#pragma once
#include <gtk/gtk.h>
G_BEGIN_DECLS

typedef struct { double value, velocity, target; } AntoSpring;
void anto_spring_init(AntoSpring *spring, double value);
void anto_spring_retarget(AntoSpring *spring, double target);
/* Frequency is in Hz, damping is the ratio to critical damping. TRUE means
 * another frame is needed. Retargeting preserves velocity. */
gboolean anto_spring_step(AntoSpring *spring, double seconds,
                         double frequency, double damping);
gboolean anto_motion_enabled(GtkWidget *widget);

/* A transform wrapper that leaves allocation, input and domain state intact. */
GtkWidget *anto_motion_bin_new(GtkWidget *child);
void anto_motion_set(GtkWidget *bin, double x, double y,
                     double scale, double opacity);
void anto_motion_animate(GtkWidget *bin, double x, double y,
                         double scale, double opacity, guint duration_ms);
/* Capture before rebuilding a page, reveal immediately after rebuilding it.
 * The old page is frozen pixels, never a second interactive widget tree. */
void anto_motion_capture(GtkWidget *bin);
void anto_motion_reveal(GtkWidget *bin, int direction);
/* Finish without emitting the 'finished' signal. */
void anto_motion_finish(GtkWidget *bin);
gboolean anto_motion_running(GtkWidget *bin);
G_END_DECLS
