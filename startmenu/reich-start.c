/*
 * reich-start — ReichArch Start menu (GTK4 + wlr-layer-shell, C).
 *
 * A small resident daemon that owns the Windows-7-style Start menu surface
 * and toggles it over a Unix socket ($XDG_RUNTIME_DIR/reich-start.sock) so the
 * Python panel never builds or scans a single widget. It mirrors the former
 * lib/reich_start_menu.py: programs list with search, places sidebar, power
 * menu, Escape / ✕ / focus-loss / pointer-leave close paths.
 */
#include <gtk/gtk.h>
#include <gtk4-layer-shell/gtk4-layer-shell.h>
#include <gio/gunixsocketaddress.h>
#include <gio/gio.h>

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SOCKET_NAME "reich-start.sock"
#define MAX_ROWS 100
#define ORB_PATH "/usr/share/pixmaps/reicharch-orb.png"

typedef struct {
    char font_family[128];
    int font_size;
    int panel_height;
    gboolean panel_bottom;
} UiConfig;

typedef struct {
    char *name;
    char *exec;
    char *icon;
    gboolean terminal;
} Entry;

typedef struct {
    GtkApplication *app;
    GtkWindow *win;
    GtkListBox *list;
    GtkSearchEntry *search;
    GtkWindow *power_win;
    GtkCssProvider *provider;
    GSocketService *service;
    UiConfig ui;
    GPtrArray *entries; /* Entry* */
    guint leave_source;
    gboolean was_active;
    gint64 last_deactivate_us;
} Start;

static Start *g_start;

static void hide_menu(void);
static void hide_power_menu(void);
static void show_menu(void);
static void toggle_menu(void);

/* ------------------------------------------------------------------ */
/* Config                                                              */

static void load_ui(UiConfig *ui) {
    snprintf(ui->font_family, sizeof(ui->font_family),
             "JetBrainsMono Nerd Font");
    ui->font_size = 15;
    ui->panel_height = 40;
    ui->panel_bottom = TRUE;
    char *path = g_build_filename(g_get_user_config_dir(), "reichdesk",
                                  "ui.conf", NULL);
    FILE *f = fopen(path, "r");
    g_free(path);
    if (f == NULL) {
        return;
    }
    char line[512];
    while (fgets(line, sizeof(line), f) != NULL) {
        char *s = g_strstrip(line);
        if (*s == '\0' || *s == '#') {
            continue;
        }
        char *eq = strchr(s, '=');
        if (eq == NULL) {
            continue;
        }
        *eq = '\0';
        char *key = g_strstrip(s);
        char *val = g_strstrip(eq + 1);
        if (strcmp(key, "font_family") == 0 && *val != '\0') {
            snprintf(ui->font_family, sizeof(ui->font_family), "%s", val);
        } else if (strcmp(key, "font_size") == 0) {
            int v = atoi(val);
            if (v >= 6 && v <= 36) {
                ui->font_size = v;
            }
        } else if (strcmp(key, "panel_height") == 0) {
            int v = atoi(val);
            if (v >= 20 && v <= 60) {
                ui->panel_height = v;
            }
        } else if (strcmp(key, "panel_position") == 0) {
            ui->panel_bottom = strcmp(val, "bottom") == 0;
        }
    }
    fclose(f);
}

/* ------------------------------------------------------------------ */
/* CSS                                                                 */

static char *build_css(const UiConfig *ui) {
    int small = ui->font_size - 2;
    if (small < 9) {
        small = 9;
    }
    return g_strdup_printf(
        "window { background-color: transparent; }\n"
        ".start-scrim { background-color: rgba(3, 1, 7, 0.58); }\n"
        ".start-card {\n"
        "    background-color: #0b0514; border: 1px solid #5a2d8a;\n"
        "    border-radius: 10px;\n"
        "    box-shadow: 0 10px 30px rgba(0, 0, 0, 0.65);\n"
        "}\n"
        ".start-card label {\n"
        "    color: #e9dbff; font-family: \"%s\", monospace;\n"
        "    font-size: %dpx;\n"
        "}\n"
        ".start-head {\n"
        "    background-image: linear-gradient(180deg, #1b0a30, #0d0618);\n"
        "    border-radius: 10px 10px 0 0; padding: 10px 12px;\n"
        "    border-bottom: 2px solid #3ddc84;\n"
        "}\n"
        "label.start-user { font-size: %dpx; font-weight: bold; color: #f6efff; }\n"
        "label.start-host { font-size: %dpx; color: #a98bc9; }\n"
        ".start-close {\n"
        "    background: transparent; border: none; border-radius: 12px;\n"
        "    min-width: 24px; min-height: 24px; padding: 0; color: #a98bc9;\n"
        "}\n"
        ".start-close:hover { background-color: #3b1d5c; color: #3ddc84; }\n"
        "label.start-section {\n"
        "    font-size: %dpx; color: #8f6fb0; padding: 2px 8px;\n"
        "}\n"
        ".start-list { background: transparent; }\n"
        ".start-item { padding: 6px 8px; border-radius: 6px; }\n"
        ".start-item:hover { background-color: #24123f; }\n"
        ".start-item:selected { background-color: #7b2cbf; }\n"
        ".start-item:selected label { color: #ffffff; }\n"
        ".start-side {\n"
        "    background-color: #080310; border-left: 1px solid #2a163f;\n"
        "    padding: 8px;\n"
        "}\n"
        ".start-side button {\n"
        "    background: transparent; border: none; border-radius: 6px;\n"
        "    padding: 7px 8px; color: #cdb6e6;\n"
        "}\n"
        ".start-side button:hover { background-color: #24123f; color: #ffffff; }\n"
        ".start-side button label { font-size: %dpx; }\n"
        ".start-foot {\n"
        "    background-color: #0a0412; border-top: 1px solid #2a163f;\n"
        "    border-radius: 0 0 10px 10px; padding: 8px;\n"
        "}\n"
        ".start-foot entry {\n"
        "    background-color: #140826; border: 1px solid #5a2d8a;\n"
        "    border-radius: 6px; color: #f2e9ff; padding: 6px 8px;\n"
        "}\n"
        ".start-foot entry:focus { border-color: #3ddc84; }\n"
        ".start-power {\n"
        "    min-width: 30px; min-height: 30px; border-radius: 15px;\n"
        "    background-image: radial-gradient(circle at 35%% 30%%,\n"
        "        #a8ffcb, #22a05f 62%%, #0a5c37);\n"
        "    border: 1px solid #8affc1; color: #04120a; font-weight: bold;\n"
        "}\n"
        ".start-power:hover {\n"
        "    background-image: radial-gradient(circle at 35%% 30%%,\n"
        "        #d0ffe4, #3ddc84 62%%, #127a4c);\n"
        "}\n"
        ".start-power-menu {\n"
        "    background-color: #120726; border: 1px solid #5a2d8a;\n"
        "    border-radius: 8px; padding: 6px;\n"
        "}\n"
        ".start-power-menu button {\n"
        "    background: transparent; border: none; border-radius: 5px;\n"
        "    padding: 7px 10px; color: #e9dbff;\n"
        "}\n"
        ".start-power-menu button:hover { background-color: #2a1150; color: #3ddc84; }\n"
        ".start-power-menu label { font-size: %dpx; }\n",
        ui->font_family, ui->font_size, ui->font_size + 2, small, small,
        small, small);
}

static void apply_css(Start *st) {
    GdkDisplay *display = gdk_display_get_default();
    if (display == NULL) {
        return;
    }
    if (st->provider != NULL) {
        gtk_style_context_remove_provider_for_display(
            display, GTK_STYLE_PROVIDER(st->provider));
        g_object_unref(st->provider);
    }
    st->provider = gtk_css_provider_new();
    char *css = build_css(&st->ui);
    gtk_css_provider_load_from_string(st->provider, css);
    g_free(css);
    gtk_style_context_add_provider_for_display(
        display, GTK_STYLE_PROVIDER(st->provider),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
}

/* ------------------------------------------------------------------ */
/* Desktop entries                                                     */

static void entry_free(gpointer p) {
    Entry *e = p;
    if (e == NULL) {
        return;
    }
    g_free(e->name);
    g_free(e->exec);
    g_free(e->icon);
    g_free(e);
}

static char *strip_field_codes(const char *exec) {
    static const char *codes[] = {"%u", "%U", "%f", "%F", "%i", "%c", "%k"};
    GString *out = g_string_new(NULL);
    for (const char *p = exec; *p != '\0'; p++) {
        gboolean skip = FALSE;
        if (*p == '%') {
            for (gsize i = 0; i < G_N_ELEMENTS(codes); i++) {
                if (strncmp(p, codes[i], 2) == 0) {
                    p++;
                    skip = TRUE;
                    break;
                }
            }
        }
        if (!skip) {
            g_string_append_c(out, *p);
        }
    }
    return g_string_free(out, FALSE);
}

static Entry *parse_entry(const char *path) {
    GKeyFile *kf = g_key_file_new();
    if (!g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL)) {
        g_key_file_free(kf);
        return NULL;
    }
    gboolean no_display = g_key_file_get_boolean(
        kf, "Desktop Entry", "NoDisplay", NULL);
    gboolean hidden = g_key_file_get_boolean(
        kf, "Desktop Entry", "Hidden", NULL);
    char *name = g_key_file_get_string(kf, "Desktop Entry", "Name", NULL);
    char *exec = g_key_file_get_string(kf, "Desktop Entry", "Exec", NULL);
    char *icon = g_key_file_get_string(kf, "Desktop Entry", "Icon", NULL);
    gboolean terminal = g_key_file_get_boolean(
        kf, "Desktop Entry", "Terminal", NULL);
    g_key_file_free(kf);
    if (no_display || hidden || name == NULL || exec == NULL) {
        g_free(name);
        g_free(exec);
        g_free(icon);
        return NULL;
    }
    g_strstrip(name);
    g_strstrip(exec);
    if (*name == '\0' || *exec == '\0') {
        g_free(name);
        g_free(exec);
        g_free(icon);
        return NULL;
    }
    Entry *e = g_new0(Entry, 1);
    e->name = name;
    e->exec = strip_field_codes(exec);
    e->icon = icon;
    e->terminal = terminal;
    g_free(exec);
    return e;
}

static gint cmp_str(gconstpointer a, gconstpointer b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static gint cmp_entry(gconstpointer a, gconstpointer b) {
    const Entry *ea = *(const Entry *const *)a;
    const Entry *eb = *(const Entry *const *)b;
    return g_ascii_strcasecmp(ea->name, eb->name);
}

static void scan_dir(const char *dir, GPtrArray *out, GHashTable *seen) {
    GDir *d = g_dir_open(dir, 0, NULL);
    if (d == NULL) {
        return;
    }
    GPtrArray *files = g_ptr_array_new_with_free_func(g_free);
    const char *n;
    while ((n = g_dir_read_name(d)) != NULL) {
        if (g_str_has_suffix(n, ".desktop")) {
            g_ptr_array_add(files, g_strdup(n));
        }
    }
    g_dir_close(d);
    g_ptr_array_sort(files, cmp_str);
    for (guint i = 0; i < files->len; i++) {
        char *path = g_build_filename(dir, files->pdata[i], NULL);
        Entry *e = parse_entry(path);
        g_free(path);
        if (e == NULL) {
            continue;
        }
        if (g_hash_table_contains(seen, e->name)) {
            entry_free(e);
            continue;
        }
        g_hash_table_add(seen, g_strdup(e->name));
        g_ptr_array_add(out, e);
    }
    g_ptr_array_unref(files);
}

static void reload_entries(Start *st) {
    if (st->entries != NULL) {
        g_ptr_array_unref(st->entries);
    }
    st->entries = g_ptr_array_new_with_free_func(entry_free);
    GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal,
                                              g_free, NULL);
    scan_dir("/usr/share/applications", st->entries, seen);
    char *user = g_build_filename(g_get_user_data_dir(), "applications", NULL);
    scan_dir(user, st->entries, seen);
    g_free(user);
    g_hash_table_unref(seen);
    g_ptr_array_sort(st->entries, cmp_entry);
}

/* ------------------------------------------------------------------ */
/* Launching                                                           */

static void child_setsid(gpointer data) {
    (void)data;
    setsid();
}

/* Spawn a desktop app detached with a clean environment (never leak the
 * layer-shell LD_PRELOAD into GTK3 clients). */
static gboolean launch_argv(char **argv) {
    if (argv == NULL || argv[0] == NULL) {
        return FALSE;
    }
    char **env = g_get_environ();
    env = g_environ_unsetenv(env, "LD_PRELOAD");
    GError *error = NULL;
    gboolean ok = g_spawn_async(NULL, argv, env,
                                G_SPAWN_SEARCH_PATH |
                                G_SPAWN_STDOUT_TO_DEV_NULL |
                                G_SPAWN_STDERR_TO_DEV_NULL,
                                child_setsid, NULL, NULL, &error);
    if (!ok) {
        if (error != NULL) {
            fprintf(stderr, "reich-start: launch %s: %s\n", argv[0],
                    error->message);
            g_error_free(error);
        }
        g_strfreev(env);
        return FALSE;
    }
    g_strfreev(env);
    return TRUE;
}

static gboolean launch_entry(const Entry *e) {
    if (e == NULL) {
        return FALSE;
    }
    char *stripped = strip_field_codes(e->exec);
    int argc = 0;
    char **argv = NULL;
    GError *error = NULL;
    if (!g_shell_parse_argv(stripped, &argc, &argv, &error) || argc == 0) {
        if (error != NULL) {
            g_error_free(error);
        }
        g_free(stripped);
        return FALSE;
    }
    g_free(stripped);
    GPtrArray *full = g_ptr_array_new();
    if (e->terminal) {
        g_ptr_array_add(full, (gpointer)"foot");
        g_ptr_array_add(full, (gpointer)"-e");
    }
    for (int i = 0; i < argc; i++) {
        g_ptr_array_add(full, argv[i]);
    }
    g_ptr_array_add(full, NULL);
    gboolean ok = launch_argv((char **)full->pdata);
    g_ptr_array_unref(full);
    g_strfreev(argv);
    return ok;
}

static void launch_simple(const char *a, const char *b, const char *c) {
    char *argv[5];
    int n = 0;
    argv[n++] = (char *)a;
    if (b != NULL) {
        argv[n++] = (char *)b;
    }
    if (c != NULL) {
        argv[n++] = (char *)c;
    }
    argv[n] = NULL;
    launch_argv(argv);
}

/* ------------------------------------------------------------------ */
/* Menu rows                                                           */

static GtkWidget *make_icon(const char *name, int size) {
    GtkWidget *img;
    if (name != NULL && g_path_is_absolute(name) &&
        g_file_test(name, G_FILE_TEST_EXISTS)) {
        img = gtk_image_new_from_file(name);
    } else {
        img = gtk_image_new_from_icon_name(
            (name != NULL && *name != '\0') ? name
                                            : "application-x-executable");
    }
    gtk_image_set_pixel_size(GTK_IMAGE(img), size);
    return img;
}

static void refill(Start *st) {
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(GTK_WIDGET(st->list))) != NULL) {
        gtk_list_box_remove(st->list, child);
    }
    const char *raw = gtk_editable_get_text(GTK_EDITABLE(st->search));
    char *query = g_utf8_strdown(raw != NULL ? raw : "", -1);
    g_strstrip(query);
    int count = 0;
    for (guint i = 0; i < st->entries->len && count < MAX_ROWS; i++) {
        Entry *e = st->entries->pdata[i];
        if (*query != '\0') {
            char *lower = g_utf8_strdown(e->name, -1);
            gboolean match = strstr(lower, query) != NULL;
            g_free(lower);
            if (!match) {
                continue;
            }
        }
        GtkWidget *row = gtk_list_box_row_new();
        gtk_widget_add_css_class(row, "start-item");
        g_object_set_data(G_OBJECT(row), "entry", e);
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_box_append(GTK_BOX(box), make_icon(e->icon, 18));
        GtkWidget *label = gtk_label_new(e->name);
        gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
        gtk_box_append(GTK_BOX(box), label);
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
        gtk_list_box_append(st->list, row);
        count++;
    }
    g_free(query);
    GtkListBoxRow *first = gtk_list_box_get_row_at_index(st->list, 0);
    if (first != NULL) {
        gtk_list_box_select_row(st->list, first);
    }
}

/* ------------------------------------------------------------------ */
/* Show / hide                                                         */

static void cancel_leave(Start *st) {
    if (st->leave_source != 0) {
        g_source_remove(st->leave_source);
        st->leave_source = 0;
    }
}

static void place_window(Start *st) {
    gboolean bottom = st->ui.panel_bottom;
    int margin = st->ui.panel_height + 2;
    gtk_layer_set_anchor(st->win, GTK_LAYER_SHELL_EDGE_TOP, !bottom);
    gtk_layer_set_anchor(st->win, GTK_LAYER_SHELL_EDGE_BOTTOM, bottom);
    gtk_layer_set_anchor(st->win, GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
    gtk_layer_set_anchor(st->win, GTK_LAYER_SHELL_EDGE_RIGHT, FALSE);
    gtk_layer_set_margin(st->win, GTK_LAYER_SHELL_EDGE_LEFT, 6);
    gtk_layer_set_margin(st->win, GTK_LAYER_SHELL_EDGE_BOTTOM,
                         bottom ? margin : 0);
    gtk_layer_set_margin(st->win, GTK_LAYER_SHELL_EDGE_TOP,
                         bottom ? 0 : margin);
}

static gboolean grab_focus_idle(gpointer data) {
    (void)data;
    if (g_start != NULL && g_start->win != NULL &&
        gtk_widget_get_visible(GTK_WIDGET(g_start->win))) {
        gtk_widget_grab_focus(GTK_WIDGET(g_start->search));
    }
    return G_SOURCE_REMOVE;
}

static void hide_power_menu(void) {
    Start *st = g_start;
    if (st != NULL && st->power_win != NULL) {
        gtk_widget_set_visible(GTK_WIDGET(st->power_win), FALSE);
    }
}

static void hide_menu(void) {
    Start *st = g_start;
    if (st == NULL || st->win == NULL ||
        !gtk_widget_get_visible(GTK_WIDGET(st->win))) {
        return;
    }
    cancel_leave(st);
    hide_power_menu();
    gtk_widget_set_visible(GTK_WIDGET(st->win), FALSE);
    st->was_active = FALSE;
}

static void show_menu(void) {
    Start *st = g_start;
    if (st == NULL || st->win == NULL) {
        return;
    }
    if (gtk_widget_get_visible(GTK_WIDGET(st->win))) {
        return;
    }
    int old_size = st->ui.font_size;
    int old_height = st->ui.panel_height;
    gboolean old_bottom = st->ui.panel_bottom;
    char old_font[128];
    snprintf(old_font, sizeof(old_font), "%s", st->ui.font_family);
    load_ui(&st->ui);
    if (st->ui.font_size != old_size ||
        st->ui.panel_height != old_height ||
        st->ui.panel_bottom != old_bottom ||
        strcmp(st->ui.font_family, old_font) != 0) {
        apply_css(st);
    }
    place_window(st);
    reload_entries(st);
    gtk_editable_set_text(GTK_EDITABLE(st->search), "");
    refill(st);
    st->was_active = FALSE;
    gtk_window_present(st->win);
    gtk_widget_grab_focus(GTK_WIDGET(st->search));
    g_idle_add(grab_focus_idle, NULL);
}

static void toggle_menu(void) {
    Start *st = g_start;
    if (st == NULL || st->win == NULL) {
        return;
    }
    if (gtk_widget_get_visible(GTK_WIDGET(st->win))) {
        hide_menu();
        return;
    }
    /* Clicking the orb while the menu is open first steals focus (which hides
     * the menu) and then delivers the click: swallow that toggle. */
    if (g_get_monotonic_time() - st->last_deactivate_us < 250000) {
        return;
    }
    show_menu();
}

/* ------------------------------------------------------------------ */
/* Signal handlers                                                     */

static gboolean on_key(GtkEventControllerKey *controller, guint keyval,
                       guint keycode, GdkModifierType state, gpointer data) {
    (void)controller;
    (void)keycode;
    (void)state;
    (void)data;
    Start *st = g_start;
    if (keyval == GDK_KEY_Escape) {
        if (st->power_win != NULL &&
            gtk_widget_get_visible(GTK_WIDGET(st->power_win))) {
            hide_power_menu();
        } else {
            hide_menu();
        }
        return TRUE;
    }
    if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter) {
        GtkListBoxRow *row = gtk_list_box_get_selected_row(st->list);
        if (row != NULL) {
            Entry *e = g_object_get_data(G_OBJECT(row), "entry");
            if (launch_entry(e)) {
                hide_menu();
            }
        }
        return TRUE;
    }
    if (keyval == GDK_KEY_Down || keyval == GDK_KEY_Up) {
        GtkListBoxRow *row = gtk_list_box_get_selected_row(st->list);
        int count = 0;
        for (GtkWidget *c = gtk_widget_get_first_child(GTK_WIDGET(st->list));
             c != NULL; c = gtk_widget_get_next_sibling(c)) {
            count++;
        }
        int index = row != NULL ? gtk_list_box_row_get_index(row) : -1;
        index += (keyval == GDK_KEY_Down) ? 1 : -1;
        if (index < 0) {
            index = 0;
        }
        if (index >= count) {
            index = count - 1;
        }
        if (index >= 0) {
            GtkListBoxRow *target =
                gtk_list_box_get_row_at_index(st->list, index);
            if (target != NULL) {
                gtk_list_box_select_row(st->list, target);
            }
        }
        return TRUE;
    }
    return FALSE;
}

static void on_motion_enter(GtkEventControllerMotion *controller,
                            double x, double y, gpointer data) {
    (void)controller;
    (void)x;
    (void)y;
    (void)data;
    cancel_leave(g_start);
}

static gboolean leave_timeout(gpointer data) {
    (void)data;
    if (g_start != NULL) {
        g_start->leave_source = 0;
    }
    hide_menu();
    return G_SOURCE_REMOVE;
}

static void on_motion_leave(GtkEventControllerMotion *controller,
                            gpointer data) {
    (void)controller;
    (void)data;
    Start *st = g_start;
    if (st == NULL || st->win == NULL ||
        !gtk_widget_get_visible(GTK_WIDGET(st->win))) {
        return;
    }
    /* The power card is a separate layer surface: moving from the menu to
     * the card leaves the main surface, so keep the menu open until the card
     * closes or focus is lost. */
    if (st->power_win != NULL &&
        gtk_widget_get_visible(GTK_WIDGET(st->power_win))) {
        cancel_leave(st);
        return;
    }
    cancel_leave(st);
    st->leave_source = g_timeout_add(260, leave_timeout, NULL);
}

static void on_active(GObject *object, GParamSpec *pspec, gpointer data) {
    (void)pspec;
    (void)data;
    Start *st = g_start;
    if (st == NULL) {
        return;
    }
    gboolean active = gtk_window_is_active(GTK_WINDOW(object));
    if (active) {
        st->was_active = TRUE;
    } else if (st->was_active) {
        st->last_deactivate_us = g_get_monotonic_time();
        hide_menu();
    }
}

static void on_row_activated(GtkListBox *list, GtkListBoxRow *row,
                             gpointer data) {
    (void)list;
    (void)data;
    Entry *e = g_object_get_data(G_OBJECT(row), "entry");
    if (launch_entry(e)) {
        hide_menu();
    }
}

static void on_search_changed(GtkSearchEntry *entry, gpointer data) {
    (void)entry;
    refill(data);
}

static void on_search_stop(GtkSearchEntry *entry, gpointer data) {
    (void)entry;
    (void)data;
    hide_menu();
}

static void on_close_clicked(GtkButton *button, gpointer data) {
    (void)button;
    (void)data;
    hide_menu();
}

static void on_side_clicked(GtkButton *button, gpointer data) {
    (void)button;
    const char *cmd = data;
    if (strcmp(cmd, "home") == 0) {
        const char *home = g_get_home_dir();
        launch_simple("pcmanfm", home, NULL);
    } else if (strcmp(cmd, "projects") == 0) {
        const char *home = g_get_home_dir();
        char *proj = g_build_filename(home, "projects", NULL);
        launch_simple("pcmanfm", proj, NULL);
        g_free(proj);
    } else if (strcmp(cmd, "terminal") == 0) {
        launch_simple("foot", NULL, NULL);
    } else if (strcmp(cmd, "files") == 0) {
        launch_simple("pcmanfm", NULL, NULL);
    } else if (strcmp(cmd, "settings") == 0) {
        launch_simple("reich-settings", NULL, NULL);
    } else if (strcmp(cmd, "restart") == 0) {
        launch_simple("reichdesk", "restart", NULL);
    } else if (strcmp(cmd, "stop") == 0) {
        launch_simple("reichdesk", "stop", NULL);
    }
    hide_menu();
}

/* A layer-shell card (not GtkPopover: a popover on a layer surface creates a
 * parentless xdg popup, which the compositor cannot place and which leaves
 * GTK blocked waiting for a configure). */
static void place_power_window(Start *st) {
    gboolean bottom = st->ui.panel_bottom;
    gtk_layer_set_anchor(st->power_win, GTK_LAYER_SHELL_EDGE_TOP, !bottom);
    gtk_layer_set_anchor(st->power_win, GTK_LAYER_SHELL_EDGE_BOTTOM, bottom);
    gtk_layer_set_anchor(st->power_win, GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
    gtk_layer_set_anchor(st->power_win, GTK_LAYER_SHELL_EDGE_RIGHT, FALSE);
    gtk_layer_set_margin(st->power_win, GTK_LAYER_SHELL_EDGE_LEFT, 360);
    int offset = st->ui.panel_height + 2 + (bottom ? 56 : 340);
    gtk_layer_set_margin(st->power_win, GTK_LAYER_SHELL_EDGE_BOTTOM,
                         bottom ? offset : 0);
    gtk_layer_set_margin(st->power_win, GTK_LAYER_SHELL_EDGE_TOP,
                         bottom ? 0 : offset);
}

static void ensure_power_window(Start *st) {
    if (st->power_win != NULL) {
        return;
    }
    GtkWidget *win = gtk_window_new();
    gtk_window_set_application(GTK_WINDOW(win), st->app);
    gtk_window_set_decorated(GTK_WINDOW(win), FALSE);
    gtk_layer_init_for_window(GTK_WINDOW(win));
    gtk_layer_set_namespace(GTK_WINDOW(win), "reich-start-power");
    gtk_layer_set_layer(GTK_WINDOW(win), GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_exclusive_zone(GTK_WINDOW(win), 0);
    gtk_layer_set_keyboard_mode(GTK_WINDOW(win),
                                GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    gtk_window_set_default_size(GTK_WINDOW(win), 190, -1);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_add_css_class(box, "start-power-menu");
    const char *labels[] = {"Restart desktop", "Close session"};
    const char *cmds[] = {"restart", "stop"};
    for (int i = 0; i < 2; i++) {
        GtkWidget *row = gtk_button_new_with_label(labels[i]);
        g_signal_connect(row, "clicked", G_CALLBACK(on_side_clicked),
                         (gpointer)cmds[i]);
        gtk_box_append(GTK_BOX(box), row);
    }
    gtk_window_set_child(GTK_WINDOW(win), box);
    st->power_win = GTK_WINDOW(win);
}

static void on_power_clicked(GtkButton *button, gpointer data) {
    (void)button;
    (void)data;
    Start *st = g_start;
    if (st->power_win != NULL &&
        gtk_widget_get_visible(GTK_WIDGET(st->power_win))) {
        hide_power_menu();
        return;
    }
    ensure_power_window(st);
    place_power_window(st);
    gtk_window_present(st->power_win);
}

/* ------------------------------------------------------------------ */
/* Widget construction                                                 */

static GtkWidget *make_label(const char *text, const char *css_class,
                             float xalign) {
    GtkWidget *label = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(label), xalign);
    if (css_class != NULL) {
        gtk_widget_add_css_class(label, css_class);
    }
    return label;
}

static GtkWidget *build_header(void) {
    GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_add_css_class(head, "start-head");
    GtkWidget *orb;
    if (g_file_test(ORB_PATH, G_FILE_TEST_EXISTS)) {
        orb = gtk_image_new_from_file(ORB_PATH);
        gtk_image_set_pixel_size(GTK_IMAGE(orb), 38);
    } else {
        orb = gtk_image_new_from_icon_name("applications-system");
        gtk_image_set_pixel_size(GTK_IMAGE(orb), 38);
    }
    gtk_box_append(GTK_BOX(head), orb);

    GtkWidget *names = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_valign(names, GTK_ALIGN_CENTER);
    gtk_widget_set_hexpand(names, TRUE);
    gtk_box_append(GTK_BOX(names), make_label(g_get_user_name(), "start-user", 0));
    char *host = g_strdup_printf("ReichArch Linux · %s", g_get_host_name());
    gtk_box_append(GTK_BOX(names), make_label(host, "start-host", 0));
    g_free(host);
    gtk_box_append(GTK_BOX(head), names);

    GtkWidget *close = gtk_button_new_with_label("✕");
    gtk_widget_add_css_class(close, "start-close");
    g_signal_connect(close, "clicked", G_CALLBACK(on_close_clicked), NULL);
    gtk_box_append(GTK_BOX(head), close);
    return head;
}

static GtkWidget *make_side_button(const char *label, const char *icon_name,
                                   const char *cmd) {
    GtkWidget *button = gtk_button_new();
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append(GTK_BOX(row), make_icon(icon_name, 16));
    gtk_box_append(GTK_BOX(row), make_label(label, NULL, 0));
    gtk_button_set_child(GTK_BUTTON(button), row);
    g_signal_connect(button, "clicked", G_CALLBACK(on_side_clicked),
                     (gpointer)cmd);
    return button;
}

static GtkWidget *build_body(Start *st) {
    GtkWidget *body = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);

    GtkWidget *left = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_size_request(left, 356, -1);
    gtk_box_append(GTK_BOX(left), make_label("Programs", "start-section", 0));
    st->list = GTK_LIST_BOX(gtk_list_box_new());
    gtk_widget_add_css_class(GTK_WIDGET(st->list), "start-list");
    gtk_list_box_set_selection_mode(st->list, GTK_SELECTION_SINGLE);
    gtk_list_box_set_activate_on_single_click(st->list, TRUE);
    g_signal_connect(st->list, "row-activated",
                     G_CALLBACK(on_row_activated), NULL);
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll),
                                  GTK_WIDGET(st->list));
    gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(scroll), 336);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroll), 336);
    gtk_box_append(GTK_BOX(left), scroll);
    gtk_box_append(GTK_BOX(body), left);

    GtkWidget *side = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_add_css_class(side, "start-side");
    gtk_widget_set_size_request(side, 190, -1);
    gtk_box_append(GTK_BOX(side), make_label("Places", "start-section", 0));
    gtk_box_append(GTK_BOX(side),
                   make_side_button("Home", "user-home", "home"));
    gtk_box_append(GTK_BOX(side),
                   make_side_button("Projects", "folder", "projects"));
    gtk_box_append(GTK_BOX(side),
                   make_side_button("Terminal", "utilities-terminal", "terminal"));
    gtk_box_append(GTK_BOX(side),
                   make_side_button("Files", "system-file-manager", "files"));
    gtk_box_append(GTK_BOX(side),
                   make_side_button("Settings", "preferences-system", "settings"));
    gtk_box_append(GTK_BOX(side), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
    gtk_box_append(GTK_BOX(side),
                   make_side_button("Restart desktop", "view-refresh", "restart"));
    gtk_box_append(GTK_BOX(side),
                   make_side_button("Close session", "application-exit", "stop"));
    gtk_box_append(GTK_BOX(body), side);
    return body;
}

static GtkWidget *build_footer(Start *st) {
    GtkWidget *foot = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_add_css_class(foot, "start-foot");
    st->search = GTK_SEARCH_ENTRY(gtk_search_entry_new());
    gtk_search_entry_set_placeholder_text(st->search,
                                          "Search programs and files…");
    gtk_widget_set_hexpand(GTK_WIDGET(st->search), TRUE);
    g_signal_connect(st->search, "search-changed",
                     G_CALLBACK(on_search_changed), st);
    g_signal_connect(st->search, "stop-search",
                     G_CALLBACK(on_search_stop), NULL);
    gtk_box_append(GTK_BOX(foot), GTK_WIDGET(st->search));

    GtkWidget *power = gtk_button_new_with_label("⏻");
    gtk_widget_add_css_class(power, "start-power");
    g_signal_connect(power, "clicked", G_CALLBACK(on_power_clicked), NULL);
    gtk_box_append(GTK_BOX(foot), power);
    return foot;
}

static void build_window(Start *st, GtkApplication *app) {
    st->win = GTK_WINDOW(gtk_window_new());
    gtk_window_set_application(st->win, app);
    gtk_window_set_decorated(st->win, FALSE);
    gtk_layer_init_for_window(st->win);
    gtk_layer_set_namespace(st->win, "reich-start");
    gtk_layer_set_layer(st->win, GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_exclusive_zone(st->win, 0);
    gtk_layer_set_keyboard_mode(st->win,
                                GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE);
    gtk_window_set_default_size(st->win, 560, 486);

    GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(card, "start-card");
    gtk_window_set_child(st->win, card);
    gtk_box_append(GTK_BOX(card), build_header());
    gtk_box_append(GTK_BOX(card), build_body(st));
    gtk_box_append(GTK_BOX(card), build_footer(st));

    GtkEventController *key = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(
        key, GTK_PHASE_CAPTURE);
    g_signal_connect(key, "key-pressed", G_CALLBACK(on_key), NULL);
    gtk_widget_add_controller(GTK_WIDGET(st->win), key);

    GtkEventController *motion = gtk_event_controller_motion_new();
    g_signal_connect(motion, "enter", G_CALLBACK(on_motion_enter), NULL);
    g_signal_connect(motion, "leave", G_CALLBACK(on_motion_leave), NULL);
    gtk_widget_add_controller(GTK_WIDGET(st->win), motion);

    g_signal_connect(st->win, "notify::is-active",
                     G_CALLBACK(on_active), NULL);
    place_window(st);
    apply_css(st);
}

/* ------------------------------------------------------------------ */
/* Socket control                                                      */

static gboolean on_socket_incoming(GSocketService *service,
                                   GSocketConnection *connection,
                                   GObject *source_object, gpointer data) {
    (void)service;
    (void)source_object;
    (void)data;
    GInputStream *in = g_io_stream_get_input_stream(G_IO_STREAM(connection));
    char buf[64];
    gssize n = g_input_stream_read(in, buf, sizeof(buf) - 1, NULL, NULL);
    if (n > 0) {
        buf[n] = '\0';
        g_strstrip(buf);
        if (strcmp(buf, "toggle") == 0) {
            toggle_menu();
        } else if (strcmp(buf, "show") == 0) {
            show_menu();
        } else if (strcmp(buf, "hide") == 0) {
            hide_menu();
        } else if (strcmp(buf, "quit") == 0) {
            g_application_quit(G_APPLICATION(g_start->app));
        }
    }
    g_io_stream_close(G_IO_STREAM(connection), NULL, NULL);
    return TRUE;
}

static void start_socket(Start *st) {
    char *path = g_build_filename(g_get_user_runtime_dir(), SOCKET_NAME, NULL);
    unlink(path);
    GSocketService *service = g_socket_service_new();
    GSocketAddress *addr = g_unix_socket_address_new(path);
    GError *error = NULL;
    if (!g_socket_listener_add_address(G_SOCKET_LISTENER(service), addr,
                                       G_SOCKET_TYPE_STREAM,
                                       G_SOCKET_PROTOCOL_DEFAULT,
                                       NULL, NULL, &error)) {
        fprintf(stderr, "reich-start: socket %s: %s\n", path,
                error != NULL ? error->message : "failed");
        if (error != NULL) {
            g_error_free(error);
        }
        g_object_unref(addr);
        g_object_unref(service);
        g_free(path);
        return;
    }
    g_object_unref(addr);
    g_signal_connect(service, "incoming",
                     G_CALLBACK(on_socket_incoming), NULL);
    g_socket_service_start(service);
    st->service = service;
    g_free(path);
}

/* ------------------------------------------------------------------ */

static void on_activate(GtkApplication *app, gpointer data) {
    (void)data;
    Start *st = g_start;
    if (st->win == NULL) {
        build_window(st, app);
        start_socket(st);
        fprintf(stderr, "reich-start: ready\n");
    }
}

int main(int argc, char **argv) {
    /* The layer-shell preload is for this process only. */
    unsetenv("LD_PRELOAD");
    signal(SIGPIPE, SIG_IGN);
    g_start = g_new0(Start, 1);
    load_ui(&g_start->ui);
    g_start->entries = g_ptr_array_new_with_free_func(entry_free);
    g_start->app = gtk_application_new("org.reicharch.StartMenu",
                                       G_APPLICATION_NON_UNIQUE);
    g_signal_connect(g_start->app, "activate",
                     G_CALLBACK(on_activate), NULL);
    int status = g_application_run(G_APPLICATION(g_start->app), argc, argv);
    return status;
}
