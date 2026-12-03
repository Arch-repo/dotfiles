#include "backend.h"
#include "service.h"

#include <stdio.h>
#include <string.h>

static char *screenshot_directory(void) {
    const char *override = g_getenv("ANTO_MENU_SCREENSHOT_DIR");
    if (override && *override) return g_strdup(override);
    const char *pictures = g_get_user_special_dir(G_USER_DIRECTORY_PICTURES);
    g_autofree char *fallback = NULL;
    if (!pictures || !*pictures) {
        fallback = g_build_filename(g_get_home_dir(), "Pictures", NULL);
        pictures = fallback;
    }
    return g_build_filename(pictures, "Screenshots", NULL);
}

static int ensure_directory(const char *path) {
    if (g_mkdir_with_parents(path, 0700) == 0) return 0;
    return backend_error(1, "mkdir",
                         "Impossibile creare la cartella Screenshot");
}

static struct json_object *hypr_query(const char *query) {
    const char *program = backend_program("ANTO_MENU_HYPRCTL", "hyprctl");
    const char *argv[] = {program, "-j", query, NULL};
    BackendCommand result = backend_command_run(argv, NULL);
    struct json_object *json = result.status == 0
        ? json_tokener_parse(result.stdout_text) : NULL;
    backend_command_clear(&result);
    return json;
}

static char *focused_output(void) {
    struct json_object *monitors = hypr_query("monitors");
    char *name = NULL;
    if (monitors && json_object_is_type(monitors, json_type_array)) {
        for (size_t i = 0; i < json_object_array_length(monitors); i++) {
            struct json_object *monitor = json_object_array_get_idx(monitors, i);
            struct json_object *focused = NULL, *output = NULL;
            if (json_object_object_get_ex(monitor, "focused", &focused) &&
                json_object_get_boolean(focused) &&
                json_object_object_get_ex(monitor, "name", &output)) {
                name = g_strdup(json_object_get_string(output));
                break;
            }
        }
    }
    if (monitors) json_object_put(monitors);
    return name;
}

static char *active_window_geometry(void) {
    struct json_object *window = hypr_query("activewindow");
    struct json_object *at = NULL, *size = NULL;
    char *geometry = NULL;
    if (window && json_object_object_get_ex(window, "at", &at) &&
        json_object_object_get_ex(window, "size", &size) &&
        json_object_is_type(at, json_type_array) &&
        json_object_is_type(size, json_type_array) &&
        json_object_array_length(at) == 2 && json_object_array_length(size) == 2) {
        int x = json_object_get_int(json_object_array_get_idx(at, 0));
        int y = json_object_get_int(json_object_array_get_idx(at, 1));
        int w = json_object_get_int(json_object_array_get_idx(size, 0));
        int h = json_object_get_int(json_object_array_get_idx(size, 1));
        /* Hyprland and slurp already report logical coordinates. Grim owns
         * output scaling, rotation and clipping; never scale them twice. */
        if (w > 0 && h > 0)
            geometry = g_strdup_printf("%d,%d %dx%d", x, y, w, h);
    }
    if (window) json_object_put(window);
    return geometry;
}

static char *select_geometry(void) {
    const char *program = backend_program("ANTO_MENU_SLURP", "slurp");
    const char *argv[] = {program, NULL};
    BackendCommand result = backend_command_run(argv, NULL);
    char *geometry =
        result.status == 0 ? g_strdup(result.stdout_text) : g_strdup("");
    g_strstrip(geometry);
    backend_command_clear(&result);
    /* slurp exits before its last Wayland frame is necessarily retired.
     * Wait for removal of its border/dim layer before requesting pixels. */
    if (*geometry) g_usleep(200000);
    return geometry;
}

static BackendCommand grim_area(const char *geometry, GBytes **image) {
    const char *program = backend_program("ANTO_MENU_GRIM", "grim");
    const char *argv[] = {program, "-g", geometry, "-", NULL};
    return backend_command_run_bytes(argv, NULL, image);
}

static int copy_bytes(GBytes *bytes, const char *mime) {
    const char *program = backend_program("ANTO_MENU_WL_COPY", "wl-copy");
    const char *argv[] = {program, "--type", mime, NULL};
    BackendCommand result =
        backend_command_run_bytes(argv, bytes, NULL);
    if (result.status != 0 && result.stderr_text)
        fputs(result.stderr_text, stderr);
    int status = result.status;
    backend_command_clear(&result);
    return status;
}

static int screenshot(const char *mode) {
    g_autofree char *directory = screenshot_directory();
    if (backend_dry_run()) {
        g_print("DRYRUN\tcapture\t%s\t%s\n", mode, directory);
        return 0;
    }
    if (ensure_directory(directory) != 0) return 1;
    /* Let the menu's exit animation and the restored window focus settle. */
    g_usleep(300000);
    g_autofree char *geometry = NULL;
    g_autofree char *output = NULL;
    if (!strcmp(mode, "region")) {
        geometry = select_geometry();
        if (!*geometry) return 0;
    } else if (!strcmp(mode, "window")) {
        geometry = active_window_geometry();
        if (!geometry)
            return backend_error(1, "window", "Nessuna finestra attiva da catturare");
    } else {
        output = focused_output();
        if (!output || !*output)
            return backend_error(1, "monitor", "Monitor attivo non disponibile");
    }
    const char *program = backend_program("ANTO_MENU_GRIM", "grim");
    const char *argv[] = {program, output ? "-o" : "-g",
                          output ? output : geometry, "-", NULL};
    g_autoptr(GBytes) image = NULL;
    BackendCommand result = backend_command_run_bytes(argv, NULL, &image);
    int status = result.status;
    if (status || !image || !g_bytes_get_size(image)) {
        backend_notify("Screenshot non riuscito", result.stderr_text);
        if (result.stderr_text) fputs(result.stderr_text, stderr);
        backend_command_clear(&result);
        return status ? status : 1;
    }
    backend_command_clear(&result);
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    g_autofree char *stamp = g_date_time_format(now, "%Y-%m-%d_%H-%M-%S-%f");
    g_autofree char *name = g_strdup_printf("Screenshot-%s.png", stamp);
    g_autofree char *path = g_build_filename(directory, name, NULL);
    gsize length = 0;
    const char *bytes = g_bytes_get_data(image, &length);
    g_autoptr(GError) error = NULL;
    if (!g_file_set_contents_full(path, bytes, length,
            G_FILE_SET_CONTENTS_CONSISTENT, 0600, &error))
        return backend_error(1, "save", error->message);
    status = copy_bytes(image, "image/png");
    backend_notify("Screenshot", status ? "Immagine salvata; copia negli appunti non riuscita"
                                         : "Immagine salvata e copiata negli appunti");
    puts(path);
    return status;
}

static int ocr_area(void) {
    if (backend_dry_run()) {
        puts("DRYRUN\tcapture\tocr\t-");
        return 0;
    }
    g_autofree char *geometry = select_geometry();
    if (!*geometry) return 0;
    g_autoptr(GBytes) image = NULL;
    BackendCommand grim = grim_area(geometry, &image);
    if (grim.status != 0) {
        if (grim.stderr_text) fputs(grim.stderr_text, stderr);
        backend_command_clear(&grim);
        return 1;
    }
    backend_command_clear(&grim);
    const char *tesseract =
        backend_program("ANTO_MENU_TESSERACT", "tesseract");
    g_autofree char *data = g_build_filename(g_get_user_data_dir(), "anto-desktop", "tessdata", NULL);
    gboolean local_data = g_file_test(data, G_FILE_TEST_IS_DIR);
    const char *argv[] = {
        tesseract, "stdin", "stdout", "-l", "ita+eng",
        local_data ? "--tessdata-dir" : NULL, local_data ? data : NULL, NULL,
    };
    g_autoptr(GBytes) text = NULL;
    BackendCommand recognition =
        backend_command_run_bytes(argv, image, &text);
    if (recognition.status != 0) {
        if (recognition.stderr_text)
            fputs(recognition.stderr_text, stderr);
        backend_command_clear(&recognition);
        return 1;
    }
    backend_command_clear(&recognition);
    int status = copy_bytes(text, "text/plain;charset=utf-8");
    if (status == 0)
        backend_notify("OCR", "Testo riconosciuto e copiato");
    return status;
}

static int open_screenshots(void) {
    g_autofree char *target = screenshot_directory();
    if (backend_dry_run()) {
        g_print("DRYRUN\tcapture\topen\t%s\n", target);
        return 0;
    }
    if (ensure_directory(target) != 0) return 1;
    const char *program =
        backend_program("ANTO_MENU_XDG_OPEN", "xdg-open");
    const char *argv[] = {program, target, NULL};
    return backend_command_forward(argv, NULL);
}

int anto_capture_execute(int argc, char **argv) {
    (void)argc;

    extern const BackendService anto_service_capture;
    switch (backend_operation_index(&anto_service_capture, argv[0])) {
        case 0: return screenshot("region");
        case 1: return screenshot("window");
        case 2: return screenshot("output");
        case 3: return screenshot("region");
        case 4: return ocr_area();
        case 5: return open_screenshots();
        default: return 2;
    }
}
