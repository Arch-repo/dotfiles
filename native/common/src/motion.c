#include "motion.h"
#include <math.h>

void anto_spring_init(AntoSpring *spring, double value) {
    spring->value = spring->target = isfinite(value) ? value : 0;
    spring->velocity = 0;
}
void anto_spring_retarget(AntoSpring *spring, double target) {
    if (isfinite(target)) spring->target = target;
}
gboolean anto_spring_step(AntoSpring *spring, double seconds,
                         double frequency, double damping) {
    if (!isfinite(spring->value) || !isfinite(spring->velocity)) {
        anto_spring_init(spring, spring->target);
        return FALSE;
    }
    if (!isfinite(seconds) || seconds < 0) seconds = 0;
    double omega = 2 * G_PI * CLAMP(isfinite(frequency) ? frequency : 5, .1, 30);
    double ratio = CLAMP(isfinite(damping) ? damping : 1, .1, 4);
    double t = MIN(seconds, 2.0), y = spring->value - spring->target;
    double velocity = spring->velocity;
    if (fabs(ratio - 1) < 1e-4) {
        double b = velocity + omega * y, e = exp(-omega * t);
        spring->value = spring->target + (y + b * t) * e;
        spring->velocity = (velocity - omega * b * t) * e;
    } else if (ratio < 1) {
        double alpha = ratio * omega, wd = omega * sqrt(1 - ratio * ratio);
        double b = (velocity + alpha * y) / wd;
        double c = cos(wd * t), s = sin(wd * t), e = exp(-alpha * t);
        double next = y * c + b * s;
        spring->value = spring->target + next * e;
        spring->velocity = e * (-alpha * next - y * wd * s + b * wd * c);
    } else {
        double root = sqrt(ratio * ratio - 1);
        double r1 = -omega * (ratio - root), r2 = -omega * (ratio + root);
        double a = (velocity - r2 * y) / (r1 - r2), b = y - a;
        double first = a * exp(r1 * t), second = b * exp(r2 * t);
        spring->value = spring->target + first + second;
        spring->velocity = r1 * first + r2 * second;
    }
    if (fabs(spring->value - spring->target) < .001 && fabs(spring->velocity) < .01) {
        spring->value = spring->target;
        spring->velocity = 0;
        return FALSE;
    }
    return TRUE;
}

gboolean anto_motion_enabled(GtkWidget *widget) {
    gboolean enabled = TRUE;
    GtkSettings *settings = gtk_widget_get_settings(widget);
    if (settings) g_object_get(settings, "gtk-enable-animations", &enabled, NULL);
    return enabled;
}

typedef struct {
    GtkWidget parent;
    GtkWidget *child;
    double value[4], from[4], target[4], velocity[4], initial_velocity[4];
    gint64 start, page_start;
    double duration, page_progress;
    guint tick;
    int direction;
    gboolean transforming, paging;
    GskRenderNode *outgoing;
} AntoMotionBin;
typedef GtkWidgetClass AntoMotionBinClass;
G_DEFINE_TYPE(AntoMotionBin, anto_motion_bin, GTK_TYPE_WIDGET)
static guint finished_signal;

static AntoMotionBin *motion_bin(GtkWidget *widget) {
    g_return_val_if_fail(G_TYPE_CHECK_INSTANCE_TYPE(widget, anto_motion_bin_get_type()), NULL);
    return (AntoMotionBin *)widget;
}
static void discard_outgoing(AntoMotionBin *bin) {
    g_clear_pointer(&bin->outgoing, gsk_render_node_unref);
}
static void stop_tick(AntoMotionBin *bin) {
    if (bin->tick) gtk_widget_remove_tick_callback(GTK_WIDGET(bin), bin->tick);
    bin->tick = 0;
}
static void settle_without_redraw(AntoMotionBin *bin) {
    stop_tick(bin);
    bin->transforming = bin->paging = FALSE;
    for (int i = 0; i < 4; i++) {bin->value[i] = bin->target[i]; bin->velocity[i] = 0;}
    bin->page_progress = 1;
    discard_outgoing(bin);
}
static void settle(AntoMotionBin *bin) {
    settle_without_redraw(bin);
    gtk_widget_queue_allocate(GTK_WIDGET(bin));
    gtk_widget_queue_draw(GTK_WIDGET(bin));
}
static void measure(GtkWidget *widget, GtkOrientation orientation, int for_size,
                    int *minimum, int *natural, int *minimum_baseline, int *natural_baseline) {
    AntoMotionBin *bin = (AntoMotionBin *)widget;
    if (bin->child) gtk_widget_measure(bin->child, orientation, for_size,
                                      minimum, natural, minimum_baseline, natural_baseline);
    else {*minimum = *natural = 0; *minimum_baseline = *natural_baseline = -1;}
}
static void allocate(GtkWidget *widget, int width, int height, int baseline) {
    AntoMotionBin *bin = (AntoMotionBin *)widget;
    if (bin->child) {
        graphene_point_t center = GRAPHENE_POINT_INIT(width / 2.0f + bin->value[0],
                                                      height / 2.0f + bin->value[1]);
        graphene_point_t origin = GRAPHENE_POINT_INIT(-width / 2.0f, -height / 2.0f);
        GskTransform *transform = gsk_transform_translate(NULL, &center);
        transform = gsk_transform_scale(transform, bin->value[2], bin->value[2]);
        transform = gsk_transform_translate(transform, &origin);
        /* GTK picking and glass-region bounds follow the visible pane, even
         * when a pointer press lands during its entrance. Takes ownership. */
        gtk_widget_allocate(bin->child, width, height, baseline, transform);
    }
}
static void translate(GtkSnapshot *snapshot, float x, float y) {
    graphene_point_t point = GRAPHENE_POINT_INIT(x, y);
    gtk_snapshot_translate(snapshot, &point);
}
static void snapshot_content(AntoMotionBin *bin, GtkSnapshot *snapshot, gboolean capture) {
    GtkWidget *widget = GTK_WIDGET(bin);
    double progress = bin->paging ? bin->page_progress : 1;
    double inv = 1.0 - progress;
    double eased = 1.0 - inv * inv * inv * inv;
    float w = (float)gtk_widget_get_width(widget);
    float h = (float)gtk_widget_get_height(widget);
    if (bin->outgoing && progress < 1) {
        double out_scale = 1.0 - 0.04 * eased;
        double out_opacity = CLAMP(1.0 - eased * 1.15, 0.0, 1.0);
        gtk_snapshot_save(snapshot);
        translate(snapshot, -bin->direction * 14.0 * eased + w * 0.5f, h * 0.5f);
        gtk_snapshot_scale(snapshot, (float)out_scale, (float)out_scale);
        translate(snapshot, -w * 0.5f, -h * 0.5f);
        gtk_snapshot_push_opacity(snapshot, out_opacity);
        gtk_snapshot_append_node(snapshot, bin->outgoing);
        gtk_snapshot_pop(snapshot);
        gtk_snapshot_restore(snapshot);
    }
    if (!bin->child) return;
    gtk_snapshot_save(snapshot);
    if (progress < 1) {
        double in_scale = 0.96 + 0.04 * eased;
        translate(snapshot, bin->direction * 20.0 * (1.0 - eased) + w * 0.5f, h * 0.5f);
        gtk_snapshot_scale(snapshot, (float)in_scale, (float)in_scale);
        translate(snapshot, -w * 0.5f, -h * 0.5f);
        gtk_snapshot_push_opacity(snapshot, eased);
    }
    if (capture) {
        GdkPaintable *paintable = gtk_widget_paintable_new(bin->child);
        gdk_paintable_snapshot(paintable, GDK_SNAPSHOT(snapshot),
                               gtk_widget_get_width(widget), gtk_widget_get_height(widget));
        g_object_unref(paintable);
    } else gtk_widget_snapshot_child(widget, bin->child, snapshot);
    if (progress < 1) gtk_snapshot_pop(snapshot);
    gtk_snapshot_restore(snapshot);
}
static void snapshot(GtkWidget *widget, GtkSnapshot *snapshot) {
    AntoMotionBin *bin = (AntoMotionBin *)widget;
    gtk_snapshot_save(snapshot);
    double opacity = CLAMP(bin->value[3], 0, 1);
    if (opacity < 1) gtk_snapshot_push_opacity(snapshot, opacity);
    snapshot_content(bin, snapshot, FALSE);
    if (opacity < 1) gtk_snapshot_pop(snapshot);
    gtk_snapshot_restore(snapshot);
}
static gboolean frame(GtkWidget *widget, GdkFrameClock *clock, gpointer data) {
    (void)data;
    AntoMotionBin *bin = (AntoMotionBin *)widget;
    gint64 now = gdk_frame_clock_get_frame_time(clock);
    gboolean finished = FALSE;
    if (!anto_motion_enabled(widget)) {
        finished = bin->transforming;
        /* The current callback removes itself when returning FALSE. */
        bin->tick = 0;
        settle(bin);
    } else {
        if (bin->transforming) {
            double t = CLAMP((now - bin->start) / (bin->duration * 1000), 0, 1);
            double t2 = t * t, t3 = t2 * t;
            for (int i = 0; i < 4; i++) {
                double v = bin->initial_velocity[i] * bin->duration / 1000;
                bin->value[i] = (2*t3-3*t2+1)*bin->from[i] +
                    (t3-2*t2+t)*v + (-2*t3+3*t2)*bin->target[i];
                bin->velocity[i] = ((6*t2-6*t)*bin->from[i] +
                    (3*t2-4*t+1)*v + (-6*t2+6*t)*bin->target[i]) * 1000 / bin->duration;
            }
            if (t >= 1) {
                bin->transforming = FALSE;
                finished = TRUE;
                for (int i = 0; i < 4; i++) {bin->value[i] = bin->target[i];bin->velocity[i] = 0;}
            }
        }
        if (bin->paging) {
            bin->page_progress = CLAMP((now - bin->page_start) / 240000.0, 0, 1);
            if (bin->page_progress >= 1) {bin->paging = FALSE;discard_outgoing(bin);}
        }
        gtk_widget_queue_allocate(widget);
        gtk_widget_queue_draw(widget);
    }
    gboolean active = bin->transforming || bin->paging;
    if (!active) bin->tick = 0;
    if (finished) g_signal_emit(bin, finished_signal, 0);
    /* A completion handler may retarget or destroy the wrapper. */
    return active;
}
static void ensure_tick(AntoMotionBin *bin) {
    if (!bin->tick && gtk_widget_get_mapped(GTK_WIDGET(bin)))
        bin->tick = gtk_widget_add_tick_callback(GTK_WIDGET(bin), frame, NULL, NULL);
}
static void unmap(GtkWidget *widget) {
    settle_without_redraw((AntoMotionBin *)widget);
    GTK_WIDGET_CLASS(anto_motion_bin_parent_class)->unmap(widget);
}
static void dispose(GObject *object) {
    AntoMotionBin *bin = (AntoMotionBin *)object;
    settle_without_redraw(bin);
    if (bin->child) {gtk_widget_unparent(bin->child);bin->child = NULL;}
    G_OBJECT_CLASS(anto_motion_bin_parent_class)->dispose(object);
}
static void anto_motion_bin_class_init(AntoMotionBinClass *class) {
    class->measure = measure;
    class->size_allocate = allocate;
    class->snapshot = snapshot;
    class->unmap = unmap;
    G_OBJECT_CLASS(class)->dispose = dispose;
    finished_signal = g_signal_new("finished", G_TYPE_FROM_CLASS(class), G_SIGNAL_RUN_LAST,
                                  0, NULL, NULL, NULL, G_TYPE_NONE, 0);
}
static void anto_motion_bin_init(AntoMotionBin *bin) {
    bin->value[2] = bin->value[3] = bin->target[2] = bin->target[3] = 1;
    bin->page_progress = 1;
    gtk_widget_set_overflow(GTK_WIDGET(bin), GTK_OVERFLOW_HIDDEN);
}
GtkWidget *anto_motion_bin_new(GtkWidget *child) {
    AntoMotionBin *bin = g_object_new(anto_motion_bin_get_type(), NULL);
    bin->child = child;
    gtk_widget_set_parent(child, GTK_WIDGET(bin));
    return GTK_WIDGET(bin);
}
void anto_motion_set(GtkWidget *widget, double x, double y, double scale, double opacity) {
    AntoMotionBin *bin = motion_bin(widget);if (!bin) return;
    if (!bin->paging) stop_tick(bin);
    double values[] = {x, y, CLAMP(scale, .01, 2), CLAMP(opacity, 0, 1)};
    for (int i = 0; i < 4; i++) {bin->value[i] = bin->target[i] = values[i];bin->velocity[i] = 0;}
    bin->transforming = FALSE;
    if (bin->paging) ensure_tick(bin);
    gtk_widget_queue_allocate(widget);
    gtk_widget_queue_draw(widget);
}
void anto_motion_animate(GtkWidget *widget, double x, double y, double scale,
                         double opacity, guint duration_ms) {
    AntoMotionBin *bin = motion_bin(widget);if (!bin) return;
    double target[] = {x, y, CLAMP(scale, .01, 2), CLAMP(opacity, 0, 1)};
    for (int i = 0; i < 4; i++) {
        bin->from[i] = bin->value[i];bin->target[i] = target[i];
        bin->initial_velocity[i] = bin->velocity[i];
    }
    bin->start = g_get_monotonic_time();
    bin->duration = MAX(duration_ms, 1u);
    bin->transforming = TRUE;
    if (!duration_ms || !gtk_widget_get_mapped(widget) || !anto_motion_enabled(widget)) {
        settle(bin);g_signal_emit(bin, finished_signal, 0);return;
    }
    ensure_tick(bin);
}
void anto_motion_capture(GtkWidget *widget) {
    AntoMotionBin *bin = motion_bin(widget);if (!bin) return;
    if (!gtk_widget_get_mapped(widget) || !anto_motion_enabled(widget)) {discard_outgoing(bin);return;}
    GtkSnapshot *snapshot = gtk_snapshot_new();
    snapshot_content(bin, snapshot, TRUE);
    GskRenderNode *node = gtk_snapshot_free_to_node(snapshot);
    discard_outgoing(bin);
    if (node) {
        /* Flatten interrupted transitions: rapid navigation cannot accumulate
         * an unbounded chain of old pages or keep their widget trees alive. */
        GtkNative *native = gtk_widget_get_native(widget);
        GskRenderer *renderer = native ? gtk_native_get_renderer(native) : NULL;
        graphene_rect_t bounds = GRAPHENE_RECT_INIT(0, 0,
            gtk_widget_get_width(widget), gtk_widget_get_height(widget));
        if (renderer && bounds.size.width > 0 && bounds.size.height > 0) {
            GdkTexture *texture = gsk_renderer_render_texture(renderer, node, &bounds);
            if (texture) {bin->outgoing = gsk_texture_node_new(texture, &bounds);g_object_unref(texture);}
        }
        gsk_render_node_unref(node);
    }
    bin->paging = FALSE;bin->page_progress = 1;
}
void anto_motion_reveal(GtkWidget *widget, int direction) {
    AntoMotionBin *bin = motion_bin(widget);if (!bin) return;
    bin->direction = direction < 0 ? -1 : direction > 0 ? 1 : 0;
    if (!gtk_widget_get_mapped(widget) || !anto_motion_enabled(widget)) {bin->paging = FALSE;bin->page_progress = 1;discard_outgoing(bin);return;}
    bin->page_start = g_get_monotonic_time();bin->page_progress = 0;bin->paging = TRUE;
    ensure_tick(bin);gtk_widget_queue_draw(widget);
}
void anto_motion_finish(GtkWidget *widget) {
    AntoMotionBin *bin = motion_bin(widget);if (bin) settle(bin);
}
gboolean anto_motion_running(GtkWidget *widget) {
    AntoMotionBin *bin = motion_bin(widget);
    return bin && (bin->transforming || bin->paging);
}
