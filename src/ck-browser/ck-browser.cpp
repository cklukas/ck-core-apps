#include <Xm/Xm.h>
#include <Xm/CascadeBG.h>
#include <Xm/DialogS.h>
#include <Xm/DrawingA.h>
#include <Xm/Form.h>
#include <Xm/Frame.h>
#include <Xm/LabelG.h>
#include <Xm/MessageB.h>
#include <Xm/MenuShell.h>
#include <Xm/Protocols.h>
#include <Xm/PushBG.h>
#include <Xm/PushB.h>
#include <Xm/RowColumn.h>
#include <Xm/SeparatoG.h>
#include <Xm/ScrolledW.h>
#include <Xm/List.h>
#include <Xm/Outline.h>
#ifndef XmNnodeParent
#define XmNnodeParent "nodeParent"
#endif
#include <Xm/TabBox.h>
#include <Xm/TabStack.h>
#include <Xm/Text.h>
#include <Xm/TextF.h>
#include <Xm/ToggleB.h>
#include <Xm/ToggleBG.h>
#include <Xm/FileSB.h>
#include <X11/Intrinsic.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <Dt/Dt.h>
#include <dlfcn.h>

#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>
#include <string.h>
#include <limits.h>
#include <unistd.h>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <stdarg.h>
#include <system_error>
#include <cmath>
#include <algorithm>
#include <functional>
#include <list>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>
#include <iterator>
#include <array>
#include <filesystem>

#include "browser_app.h"
#include "browser_dialogs.h"
#include "history_ui.h"
#include "ipc_server.h"
#include "preferences_dialog.h"

extern "C" {
#include "../shared/about_dialog.h"
#include "../shared/session_utils.h"
#include "../shared/config_utils.h"
}


#include <include/cef_display_handler.h>
#include <include/cef_focus_handler.h>
#include <include/cef_load_handler.h>
#include <include/cef_request_handler.h>
#include <include/cef_context_menu_handler.h>
#include <include/cef_menu_model.h>
#include <include/cef_process_message.h>
#include <include/cef_render_process_handler.h>
#include <include/cef_v8.h>
#include <include/cef_app.h>
#include <include/cef_browser.h>
#include <include/cef_command_line.h>
#include <include/cef_client.h>
#include <include/cef_frame.h>
#include <include/cef_navigation_entry.h>
#include <include/cef_ssl_status.h>
#include <include/cef_image.h>
#include <include/cef_values.h>
#include <include/cef_parser.h>
#include <include/internal/cef_linux.h>
#include <include/wrapper/cef_helpers.h>

#include "browser_tab.h"
#include "bookmark_manager.h"
#include "tab_manager.h"
#include "wayland_input.h"
#include "wayland_surface.h"

#include "browser_ui_bridge.h"
#include "ui_builder.h"

struct BookmarkDialogContext {
    Widget dialog = NULL;
    Widget name_field = NULL;
    Widget add_to_menu_checkbox = NULL;
    Widget url_field = NULL;
    std::vector<BookmarkGroup *> group_entries;
    BookmarkEntry *editing_entry = NULL;
    BookmarkGroup *editing_group = NULL;
    Widget group_list = NULL;
    BookmarkGroup *selected_group = NULL;
};

struct BookmarkManagerContext {
    Widget dialog = NULL;
    Widget group_list = NULL;
    Widget bookmark_list = NULL;
    Widget open_button = NULL;
    Widget edit_button = NULL;
    Widget delete_button = NULL;
    Widget rename_group_button = NULL;
    Widget delete_group_button = NULL;
    std::vector<BookmarkGroup *> group_entries;
    std::vector<BookmarkEntry *> entry_items;
    std::vector<Widget> bookmark_entry_widgets;
    std::vector<Pixmap> bookmark_entry_pixmaps;
    Widget selected_entry_widget = NULL;
    BookmarkGroup *selected_group = NULL;
    BookmarkEntry *selected_entry = NULL;
};

struct BookmarkManagerNewGroupDialogData {
    BookmarkManagerContext *ctx = NULL;
    Widget dialog = NULL;
    Widget text_field = NULL;
};

struct BookmarkManagerRenameGroupDialogData {
    BookmarkManagerContext *ctx = NULL;
    BookmarkGroup *group = NULL;
    Widget dialog = NULL;
    Widget text_field = NULL;
};

struct BookmarkManagerDeleteGroupDialogData {
    BookmarkManagerContext *ctx = NULL;
    BookmarkGroup *group = NULL;
    Widget dialog = NULL;
    Widget move_target_list = NULL;
    Widget delete_option = NULL;
    Widget move_option = NULL;
    std::vector<BookmarkGroup *> target_entries;
    BookmarkGroup *selected_target_group = NULL;
};

static void log_function_entry(const char *func, const char *fmt, ...)
{
    if (!func || !fmt) return;
    va_list args;
    va_start(args, fmt);
    fprintf(stderr, "[ck-browser] %s(): ", func);
    vfprintf(stderr, fmt, args);
    fprintf(stderr, "\n");
    va_end(args);
}

#define LOG_ENTER(fmt, ...) log_function_entry(__func__, fmt, ##__VA_ARGS__)

static XtAppContext g_app = NULL;
static Widget g_toplevel = NULL;
static Widget g_tab_stack = NULL;
static Widget g_tab_box = NULL;
static XmRenderTable g_unicode_render_table = NULL;
static Widget g_about_shell = NULL;
static Widget g_url_field = NULL;
static Widget g_home_button = NULL;
static Widget g_home_button_menu = NULL;
static Widget g_security_label = NULL;
static Widget g_file_open_dialog = NULL;
static std::string g_file_open_last_dir;
static bool g_tab_sync_scheduled = false;
static std::string g_homepage_url;
static char g_subprocess_path[PATH_MAX] = "";
static Widget g_tab_header_menu = NULL;
static BrowserTab *g_tab_header_menu_target = NULL;
static bool g_tab_handlers_attached = false;
static SessionData *g_session_data = NULL;
static bool g_session_loaded = false;
static bool g_cef_initialized = false;
static bool g_shutdown_requested = false;
static int g_shutdown_pending_browsers = 0;

using UiBuilder::create_menu_item;
using UiBuilder::create_cascade_menu;
using UiBuilder::set_menu_accelerator;
using UiBuilder::make_string;

namespace {
SurfaceNewTabCallback g_surface_new_tab_handler = nullptr;
SurfaceTabCallback g_surface_tab_load_finished_handler = nullptr;
}  // namespace

void set_surface_new_tab_handler(SurfaceNewTabCallback handler)
{
    g_surface_new_tab_handler = std::move(handler);
}

void set_surface_tab_load_finished_handler(SurfaceTabCallback handler)
{
    g_surface_tab_load_finished_handler = std::move(handler);
}

void notify_surface_new_tab_request(const std::string &url, bool select)
{
    if (g_surface_new_tab_handler) {
        g_surface_new_tab_handler(url, select);
    }
}

void notify_surface_tab_load_finished(BrowserTab *tab)
{
    if (g_surface_tab_load_finished_handler) {
        g_surface_tab_load_finished_handler(tab);
    }
}

int get_url_field_height()
{
    return TabManager::instance().getUrlFieldHeight();
}

Widget get_toplevel_widget()
{
    return g_toplevel;
}

Display *get_browser_display()
{
    return g_toplevel ? XtDisplay(g_toplevel) : NULL;
}

XmRenderTable ck_browser_unicode_render_table()
{
    return g_unicode_render_table;
}

void ck_browser_apply_unicode_font(Widget widget)
{
    if (!widget || !g_unicode_render_table) return;
    XtVaSetValues(widget, XmNrenderTable, g_unicode_render_table, NULL);
}

void ck_browser_destroy_dialog_widget(Widget dialog_or_shell)
{
    if (!dialog_or_shell) return;
    Widget parent = XtParent(dialog_or_shell);
    if (parent && XmIsDialogShell(parent)) {
        XtDestroyWidget(parent);
    } else {
        XtDestroyWidget(dialog_or_shell);
    }
}

void ck_browser_destroy_dialog_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)call_data;
    Widget target = client_data ? (Widget)client_data : w;
    ck_browser_destroy_dialog_widget(target);
}

static void on_dialog_escape_key(Widget w, XtPointer client_data, XEvent *event, Boolean *cont)
{
    (void)w;
    if (!event || event->type != KeyPress) return;
    KeySym ks = XLookupKeysym(&event->xkey, 0);
    if (ks != XK_Escape) return;
    Widget cancel_button = (Widget)client_data;
    if (cancel_button && XtIsObject(cancel_button) && XtIsSensitive(cancel_button)) {
        XtCallCallbacks(cancel_button, XmNactivateCallback, NULL);
        if (cont) *cont = False;
    }
}

static void attach_escape_handler_recursive(Widget w, Widget cancel_button)
{
    if (!w || !cancel_button) return;
    if (XtIsWidget(w)) {
        XtInsertEventHandler(w, KeyPressMask, False, on_dialog_escape_key, cancel_button, XtListHead);
    }
    if (XtIsComposite(w)) {
        WidgetList children = NULL;
        Cardinal num_children = 0;
        XtVaGetValues(w, XmNchildren, &children, XmNnumChildren, &num_children, NULL);
        for (Cardinal i = 0; i < num_children; ++i) {
            attach_escape_handler_recursive(children[i], cancel_button);
        }
    }
}

void ck_browser_configure_dialog(Widget dialog_form,
                                 Widget default_button,
                                 Widget cancel_button,
                                 XtCallbackProc wm_delete_cb,
                                 XtPointer wm_delete_data)
{
    if (!dialog_form) return;
    if (default_button) {
        XtVaSetValues(dialog_form, XmNdefaultButton, default_button, NULL);
    }
    if (cancel_button) {
        XtVaSetValues(dialog_form, XmNcancelButton, cancel_button, NULL);
        attach_escape_handler_recursive(dialog_form, cancel_button);
    }
    Widget shell = XtParent(dialog_form);
    if (shell && XmIsDialogShell(shell)) {
        if (cancel_button) {
            XtInsertEventHandler(shell, KeyPressMask, False, on_dialog_escape_key, cancel_button, XtListHead);
        }
        if (wm_delete_cb) {
            XtVaSetValues(shell, XmNdeleteResponse, XmDO_NOTHING, NULL);
            Atom wm_delete = XmInternAtom(XtDisplay(shell), const_cast<char *>("WM_DELETE_WINDOW"), False);
            XmAddWMProtocolCallback(shell, wm_delete, wm_delete_cb, wm_delete_data);
            XmActivateWMProtocol(shell, wm_delete);
        } else {
            XtVaSetValues(shell, XmNdeleteResponse, XmDESTROY, NULL);
        }
    }
}


static const int kThemeColorRetryLimit = 3;
static const int kThemeColorReadyRetryLimit = 6;
static Widget g_bookmarks_menu = NULL;
static Widget g_main_form = NULL;
static Widget g_toolbar_widget = NULL;
static Widget g_bookmarks_bar_frame = NULL;
static Widget g_bookmarks_bar_row = NULL;
static Widget g_status_bar_widget = NULL;
static Widget g_find_bar_frame = NULL;
static Widget g_find_field = NULL;
static Widget g_find_match_case_toggle = NULL;
static Widget g_find_count_label = NULL;
static bool g_find_bar_visible = false;
static std::string g_find_last_query;
static Widget g_empty_panel_frame = NULL;
static Widget g_empty_info_label = NULL;
static Widget g_empty_reopen_button = NULL;
static Widget g_empty_quick_links_row = NULL;
static std::vector<Widget> g_empty_quick_link_buttons;
static int g_ipc_listen_fd = -1;
static std::string g_ipc_socket_path;
static XtInputId g_ipc_input_id = 0;
static Widget g_help_dialog = NULL;
static Widget g_menu_reopen_tab = NULL;
static Widget g_menu_view_bookmarks_bar = NULL;
static Widget g_menu_view_status_bar = NULL;
static Widget g_menu_view_fullscreen = NULL;
static bool g_show_bookmarks_bar = true;
static bool g_show_status_bar = true;
static bool g_is_fullscreen = false;
static std::vector<Widget> g_bookmarks_bar_items;
static std::vector<Pixmap> g_bookmarks_bar_pixmaps;
static Widget g_bookmarks_bar_context_menu = NULL;
static BookmarkEntry *g_bookmarks_bar_context_entry = NULL;
static std::vector<Widget> g_bookmark_menu_items;
static std::vector<Widget> g_bookmark_group_cascade_widgets;
static std::vector<Widget> g_bookmark_group_submenu_widgets;
static std::vector<Widget> g_bookmark_group_separator_widgets;
static std::vector<Pixmap> g_bookmark_menu_icon_pixmaps;
static time_t g_bookmarks_file_mtime = 0;
const char *kInitialBrowserUrl = "https://www.wikipedia.org";
std::string normalize_url(const char *input);
static const char *display_url_for_tab(const BrowserTab *tab);
void update_url_field_for_tab(BrowserTab *tab);
void load_url_for_tab(BrowserTab *tab, const std::string &url);
void select_tab_page(BrowserTab *tab);
static void show_devtools_for_tab_impl(BrowserTab *tab, int inspect_x, int inspect_y);
static void start_devtools_browser_cb(XtPointer client_data, XtIntervalId *id);
char *xm_name(const char *name);
void on_tab_destroyed(Widget w, XtPointer client_data, XtPointer call_data);
static void on_tab_selection_changed(Widget w, XtPointer client_data, XtPointer call_data);
BrowserTab *get_selected_tab();
bool is_tab_selected(const BrowserTab *tab);
void set_current_tab(BrowserTab *tab);
static void tab_selection_handler(BrowserTab *tab, BrowserTab *previous);
void schedule_tab_browser_creation(BrowserTab *tab);
void on_back(Widget w, XtPointer client_data, XtPointer call_data);
void on_forward(Widget w, XtPointer client_data, XtPointer call_data);
void on_reload(Widget w, XtPointer client_data, XtPointer call_data);
void on_home(Widget w, XtPointer client_data, XtPointer call_data);
void on_enter_url(Widget w, XtPointer client_data, XtPointer call_data);
void on_go_back_menu(Widget w, XtPointer client_data, XtPointer call_data);
void on_go_forward_menu(Widget w, XtPointer client_data, XtPointer call_data);
void on_reload_menu(Widget w, XtPointer client_data, XtPointer call_data);
void on_open_file_menu(Widget w, XtPointer client_data, XtPointer call_data);
static void on_file_open_dialog_ok(Widget w, XtPointer client_data, XtPointer call_data);
static void on_file_open_dialog_cancel(Widget w, XtPointer client_data, XtPointer call_data);
void set_status_label_text(const char *text);
void update_tab_label(BrowserTab *tab, const char *text);
void update_all_tab_labels(const char *reason);
static void log_widget_size(const char *context, Widget widget);
static void on_main_window_resize(Widget w, XtPointer client_data, XtPointer call_data);
static void on_tab_stack_resize(Widget w, XtPointer client_data, XtPointer call_data);
static void resize_cef_browser_to_area(BrowserTab *tab, const char *reason);
void on_zoom_reset(Widget w, XtPointer client_data, XtPointer call_data);
void on_zoom_in(Widget w, XtPointer client_data, XtPointer call_data);
void on_zoom_out(Widget w, XtPointer client_data, XtPointer call_data);
static void collect_bookmark_groups(BookmarkGroup *group,
                                    std::vector<BookmarkGroup *> &entries,
                                    std::vector<std::string> &labels,
                                    int depth);
static void clear_bookmark_group_submenus();
static Widget add_bookmark_menu_entry(Widget parent,
                                      BookmarkEntry *entry,
                                      Pixel menu_bg,
                                      const char *accel = NULL,
                                      const char *accel_text = NULL);
static void build_bookmark_group_menu_recursive(BookmarkGroup *group,
                                                Widget parent_menu,
                                                Pixel menu_bg);
static void create_bookmark_group_submenus(BookmarkGroup *root, Pixel menu_bg);
static void rebuild_bookmarks_menu_items();
static void on_bookmark_menu_activate(Widget w, XtPointer client_data, XtPointer call_data);
static void on_bookmark_dialog_save(Widget w, XtPointer client_data, XtPointer call_data);
static void on_bookmark_dialog_cancel(Widget w, XtPointer client_data, XtPointer call_data);
static void show_add_bookmark_dialog(BrowserTab *tab, BookmarkEntry *entry = NULL, BookmarkGroup *group = NULL);
static void bookmark_dialog_group_list_selection_cb(Widget w, XtPointer client_data, XtPointer call_data);
static void bookmark_dialog_populate_group_list(BookmarkDialogContext *ctx, Widget list, BookmarkGroup *group, int depth);
static time_t get_file_mtime(const char *path);
static bool bookmark_entry_set_icon_png(BookmarkEntry *entry, const unsigned char *png_data, size_t png_size);
static void bookmark_entry_copy_icon_from_cache(BookmarkEntry *entry, const char *url);
static Pixmap create_bookmark_icon_pixmap(BookmarkEntry *entry, int target_size, Pixel bg_pixel);
static void clear_bookmark_menu_icon_pixmaps();
static void bookmark_manager_free_entry_pixmaps(BookmarkManagerContext *ctx);
static void bookmark_manager_clear_entry_widgets(BookmarkManagerContext *ctx);
static void bookmark_manager_entry_activate_cb(Widget w, XtPointer client_data, XtPointer call_data);
static void show_invalid_url_dialog(const char *text);
static void bookmark_file_monitor_timer_cb(XtPointer client_data, XtIntervalId *id);
static void save_bookmarks_and_refresh_mtime();
static void close_bookmark_manager_dialog(BookmarkManagerContext *ctx);
static void bookmark_manager_update_entry_list(BookmarkManagerContext *ctx);
static void bookmark_manager_group_selection_cb(Widget w, XtPointer client_data, XtPointer call_data);
static void on_bookmark_manager_open(Widget w, XtPointer client_data, XtPointer call_data);
static void on_bookmark_manager_edit(Widget w, XtPointer client_data, XtPointer call_data);
static void on_bookmark_manager_new_group(Widget w, XtPointer client_data, XtPointer call_data);
static void on_bookmark_manager_delete(Widget w, XtPointer client_data, XtPointer call_data);
static void on_bookmark_manager_rename_group(Widget w, XtPointer client_data, XtPointer call_data);
static void on_bookmark_manager_delete_group(Widget w, XtPointer client_data, XtPointer call_data);
static void on_bookmark_manager_cancel(Widget w, XtPointer client_data, XtPointer call_data);
static void bookmark_manager_rename_group_confirm_cb(Widget button, XtPointer client_data, XtPointer call_data);
static void bookmark_manager_rename_group_cancel_cb(Widget button, XtPointer client_data, XtPointer call_data);
static void bookmark_manager_delete_group_confirm_cb(Widget button, XtPointer client_data, XtPointer call_data);
static void bookmark_manager_delete_group_cancel_cb(Widget button, XtPointer client_data, XtPointer call_data);
static void bookmark_manager_delete_group_toggle_cb(Widget widget, XtPointer client_data, XtPointer call_data);
static void bookmark_manager_delete_group_target_selection_cb(Widget widget, XtPointer client_data, XtPointer call_data);
static void bookmark_manager_populate_move_target_list(BookmarkManagerDeleteGroupDialogData *data, BookmarkGroup *group, int depth);
static void bookmark_manager_new_group_confirm_cb(Widget dialog, XtPointer client_data, XtPointer call_data);
static void bookmark_manager_new_group_cancel_cb(Widget dialog, XtPointer client_data, XtPointer call_data);
static void bookmark_manager_refresh_group_list(BookmarkManagerContext *ctx, BookmarkGroup *preferred_group);
static void update_bookmark_manager_group_controls(BookmarkManagerContext *ctx);
static void show_bookmark_manager_dialog();
static void set_security_label_text(const char *text);
static void focus_motif_widget(Widget widget);
void browser_set_focus(BrowserTab *tab, bool focus);
void on_url_focus(Widget w, XtPointer client_data, XtPointer call_data);
void on_url_button_press(Widget w, XtPointer client_data, XEvent *event, Boolean *continue_to_dispatch);
void on_browser_area_button_press(Widget w, XtPointer client_data, XEvent *event, Boolean *continue_to_dispatch);
static Widget pick_adjacent_tab_page(Widget current_page);
std::string extract_host_from_url(const std::string &url);
static Widget find_tab_stack_tabbox(Widget tab_stack);
static void sync_current_tab_cb(XtPointer client_data, XtIntervalId *id);
static void sync_current_tab_timeout_cb(XtPointer client_data, XtIntervalId *id);
static void schedule_sync_current_tab(const char *reason);
static void on_tabbox_input(Widget w, XtPointer client_data, XEvent *event, Boolean *continue_to_dispatch);
static void on_global_button_press(Widget w, XtPointer client_data, XEvent *event, Boolean *continue_to_dispatch);
static void ensure_tab_header_menu();
static BrowserTab *get_visible_tab_at_index(int index);
static int get_visible_tab_index(const BrowserTab *tab);
static void on_tab_menu_reload(Widget w, XtPointer client_data, XtPointer call_data);
static void on_tab_menu_mute(Widget w, XtPointer client_data, XtPointer call_data);
static void on_tab_menu_duplicate(Widget w, XtPointer client_data, XtPointer call_data);
static void on_tab_menu_pin(Widget w, XtPointer client_data, XtPointer call_data);
static void on_tab_menu_close(Widget w, XtPointer client_data, XtPointer call_data);
static void on_tab_menu_close_right(Widget w, XtPointer client_data, XtPointer call_data);
static void on_tab_menu_move_new_window(Widget w, XtPointer client_data, XtPointer call_data);
static void ensure_tab_default_colors(BrowserTab *tab);
static bool alloc_rgb_pixel(Display *display, int screen, unsigned char r, unsigned char g, unsigned char b, Pixel *out_pixel);
static void pick_contrast_color(unsigned char bg_r, unsigned char bg_g, unsigned char bg_b,
                                unsigned char *out_r, unsigned char *out_g, unsigned char *out_b);
void apply_tab_theme_colors(BrowserTab *tab, bool active);
static void attach_tab_handlers_cb(XtPointer client_data, XtIntervalId *id);
static void theme_color_request_timer_cb(XtPointer client_data, XtIntervalId *id);
void schedule_theme_color_request(BrowserTab *tab, int delay_ms);
void open_url_in_new_tab(const std::string &url, bool select);
static void capture_session_state(const char *reason);
static void save_last_session_file(const char *reason);
static void restore_last_session_from_file(const char *reason);
std::string load_homepage_file();
static void save_homepage_file(const std::string &url, const char *reason);
static void wm_save_yourself_cb(Widget w, XtPointer client_data, XtPointer call_data);
static void restore_tabs_from_session_data(SessionData *data);
void on_restore_session(Widget w, XtPointer client_data, XtPointer call_data);
void on_new_window(Widget w, XtPointer client_data, XtPointer call_data);
void resize_devtools_to_area(BrowserTab *tab, const char *reason);
static void on_devtools_area_resize(Widget w, XtPointer client_data, XtPointer call_data);
static void on_devtools_shell_wm_delete(Widget w, XtPointer client_data, XtPointer call_data);
static void ensure_home_button_menu();
void on_home_button_press(Widget w, XtPointer client_data, XEvent *event, Boolean *continue_to_dispatch);
static void on_home_menu_set_blank(Widget w, XtPointer client_data, XtPointer call_data);
static void on_home_menu_use_current(Widget w, XtPointer client_data, XtPointer call_data);
static int count_open_browsers();
static void begin_shutdown_sequence(const char *reason);
static void focus_url_field_timer(XtPointer client_data, XtIntervalId *id);
static void relayout_main_content_area();
static void update_empty_state_ui();
static void update_reopen_tab_controls();
static void rebuild_bookmarks_bar_items();

void on_add_bookmark_menu(Widget w, XtPointer client_data, XtPointer call_data);
void on_open_bookmark_manager_menu(Widget w, XtPointer client_data, XtPointer call_data);

BrowserTab::~BrowserTab() = default;

static void wm_delete_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    capture_session_state("wm delete");
    if (g_session_data && g_toplevel) {
        session_save(g_toplevel, g_session_data, g_subprocess_path);
    }
    save_last_session_file("wm delete");
    begin_shutdown_sequence("wm delete");
}

static bool alloc_rgb_pixel(Display *display, int screen, unsigned char r, unsigned char g, unsigned char b, Pixel *out_pixel)
{
    if (!out_pixel) return false;
    *out_pixel = 0;
    if (!display) return false;
    Colormap cmap = DefaultColormap(display, screen);
    XColor color;
    color.red = (unsigned short)r << 8;
    color.green = (unsigned short)g << 8;
    color.blue = (unsigned short)b << 8;
    color.flags = DoRed | DoGreen | DoBlue;
    if (!XAllocColor(display, cmap, &color)) return false;
    *out_pixel = color.pixel;
    return true;
}

static void pick_contrast_color(unsigned char bg_r, unsigned char bg_g, unsigned char bg_b,
                                unsigned char *out_r, unsigned char *out_g, unsigned char *out_b)
{
    double lum = 0.299 * (double)bg_r + 0.587 * (double)bg_g + 0.114 * (double)bg_b;
    bool use_dark = lum > 160.0;
    unsigned char v = use_dark ? 0 : 255;
    if (out_r) *out_r = v;
    if (out_g) *out_g = v;
    if (out_b) *out_b = v;
}

static void ensure_tab_default_colors(BrowserTab *tab)
{
    if (!tab || !tab->page || tab->tab_default_colors_initialized) return;
    Pixel bg = 0;
    Pixel fg = 0;
    XtVaGetValues(tab->page,
                  XmNtabBackground, &bg,
                  XmNtabForeground, &fg,
                  NULL);
    tab->tab_default_background = bg;
    tab->tab_default_foreground = fg;
    tab->tab_default_colors_initialized = true;
}

void apply_tab_theme_colors(BrowserTab *tab, bool active)
{
    if (!tab || !tab->page) return;
    ensure_tab_default_colors(tab);

    if (!active || !tab->has_theme_color || !g_toplevel || !XtIsRealized(g_toplevel)) {
        XtVaSetValues(tab->page,
                      XmNtabBackground, tab->tab_default_background,
                      XmNtabForeground, tab->tab_default_foreground,
                      NULL);
        return;
    }

    Display *display = XtDisplay(g_toplevel);
    if (!display) return;
    int screen = DefaultScreen(display);

    Pixel bg_pixel = 0;
    if (!alloc_rgb_pixel(display, screen, tab->theme_r, tab->theme_g, tab->theme_b, &bg_pixel)) {
        return;
    }
    unsigned char fg_r = 0, fg_g = 0, fg_b = 0;
    pick_contrast_color(tab->theme_r, tab->theme_g, tab->theme_b, &fg_r, &fg_g, &fg_b);
    Pixel fg_pixel = 0;
    if (!alloc_rgb_pixel(display, screen, fg_r, fg_g, fg_b, &fg_pixel)) {
        fg_pixel = tab->tab_default_foreground;
    }
    XtVaSetValues(tab->page,
                  XmNtabBackground, bg_pixel,
                  XmNtabForeground, fg_pixel,
                  NULL);
}

static void capture_session_state(const char *reason)
{
    LOG_ENTER("reason=%s session=%p toplevel=%p",
              reason ? reason : "(null)",
              (void *)g_session_data,
              (void *)g_toplevel);
    if (!g_session_data || !g_toplevel) {
        LOG_ENTER("capture skipped (session=%p toplevel=%p)",
                  (void *)g_session_data,
                  (void *)g_toplevel);
        return;
    }
    session_capture_geometry(g_toplevel, g_session_data, "x", "y", "w", "h");

    BrowserTab *selected = get_selected_tab();
    int active_idx = selected ? get_visible_tab_index(selected) : -1;
    if (active_idx < 0) active_idx = 0;
    session_data_set_int(g_session_data, "active_tab", active_idx);

    const auto &tabs = TabManager::instance().tabs();
    int count = 0;
    for (const auto &entry : tabs) {
        BrowserTab *tab = entry.get();
        if (!tab) continue;
        char key[64];
        snprintf(key, sizeof(key), "tab_url_%d", count);
        const char *url = display_url_for_tab(tab);
        session_data_set(g_session_data, key, url ? url : "");
        count++;
        if (count > 100) break;
    }
    session_data_set_int(g_session_data, "tab_count", count);
    fprintf(stderr, "[ck-browser] capture_session_state reason=%s tabs=%d active=%d\n",
            reason ? reason : "(null)", count, active_idx);
}

static void ensure_parent_dir_exists(const char *path)
{
    if (!path || !path[0]) return;
    char dir[PATH_MAX];
    strncpy(dir, path, sizeof(dir) - 1);
    dir[sizeof(dir) - 1] = '\0';
    char *slash = strrchr(dir, '/');
    if (!slash) return;
    *slash = '\0';
    if (!dir[0]) return;
    mkdir(dir, 0700);
}

std::string load_homepage_file()
{
    char path[PATH_MAX];
    config_build_path(path, sizeof(path), "ck-browser.homepage");
    if (!path[0]) return std::string();
    FILE *fp = fopen(path, "r");
    if (!fp) return std::string();
    char line[4096];
    std::string url;
    while (fgets(line, sizeof(line), fp)) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
            line[--len] = '\0';
        }
        if (len == 0) continue;
        if (line[0] == '#') continue;
        url = std::string(line);
        break;
    }
    fclose(fp);
    if (url.empty()) return std::string();
    url = normalize_url(url.c_str());
    return url;
}

static void save_homepage_file(const std::string &url, const char *reason)
{
    char path[PATH_MAX];
    config_build_path(path, sizeof(path), "ck-browser.homepage");
    if (!path[0]) return;
    ensure_parent_dir_exists(path);
    FILE *fp = fopen(path, "w");
    if (!fp) return;
    fprintf(fp, "# ck-browser homepage\n");
    fprintf(fp, "%s\n", url.c_str());
    fclose(fp);
    fprintf(stderr, "[ck-browser] saved homepage reason=%s url=%s path=%s\n",
            reason ? reason : "(null)", url.c_str(), path);
}

static void save_last_session_file(const char *reason)
{
    LOG_ENTER("reason=%s", reason ? reason : "(null)");
    char path[PATH_MAX];
    config_build_path(path, sizeof(path), "ck-browser.lastsession");
    if (!path[0]) return;
    ensure_parent_dir_exists(path);

    FILE *fp = fopen(path, "w");
    if (!fp) return;
    fprintf(fp, "# ck-browser last session\n");
    const auto &tabs = TabManager::instance().tabs();
    int count = 0;
    for (const auto &entry : tabs) {
        BrowserTab *tab = entry.get();
        if (!tab) continue;
        const char *url = display_url_for_tab(tab);
        if (url && url[0]) {
            fprintf(fp, "%s\n", url);
            count++;
        }
    }
    fclose(fp);
    fprintf(stderr, "[ck-browser] saved last session reason=%s path=%s tabs=%d\n",
            reason ? reason : "(null)", path, count);
}

static void restore_last_session_from_file(const char *reason)
{
    (void)reason;
    if (!g_tab_stack) return;
    char path[PATH_MAX];
    config_build_path(path, sizeof(path), "ck-browser.lastsession");
    if (!path[0]) return;
    FILE *fp = fopen(path, "r");
    if (!fp) {
        fprintf(stderr, "[ck-browser] restore session: no file %s\n", path);
        return;
    }
    std::vector<std::string> urls;
    char line[4096];
    while (fgets(line, sizeof(line), fp)) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
            line[--len] = '\0';
        }
        if (len == 0) continue;
        if (line[0] == '#') continue;
        urls.emplace_back(normalize_url(line));
        if ((int)urls.size() >= 100) break;
    }
    fclose(fp);
    fprintf(stderr, "[ck-browser] restore last session reason=%s path=%s tabs=%d\n",
            reason ? reason : "(null)", path, (int)urls.size());

    std::vector<Widget> existing_pages;
    const auto &tabs = TabManager::instance().tabs();
    existing_pages.reserve(tabs.size());
    for (const auto &entry : tabs) {
        BrowserTab *tab = entry.get();
        if (tab && tab->page) {
            existing_pages.push_back(tab->page);
        }
    }
    for (Widget page : existing_pages) {
        XtDestroyWidget(page);
    }

    if (urls.empty()) {
        const char *fallback = g_homepage_url.empty() ? kInitialBrowserUrl : g_homepage_url.c_str();
        BrowserTab *tab_home = TabManager::instance().createTab(g_tab_stack, "tabWelcome", "Welcome", "Welcome", fallback);
        TabManager::instance().scheduleBrowserCreation(tab_home);
        XmTabStackSelectTab(tab_home->page, False);
        set_current_tab(tab_home);
        return;
    }

    std::vector<BrowserTab *> created;
    created.reserve(urls.size());
    int idx = 0;
    for (const auto &url : urls) {
        if (url.empty()) continue;
        idx++;
        char name[32];
        snprintf(name, sizeof(name), "tabRest%d", idx);
        BrowserTab *tab = TabManager::instance().createTab(g_tab_stack, name, url.c_str(), "Session", url.c_str());
        TabManager::instance().scheduleBrowserCreation(tab);
        created.push_back(tab);
    }
    if (!created.empty()) {
        XmTabStackSelectTab(created[0]->page, False);
        set_current_tab(created[0]);
    }
}

static void wm_save_yourself_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    fprintf(stderr, "[ck-browser] WM_SAVE_YOURSELF\n");
    capture_session_state("wm_save_yourself");
    if (g_session_data && g_toplevel) {
        session_save(g_toplevel, g_session_data, g_subprocess_path);
    }
    save_last_session_file("wm_save_yourself");
}

static void restore_tabs_from_session_data(SessionData *data)
{
    if (!data || !g_tab_stack) return;
    int count = session_data_get_int(data, "tab_count", 0);
    int active = session_data_get_int(data, "active_tab", 0);
    if (count <= 0) return;
    if (count > 100) count = 100;
    if (active < 0) active = 0;
    if (active >= count) active = 0;
    std::vector<BrowserTab *> created;
    created.reserve((size_t)count);
    for (int i = 0; i < count; ++i) {
        char key[64];
        snprintf(key, sizeof(key), "tab_url_%d", i);
        const char *url = session_data_get(data, key);
        std::string normalized = normalize_url(url ? url : "");
        if (normalized.empty()) {
            normalized = kInitialBrowserUrl;
        }
        char name[32];
        snprintf(name, sizeof(name), "tabSess%d", i + 1);
        char title[256];
        snprintf(title, sizeof(title), "%s", normalized.c_str());
        BrowserTab *tab = TabManager::instance().createTab(g_tab_stack, name, title, "Session", normalized.c_str());
        TabManager::instance().scheduleBrowserCreation(tab);
        created.push_back(tab);
    }
    if (!created.empty()) {
        BrowserTab *tab = created[(size_t)active];
        XmTabStackSelectTab(tab->page, False);
        set_current_tab(tab);
    }
}

void on_restore_session(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    restore_last_session_from_file("menu");
}

std::string normalize_url(const char *input)
{
    if (!input || input[0] == '\0') return std::string();
    std::string normalized(input);
    size_t colon = normalized.find(':');
    bool has_scheme = false;
    if (colon != std::string::npos && colon > 0) {
        std::string prefix = normalized.substr(0, colon);
        std::string lower;
        lower.reserve(prefix.size());
        for (char c : prefix) {
            if (c >= 'A' && c <= 'Z') lower.push_back((char)(c - 'A' + 'a'));
            else lower.push_back(c);
        }
        if (lower == "about" || lower == "chrome" || lower == "chrome-devtools" ||
            lower == "devtools" || lower == "data" || lower == "file" ||
            lower == "view-source" || lower == "javascript" || lower == "mailto") {
            has_scheme = true;
        } else if (normalized.size() >= colon + 3 && normalized[colon + 1] == '/' &&
                   normalized[colon + 2] == '/') {
            has_scheme = true;
        }
    }
    if (!has_scheme) {
        normalized.insert(0, "https://");
    }
    return normalized;
}

static void devtools_resize_timer_cb(XtPointer client_data, XtIntervalId *id)
{
    (void)id;
    BrowserTab *tab = (BrowserTab *)client_data;
    if (!tab) return;
    resize_devtools_to_area(tab, "devtools timer");
}

static void start_devtools_browser_cb(XtPointer client_data, XtIntervalId *id)
{
    (void)id;
    BrowserTab *tab = (BrowserTab *)client_data;
    if (!tab) return;
    tab->devtools_show_scheduled = false;
    if (!tab->browser || !tab->devtools_area || !tab->devtools_shell || !tab->devtools_client) {
        return;
    }

    if (!XtIsRealized(tab->devtools_area)) {
        if (g_app) {
            tab->devtools_show_scheduled = true;
            XtAppAddTimeOut(g_app, 20, start_devtools_browser_cb, (XtPointer)tab);
        }
        return;
    }

    CefRefPtr<CefBrowserHost> host = tab->browser->GetHost();
    if (!host) return;

    Dimension width = 0;
    Dimension height = 0;
    XtVaGetValues(tab->devtools_area, XmNwidth, &width, XmNheight, &height, NULL);
    if (width <= 1 || height <= 1) {
        if (g_app) {
            tab->devtools_show_scheduled = true;
            XtAppAddTimeOut(g_app, 20, start_devtools_browser_cb, (XtPointer)tab);
        }
        return;
    }

    Window xid = XtWindow(tab->devtools_area);
    if (!xid) {
        if (g_app) {
            tab->devtools_show_scheduled = true;
            XtAppAddTimeOut(g_app, 20, start_devtools_browser_cb, (XtPointer)tab);
        }
        return;
    }

    CefWindowInfo wi;
    wi.SetAsChild((CefWindowHandle)xid, CefRect(0, 0, (int)width, (int)height));
    CefBrowserSettings bs;
    CefPoint point(tab->devtools_inspect_x, tab->devtools_inspect_y);
    fprintf(stderr,
            "[ck-browser] ShowDevTools tab=%p parent_xid=%lu area=%dx%d point=%d,%d\n",
            (void *)tab,
            (unsigned long)xid,
            (int)width,
            (int)height,
            tab->devtools_inspect_x,
            tab->devtools_inspect_y);
    host->ShowDevTools(wi, tab->devtools_client, bs, point);
    fprintf(stderr, "[ck-browser] ShowDevTools returned HasDevTools=%d\n", host->HasDevTools() ? 1 : 0);
    resize_devtools_to_area(tab, "devtools show");
    if (g_app) {
        XtAppAddTimeOut(g_app, 50, devtools_resize_timer_cb, (XtPointer)tab);
    } else {
        devtools_resize_timer_cb((XtPointer)tab, NULL);
    }
}

void BrowserApp::show_devtools_for_tab(BrowserTab *tab, int inspect_x, int inspect_y)
{
    show_devtools_for_tab_impl(tab, inspect_x, inspect_y);
}

static void show_devtools_for_tab_impl(BrowserTab *tab, int inspect_x, int inspect_y)
{
    if (!tab || !tab->browser || !g_toplevel) return;
    CefRefPtr<CefBrowserHost> host = tab->browser->GetHost();
    if (!host) return;

    if (tab->devtools_shell && XtIsRealized(tab->devtools_shell)) {
        XtPopup(tab->devtools_shell, XtGrabNone);
        return;
    }

    bool had_devtools = host->HasDevTools();
    fprintf(stderr, "[ck-browser] show_devtools_for_tab tab=%p HasDevTools=%d\n",
            (void *)tab, had_devtools ? 1 : 0);
    if (had_devtools) {
        fprintf(stderr, "[ck-browser] show_devtools_for_tab closing existing DevTools first\n");
        host->CloseDevTools();
    }

    Widget shell = XtVaCreatePopupShell(
        "devtoolsShell",
        topLevelShellWidgetClass,
        g_toplevel,
        XmNtitle, "Developer Tools",
        XmNiconName, "Developer Tools",
        XmNwidth, 1100,
        XmNheight, 800,
        NULL);

    Widget form = XmCreateForm(shell, xm_name("devtoolsForm"), NULL, 0);
    XtVaSetValues(form,
                  XmNmarginWidth, 0,
                  XmNmarginHeight, 0,
                  NULL);
    XtManageChild(form);

    Widget area = XmCreateDrawingArea(form, xm_name("devtoolsView"), NULL, 0);
    XtVaSetValues(area,
                  XmNtopAttachment, XmATTACH_FORM,
                  XmNbottomAttachment, XmATTACH_FORM,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNresizePolicy, XmRESIZE_ANY,
                  NULL);
    XtAddCallback(area, XmNresizeCallback, on_devtools_area_resize, tab);
    XtManageChild(area);

    XtRealizeWidget(shell);
    XtPopup(shell, XtGrabNone);

    Display *dpy = XtDisplay(area);
    Window xid = XtWindow(area);
    if (!dpy || !xid) {
        fprintf(stderr, "[ck-browser] show_devtools: missing XID\n");
        XtDestroyWidget(shell);
        return;
    }

    tab->devtools_shell = shell;
    tab->devtools_area = area;
    tab->devtools_client = new DevToolsClient(tab);

    Atom wm_delete = XmInternAtom(XtDisplay(shell), xm_name("WM_DELETE_WINDOW"), False);
    XmAddWMProtocolCallback(shell, wm_delete, on_devtools_shell_wm_delete, tab);
    XmActivateWMProtocol(shell, wm_delete);

    tab->devtools_inspect_x = inspect_x;
    tab->devtools_inspect_y = inspect_y;
    tab->devtools_show_scheduled = false;
    if (g_app) {
        tab->devtools_show_scheduled = true;
        XtAppAddTimeOut(g_app, 20, start_devtools_browser_cb, (XtPointer)tab);
    } else {
        start_devtools_browser_cb((XtPointer)tab, NULL);
    }
}

void resize_devtools_to_area(BrowserTab *tab, const char *reason)
{
    if (!tab || !tab->devtools_browser || !tab->devtools_area) return;
    CefRefPtr<CefBrowserHost> host = tab->devtools_browser->GetHost();
    if (!host) return;

    Dimension width = 0;
    Dimension height = 0;
    XtVaGetValues(tab->devtools_area, XmNwidth, &width, XmNheight, &height, NULL);
    if (width <= 1 || height <= 1) return;

    CefWindowHandle child_handle = host->GetWindowHandle();
    Display *dpy = XtDisplay(tab->devtools_area);
    if (child_handle && dpy) {
        XMoveResizeWindow(dpy,
                          (Window)child_handle,
                          0,
                          0,
                          (unsigned int)width,
                          (unsigned int)height);
        XFlush(dpy);
    }

    host->NotifyMoveOrResizeStarted();
    host->WasResized();

    fprintf(stderr,
            "[ck-browser] resize_devtools_to_area(%s) tab=%p child=%lu area=%dx%d\n",
            reason ? reason : "unknown",
            (void *)tab,
            (unsigned long)child_handle,
            (int)width,
            (int)height);
}

static void on_devtools_area_resize(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    BrowserTab *tab = (BrowserTab *)client_data;
    if (!tab) return;
    resize_devtools_to_area(tab, "devtools area resize");
}

static void on_devtools_shell_wm_delete(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    BrowserTab *tab = (BrowserTab *)client_data;
    if (!tab || !tab->browser) return;
    CefRefPtr<CefBrowserHost> host = tab->browser->GetHost();
    if (host && host->HasDevTools()) {
        fprintf(stderr, "[ck-browser] devtools WM_DELETE -> CloseDevTools tab=%p\n", (void *)tab);
        host->CloseDevTools();
    }
    if (tab->devtools_shell) {
        XtDestroyWidget(tab->devtools_shell);
        tab->devtools_shell = NULL;
        tab->devtools_area = NULL;
    }
    tab->devtools_browser = nullptr;
    tab->devtools_client = nullptr;
}

static const char *display_url_for_tab(const BrowserTab *tab)
{
    if (!tab) return kInitialBrowserUrl;
    if (!tab->current_url.empty()) return tab->current_url.c_str();
    if (!tab->pending_url.empty()) return tab->pending_url.c_str();
    return kInitialBrowserUrl;
}

void update_url_field_for_tab(BrowserTab *tab)
{
    TabManager::instance().updateUrlField(tab);
}

void set_status_label_text(const char *text)
{
    TabManager::instance().setStatusText(text);
}

static void set_security_label_text(const char *text)
{
    if (!g_security_label) return;
    const char *display = text ? text : "Security: None";
    XmString xm_text = make_string(display);
    XtVaSetValues(g_security_label, XmNlabelString, xm_text, NULL);
    XmStringFree(xm_text);
}

void update_security_controls(BrowserTab *tab)
{
    if (!tab) {
        set_security_label_text("Security: None");
        return;
    }
    if (tab->security_status.empty()) {
        update_tab_security_status(tab);
    }
    set_security_label_text(tab->security_status.empty() ? "Security: None" : tab->security_status.c_str());
}

static std::string cert_status_to_short_text(cef_cert_status_t status)
{
    if (status == CERT_STATUS_NONE) {
        return "Valid Certificate";
    }
    std::vector<std::string> issues;
    if (status & CERT_STATUS_COMMON_NAME_INVALID) issues.push_back("CN mismatch");
    if (status & CERT_STATUS_DATE_INVALID) issues.push_back("Expired");
    if (status & CERT_STATUS_AUTHORITY_INVALID) issues.push_back("Untrusted");
    if (status & CERT_STATUS_REVOKED) issues.push_back("Revoked");
    if (status & CERT_STATUS_INVALID) issues.push_back("Invalid");
    if (status & CERT_STATUS_WEAK_SIGNATURE_ALGORITHM) issues.push_back("Weak signature");
    if (status & CERT_STATUS_NON_UNIQUE_NAME) issues.push_back("Non-unique name");
    if (status & CERT_STATUS_WEAK_KEY) issues.push_back("Weak key");
    if (status & CERT_STATUS_PINNED_KEY_MISSING) issues.push_back("Pinned key missing");
    if (issues.empty()) {
        return "Certificate Error";
    }
    std::string joined;
    for (size_t i = 0; i < issues.size(); ++i) {
        if (i) joined += ", ";
        joined += issues[i];
    }
    return joined;
}

static std::string content_status_to_short_text(cef_ssl_content_status_t status)
{
    if (status == SSL_CONTENT_NORMAL_CONTENT) {
        return "No Mixed Content";
    }
    std::vector<std::string> issues;
    if (status & SSL_CONTENT_DISPLAYED_INSECURE_CONTENT) issues.push_back("Displayed mixed content");
    if (status & SSL_CONTENT_RAN_INSECURE_CONTENT) issues.push_back("Ran mixed content");
    if (issues.empty()) {
        return "Mixed Content";
    }
    std::string joined;
    for (size_t i = 0; i < issues.size(); ++i) {
        if (i) joined += ", ";
        joined += issues[i];
    }
    return joined;
}

void update_tab_security_status(BrowserTab *tab)
{
    if (!tab) return;
    std::string url = tab->current_url.empty() ? tab->pending_url : tab->current_url;
    bool is_https = (url.rfind("https://", 0) == 0);
    if (!tab->browser || !is_https) {
        tab->security_status = is_https ? "Security: TLS (unknown)" : "Security: None";
        return;
    }

    CefRefPtr<CefBrowserHost> host = tab->browser->GetHost();
    if (!host) {
        tab->security_status = "Security: TLS (unknown)";
        return;
    }
    CefRefPtr<CefNavigationEntry> entry = host->GetVisibleNavigationEntry();
    if (!entry) {
        tab->security_status = "Security: TLS (unknown)";
        return;
    }
    CefRefPtr<CefSSLStatus> ssl = entry->GetSSLStatus();
    if (!ssl || !ssl->IsSecureConnection()) {
        tab->security_status = "Security: None";
        return;
    }

    cef_cert_status_t cert = ssl->GetCertStatus();
    cef_ssl_content_status_t content = ssl->GetContentStatus();
    if (cert != CERT_STATUS_NONE) {
        tab->security_status = std::string("Security: TLS (") + cert_status_to_short_text(cert) + ")";
        return;
    }
    if (content != SSL_CONTENT_NORMAL_CONTENT) {
        tab->security_status = std::string("Security: TLS (") + content_status_to_short_text(content) + ")";
        return;
    }
    tab->security_status = "Security: TLS (Valid)";
}

void update_tab_label(BrowserTab *tab, const char *text)
{
    if (!tab || !tab->page) return;
    const char *label = (text && text[0]) ? text : (tab->base_title.empty() ? "New Tab" : tab->base_title.c_str());
    tab->title_full = label ? label : "";
    std::string decorated;
    if (tab->pinned) decorated += "[P] ";
    if (tab->muted) decorated += "[Muted] ";
    decorated += tab->title_full;
    label = decorated.c_str();

    Dimension tabbox_width = 0;
    Widget tabbox = g_tab_stack ? find_tab_stack_tabbox(g_tab_stack) : NULL;
    if (tabbox) {
        XtVaGetValues(tabbox, XmNwidth, &tabbox_width, NULL);
    } else if (g_tab_stack) {
        XtVaGetValues(g_tab_stack, XmNwidth, &tabbox_width, NULL);
    }
    int available_width = (int)tabbox_width;
    if (available_width <= 0) available_width = 400;

    const auto &tabs = TabManager::instance().tabs();
    size_t tab_count = tabs.empty() ? 1u : tabs.size();
    int per_tab = available_width / (int)tab_count;
    int max_label_width = per_tab - 36;
    if (max_label_width < 80) max_label_width = 80;
    if (max_label_width > available_width - 40) max_label_width = available_width - 40;

    XmFontList fontlist = g_unicode_render_table;
    if (!fontlist && tabbox) {
        XtVaGetValues(tabbox, XmNfontList, &fontlist, NULL);
    }
    if (!fontlist && g_tab_stack) {
        XtVaGetValues(g_tab_stack, XmNfontList, &fontlist, NULL);
    }

    auto string_width_px = [&](const std::string &value) -> int {
        if (!fontlist) return (int)value.size() * 8;
        XmString s = XmStringCreateLocalized((String)value.c_str());
        Dimension w = 0, h = 0;
        XmStringExtent(fontlist, s, &w, &h);
        XmStringFree(s);
        return (int)w;
    };

    auto utf8_codepoints = [](const std::string &s) -> size_t {
        size_t count = 0;
        for (size_t i = 0; i < s.size(); ++i) {
            unsigned char c = (unsigned char)s[i];
            if ((c & 0xC0) != 0x80) count++;
        }
        return count;
    };

    auto utf8_prefix_bytes = [](const std::string &s, size_t codepoints) -> size_t {
        if (codepoints == 0) return 0;
        size_t seen = 0;
        for (size_t i = 0; i < s.size(); ++i) {
            unsigned char c = (unsigned char)s[i];
            if ((c & 0xC0) != 0x80) {
                seen++;
                if (seen > codepoints) return i;
            }
        }
        return s.size();
    };

    std::string display(label ? label : "");
    if (max_label_width > 0 && string_width_px(display) > max_label_width) {
        const std::string ellipsis = "...";
        if (string_width_px(ellipsis) >= max_label_width) {
            display = ellipsis;
        } else {
            size_t total = utf8_codepoints(display);
            size_t lo = 0;
            size_t hi = total;
            size_t best = 0;
            while (lo <= hi) {
                size_t mid = (lo + hi) / 2;
                size_t bytes = utf8_prefix_bytes(display, mid);
                std::string candidate = display.substr(0, bytes) + ellipsis;
                if (string_width_px(candidate) <= max_label_width) {
                    best = mid;
                    lo = mid + 1;
                } else {
                    if (mid == 0) break;
                    hi = mid - 1;
                }
            }
            size_t bytes = utf8_prefix_bytes(display, best);
            display = display.substr(0, bytes) + ellipsis;
        }
    }

    XmString xm_label = make_string(display.c_str());
    XtVaSetValues(tab->page, XmNtabLabelString, xm_label, NULL);
    XmStringFree(xm_label);
}

void update_all_tab_labels(const char *reason)
{
    (void)reason;
    for (const auto &entry : TabManager::instance().tabs()) {
        BrowserTab *tab = entry.get();
        if (!tab) continue;
        const char *label = tab->title_full.empty()
                                ? (tab->base_title.empty() ? "New Tab" : tab->base_title.c_str())
                                : tab->title_full.c_str();
        update_tab_label(tab, label);
    }
}

void open_url_in_new_tab(const std::string &url, bool select)
{
    TabManager::instance().openNewTab(url, select);
    update_empty_state_ui();
}

void select_tab_page(BrowserTab *tab)
{
    if (!g_tab_stack || !tab || !tab->page) return;
    XmTabStackSelectTab(tab->page, True);
}


static void log_widget_size(const char *context, Widget widget)
{
    if (!context || !widget) return;
    Dimension width = 0;
    Dimension height = 0;
    XtVaGetValues(widget, XmNwidth, &width, XmNheight, &height, NULL);
    fprintf(stderr, "[ck-browser] %s size %dx%d\n", context, (int)width, (int)height);
}

void on_zoom_reset(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    BrowserTab *tab = get_selected_tab();
    if (!tab) return;
    set_current_tab(tab);
    browser_set_focus(tab, false);
    TabManager::instance().zoomReset(tab);
}

void on_zoom_in(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    BrowserTab *tab = get_selected_tab();
    if (!tab) return;
    set_current_tab(tab);
    browser_set_focus(tab, false);
    TabManager::instance().zoomIn(tab);
}

void on_zoom_out(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    BrowserTab *tab = get_selected_tab();
    if (!tab) return;
    set_current_tab(tab);
    browser_set_focus(tab, false);
    TabManager::instance().zoomOut(tab);
}

std::string
extract_host_from_url(const std::string &url)
{
    size_t scheme = url.find("://");
    if (scheme == std::string::npos) return std::string();
    size_t start = scheme + 3;
    if (start >= url.size()) return std::string();
    size_t end = start;
    if (url[start] == '[') {
        end = start + 1;
        while (end < url.size() && url[end] != ']') {
            end++;
        }
        if (end < url.size()) {
            end++;
        }
    } else {
        while (end < url.size()) {
            char ch = url[end];
            if (ch == '/' || ch == ':' || ch == '?' || ch == '#') break;
            end++;
        }
    }
    if (start >= end) return std::string();
    std::string host = url.substr(start, end - start);
    size_t at_pos = host.rfind('@');
    if (at_pos != std::string::npos) {
        host.erase(0, at_pos + 1);
    }
    while (!host.empty() && host.back() == '.') {
        host.pop_back();
    }
    for (char &c : host) {
        c = (char)std::tolower((unsigned char)c);
    }
    return host;
}

void load_url_for_tab(BrowserTab *tab, const std::string &url)
{
    TabManager::instance().loadUrl(tab, url);
}

static void theme_color_request_timer_cb(XtPointer client_data, XtIntervalId *id)
{
    (void)id;
    BrowserTab *tab = (BrowserTab *)client_data;
    if (!tab) return;
    tab->theme_color_retry_scheduled = false;
    BrowserApp::instance().request_theme_color_for_tab(tab);
}

void schedule_theme_color_request(BrowserTab *tab, int delay_ms)
{
    if (!tab) {
        fprintf(stderr,
                "[ck-browser] schedule_theme_color_request skipped (no tab) delay=%d\n",
                delay_ms);
        return;
    }
    if (!g_app) {
        fprintf(stderr,
                "[ck-browser] schedule_theme_color_request skipped (no app context) tab=%s delay=%d\n",
                tab->base_title.empty() ? "Tab" : tab->base_title.c_str(),
                delay_ms);
        return;
    }
    if (tab->theme_color_retry_scheduled) {
        fprintf(stderr,
                "[ck-browser] schedule_theme_color_request already pending tab=%s delay=%d pending=%s\n",
                tab->base_title.empty() ? "Tab" : tab->base_title.c_str(),
                delay_ms,
                tab->pending_url.empty() ? "(none)" : tab->pending_url.c_str());
        return;
    }
    tab->theme_color_retry_scheduled = true;
    fprintf(stderr,
            "[ck-browser] schedule_theme_color_request tab=%s delay=%d pending=%s\n",
            tab->base_title.empty() ? "Tab" : tab->base_title.c_str(),
            delay_ms,
            tab->pending_url.empty() ? "(none)" : tab->pending_url.c_str());
    XtAppAddTimeOut(g_app, delay_ms, theme_color_request_timer_cb, (XtPointer)tab);
}

static std::string percent_encode_path(const std::string &path)
{
    static const char *safe_chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_.~/";
    std::string encoded;
    encoded.reserve(path.size());
    for (unsigned char ch : path) {
        if (std::strchr(safe_chars, (char)ch)) {
            encoded.push_back((char)ch);
        } else {
            char buf[4];
            snprintf(buf, sizeof(buf), "%%%02X", ch);
            encoded += buf;
        }
    }
    return encoded;
}

static std::string make_absolute_path_for_file(const std::string &path)
{
    if (path.empty()) return std::string();
    std::filesystem::path fs_path(path);
    std::error_code ec;
    if (!fs_path.is_absolute()) {
        const std::filesystem::path cwd = std::filesystem::current_path(ec);
        if (!ec) {
            fs_path = cwd / fs_path;
        }
    }
    fs_path = fs_path.lexically_normal();
    return fs_path.string();
}

static void close_file_open_dialog()
{
    if (!g_file_open_dialog) return;
    XtUnmanageChild(g_file_open_dialog);
}

static void on_file_open_dialog_ok(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    XmFileSelectionBoxCallbackStruct *cb = (XmFileSelectionBoxCallbackStruct *)call_data;
    if (!cb) {
        close_file_open_dialog();
        return;
    }
    char *raw_path = NULL;
    if (cb->value) {
        XmStringGetLtoR(cb->value, XmSTRING_DEFAULT_CHARSET, &raw_path);
    }
    if (raw_path) {
        std::string selection(raw_path);
        XtFree(raw_path);
        std::string absolute = make_absolute_path_for_file(selection);
        std::string file_url = absolute.empty() ? std::string() : std::string("file://") + percent_encode_path(absolute);
        if (!file_url.empty()) {
            BrowserTab *tab = get_selected_tab();
            if (tab) {
                load_url_for_tab(tab, file_url);
            } else {
                open_url_in_new_tab(file_url, true);
            }
            std::filesystem::path parent_dir(absolute);
            std::filesystem::path directory = parent_dir.has_parent_path() ? parent_dir.parent_path() : parent_dir;
            if (!directory.empty()) {
                g_file_open_last_dir = directory.string();
            }
        }
    }
    close_file_open_dialog();
}

static void on_file_open_dialog_cancel(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    close_file_open_dialog();
}

void on_open_file_menu(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    if (!g_file_open_dialog) {
        static const char dialog_name[] = "fileOpenDialog";
        g_file_open_dialog =
            XmCreateFileSelectionDialog(g_toplevel, const_cast<String>(dialog_name), NULL, 0);
        XtAddCallback(g_file_open_dialog, XmNokCallback, on_file_open_dialog_ok, NULL);
        XtAddCallback(g_file_open_dialog, XmNcancelCallback, on_file_open_dialog_cancel, NULL);
        XtAddCallback(g_file_open_dialog, XmNhelpCallback, on_file_open_dialog_cancel, NULL);
        XtVaSetValues(XtParent(g_file_open_dialog), XmNtitle, "Open File...", NULL);
    }
    if (g_file_open_last_dir.empty()) {
        std::error_code ec;
        const std::filesystem::path cwd = std::filesystem::current_path(ec);
        if (!ec && !cwd.empty()) {
            g_file_open_last_dir = cwd.string();
        }
    }
    if (!g_file_open_last_dir.empty()) {
        XmString xm_dir = make_string(g_file_open_last_dir.c_str());
        XtVaSetValues(g_file_open_dialog, XmNdirectory, xm_dir, NULL);
        XmStringFree(xm_dir);
    }
    XtManageChild(g_file_open_dialog);
}

static void close_tab_browser(BrowserTab *tab)
{
    LOG_ENTER("tab=%p title='%s' browser=%p",
              (void *)tab,
              tab ? (tab->base_title.empty() ? "Tab" : tab->base_title.c_str()) : "(null)",
              tab ? (void *)tab->browser.get() : (void *)NULL);
    if (!tab || !tab->browser) {
        LOG_ENTER("close_tab_browser aborted (tab=%p browser=%p)",
                  (void *)tab,
                  tab ? (void *)tab->browser.get() : (void *)NULL);
        return;
    }
    CefRefPtr<CefBrowserHost> host = tab->browser->GetHost();
    if (host) {
        if (host->HasDevTools()) {
            host->CloseDevTools();
        }
        host->CloseBrowser(true);
    }
}

static int count_open_browsers()
{
    int pending = 0;
    for (const auto &tab : TabManager::instance().tabs()) {
        if (tab->browser) pending++;
        if (tab->devtools_browser) pending++;
    }
    return pending;
}

void BrowserApp::notify_browser_closed(const char *tag)
{
    if (!g_shutdown_requested) return;
    if (g_shutdown_pending_browsers > 0) {
        g_shutdown_pending_browsers--;
    }
    fprintf(stderr,
            "[ck-browser] %s closed, pending=%d\n",
            tag ? tag : "browser",
            g_shutdown_pending_browsers);
    if (g_shutdown_pending_browsers <= 0 && g_app) {
        fprintf(stderr, "[ck-browser] shutdown complete, exiting main loop\n");
        XtAppSetExitFlag(g_app);
    }
}

static void begin_shutdown_sequence(const char *reason)
{
    if (g_shutdown_requested) return;
    g_shutdown_requested = true;
    g_shutdown_pending_browsers = count_open_browsers();
    fprintf(stderr,
            "[ck-browser] begin shutdown reason=%s pending=%d\n",
            reason ? reason : "(null)",
            g_shutdown_pending_browsers);
    if (g_shutdown_pending_browsers == 0) {
        if (g_app) {
            XtAppSetExitFlag(g_app);
        }
        return;
    }
    for (const auto &tab : TabManager::instance().tabs()) {
        close_tab_browser(tab.get());
    }
}

static void resize_cef_browser_to_area(BrowserTab *tab, const char *reason)
{
    if (!tab || !tab->browser || !tab->browser_area) return;
    CefRefPtr<CefBrowserHost> host = tab->browser->GetHost();
    if (!host) return;

    if (tab->wayland_surface) {
        if (!tab->wayland_surface->is_attached()) {
            tab->wayland_surface->attach(tab->browser_area);
        } else {
            tab->wayland_surface->update_geometry();
        }
        host->NotifyMoveOrResizeStarted();
        host->WasResized();
        host->NotifyScreenInfoChanged();
        fprintf(stderr,
                "[ck-browser] resize_cef_browser_to_area(%s) [wayland-osr] tab=%s (%p) area=%dx%d scale=%.2f\n",
                reason ? reason : "unknown",
                tab->base_title.empty() ? "Tab" : tab->base_title.c_str(),
                (void *)tab,
                tab->wayland_surface->logical_width(),
                tab->wayland_surface->logical_height(),
                tab->wayland_surface->scale());
        return;
    }

    Dimension width = 0;
    Dimension height = 0;
    XtVaGetValues(tab->browser_area, XmNwidth, &width, XmNheight, &height, NULL);
    if (width <= 1 || height <= 1) return;

    CefWindowHandle child_handle = host->GetWindowHandle();
    Display *dpy = XtDisplay(tab->browser_area);
    if (child_handle && dpy) {
        XMoveResizeWindow(dpy,
                          (Window)child_handle,
                          0,
                          0,
                          (unsigned int)width,
                          (unsigned int)height);
        XFlush(dpy);
    }

    host->NotifyMoveOrResizeStarted();
    host->WasResized();

    fprintf(stderr,
            "[ck-browser] resize_cef_browser_to_area(%s) tab=%s (%p) child=%lu area=%dx%d\n",
            reason ? reason : "unknown",
            tab->base_title.empty() ? "Tab" : tab->base_title.c_str(),
            (void *)tab,
            (unsigned long)child_handle,
            (int)width,
            (int)height);
}

static void on_main_window_resize(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)client_data;
    (void)call_data;
    log_widget_size("main window (resize)", w);
    if (g_tab_stack) {
        log_widget_size("tab stack (window resize)", g_tab_stack);
    }
    BrowserTab *tab = get_selected_tab();
    if (tab && tab->browser_area) {
        log_widget_size("current browser area (window resize)", tab->browser_area);
        resize_cef_browser_to_area(tab, "window resize");
    }
    update_all_tab_labels("main window resize");
}

static void on_tab_stack_resize(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)client_data;
    (void)call_data;
    log_widget_size("tab stack (resize)", w);
    BrowserTab *tab = get_selected_tab();
    if (tab && tab->browser_area) {
        log_widget_size("current browser area (tab stack resize)", tab->browser_area);
        resize_cef_browser_to_area(tab, "tab stack resize");
    }
    update_all_tab_labels("tab stack resize");
}

void on_browser_resize(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    BrowserTab *tab = (BrowserTab *)client_data;
    if (!tab || !tab->browser) return;
    Dimension width = 0, height = 0;
    XtVaGetValues(tab->browser_area, XmNwidth, &width, XmNheight, &height, NULL);
    fprintf(stderr, "[ck-browser] resize callback for tab %s (%p) browser area: %dx%d\n",
            tab->base_title.empty() ? "Tab" : tab->base_title.c_str(), (void *)tab, (int)width, (int)height);
    log_widget_size("browser area (browser resize)", tab->browser_area);
    if (tab->page) {
        log_widget_size("tab page (browser resize)", tab->page);
    }
    if (g_tab_stack) {
        log_widget_size("tab stack (browser resize)", g_tab_stack);
    }
    resize_cef_browser_to_area(tab, "browser area resize");
}

void on_url_activate(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)client_data;
    (void)call_data;
    ck_browser_hide_url_autocomplete();
    char *value = XmTextFieldGetString(w);
    if (!value) return;
    std::string typed = value;
    XtFree(value);
    size_t first = typed.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return;
    size_t last = typed.find_last_not_of(" \t\r\n");
    typed = typed.substr(first, last - first + 1);

    ck_browser_resolve_or_prompt_omnibox(g_toplevel, typed, [typed](const std::string &resolved) {
        if (resolved.empty()) {
            show_invalid_url_dialog(typed.c_str());
            set_status_label_text("Invalid URL");
            return;
        }
        BrowserTab *active = get_selected_tab();
        if (!active) {
            open_url_in_new_tab(resolved, true);
            return;
        }
        set_current_tab(active);
        load_url_for_tab(active, resolved);
    });
}

void on_back_button_press(Widget w, XtPointer client_data, XEvent *event, Boolean *continue_to_dispatch)
{
    (void)client_data;
    if (!event || event->type != ButtonPress) return;
    XButtonEvent *bev = &event->xbutton;
    if (bev->button == Button3) {
        BrowserTab *tab = get_selected_tab();
        if (tab) {
            ck_browser_show_nav_history_menu(w, bev, tab, false);
            if (continue_to_dispatch) *continue_to_dispatch = False;
        }
    }
}

void on_forward_button_press(Widget w, XtPointer client_data, XEvent *event, Boolean *continue_to_dispatch)
{
    (void)client_data;
    if (!event || event->type != ButtonPress) return;
    XButtonEvent *bev = &event->xbutton;
    if (bev->button == Button3) {
        BrowserTab *tab = get_selected_tab();
        if (tab) {
            ck_browser_show_nav_history_menu(w, bev, tab, true);
            if (continue_to_dispatch) *continue_to_dispatch = False;
        }
    }
}

void on_back(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    BrowserTab *tab = get_selected_tab();
    if (!tab) return;
    TabManager::instance().goBack(tab);
}

void on_forward(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    BrowserTab *tab = get_selected_tab();
    if (!tab) return;
    TabManager::instance().goForward(tab);
}

void on_reload(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    BrowserTab *tab = get_selected_tab();
    if (!tab) return;
    Dimension width = 0, height = 0;
    if (tab->browser_area) {
        XtVaGetValues(tab->browser_area, XmNwidth, &width, XmNheight, &height, NULL);
    }
    fprintf(stderr, "[ck-browser] Reload requested for tab %s (%p), browser area %dx%d\n",
            tab->base_title.empty() ? "Tab" : tab->base_title.c_str(), (void *)tab,
            (int)width, (int)height);
    if (tab->browser_area) {
        log_widget_size("browser area (reload)", tab->browser_area);
    }
    if (tab->page) {
        log_widget_size("tab page (reload)", tab->page);
    }
    if (g_tab_stack) {
        log_widget_size("tab stack (reload)", g_tab_stack);
    }
    if (g_toplevel) {
        log_widget_size("main window (reload)", g_toplevel);
    }
    resize_cef_browser_to_area(tab, "reload");
    TabManager::instance().reloadTab(tab);
}

void on_home(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    const char *url = g_homepage_url.empty() ? kInitialBrowserUrl : g_homepage_url.c_str();
    BrowserTab *tab = get_selected_tab();
    if (!tab) {
        open_url_in_new_tab(url, true);
        return;
    }
    browser_set_focus(tab, false);
    load_url_for_tab(tab, url);
}

static void focus_url_field_timer(XtPointer client_data, XtIntervalId *id)
{
    (void)client_data;
    (void)id;
    if (!g_url_field) return;
    focus_motif_widget(g_url_field);
    char *value = XmTextFieldGetString(g_url_field);
    int len = value ? (int)strlen(value) : 0;
    XmTextFieldSetSelection(g_url_field, 0, len, CurrentTime);
    XmTextFieldSetInsertionPosition(g_url_field, len);
    XmTextFieldShowPosition(g_url_field, len);
    if (value) XtFree(value);
}

void on_enter_url(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    if (!g_url_field) return;
    BrowserTab *tab = get_selected_tab();
    if (tab) {
        browser_set_focus(tab, false);
    }
    if (g_app) {
        XtAppAddTimeOut(g_app, 10, focus_url_field_timer, NULL);
    } else {
        focus_url_field_timer(NULL, NULL);
    }
}

void on_go_back_menu(Widget w, XtPointer client_data, XtPointer call_data)
{
    on_back(w, client_data, call_data);
}

void on_go_forward_menu(Widget w, XtPointer client_data, XtPointer call_data)
{
    on_forward(w, client_data, call_data);
}

void on_reload_menu(Widget w, XtPointer client_data, XtPointer call_data)
{
    on_reload(w, client_data, call_data);
}

class TabScheduler {
 public:
  static TabScheduler &instance();
  void set_app_context(XtAppContext app);
  void schedule_browser_creation(BrowserTab *tab);

 private:
  TabScheduler() = default;
  TabScheduler(const TabScheduler &) = delete;
  TabScheduler &operator=(const TabScheduler &) = delete;

  static void initialize_cef_browser_cb(XtPointer client_data, XtIntervalId *id);
  static void cef_message_pump_cb(XtPointer client_data, XtIntervalId *id);
  void initialize_browser(BrowserTab *tab);
  void schedule_retry(BrowserTab *tab);
  bool create_cef_browser_for_tab(BrowserTab *tab);
  void run_cef_message_pump();

  XtAppContext app_ = NULL;
  bool cef_message_pump_started_ = false;
};

void schedule_tab_browser_creation(BrowserTab *tab)
{
    TabScheduler::instance().schedule_browser_creation(tab);
}

TabScheduler &TabScheduler::instance()
{
    static TabScheduler scheduler;
    return scheduler;
}

void TabScheduler::set_app_context(XtAppContext app)
{
    app_ = app;
}

void TabScheduler::schedule_browser_creation(BrowserTab *tab)
{
    if (!tab || tab->browser || tab->create_scheduled || !app_) return;
    tab->create_scheduled = true;
    XtAppAddTimeOut(app_, 20, initialize_cef_browser_cb, tab);
}

void TabScheduler::initialize_browser(BrowserTab *tab)
{
    if (!tab) return;
    if (tab->browser) {
        tab->create_scheduled = false;
        return;
    }
    if (!app_ || !tab->browser_area) return;
    if (!XtIsRealized(tab->browser_area)) {
        schedule_retry(tab);
        return;
    }
    Dimension width = 0;
    Dimension height = 0;
    XmUpdateDisplay(tab->browser_area);
    XtVaGetValues(tab->browser_area, XmNwidth, &width, XmNheight, &height, NULL);
    if (width <= 1 || height <= 1) {
        schedule_retry(tab);
        return;
    }
    if (!create_cef_browser_for_tab(tab)) {
        schedule_retry(tab);
        return;
    }
    tab->create_scheduled = false;
}

void TabScheduler::schedule_retry(BrowserTab *tab)
{
    if (!tab || !app_) return;
    XtAppAddTimeOut(app_, 20, initialize_cef_browser_cb, tab);
}

static void on_wayland_osr_event(Widget w, XtPointer client_data, XEvent *event, Boolean *cont)
{
    (void)w;
    (void)cont;
    BrowserTab *tab = static_cast<BrowserTab *>(client_data);
    if (!tab || !tab->browser || !event) return;
    CefRefPtr<CefBrowserHost> host = tab->browser->GetHost();
    if (!host) return;

    const double w2d = (tab->wayland_surface && tab->wayland_surface->is_attached() &&
                        tab->wayland_surface->widget_to_dip_scale() > 0.25)
                           ? tab->wayland_surface->widget_to_dip_scale()
                           : 1.0;

    switch (event->type) {
        case ButtonPress:
        case ButtonRelease: {
            const bool is_up = (event->type == ButtonRelease);
            CefMouseEvent me;
            me.x = static_cast<int>(std::lround(event->xbutton.x / w2d));
            me.y = static_cast<int>(std::lround(event->xbutton.y / w2d));
            me.modifiers = ck_browser_wayland::x11_state_to_cef_modifiers(event->xbutton.state);

            if (!is_up && (event->xbutton.button == Button4 || event->xbutton.button == Button5 ||
                           event->xbutton.button == 6 || event->xbutton.button == 7)) {
                int dx = 0, dy = 0;
                if (event->xbutton.button == Button4) dy = 120;
                else if (event->xbutton.button == Button5) dy = -120;
                else if (event->xbutton.button == 6) dx = 120;
                else if (event->xbutton.button == 7) dx = -120;
                host->SendMouseWheelEvent(me, dx, dy);
                break;
            }

            cef_mouse_button_type_t btn = MBT_LEFT;
            if (event->xbutton.button == Button2) btn = MBT_MIDDLE;
            else if (event->xbutton.button == Button3) btn = MBT_RIGHT;
            else if (event->xbutton.button != Button1) break;

            if (!is_up && tab->browser_area) {
                XmProcessTraversal(tab->browser_area, XmTRAVERSE_CURRENT);
                host->SetFocus(true);
            }
            host->SendMouseClickEvent(me, btn, is_up, 1);
            break;
        }
        case MotionNotify: {
            CefMouseEvent me;
            me.x = static_cast<int>(std::lround(event->xmotion.x / w2d));
            me.y = static_cast<int>(std::lround(event->xmotion.y / w2d));
            me.modifiers = ck_browser_wayland::x11_state_to_cef_modifiers(event->xmotion.state);
            host->SendMouseMoveEvent(me, false);
            break;
        }
        case EnterNotify:
        case LeaveNotify: {
            CefMouseEvent me;
            me.x = static_cast<int>(std::lround(event->xcrossing.x / w2d));
            me.y = static_cast<int>(std::lround(event->xcrossing.y / w2d));
            me.modifiers = ck_browser_wayland::x11_state_to_cef_modifiers(event->xcrossing.state);
            host->SendMouseMoveEvent(me, event->type == LeaveNotify);
            break;
        }
        case KeyPress:
        case KeyRelease: {
            char buf[32] = {0};
            KeySym keysym = NoSymbol;
            int len = XLookupString(&event->xkey, buf, sizeof(buf) - 1, &keysym, nullptr);
            uint32_t mods = ck_browser_wayland::x11_state_to_cef_modifiers(event->xkey.state);
            int vk = ck_browser_wayland::keysym_to_windows_key_code(static_cast<unsigned long>(keysym));

            CefKeyEvent ke;
            ke.type = (event->type == KeyPress) ? KEYEVENT_RAWKEYDOWN : KEYEVENT_KEYUP;
            ke.modifiers = mods;
            ke.windows_key_code = vk;
            ke.native_key_code = static_cast<int>(event->xkey.keycode);
            ke.is_system_key = false;
            host->SendKeyEvent(ke);

            if (event->type == KeyPress && len > 0 &&
                (mods & (ck_browser_wayland::kModControl | ck_browser_wayland::kModAlt |
                         ck_browser_wayland::kModCommand)) == 0) {
                for (int i = 0; i < len; ++i) {
                    unsigned char ch = static_cast<unsigned char>(buf[i]);
                    if (ch < 0x20 && ch != '\r' && ch != '\n' && ch != '\t') continue;
                    CefKeyEvent ce;
                    ce.type = KEYEVENT_CHAR;
                    ce.modifiers = mods;
                    ce.windows_key_code = ch;
                    ce.character = static_cast<char16_t>(ch);
                    ce.unmodified_character = static_cast<char16_t>(ch);
                    ce.native_key_code = static_cast<int>(event->xkey.keycode);
                    host->SendKeyEvent(ce);
                }
            }
            break;
        }
        case FocusIn:
            host->SetFocus(true);
            break;
        case FocusOut:
            host->SetFocus(false);
            break;
        case ConfigureNotify:
            resize_cef_browser_to_area(tab, "osr configure");
            break;
        default:
            break;
    }
}

bool TabScheduler::create_cef_browser_for_tab(BrowserTab *tab)
{
    if (!tab || !tab->browser_area) return false;
    if (!XtIsRealized(tab->browser_area)) return false;
    Window xid = XtWindow(tab->browser_area);
    if (!xid) return false;

    Dimension width = 0;
    Dimension height = 0;
    XtVaGetValues(tab->browser_area, XmNwidth, &width, XmNheight, &height, NULL);
    if (width <= 1 || height <= 1) return false;

    CefWindowInfo window_info;
    const bool use_osr = BrowserApp::instance().use_wayland_osr();
    if (use_osr) {
        if (!tab->wayland_surface) {
            tab->wayland_surface = std::make_unique<WaylandBrowserSurface>();
        }
        tab->wayland_surface->attach(tab->browser_area);
        tab->wayland_surface->set_visible(is_tab_selected(tab));
        window_info.SetAsWindowless(0);
        const char *disable_dmabuf_env = getenv("CK_BROWSER_DISABLE_DMABUF");
        const bool disable_dmabuf = (disable_dmabuf_env && disable_dmabuf_env[0] != '\0' &&
                                     strcmp(disable_dmabuf_env, "0") != 0);
        const bool use_dmabuf = !BrowserApp::instance().should_disable_gpu() &&
                                tab->wayland_surface->has_dmabuf() &&
                                !disable_dmabuf;
        window_info.shared_texture_enabled = use_dmabuf ? 1 : 0;
        fprintf(stderr, "[ck-browser] native Wayland OSR transport: %s\n",
                use_dmabuf ? "dmabuf-zero-copy (zwp_linux_dmabuf_v1)" : "wl_shm (software paint)");
        if (!tab->wayland_input_attached) {
            XtAddEventHandler(tab->browser_area,
                              ButtonPressMask | ButtonReleaseMask | PointerMotionMask |
                                  EnterWindowMask | LeaveWindowMask | KeyPressMask |
                                  KeyReleaseMask | FocusChangeMask | StructureNotifyMask,
                              False,
                              on_wayland_osr_event,
                              tab);
            tab->wayland_input_attached = true;
        }
    } else {
        window_info.SetAsChild(reinterpret_cast<CefWindowHandle>(xid),
                               CefRect(0, 0, (int)width, (int)height));
    }

    CefBrowserSettings browser_settings;
    browser_settings.chrome_status_bubble = STATE_DISABLED;
    const std::string initial = tab->pending_url.empty() ? kInitialBrowserUrl : tab->pending_url;
    CefString cef_url(initial);
    tab->client = create_browser_client(tab);
    tab->browser = CefBrowserHost::CreateBrowserSync(window_info,
                                                     tab->client,
                                                     cef_url,
                                                     browser_settings,
                                                     nullptr,
                                                     nullptr);
    if (!tab->browser) {
        tab->client = nullptr;
        return false;
    }
    tab->current_url = initial;
    if (!cef_message_pump_started_ && app_) {
        cef_message_pump_started_ = true;
        XtAppAddTimeOut(app_, 10, cef_message_pump_cb, this);
    }
    CefRefPtr<CefBrowserHost> host = tab->browser->GetHost();
    if (host) {
        resize_cef_browser_to_area(tab, "initial create");
    }
    return true;
}

void TabScheduler::run_cef_message_pump()
{
    CefDoMessageLoopWork();
    TabManager::instance().pollZoomLevels();
    if (app_) {
        XtAppAddTimeOut(app_, 10, cef_message_pump_cb, this);
    }
}

void TabScheduler::initialize_cef_browser_cb(XtPointer client_data, XtIntervalId *id)
{
    (void)id;
    BrowserTab *tab = reinterpret_cast<BrowserTab *>(client_data);
    if (!tab) return;
    instance().initialize_browser(tab);
}

void TabScheduler::cef_message_pump_cb(XtPointer client_data, XtIntervalId *id)
{
    (void)id;
    TabScheduler *scheduler = reinterpret_cast<TabScheduler *>(client_data);
    if (!scheduler) return;
    scheduler->run_cef_message_pump();
}

static BrowserTab *get_tab_for_widget(Widget page)
{
    if (!page) return NULL;
    BrowserTab *tab = NULL;
    XtVaGetValues(page, XmNuserData, &tab, NULL);
    return tab;
}

BrowserTab *get_selected_tab()
{
    if (!g_tab_stack) return NULL;
    Widget selected = XmTabStackGetSelectedTab(g_tab_stack);
    return get_tab_for_widget(selected);
}

BrowserTab *get_current_tab()
{
    return TabManager::instance().currentTab();
}

bool is_tab_selected(const BrowserTab *tab)
{
    if (!tab || !g_tab_stack) return false;
    Widget selected = XmTabStackGetSelectedTab(g_tab_stack);
    return selected == tab->page;
}

static void focus_motif_widget(Widget widget)
{
    if (!widget) return;
    XmProcessTraversal(widget, XmTRAVERSE_CURRENT);
    if (XtIsRealized(widget)) {
        Display *dpy = XtDisplay(widget);
        Window xid = XtWindow(widget);
        if (dpy && xid) {
            XSetInputFocus(dpy, xid, RevertToParent, CurrentTime);
            XFlush(dpy);
        }
    }
}

void browser_set_focus(BrowserTab *tab, bool focus)
{
    if (!tab || !tab->browser) return;
    CefRefPtr<CefBrowserHost> host = tab->browser->GetHost();
    if (!host) return;
    host->SetFocus(focus ? 1 : 0);
}

void focus_browser_area(BrowserTab *tab)
{
    static bool s_in_focus_browser_area = false;
    if (s_in_focus_browser_area) return;
    if (!tab || !tab->browser_area) return;
    s_in_focus_browser_area = true;
    if (g_url_field) {
        XtVaSetValues(g_url_field, XmNcursorPositionVisible, False, NULL);
    }
    if (g_toplevel) {
        XtSetKeyboardFocus(tab->page ? tab->page : g_toplevel, tab->browser_area);
    }
    XmProcessTraversal(tab->browser_area, XmTRAVERSE_CURRENT);
    if (tab->browser && !BrowserApp::instance().use_wayland_osr()) {
        CefRefPtr<CefBrowserHost> host = tab->browser->GetHost();
        if (host) {
            CefWindowHandle child_handle = host->GetWindowHandle();
            Display *dpy = XtDisplay(tab->browser_area);
            if (child_handle && dpy) {
                XSetInputFocus(dpy, (Window)child_handle, RevertToParent, CurrentTime);
                XFlush(dpy);
            }
            host->SetFocus(1);
        }
    }
    s_in_focus_browser_area = false;
}

void on_url_focus(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)client_data;
    (void)call_data;
    BrowserTab *tab = get_selected_tab();
    if (tab) {
        set_current_tab(tab);
        browser_set_focus(tab, false);
    }
    XtVaSetValues(w, XmNcursorPositionVisible, True, NULL);
    focus_motif_widget(w);
}

void on_url_button_press(Widget w, XtPointer client_data, XEvent *event, Boolean *continue_to_dispatch)
{
    (void)client_data;
    (void)event;
    if (continue_to_dispatch) {
        *continue_to_dispatch = True;
    }
    BrowserTab *tab = get_selected_tab();
    if (tab) {
        set_current_tab(tab);
        browser_set_focus(tab, false);
    }
    XtVaSetValues(w, XmNcursorPositionVisible, True, NULL);
    focus_motif_widget(w);
}

static void
show_invalid_url_dialog(const char *text)
{
    if (!g_toplevel) return;
    Widget dialog = XmCreateErrorDialog(g_toplevel, xm_name("invalidUrlDialog"), NULL, 0);
    std::string combined = "Invalid URL";
    combined += "\n";
    combined += text && text[0] ? text : "Please check the address.";
    XmString message = make_string(combined.c_str());
    XtVaSetValues(dialog,
                  XmNdialogType, XmDIALOG_ERROR,
                  XmNmessageString, message,
                  NULL);
    XmStringFree(message);
    Widget help = XmMessageBoxGetChild(dialog, XmDIALOG_HELP_BUTTON);
    if (help) XtUnmanageChild(help);
    Widget cancel = XmMessageBoxGetChild(dialog, XmDIALOG_CANCEL_BUTTON);
    if (cancel) XtUnmanageChild(cancel);
    XtAddCallback(dialog, XmNokCallback, ck_browser_destroy_dialog_cb, dialog);
    Widget ok_btn = XmMessageBoxGetChild(dialog, XmDIALOG_OK_BUTTON);
    ck_browser_configure_dialog(dialog, ok_btn, ok_btn);
    XtManageChild(dialog);
}

void on_browser_area_button_press(Widget w, XtPointer client_data, XEvent *event, Boolean *continue_to_dispatch)
{
    (void)w;
    (void)event;
    if (continue_to_dispatch) {
        *continue_to_dispatch = True;
    }
    BrowserTab *tab = (BrowserTab *)client_data;
    if (!tab) return;
    focus_browser_area(tab);
}

static Widget pick_adjacent_tab_page(Widget current_page)
{
    if (!g_tab_stack || !current_page) return NULL;
    WidgetList children = NULL;
    Cardinal num_children = 0;
    XtVaGetValues(g_tab_stack, XmNchildren, &children, XmNnumChildren, &num_children, NULL);
    if (!children || num_children == 0) return NULL;

    int current_index = -1;
    for (Cardinal i = 0; i < num_children; ++i) {
        if (children[i] == current_page) {
            current_index = (int)i;
            break;
        }
    }
    if (current_index < 0) return NULL;

    for (int offset = 1; offset < (int)num_children; ++offset) {
        int idx = current_index + offset;
        if (idx >= 0 && idx < (int)num_children) {
            if (get_tab_for_widget(children[idx])) return children[idx];
        }
    }
    for (int offset = 1; offset < (int)num_children; ++offset) {
        int idx = current_index - offset;
        if (idx >= 0 && idx < (int)num_children) {
            if (get_tab_for_widget(children[idx])) return children[idx];
        }
    }
    return NULL;
}

static Widget find_tab_stack_tabbox(Widget tab_stack)
{
    if (!tab_stack) return NULL;
    WidgetList children = NULL;
    Cardinal num_children = 0;
    XtVaGetValues(tab_stack, XmNchildren, &children, XmNnumChildren, &num_children, NULL);
    for (Cardinal i = 0; i < num_children; ++i) {
        if (XmIsTabBox(children[i])) return children[i];
    }
    for (Cardinal i = 0; i < num_children; ++i) {
        WidgetList nested = NULL;
        Cardinal nested_count = 0;
        XtVaGetValues(children[i], XmNchildren, &nested, XmNnumChildren, &nested_count, NULL);
        for (Cardinal j = 0; j < nested_count; ++j) {
            if (XmIsTabBox(nested[j])) return nested[j];
        }
    }
    return NULL;
}

static void sync_current_tab_cb(XtPointer client_data, XtIntervalId *id)
{
    (void)client_data;
    (void)id;
    BrowserTab *tab = get_selected_tab();
    fprintf(stderr, "[ck-browser] sync_current_tab_cb selected_page=%p tab=%p\n",
            (void *)(g_tab_stack ? XmTabStackGetSelectedTab(g_tab_stack) : NULL),
            (void *)tab);
    if (tab) {
        TabManager::instance().scheduleBrowserCreation(tab);
        resize_cef_browser_to_area(tab, "sync tab selection");
    }
    set_current_tab(tab);
}

static void sync_current_tab_timeout_cb(XtPointer client_data, XtIntervalId *id)
{
    (void)client_data;
    (void)id;
    g_tab_sync_scheduled = false;
    sync_current_tab_cb(NULL, NULL);
}

static void schedule_sync_current_tab(const char *reason)
{
    (void)reason;
    if (!g_app) return;
    if (g_tab_sync_scheduled) return;
    g_tab_sync_scheduled = true;
    fprintf(stderr, "[ck-browser] schedule_sync_current_tab reason=%s\n", reason ? reason : "(null)");
    XtAppAddTimeOut(g_app, 0, sync_current_tab_timeout_cb, NULL);
}

static void ensure_tab_header_menu()
{
    if (g_tab_header_menu || !g_tab_stack) return;
    Widget tabbox = find_tab_stack_tabbox(g_tab_stack);
    Widget parent = tabbox ? tabbox : g_tab_stack;
    Widget menu = XmCreatePopupMenu(parent, xm_name("tabHeaderMenu"), NULL, 0);
    XtVaSetValues(menu, XmNwhichButton, Button3, NULL);
    XmString reload_label = make_string("Reload");
    Widget reload = XtVaCreateManagedWidget("tabMenuReload", xmPushButtonGadgetClass, menu,
                                            XmNlabelString, reload_label,
                                            NULL);
    XmStringFree(reload_label);

    XmString dup_label = make_string("Duplicate Tab");
    Widget dup = XtVaCreateManagedWidget("tabMenuDuplicate", xmPushButtonGadgetClass, menu,
                                         XmNlabelString, dup_label,
                                         NULL);
    XmStringFree(dup_label);

    XmString mute_label = make_string("Mute / Unmute Tab");
    Widget mute = XtVaCreateManagedWidget("tabMenuMute", xmPushButtonGadgetClass, menu,
                                          XmNlabelString, mute_label,
                                          NULL);
    XmStringFree(mute_label);

    XmString pin_label = make_string("Pin / Unpin Tab");
    Widget pin = XtVaCreateManagedWidget("tabMenuPin", xmPushButtonGadgetClass, menu,
                                         XmNlabelString, pin_label,
                                         NULL);
    XmStringFree(pin_label);
    XtAddCallback(dup, XmNactivateCallback, on_tab_menu_duplicate, NULL);
    XtAddCallback(mute, XmNactivateCallback, on_tab_menu_mute, NULL);
    XtAddCallback(pin, XmNactivateCallback, on_tab_menu_pin, NULL);

    XmString close_label = make_string("Close Tab");
    Widget close = XtVaCreateManagedWidget("tabMenuClose", xmPushButtonGadgetClass, menu,
                                           XmNlabelString, close_label,
                                           NULL);
    XmStringFree(close_label);

    XmString close_right_label = make_string("Close Tabs to The Right");
    Widget close_right = XtVaCreateManagedWidget("tabMenuCloseRight", xmPushButtonGadgetClass, menu,
                                                 XmNlabelString, close_right_label,
                                                 NULL);
    XmStringFree(close_right_label);

    XmString move_label = make_string("Move Tab to New Window");
    Widget move_new_window = XtVaCreateManagedWidget("tabMenuMoveNewWindow", xmPushButtonGadgetClass, menu,
                                                     XmNlabelString, move_label,
                                                     NULL);
    XmStringFree(move_label);
    XtAddCallback(reload, XmNactivateCallback, on_tab_menu_reload, NULL);
    XtAddCallback(close, XmNactivateCallback, on_tab_menu_close, NULL);
    XtAddCallback(close_right, XmNactivateCallback, on_tab_menu_close_right, NULL);
    XtAddCallback(move_new_window, XmNactivateCallback, on_tab_menu_move_new_window, NULL);
    g_tab_header_menu = menu;
}

static BrowserTab *get_visible_tab_at_index(int index)
{
    if (!g_tab_stack || index < 0) return NULL;
    WidgetList children = NULL;
    Cardinal num_children = 0;
    XtVaGetValues(g_tab_stack, XmNchildren, &children, XmNnumChildren, &num_children, NULL);
    int seen = 0;
    for (Cardinal i = 0; i < num_children; ++i) {
        BrowserTab *tab = get_tab_for_widget(children[i]);
        if (!tab) continue;
        if (seen == index) return tab;
        seen++;
    }
    return NULL;
}

static int get_visible_tab_index(const BrowserTab *tab)
{
    if (!g_tab_stack || !tab) return -1;
    WidgetList children = NULL;
    Cardinal num_children = 0;
    XtVaGetValues(g_tab_stack, XmNchildren, &children, XmNnumChildren, &num_children, NULL);
    int seen = 0;
    for (Cardinal i = 0; i < num_children; ++i) {
        BrowserTab *candidate = get_tab_for_widget(children[i]);
        if (!candidate) continue;
        if (candidate == tab) return seen;
        seen++;
    }
    return -1;
}

static void on_tab_menu_reload(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    BrowserTab *tab = g_tab_header_menu_target;
    if (!tab || !tab->browser) return;
    fprintf(stderr, "[ck-browser] tab menu: reload tab=%s (%p)\n",
            tab->base_title.empty() ? "Tab" : tab->base_title.c_str(),
            (void *)tab);
    tab->browser->Reload();
    resize_cef_browser_to_area(tab, "tab menu reload");
}

static void on_tab_menu_mute(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    BrowserTab *tab = g_tab_header_menu_target;
    if (!tab) return;
    tab->muted = !tab->muted;
    if (tab->browser && tab->browser->GetHost()) {
        tab->browser->GetHost()->SetAudioMuted(tab->muted);
    }
    update_tab_label(tab, tab->title_full.c_str());
    set_status_label_text(tab->muted ? "Tab muted" : "Tab unmuted");
}

static void on_tab_menu_duplicate(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    BrowserTab *tab = g_tab_header_menu_target;
    if (!tab) return;
    std::string url = tab->current_url.empty() ? tab->pending_url : tab->current_url;
    if (url.empty()) url = kInitialBrowserUrl;
    open_url_in_new_tab(url, true);
}

static void on_tab_menu_pin(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    BrowserTab *tab = g_tab_header_menu_target;
    if (!tab) return;
    tab->pinned = !tab->pinned;
    update_tab_label(tab, tab->title_full.c_str());
    set_status_label_text(tab->pinned ? "Tab pinned" : "Tab unpinned");
}

static void on_tab_menu_close(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    BrowserTab *tab = g_tab_header_menu_target;
    if (!tab || !tab->page) return;
    fprintf(stderr, "[ck-browser] tab menu: close tab=%s (%p)\n",
            tab->base_title.empty() ? "Tab" : tab->base_title.c_str(),
            (void *)tab);
    if (g_tab_stack) {
        XmTabStackSelectTab(tab->page, True);
    }
    set_current_tab(tab);
    browser_set_focus(tab, false);
    close_tab_browser(tab);
    XtDestroyWidget(tab->page);
}

static void on_tab_menu_close_right(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    BrowserTab *tab = g_tab_header_menu_target;
    if (!tab) return;
    int index = get_visible_tab_index(tab);
    if (index < 0) return;
    fprintf(stderr, "[ck-browser] tab menu: close right from index=%d tab=%s (%p)\n",
            index,
            tab->base_title.empty() ? "Tab" : tab->base_title.c_str(),
            (void *)tab);
    std::vector<BrowserTab *> to_close;
    for (int i = index + 1;; ++i) {
        BrowserTab *candidate = get_visible_tab_at_index(i);
        if (!candidate) break;
        if (candidate->pinned) continue;
        to_close.push_back(candidate);
    }
    for (auto it = to_close.rbegin(); it != to_close.rend(); ++it) {
        BrowserTab *candidate = *it;
        if (!candidate || !candidate->page) continue;
        browser_set_focus(candidate, false);
        close_tab_browser(candidate);
        XtDestroyWidget(candidate->page);
    }
}

static void on_tab_menu_move_new_window(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    BrowserTab *tab = g_tab_header_menu_target;
    if (!tab) return;
    std::string url = normalize_url(display_url_for_tab(tab));
    fprintf(stderr,
            "[ck-browser] tab menu: move to new window (url-only) tab=%s (%p) url=%s\n",
            tab->base_title.empty() ? "Tab" : tab->base_title.c_str(),
            (void *)tab,
            url.c_str());
    if (!url.empty()) {
        BrowserApp::instance().spawn_new_browser_window(url);
    }
    if (tab->page) {
        if (g_tab_stack) {
            XmTabStackSelectTab(tab->page, True);
        }
        set_current_tab(tab);
        browser_set_focus(tab, false);
        close_tab_browser(tab);
        XtDestroyWidget(tab->page);
    }
}

static void on_tabbox_input(Widget w, XtPointer client_data, XEvent *event, Boolean *continue_to_dispatch)
{
    (void)w;
    (void)client_data;
    if (continue_to_dispatch) {
        *continue_to_dispatch = True;
    }
    if (!event) return;
    int type = event->type;
    const char *type_name = "other";
    if (type == ButtonPress) type_name = "ButtonPress";
    else if (type == ButtonRelease) type_name = "ButtonRelease";
    else if (type == KeyPress) type_name = "KeyPress";
    else if (type == KeyRelease) type_name = "KeyRelease";
    fprintf(stderr, "[ck-browser] on_tabbox_input type=%s\n", type_name);
    if (type == ButtonPress) {
        XButtonEvent *bev = (XButtonEvent *)event;
        fprintf(stderr, "[ck-browser] on_tabbox_input ButtonPress button=%u x=%d y=%d x_root=%d y_root=%d\n",
                (unsigned int)bev->button, bev->x, bev->y, bev->x_root, bev->y_root);
        if (bev->button == Button2) {
            Widget tabbox = g_tab_stack ? find_tab_stack_tabbox(g_tab_stack) : NULL;
            BrowserTab *tab = NULL;
            if (tabbox && XtIsRealized(tabbox)) {
                int idx = XmTabBoxXYToIndex(tabbox, bev->x, bev->y);
                if (idx >= 0) {
                    tab = get_visible_tab_at_index(idx);
                }
            }
            if (tab && tab->page) {
                std::string closed_url = tab->current_url.empty() ? tab->pending_url : tab->current_url;
                std::string closed_title = tab->title_full.empty() ? tab->base_title : tab->title_full;
                TabManager::instance().pushClosedTab(closed_url, closed_title);
                Widget next_page = pick_adjacent_tab_page(tab->page);
                if (next_page && next_page != tab->page) {
                    XmTabStackSelectTab(next_page, True);
                    set_current_tab(get_tab_for_widget(next_page));
                }
                browser_set_focus(tab, false);
                XtDestroyWidget(tab->page);
                update_reopen_tab_controls();
                if (continue_to_dispatch) {
                    *continue_to_dispatch = False;
                }
                return;
            }
        }
        if (bev->button == Button3) {
            ensure_tab_header_menu();
            if (!g_tab_header_menu) return;
            BrowserTab *tab = NULL;
            Widget tabbox = g_tab_stack ? find_tab_stack_tabbox(g_tab_stack) : NULL;
            if (tabbox && XtIsRealized(tabbox)) {
                Dimension tb_w = 0;
                Dimension tb_h = 0;
                XtVaGetValues(tabbox, XmNwidth, &tb_w, XmNheight, &tb_h, NULL);
                fprintf(stderr, "[ck-browser] tab header context coords x=%d y=%d tabbox=%dx%d\n",
                        bev->x, bev->y, (int)tb_w, (int)tb_h);
                int idx = XmTabBoxXYToIndex(tabbox, bev->x, bev->y);
                if (idx >= 0) {
                    tab = get_visible_tab_at_index(idx);
                    fprintf(stderr, "[ck-browser] tab header context idx=%d tab=%p\n", idx, (void *)tab);
                }
            }
            if (!tab) {
                fprintf(stderr, "[ck-browser] tab header context fallback root x=%d y=%d\n",
                        bev->x_root, bev->y_root);
                if (tabbox && XtIsRealized(tabbox)) {
                    int tx = 0, ty = 0;
                    Window child = 0;
                    Display *dpy = XtDisplay(tabbox);
                    if (XTranslateCoordinates(dpy,
                                              RootWindow(dpy, DefaultScreen(dpy)),
                                              XtWindow(tabbox),
                                              bev->x_root,
                                              bev->y_root,
                                              &tx,
                                              &ty,
                                              &child)) {
                        int idx = XmTabBoxXYToIndex(tabbox, tx, ty);
                        tab = get_visible_tab_at_index(idx);
                        fprintf(stderr, "[ck-browser] tab header context fallback idx=%d tab=%p\n", idx, (void *)tab);
                    }
                }
            }
            g_tab_header_menu_target = tab ? tab : get_selected_tab();
            fprintf(stderr, "[ck-browser] tab header context target=%p selected=%p\n",
                    (void *)g_tab_header_menu_target,
                    (void *)get_selected_tab());
            if (continue_to_dispatch) {
                *continue_to_dispatch = False;
            }
            XmMenuPosition(g_tab_header_menu, bev);
            XtManageChild(g_tab_header_menu);
            return;
        }
    }
    if (type == ButtonRelease) {
        XButtonEvent *bev = (XButtonEvent *)event;
        if (bev->button == Button3) {
            return;
        }
    }
    if (type == ButtonRelease || type == KeyRelease) {
        schedule_sync_current_tab("tabbox input release");
    }
}

static void on_global_button_press(Widget w, XtPointer client_data, XEvent *event, Boolean *continue_to_dispatch)
{
    (void)w;
    (void)client_data;
    if (continue_to_dispatch) {
        *continue_to_dispatch = True;
    }
    if (!event || event->type != ButtonPress) return;

    XButtonEvent *bev = (XButtonEvent *)event;
    if (bev->button != Button3) return;

    if (!g_tab_box || !XtIsRealized(g_tab_box)) {
        fprintf(stderr, "[ck-browser] tab header context: no tab box (global handler)\n");
        return;
    }

    Display *dpy = XtDisplay(g_tab_box);
    Window tab_win = XtWindow(g_tab_box);
    if (!dpy || !tab_win) return;

    Window child = 0;
    int x = 0;
    int y = 0;
    if (!XTranslateCoordinates(dpy,
                               RootWindow(dpy, DefaultScreen(dpy)),
                               tab_win,
                               bev->x_root,
                               bev->y_root,
                               &x,
                               &y,
                               &child)) {
        return;
    }

    Dimension w_px = 0;
    Dimension h_px = 0;
    XtVaGetValues(g_tab_box, XmNwidth, &w_px, XmNheight, &h_px, NULL);
    if (x < 0 || y < 0 || x >= (int)w_px || y >= (int)h_px) {
        return;
    }

    fprintf(stderr,
            "[ck-browser] global tab header right click x=%d y=%d root=%d,%d\n",
            x, y, bev->x_root, bev->y_root);

    ensure_tab_header_menu();
    if (!g_tab_header_menu) return;

    int idx = XmTabBoxXYToIndex(g_tab_box, x, y);
    BrowserTab *tab = get_visible_tab_at_index(idx);
    fprintf(stderr, "[ck-browser] global tab header context idx=%d tab=%p\n", idx, (void *)tab);
    g_tab_header_menu_target = tab ? tab : get_selected_tab();

    XButtonEvent pos = *bev;
    pos.window = tab_win;
    pos.x = x;
    pos.y = y;
    XmMenuPosition(g_tab_header_menu, &pos);
    XtManageChild(g_tab_header_menu);
    if (continue_to_dispatch) {
        *continue_to_dispatch = False;
    }
}

static void attach_tab_handlers_cb(XtPointer client_data, XtIntervalId *id)
{
    (void)client_data;
    (void)id;
    if (g_tab_handlers_attached) return;
    if (!g_tab_stack) return;
    if (!XtIsRealized(g_tab_stack)) {
        if (g_app) {
            XtAppAddTimeOut(g_app, 50, attach_tab_handlers_cb, NULL);
        }
        return;
    }

    Widget tab_box = find_tab_stack_tabbox(g_tab_stack);
    g_tab_box = tab_box;
    fprintf(stderr,
            "[ck-browser] attach_tab_handlers tab_stack=%p realized=%d tab_box=%p\n",
            (void *)g_tab_stack,
            XtIsRealized(g_tab_stack) ? 1 : 0,
            (void *)tab_box);

    XtCallbackStatus stack_has = XtHasCallbacks(g_tab_stack, XmNtabSelectedCallback);
    fprintf(stderr, "[ck-browser] XtHasCallbacks(tab_stack, XmNtabSelectedCallback)=%d\n", (int)stack_has);
    if (stack_has != XtCallbackNoList) {
        XtAddCallback(g_tab_stack, XmNtabSelectedCallback, on_tab_selection_changed, NULL);
    }

    long tab_mask = ButtonPressMask | ButtonReleaseMask | KeyPressMask | KeyReleaseMask;
    XtInsertEventHandler(g_tab_stack, tab_mask, False, on_tabbox_input, NULL, XtListHead);

    if (tab_box) {
        XtVaSetValues(tab_box, XmNuniformTabSize, False, NULL);
        XtCallbackStatus box_has = XtHasCallbacks(tab_box, XmNtabSelectedCallback);
        fprintf(stderr, "[ck-browser] XtHasCallbacks(tab_box, XmNtabSelectedCallback)=%d\n", (int)box_has);
        if (box_has != XtCallbackNoList) {
            XtAddCallback(tab_box, XmNtabSelectedCallback, on_tab_selection_changed, NULL);
        }
        XtInsertEventHandler(tab_box, tab_mask, False, on_tabbox_input, NULL, XtListHead);
    }

    if (g_toplevel) {
        XtInsertEventHandler(g_toplevel, ButtonPressMask, True, on_global_button_press, NULL, XtListHead);
    }

    g_tab_handlers_attached = true;
    fprintf(stderr, "[ck-browser] attach_tab_handlers done\n");
}

static void ensure_home_button_menu()
{
    if (g_home_button_menu || !g_home_button) return;
    Widget menu = XmCreatePopupMenu(g_home_button, xm_name("homeButtonMenu"), NULL, 0);
    XtVaSetValues(menu, XmNwhichButton, Button3, NULL);
    XmString blank_label = make_string("Set To Blank Page");
    Widget item_blank = XtVaCreateManagedWidget("homeSetBlank", xmPushButtonGadgetClass, menu,
                                                XmNlabelString, blank_label, NULL);
    XmStringFree(blank_label);
    XmString current_label = make_string("Use Current Page");
    Widget item_current = XtVaCreateManagedWidget("homeUseCurrent", xmPushButtonGadgetClass, menu,
                                                  XmNlabelString, current_label, NULL);
    XmStringFree(current_label);

    XtAddCallback(item_blank, XmNactivateCallback, on_home_menu_set_blank, NULL);
    XtAddCallback(item_current, XmNactivateCallback, on_home_menu_use_current, NULL);
    g_home_button_menu = menu;
}

void on_home_button_press(Widget w, XtPointer client_data, XEvent *event, Boolean *continue_to_dispatch)
{
    (void)w;
    (void)client_data;
    if (continue_to_dispatch) {
        *continue_to_dispatch = True;
    }
    if (!event || event->type != ButtonPress) return;
    XButtonEvent *bev = (XButtonEvent *)event;
    if (bev->button != Button3) return;
    ensure_home_button_menu();
    if (!g_home_button_menu) return;
    fprintf(stderr, "[ck-browser] home button context menu\n");
    XmMenuPosition(g_home_button_menu, bev);
    XtManageChild(g_home_button_menu);
    if (continue_to_dispatch) {
        *continue_to_dispatch = False;
    }
}

static void on_home_menu_set_blank(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    g_homepage_url = "about:blank";
    save_homepage_file(g_homepage_url, "home menu blank");
}

static void on_home_menu_use_current(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    BrowserTab *tab = get_selected_tab();
    std::string url = normalize_url(display_url_for_tab(tab));
    if (url.empty()) url = kInitialBrowserUrl;
    g_homepage_url = url;
    save_homepage_file(g_homepage_url, "home menu current");
}

void detach_tab_clients(BrowserTab *tab)
{
    if (!tab) return;
    if (tab->client) {
        detach_browser_client(tab->client);
        tab->client = nullptr;
    }
    if (tab->devtools_client) {
        tab->devtools_client->detach_tab();
        tab->devtools_client = nullptr;
    }
}

void on_new_tab(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    if (!g_tab_stack) return;

    const char *base = "New Tab";
    int count = TabManager::instance().countTabsWithBaseTitle(base);
    char name[32];
    snprintf(name, sizeof(name), "tabNew%d", count + 1);
    char tab_title[64];
    snprintf(tab_title, sizeof(tab_title), "%s (%d)", base, count + 1);

    const char *home_url = g_homepage_url.empty() ? kInitialBrowserUrl : g_homepage_url.c_str();
    BrowserTab *tab = TabManager::instance().createTab(g_tab_stack, name, tab_title, base, home_url);
    update_empty_state_ui();
    TabManager::instance().scheduleBrowserCreation(tab);
    XmTabStackSelectTab(tab->page, True);
    set_current_tab(tab);
    update_all_tab_labels("new tab");
}

void on_reopen_closed_tab(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    ClosedTabRecord rec;
    if (!TabManager::instance().popClosedTab(&rec)) {
        update_reopen_tab_controls();
        return;
    }
    update_reopen_tab_controls();
    open_url_in_new_tab(rec.url, true);
}

void on_new_window(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    BrowserTab *tab = get_selected_tab();
    std::string url = normalize_url(display_url_for_tab(tab));
    if (url.empty()) url = kInitialBrowserUrl;
    fprintf(stderr, "[ck-browser] new window requested url=%s\n", url.c_str());
    BrowserApp::instance().spawn_new_browser_window(url);
}

void on_new_private_window(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    const char *url = g_homepage_url.empty() ? kInitialBrowserUrl : g_homepage_url.c_str();
    BrowserApp::instance().spawn_new_private_window(url);
}

void on_allow_blocked_popups(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    BrowserTab *tab = get_selected_tab();
    if (!tab || tab->blocked_popups.empty()) {
        set_status_label_text("No blocked popups for this tab");
        return;
    }
    std::vector<std::string> popups = std::move(tab->blocked_popups);
    tab->blocked_popups.clear();
    for (const std::string &u : popups) {
        open_url_in_new_tab(u, true);
    }
}

void on_close_tab(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    if (!g_tab_stack) return;
    Widget selected = XmTabStackGetSelectedTab(g_tab_stack);
    if (!selected) return;

    BrowserTab *tab = get_tab_for_widget(selected);
    if (tab) {
        std::string closed_url = tab->current_url.empty() ? tab->pending_url : tab->current_url;
        std::string closed_title = tab->title_full.empty() ? tab->base_title : tab->title_full;
        TabManager::instance().pushClosedTab(closed_url, closed_title);
    }

    Widget next_page = pick_adjacent_tab_page(selected);
    if (next_page && next_page != selected) {
        XmTabStackSelectTab(next_page, True);
        BrowserTab *next_tab = get_tab_for_widget(next_page);
        set_current_tab(next_tab);
    } else {
        set_current_tab(NULL);
    }

    if (tab) {
        browser_set_focus(tab, false);
    }
    XtDestroyWidget(selected);
    update_reopen_tab_controls();
    update_empty_state_ui();
}

void set_current_tab(BrowserTab *tab)
{
    TabManager::instance().selectTab(tab);
}

static void tab_selection_handler(BrowserTab *tab, BrowserTab *previous)
{
    if (previous && previous != tab) {
        apply_tab_theme_colors(previous, false);
        if (previous->wayland_surface) {
            previous->wayland_surface->set_visible(false);
        }
    }
    if (tab && tab->wayland_surface) {
        tab->wayland_surface->set_visible(true);
    }
    if (tab) {
        apply_tab_theme_colors(tab, true);
    }
    if (tab) {
        fprintf(stderr, "[ck-browser] set_current_tab -> %s (%p) status='%s'\n",
                tab->base_title.empty() ? "Tab" : tab->base_title.c_str(),
                (void *)tab,
                tab->status_message.c_str());
    } else {
        fprintf(stderr, "[ck-browser] set_current_tab -> (none)\n");
    }
    update_url_field_for_tab(tab);
    if (tab) {
        set_status_label_text(tab->status_message.c_str());
    } else {
        set_status_label_text(NULL);
    }
    TabManager::instance().updateNavigationButtons(tab);
    TabManager::instance().updateReloadButton(tab);
    TabManager::instance().updateBookmarkStar(tab);
    update_security_controls(tab);
    TabManager::instance().updateFaviconControls(tab);
    if (tab && tab->browser) {
        CefRefPtr<CefBrowserHost> host = tab->browser->GetHost();
        if (host) {
            tab->zoom_level = host->GetZoomLevel();
        }
    }
    TabManager::instance().updateZoomControls(tab);
}

static void on_tab_selection_changed(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    XmTabStackCallbackStruct *info = (XmTabStackCallbackStruct *)call_data;
    if (!g_tab_stack) return;
    Widget selected = XmTabStackGetSelectedTab(g_tab_stack);
    fprintf(stderr, "[ck-browser] on_tab_selection_changed selected_page=%p name=%s\n",
            (void *)selected,
            selected ? XtName(selected) : "(null)");
    if (info) {
        fprintf(stderr,
                "[ck-browser] on_tab_selection_changed reason=%d event=%p selected_child=%p\n",
                info->reason,
                (void *)info->event,
                (void *)info->selected_child);
    }
    BrowserTab *tab = get_tab_for_widget(selected);
    fprintf(stderr, "[ck-browser] active tab changed -> tab=%p title=%s url=%s\n",
            (void *)tab,
            tab ? (tab->base_title.empty() ? "Tab" : tab->base_title.c_str()) : "(none)",
            tab ? display_url_for_tab(tab) : "(none)");
    if (tab) {
        TabManager::instance().scheduleBrowserCreation(tab);
        resize_cef_browser_to_area(tab, "tab selection changed");
    }
    set_current_tab(tab);
    if (tab) {
        fprintf(stderr, "[ck-browser] tab selection changed to %s (%p)\n",
                tab->base_title.empty() ? "Tab" : tab->base_title.c_str(), (void *)tab);
    }
}

void on_tab_destroyed(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    BrowserTab *tab = (BrowserTab *)client_data;
    if (!tab) return;
    bool was_current = (TabManager::instance().currentTab() == tab);
    if (was_current) {
        Widget next = g_tab_stack ? XmTabStackGetSelectedTab(g_tab_stack) : NULL;
        BrowserTab *next_tab = get_tab_for_widget(next);
        if (next_tab == tab) {
            next_tab = NULL;
        }
        set_current_tab(next_tab);
    }
    if (g_toplevel && XtIsRealized(g_toplevel)) {
        Display *display = XtDisplay(g_toplevel);
        if (display) {
            if (tab->favicon_toolbar_pixmap != None) {
                XFreePixmap(display, tab->favicon_toolbar_pixmap);
                tab->favicon_toolbar_pixmap = None;
            }
            if (tab->favicon_window_pixmap != None) {
                XFreePixmap(display, tab->favicon_window_pixmap);
                tab->favicon_window_pixmap = None;
            }
            if (tab->favicon_window_mask != None) {
                XFreePixmap(display, tab->favicon_window_mask);
                tab->favicon_window_mask = None;
            }
        }
    }
    close_tab_browser(tab);
    TabManager::instance().removeTab(tab);
    update_all_tab_labels("tab destroyed");
    update_empty_state_ui();
}

static void on_about_destroy(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    g_about_shell = NULL;
}

void on_help_about(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    if (!g_toplevel) return;
    if (g_about_shell && XtIsWidget(g_about_shell)) {
        XtPopup(g_about_shell, XtGrabNone);
        return;
    }

    Widget shell = NULL;
    Widget notebook = about_dialog_build(g_toplevel, "about_browser", "About Internet Web Browser", &shell);
    if (!notebook || !shell) return;

    about_add_standard_pages(notebook, 1,
                             "Web Browser",
                             "Internet Web Browser",
                             "A simple-to-use integrated web browser for CK-Core.\n"
                             "Based on Chromium browser engine.",
                             True);
    XtAddCallback(shell, XmNdestroyCallback, on_about_destroy, NULL);
    g_about_shell = shell;
    XtPopup(shell, XtGrabNone);
}

static void on_help_dialog_destroy(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    g_help_dialog = NULL;
}

void on_help_view(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    if (!g_toplevel) return;
    if (g_help_dialog && XtIsWidget(g_help_dialog)) {
        XtManageChild(g_help_dialog);
        return;
    }

    Arg args[4];
    int n = 0;
    XmString title = make_string("Internet Web Browser — Help");
    XtSetArg(args[n], XmNdialogTitle, title); n++;
    XtSetArg(args[n], XmNwidth, 640); n++;
    XtSetArg(args[n], XmNheight, 480); n++;
    Widget form = XmCreateFormDialog(g_toplevel, xm_name("browserHelpDialog"), args, n);
    XmStringFree(title);
    g_help_dialog = form;
    XtAddCallback(form, XmNdestroyCallback, on_help_dialog_destroy, NULL);

    XmString close_xm = make_string("Close");
    Widget close_btn = XtVaCreateManagedWidget("helpCloseBtn", xmPushButtonWidgetClass, form,
                                               XmNlabelString, close_xm,
                                               XmNmarginWidth, 16,
                                               XmNmarginHeight, 4,
                                               XmNbottomAttachment, XmATTACH_FORM,
                                               XmNbottomOffset, 10,
                                               XmNrightAttachment, XmATTACH_FORM,
                                               XmNrightOffset, 12,
                                               NULL);
    XmStringFree(close_xm);
    XtAddCallback(close_btn, XmNactivateCallback, ck_browser_destroy_dialog_cb, form);

    static const char *kHelpText =
        "Internet Web Browser (ck-browser) — Quick Reference\n"
        "===================================================\n\n"
        "NAVIGATION & TABS\n"
        "  Ctrl+T              Open New Tab\n"
        "  Ctrl+W              Close Tab (or middle-click a tab header)\n"
        "  Ctrl+Shift+T        Reopen Closed Tab\n"
        "  Ctrl+Tab / Shift    Switch to Next / Previous Tab\n"
        "  Ctrl+N              Open New Window\n"
        "  Ctrl+Shift+N        Open New Private Window (no history / ephemeral cookies)\n"
        "  Ctrl+L              Focus Address Bar (with Bookmark & History autocomplete)\n"
        "  Alt+Left / Right    Go Back / Forward (right-click buttons for tab history)\n"
        "  Ctrl+R / F5         Reload Page\n"
        "  Right-click Tab     Reload, Duplicate, Mute/Unmute, Pin/Unpin, Close\n\n"
        "PAGE TOOLS & VIEW\n"
        "  Ctrl+F              Find in Page (Enter = Next, Shift+Enter = Prev, Esc = Close)\n"
        "  Ctrl+S / Ctrl+P     Save Page As... / Print... (also Print to PDF in File)\n"
        "  Ctrl+Shift+C        Copy Current Page Link\n"
        "  Alt+R               Toggle Reader Mode\n"
        "  Ctrl+Shift+B        Show / Hide Bookmarks Bar\n"
        "  Ctrl++ / - / 0      Zoom In / Out / Reset (saved automatically per site)\n"
        "  F11                 Toggle Full Screen\n"
        "  Ctrl+U / F12        View Page Source / Developer Tools\n\n"
        "BOOKMARKS, HISTORY, DOWNLOADS & PRIVACY\n"
        "  Ctrl+D              Add / Edit Bookmark for Current Page\n"
        "  Ctrl+H              Open Browsing History Manager\n"
        "  Ctrl+J              Open Downloads Manager (or click Downloads in status bar)\n"
        "  Click Security bar  Inspect TLS/SSL Certificate Details\n"
        "  Edit -> Preferences Configure Homepage, Search Engine, Downloads, Ad/Tracker\n"
        "                      Blocker, Popup Blocker, Proxy, and Custom User-Agent.\n\n"
        "CDE INTEGRATION & CLI\n"
        "  ck-browser <url>    Opens <url> as a new tab in the running browser window\n"
        "  --ck-new-window     Force a separate window\n"
        "  --ck-private        Start a Private window\n"
        "  Drag & Drop         Drop local .html / .pdf / image files onto the browser\n";

    Arg targs[6];
    int tn = 0;
    XtSetArg(targs[tn], XmNeditMode, XmMULTI_LINE_EDIT); tn++;
    XtSetArg(targs[tn], XmNeditable, False); tn++;
    XtSetArg(targs[tn], XmNcursorPositionVisible, False); tn++;
    XtSetArg(targs[tn], XmNwordWrap, True); tn++;
    XtSetArg(targs[tn], XmNvalue, const_cast<char *>(kHelpText)); tn++;
    Widget text = XmCreateScrolledText(form, xm_name("helpScrolledText"), targs, tn);
    ck_browser_apply_unicode_font(text);
    XtManageChild(text);
    Widget sw = XtParent(text);
    XtVaSetValues(sw,
                  XmNtopAttachment, XmATTACH_FORM,
                  XmNtopOffset, 10,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNleftOffset, 10,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNrightOffset, 10,
                  XmNbottomAttachment, XmATTACH_WIDGET,
                  XmNbottomWidget, close_btn,
                  XmNbottomOffset, 10,
                  NULL);

    ck_browser_configure_dialog(form, close_btn, close_btn);
    XtManageChild(form);
}

void on_add_bookmark_menu(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    fprintf(stderr, "[ck-browser] Add Page menu selected\n");
    show_add_bookmark_dialog(get_selected_tab());
}

void on_open_bookmark_manager_menu(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    fprintf(stderr, "[ck-browser] Open Bookmark Manager menu selected\n");
    show_bookmark_manager_dialog();
}

static void
close_bookmark_manager_dialog(BookmarkManagerContext *ctx)
{
    if (!ctx) return;
    bookmark_manager_clear_entry_widgets(ctx);
    if (ctx->dialog) {
        ck_browser_destroy_dialog_widget(ctx->dialog);
    }
    delete ctx;
}

static void
bookmark_manager_update_entry_list(BookmarkManagerContext *ctx)
{
    if (!ctx || !ctx->bookmark_list) return;
    bookmark_manager_clear_entry_widgets(ctx);
    if (!ctx->selected_group) return;
    Pixel bg = 0;
    XtVaGetValues(ctx->bookmark_list, XmNbackground, &bg, NULL);
    for (const auto &entry : ctx->selected_group->entries) {
        if (!entry) continue;
        std::string label;
        if (!entry->name.empty()) {
            label = entry->name;
        } else if (!entry->url.empty()) {
            label = entry->url;
        }
        if (label.empty()) {
            label = "Bookmark";
        }
        Pixmap icon_pix = create_bookmark_icon_pixmap(entry.get(), desired_favicon_size(), bg);
        if (icon_pix != None) {
            ctx->bookmark_entry_pixmaps.push_back(icon_pix);
        }
        char item_name[64];
        snprintf(item_name, sizeof(item_name), "bookmarkManagerEntry%p", (void *)entry.get());
        Widget item = create_menu_item(ctx->bookmark_list, item_name, label.c_str(), icon_pix);
        ck_browser_apply_unicode_font(item);
        XtVaSetValues(item,
                      XmNalignment, XmALIGNMENT_BEGINNING,
                      XmNuserData, entry.get(),
                      NULL);
        XtAddCallback(item, XmNactivateCallback, bookmark_manager_entry_activate_cb, ctx);
        ctx->bookmark_entry_widgets.push_back(item);
        ctx->entry_items.push_back(entry.get());
    }
    if (!ctx->bookmark_entry_widgets.empty()) {
        Widget first = ctx->bookmark_entry_widgets[0];
        if (first) {
            bookmark_manager_entry_activate_cb(first, ctx, NULL);
        }
    }
}

static void
bookmark_manager_group_selection_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    BookmarkManagerContext *ctx = (BookmarkManagerContext *)client_data;
    if (!ctx || !call_data) return;
    XmListCallbackStruct *cbs = (XmListCallbackStruct *)call_data;
    if (cbs->item_position <= 0 ||
        cbs->item_position > (int)ctx->group_entries.size()) {
        return;
    }
    ctx->selected_group = ctx->group_entries[cbs->item_position - 1];
    bookmark_manager_update_entry_list(ctx);
    update_bookmark_manager_group_controls(ctx);
}

static void
update_bookmark_manager_group_controls(BookmarkManagerContext *ctx)
{
    if (!ctx) return;
    BookmarkGroup *selected = ctx->selected_group;
    BookmarkGroup *root = get_bookmark_root();
    bool enable = selected && selected != root;
    if (ctx->rename_group_button) {
        XtSetSensitive(ctx->rename_group_button, enable);
    }
    if (ctx->delete_group_button) {
        XtSetSensitive(ctx->delete_group_button, enable);
    }
}

static void
bookmark_manager_refresh_group_list(BookmarkManagerContext *ctx, BookmarkGroup *preferred_group)
{
    if (!ctx || !ctx->group_list) return;
    BookmarkGroup *root = ensure_bookmark_groups();
    if (!root) return;
    ctx->group_entries.clear();
    XmListDeleteAllItems(ctx->group_list);
    std::vector<std::string> labels;
    collect_bookmark_groups(root, ctx->group_entries, labels, 0);
    int select_pos = -1;
    for (size_t i = 0; i < ctx->group_entries.size(); ++i) {
        XmString xm_label = make_string(labels[i].c_str());
        XmListAddItemUnselected(ctx->group_list, xm_label, (int)i + 1);
        XmStringFree(xm_label);
        if (preferred_group && ctx->group_entries[i] == preferred_group) {
            select_pos = (int)i + 1;
        }
    }
    if (select_pos < 0 && !ctx->group_entries.empty()) {
        select_pos = 1;
    }
    if (select_pos > 0) {
        XmListSelectPos(ctx->group_list, select_pos, False);
        ctx->selected_group = ctx->group_entries[select_pos - 1];
    } else {
        ctx->selected_group = NULL;
    }
    bookmark_manager_update_entry_list(ctx);
    update_bookmark_manager_group_controls(ctx);
}

static void
on_bookmark_manager_open(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    BookmarkManagerContext *ctx = (BookmarkManagerContext *)client_data;
    if (!ctx || !ctx->selected_entry || ctx->selected_entry->url.empty()) return;
    BrowserTab *tab = get_selected_tab();
    if (!tab) {
        BrowserApp::instance().spawn_new_browser_window(ctx->selected_entry->url);
        close_bookmark_manager_dialog(ctx);
        return;
    }
    set_current_tab(tab);
    load_url_for_tab(tab, ctx->selected_entry->url);
    close_bookmark_manager_dialog(ctx);
}

static void
on_bookmark_manager_edit(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    BookmarkManagerContext *ctx = (BookmarkManagerContext *)client_data;
    if (!ctx || !ctx->selected_entry) return;
    BookmarkEntry *entry = ctx->selected_entry;
    BookmarkGroup *group = ctx->selected_group ? ctx->selected_group : ensure_bookmark_groups();
    close_bookmark_manager_dialog(ctx);
  show_add_bookmark_dialog(get_selected_tab(), entry, group);
}

static void
on_bookmark_manager_new_group(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    BookmarkManagerContext *ctx = (BookmarkManagerContext *)client_data;
    if (!ctx || !g_toplevel) return;
    Widget dialog = XmCreateFormDialog(g_toplevel, xm_name("bookmarkManagerNewFolderDialog"), NULL, 0);
    XmString title = make_string("New Bookmark Folder");
    XtVaSetValues(dialog,
                  XmNtitle, "New Bookmark Folder",
                  XmNdialogTitle, title,
                  XmNautoUnmanage, False,
                  XmNmarginWidth, 12,
                  XmNmarginHeight, 12,
                  NULL);
    XmStringFree(title);

    XmString label_text = make_string("Folder name:");
    Widget label = XmCreateLabelGadget(dialog, xm_name("bookmarkManagerNewFolderLabel"), NULL, 0);
    XtVaSetValues(label,
                  XmNlabelString, label_text,
                  XmNalignment, XmALIGNMENT_BEGINNING,
                  XmNtopAttachment, XmATTACH_FORM,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNtopOffset, 6,
                  XmNleftOffset, 6,
                  XmNrightOffset, 6,
                  NULL);
    XmStringFree(label_text);
    XtManageChild(label);

    Widget text_field = XmCreateTextField(dialog, xm_name("bookmarkManagerNewFolderField"), NULL, 0);
    ck_browser_apply_unicode_font(text_field);
    XtVaSetValues(text_field,
                  XmNcolumns, 36,
                  XmNeditable, True,
                  XmNtopAttachment, XmATTACH_WIDGET,
                  XmNtopWidget, label,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNleftOffset, 6,
                  XmNrightOffset, 6,
                  XmNtopOffset, 4,
                  NULL);
    XtManageChild(text_field);

    Widget button_row = XmCreateRowColumn(dialog, xm_name("bookmarkManagerNewFolderButtons"), NULL, 0);
    XtVaSetValues(button_row,
                  XmNorientation, XmHORIZONTAL,
                  XmNpacking, XmPACK_TIGHT,
                  XmNspacing, 10,
                  XmNtopAttachment, XmATTACH_WIDGET,
                  XmNtopWidget, text_field,
                  XmNtopOffset, 12,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNbottomAttachment, XmATTACH_FORM,
                  XmNbottomOffset, 6,
                  NULL);
    XtManageChild(button_row);

    BookmarkManagerNewGroupDialogData *data = new BookmarkManagerNewGroupDialogData{ctx, dialog, text_field};

    XmString ok_label = make_string("Create");
    Widget ok_button = XmCreatePushButtonGadget(button_row, xm_name("bookmarkManagerNewFolderOk"), NULL, 0);
    XtVaSetValues(ok_button, XmNlabelString, ok_label, NULL);
    XmStringFree(ok_label);
    XtAddCallback(ok_button, XmNactivateCallback, bookmark_manager_new_group_confirm_cb, data);
    XtManageChild(ok_button);

    XmString cancel_label = make_string("Cancel");
    Widget cancel_button = XmCreatePushButtonGadget(button_row, xm_name("bookmarkManagerNewFolderCancel"), NULL, 0);
    XtVaSetValues(cancel_button, XmNlabelString, cancel_label, NULL);
    XmStringFree(cancel_label);
    XtAddCallback(cancel_button, XmNactivateCallback, bookmark_manager_new_group_cancel_cb, data);
    XtManageChild(cancel_button);

    ck_browser_configure_dialog(dialog, ok_button, cancel_button, bookmark_manager_new_group_cancel_cb, data);
    XtManageChild(dialog);
}

static void
bookmark_manager_new_group_confirm_cb(Widget button, XtPointer client_data, XtPointer call_data)
{
    (void)button;
    (void)call_data;
    BookmarkManagerNewGroupDialogData *data = (BookmarkManagerNewGroupDialogData *)client_data;
    if (!data || !data->ctx) {
        delete data;
        return;
    }
    char *value = XmTextFieldGetString(data->text_field);
    std::string name = value ? value : "";
    if (value) XtFree(value);
    if (!name.empty()) {
        BookmarkGroup *parent = data->ctx->selected_group ? data->ctx->selected_group : ensure_bookmark_groups();
        BookmarkGroup *new_group = add_bookmark_group(parent, name.c_str());
        fprintf(stderr,
                "[ck-browser] bookmark manager created new group name='%s' parent='%s'\n",
                name.c_str(),
                parent ? parent->name.c_str() : "(root)");
        bookmark_manager_refresh_group_list(data->ctx, new_group ? new_group : parent);
    }
    if (data->dialog) {
        ck_browser_destroy_dialog_widget(data->dialog);
    }
    delete data;
}

static void
bookmark_manager_new_group_cancel_cb(Widget button, XtPointer client_data, XtPointer call_data)
{
    (void)button;
    (void)call_data;
    BookmarkManagerNewGroupDialogData *data = (BookmarkManagerNewGroupDialogData *)client_data;
    if (!data) return;
    if (data->dialog) {
        ck_browser_destroy_dialog_widget(data->dialog);
    }
    delete data;
}

static void
on_bookmark_manager_delete(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    BookmarkManagerContext *ctx = (BookmarkManagerContext *)client_data;
    if (!ctx || !ctx->selected_entry || !ctx->selected_group) return;
    BookmarkEntry *entry = ctx->selected_entry;
    BookmarkGroup *group = ctx->selected_group;
    std::string entry_name = entry->name.empty() ? "(none)" : entry->name;
    std::string entry_url = entry->url.empty() ? "(none)" : entry->url;
    std::string group_name = group->name.empty() ? "(group)" : group->name;
    bool removed = false;
    auto &entries = group->entries;
    for (auto it = entries.begin(); it != entries.end(); ++it) {
        if (it->get() == entry) {
            entries.erase(it);
            removed = true;
            break;
        }
    }
    if (!removed) return;
    fprintf(stderr,
            "[ck-browser] bookmark deleted name='%s' url='%s' group='%s'\n",
            entry_name.c_str(),
            entry_url.c_str(),
            group_name.c_str());
    ctx->selected_entry = NULL;
    ctx->selected_entry_widget = NULL;
    bookmark_manager_update_entry_list(ctx);
    rebuild_bookmarks_menu_items();
    save_bookmarks_and_refresh_mtime();
}

static void
on_bookmark_manager_rename_group(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    BookmarkManagerContext *ctx = (BookmarkManagerContext *)client_data;
    BookmarkGroup *root = get_bookmark_root();
    if (!ctx || !ctx->selected_group || ctx->selected_group == root) return;
    BookmarkManagerRenameGroupDialogData *data = new BookmarkManagerRenameGroupDialogData();
    data->ctx = ctx;
    data->group = ctx->selected_group;
    Widget dialog = XmCreateFormDialog(g_toplevel, xm_name("bookmarkManagerRenameFolderDialog"), NULL, 0);
    XmString title = make_string("Rename Bookmark Folder");
    XtVaSetValues(dialog,
                  XmNautoUnmanage, False,
                  XmNmarginWidth, 8,
                  XmNmarginHeight, 8,
                  XmNtitle, "Rename Bookmark Folder",
                  XmNdialogTitle, title,
                  NULL);
    XmStringFree(title);
    data->dialog = dialog;

    Widget column = XmCreateRowColumn(dialog, xm_name("bookmarkManagerRenameColumn"), NULL, 0);
    XtVaSetValues(column,
                  XmNorientation, XmVERTICAL,
                  XmNpacking, XmPACK_TIGHT,
                  XmNspacing, 6,
                  XmNtopAttachment, XmATTACH_FORM,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNbottomAttachment, XmATTACH_FORM,
                  NULL);
    XtManageChild(column);

    XmString label_text = make_string("Folder Name:");
    Widget name_label = XmCreateLabelGadget(column, xm_name("bookmarkManagerRenameLabel"), NULL, 0);
    XtVaSetValues(name_label,
                  XmNlabelString, label_text,
                  XmNalignment, XmALIGNMENT_BEGINNING,
                  NULL);
    XmStringFree(label_text);
    XtManageChild(name_label);

    Widget name_field = XmCreateTextField(column, xm_name("bookmarkManagerRenameField"), NULL, 0);
    ck_browser_apply_unicode_font(name_field);
    XtVaSetValues(name_field,
                  XmNcolumns, 40,
                  XmNeditable, True,
                  XmNvalue, "",
                  NULL);
    const char *current_name = ctx->selected_group->name.empty() ? "" : ctx->selected_group->name.c_str();
    XmTextFieldSetString(name_field, const_cast<char *>(current_name));
    data->text_field = name_field;
    XtManageChild(name_field);

    Widget button_row = XmCreateRowColumn(column, xm_name("bookmarkManagerRenameButtons"), NULL, 0);
    XtVaSetValues(button_row,
                  XmNorientation, XmHORIZONTAL,
                  XmNpacking, XmPACK_TIGHT,
                  XmNspacing, 10,
                  XmNalignment, XmALIGNMENT_CENTER,
                  NULL);
    XtManageChild(button_row);

    XmString rename_label = make_string("Rename");
    Widget rename_button = XmCreatePushButtonGadget(button_row, xm_name("bookmarkManagerRenameConfirm"), NULL, 0);
    XtVaSetValues(rename_button, XmNlabelString, rename_label, NULL);
    XmStringFree(rename_label);
    XtAddCallback(rename_button, XmNactivateCallback, bookmark_manager_rename_group_confirm_cb, data);
    XtManageChild(rename_button);

    XmString cancel_label = make_string("Cancel");
    Widget cancel_button = XmCreatePushButtonGadget(button_row, xm_name("bookmarkManagerRenameCancel"), NULL, 0);
    XtVaSetValues(cancel_button, XmNlabelString, cancel_label, NULL);
    XmStringFree(cancel_label);
    XtAddCallback(cancel_button, XmNactivateCallback, bookmark_manager_rename_group_cancel_cb, data);
    XtManageChild(cancel_button);

    ck_browser_configure_dialog(dialog, rename_button, cancel_button, bookmark_manager_rename_group_cancel_cb, data);
    XtManageChild(dialog);
}

static void
bookmark_manager_rename_group_confirm_cb(Widget button, XtPointer client_data, XtPointer call_data)
{
    (void)button;
    (void)call_data;
    BookmarkManagerRenameGroupDialogData *data = (BookmarkManagerRenameGroupDialogData *)client_data;
    if (!data || !data->ctx || !data->group) {
        delete data;
        return;
    }
    char *value = NULL;
    if (data->text_field) {
        value = XmTextFieldGetString(data->text_field);
    }
    std::string name = value ? value : "";
    if (value) XtFree(value);
    if (!name.empty()) {
        data->group->name = name;
        set_selected_bookmark_group(data->group);
        fprintf(stderr, "[ck-browser] bookmark manager renamed group to '%s'\n", name.c_str());
        rebuild_bookmarks_menu_items();
        save_bookmarks_and_refresh_mtime();
        bookmark_manager_refresh_group_list(data->ctx, data->group);
    }
    if (data->dialog) {
        ck_browser_destroy_dialog_widget(data->dialog);
    }
    delete data;
}

static void
bookmark_manager_rename_group_cancel_cb(Widget button, XtPointer client_data, XtPointer call_data)
{
    (void)button;
    (void)call_data;
    BookmarkManagerRenameGroupDialogData *data = (BookmarkManagerRenameGroupDialogData *)client_data;
    if (!data) return;
    if (data->dialog) {
        ck_browser_destroy_dialog_widget(data->dialog);
    }
    delete data;
}

static void
bookmark_manager_populate_move_target_list(BookmarkManagerDeleteGroupDialogData *data,
                                          BookmarkGroup *group,
                                          int depth)
{
    if (!data || !group) return;
    if (is_group_descendant_or_same(group, data->group)) return;
    std::string indent(depth * 2, ' ');
    std::string label = indent + (group->name.empty() ? "Bookmarks" : group->name);
    XmString xm_label = make_string(label.c_str());
    XmListAddItemUnselected(data->move_target_list, xm_label, (int)data->target_entries.size() + 1);
    XmStringFree(xm_label);
    data->target_entries.push_back(group);
    for (const auto &child : group->children) {
        bookmark_manager_populate_move_target_list(data, child.get(), depth + 1);
    }
}

static void
bookmark_manager_delete_group_toggle_cb(Widget widget, XtPointer client_data, XtPointer call_data)
{
    (void)widget;
    (void)call_data;
    BookmarkManagerDeleteGroupDialogData *data = (BookmarkManagerDeleteGroupDialogData *)client_data;
    if (!data || !data->move_target_list) return;
    Boolean move_selected = False;
    if (data->move_option) {
        XtVaGetValues(data->move_option, XmNset, &move_selected, NULL);
    }
    XtSetSensitive(data->move_target_list, move_selected);
}

static void
bookmark_manager_delete_group_target_selection_cb(Widget widget, XtPointer client_data, XtPointer call_data)
{
    (void)widget;
    BookmarkManagerDeleteGroupDialogData *data = (BookmarkManagerDeleteGroupDialogData *)client_data;
    if (!data || !call_data) return;
    XmListCallbackStruct *cbs = (XmListCallbackStruct *)call_data;
    if (!cbs) return;
    int pos = cbs->item_position - 1;
    if (pos < 0 || pos >= (int)data->target_entries.size()) return;
    data->selected_target_group = data->target_entries[pos];
}

static void
bookmark_manager_delete_group_confirm_cb(Widget button, XtPointer client_data, XtPointer call_data)
{
    (void)button;
    (void)call_data;
    BookmarkManagerDeleteGroupDialogData *data = (BookmarkManagerDeleteGroupDialogData *)client_data;
    if (!data || !data->ctx || !data->group) {
        delete data;
        return;
    }
    BookmarkGroup *group = data->group;
    BookmarkGroup *root = ensure_bookmark_groups();
    if (!root) {
        delete data;
        return;
    }
    BookmarkGroup *parent = find_parent_group(root, group);
    if (!parent) {
        delete data;
        return;
    }
    Boolean move_selected = False;
    BookmarkGroup *move_target = NULL;
    if (data->move_option) {
        XtVaGetValues(data->move_option, XmNset, &move_selected, NULL);
    }
    if (move_selected && data->selected_target_group) {
        move_target = data->selected_target_group;
        move_all_bookmarks_from_subtree(group, move_target);
    } else {
        move_selected = False;
    }
    remove_bookmark_group_from_parent(parent, group);
    BookmarkGroup *new_selected = parent ? parent : root;
    set_selected_bookmark_group(new_selected);
    std::string action = "deleted";
    if (move_selected && move_target) {
        std::string target_name = move_target->name.empty() ? "(unnamed)" : move_target->name;
        action = "moved bookmarks to '" + target_name + "'";
    }
    fprintf(stderr,
            "[ck-browser] bookmark manager %s folder name='%s'\n",
            action.c_str(),
            group->name.empty() ? "(unnamed)" : group->name.c_str());
    rebuild_bookmarks_menu_items();
    save_bookmarks_and_refresh_mtime();
    bookmark_manager_refresh_group_list(data->ctx, new_selected);
    if (data->dialog) {
        ck_browser_destroy_dialog_widget(data->dialog);
    }
    delete data;
}

static void
bookmark_manager_delete_group_cancel_cb(Widget button, XtPointer client_data, XtPointer call_data)
{
    (void)button;
    (void)call_data;
    BookmarkManagerDeleteGroupDialogData *data = (BookmarkManagerDeleteGroupDialogData *)client_data;
    if (!data) return;
    if (data->dialog) {
        ck_browser_destroy_dialog_widget(data->dialog);
    }
    delete data;
}

static void
on_bookmark_manager_delete_group(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    BookmarkManagerContext *ctx = (BookmarkManagerContext *)client_data;
    BookmarkGroup *root = ensure_bookmark_groups();
    if (!ctx || !ctx->selected_group || ctx->selected_group == root) return;
    BookmarkManagerDeleteGroupDialogData *data = new BookmarkManagerDeleteGroupDialogData();
    data->ctx = ctx;
    data->group = ctx->selected_group;
    Widget dialog = XmCreateFormDialog(g_toplevel, xm_name("bookmarkManagerDeleteFolderDialog"), NULL, 0);
    XmString title = make_string("Delete Bookmark Folder");
    XtVaSetValues(dialog,
                  XmNautoUnmanage, False,
                  XmNmarginWidth, 8,
                  XmNmarginHeight, 8,
                  XmNtitle, "Delete Bookmark Folder",
                  XmNdialogTitle, title,
                  NULL);
    XmStringFree(title);
    data->dialog = dialog;

    Widget column = XmCreateRowColumn(dialog, xm_name("bookmarkManagerDeleteColumn"), NULL, 0);
    XtVaSetValues(column,
                  XmNorientation, XmVERTICAL,
                  XmNpacking, XmPACK_TIGHT,
                  XmNspacing, 8,
                  XmNtopAttachment, XmATTACH_FORM,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNbottomAttachment, XmATTACH_FORM,
                  NULL);
    XtManageChild(column);

    std::string prompt = "Delete folder '" + (ctx->selected_group->name.empty() ? "(unnamed)" : ctx->selected_group->name) + "'";
    XmString prompt_str = make_string(prompt.c_str());
    Widget prompt_label = XmCreateLabelGadget(column, xm_name("bookmarkManagerDeletePrompt"), NULL, 0);
    XtVaSetValues(prompt_label,
                  XmNlabelString, prompt_str,
                  XmNalignment, XmALIGNMENT_BEGINNING,
                  NULL);
    XmStringFree(prompt_str);
    XtManageChild(prompt_label);

    Widget radio_box = XmCreateRadioBox(column, xm_name("bookmarkManagerDeleteRadio"), NULL, 0);
    XtManageChild(radio_box);

    XmString delete_label = make_string("Delete folder and all bookmarks");
    Widget delete_toggle = XmCreateToggleButton(radio_box, xm_name("bookmarkManagerDeleteOption"), NULL, 0);
    XtVaSetValues(delete_toggle,
                  XmNlabelString, delete_label,
                  XmNset, True,
                  NULL);
    XmStringFree(delete_label);
    XtAddCallback(delete_toggle, XmNvalueChangedCallback, bookmark_manager_delete_group_toggle_cb, data);
    data->delete_option = delete_toggle;
    XtManageChild(delete_toggle);

    XmString move_label = make_string("Move bookmarks to another folder");
    Widget move_toggle = XmCreateToggleButton(radio_box, xm_name("bookmarkManagerDeleteMoveOption"), NULL, 0);
    XtVaSetValues(move_toggle,
                  XmNlabelString, move_label,
                  XmNset, False,
                  NULL);
    XmStringFree(move_label);
    XtAddCallback(move_toggle, XmNvalueChangedCallback, bookmark_manager_delete_group_toggle_cb, data);
    data->move_option = move_toggle;
    XtManageChild(move_toggle);

    Widget list_frame = XmCreateFrame(column, xm_name("bookmarkManagerDeleteTargetFrame"), NULL, 0);
    XtManageChild(list_frame);
    Widget list = XmCreateScrolledList(list_frame, xm_name("bookmarkManagerDeleteTargetList"), NULL, 0);
    ck_browser_apply_unicode_font(list);
    XtVaSetValues(list,
                  XmNscrollingPolicy, XmAUTOMATIC,
                  XmNlistSizePolicy, XmCONSTANT,
                  XmNvisibleItemCount, 6,
                  NULL);
    XtAddCallback(list, XmNbrowseSelectionCallback, bookmark_manager_delete_group_target_selection_cb, data);
    data->move_target_list = list;
    XtManageChild(list);

    bookmark_manager_populate_move_target_list(data, root, 0);
    if (!data->target_entries.empty()) {
        data->selected_target_group = data->target_entries[0];
        XmListSelectPos(list, 1, False);
        XmListSetPos(list, 1);
    } else if (data->move_option) {
        XtSetSensitive(data->move_option, False);
    }
    bookmark_manager_delete_group_toggle_cb(NULL, data, NULL);

    Widget button_row = XmCreateRowColumn(column, xm_name("bookmarkManagerDeleteButtons"), NULL, 0);
    XtVaSetValues(button_row,
                  XmNorientation, XmHORIZONTAL,
                  XmNpacking, XmPACK_TIGHT,
                  XmNspacing, 10,
                  XmNalignment, XmALIGNMENT_CENTER,
                  NULL);
    XtManageChild(button_row);

    XmString confirm_label = make_string("Delete");
    Widget confirm_button = XmCreatePushButtonGadget(button_row, xm_name("bookmarkManagerDeleteConfirm"), NULL, 0);
    XtVaSetValues(confirm_button, XmNlabelString, confirm_label, NULL);
    XmStringFree(confirm_label);
    XtAddCallback(confirm_button, XmNactivateCallback, bookmark_manager_delete_group_confirm_cb, data);
    XtManageChild(confirm_button);

    XmString cancel_label = make_string("Cancel");
    Widget cancel_button = XmCreatePushButtonGadget(button_row, xm_name("bookmarkManagerDeleteCancel"), NULL, 0);
    XtVaSetValues(cancel_button, XmNlabelString, cancel_label, NULL);
    XmStringFree(cancel_label);
    XtAddCallback(cancel_button, XmNactivateCallback, bookmark_manager_delete_group_cancel_cb, data);
    XtManageChild(cancel_button);

    ck_browser_configure_dialog(dialog, confirm_button, cancel_button, bookmark_manager_delete_group_cancel_cb, data);
    XtManageChild(dialog);
}

static void
on_bookmark_manager_cancel(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    BookmarkManagerContext *ctx = (BookmarkManagerContext *)client_data;
    close_bookmark_manager_dialog(ctx);
}

static void
on_bookmark_manager_show_bookmarks(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    BookmarkGroup *root = ensure_bookmark_groups();
    if (!root) return;
    save_bookmarks_and_refresh_mtime();
    const char *path = get_bookmarks_file_path();
    if (!path || !path[0]) return;
    std::string url = std::string("file://") + path;
    open_url_in_new_tab(url, True);
}

static void
show_bookmark_manager_dialog()
{
    if (!g_toplevel) return;
    BookmarkGroup *root = ensure_bookmark_groups();
    if (!root) return;
    BookmarkManagerContext *ctx = new BookmarkManagerContext();
    Widget dialog = XmCreateFormDialog(g_toplevel, xm_name("bookmarkManagerDialog"), NULL, 0);
    XmString manager_title = make_string("Bookmark Manager");
    XtVaSetValues(dialog,
                  XmNautoUnmanage, False,
                  XmNmarginWidth, 8,
                  XmNmarginHeight, 8,
                  XmNtitle, "Bookmark Manager",
                  XmNdialogTitle, manager_title,
                  NULL);
    XmStringFree(manager_title);
    ctx->dialog = dialog;

    Widget button_row = XmCreateRowColumn(dialog, xm_name("bookmarkManagerButtons"), NULL, 0);
    XtVaSetValues(button_row,
                  XmNorientation, XmHORIZONTAL,
                  XmNpacking, XmPACK_TIGHT,
                  XmNspacing, 10,
                  XmNtopAttachment, XmATTACH_NONE,
                  XmNbottomAttachment, XmATTACH_FORM,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNbottomOffset, 10,
                  XmNleftOffset, 0,
                  XmNrightOffset, 0,
                  NULL);
    XtManageChild(button_row);

    XmString new_label = make_string("New Folder");
    Widget new_button = XmCreatePushButtonGadget(button_row, xm_name("bookmarkManagerNewFolder"), NULL, 0);
    XtVaSetValues(new_button, XmNlabelString, new_label, NULL);
    XmStringFree(new_label);
    XtAddCallback(new_button, XmNactivateCallback, on_bookmark_manager_new_group, ctx);
    XtManageChild(new_button);

    XmString rename_label = make_string("Rename Folder");
    Widget rename_button = XmCreatePushButtonGadget(button_row, xm_name("bookmarkManagerRenameFolder"), NULL, 0);
    XtVaSetValues(rename_button, XmNlabelString, rename_label, NULL);
    XmStringFree(rename_label);
    XtSetSensitive(rename_button, False);
    XtAddCallback(rename_button, XmNactivateCallback, on_bookmark_manager_rename_group, ctx);
    ctx->rename_group_button = rename_button;
    XtManageChild(rename_button);

    XmString delete_folder_label = make_string("Delete Folder");
    Widget delete_folder_button =
        XmCreatePushButtonGadget(button_row, xm_name("bookmarkManagerDeleteFolder"), NULL, 0);
    XtVaSetValues(delete_folder_button, XmNlabelString, delete_folder_label, NULL);
    XmStringFree(delete_folder_label);
    XtSetSensitive(delete_folder_button, False);
    XtAddCallback(delete_folder_button, XmNactivateCallback, on_bookmark_manager_delete_group, ctx);
    ctx->delete_group_button = delete_folder_button;
    XtManageChild(delete_folder_button);

    XmString open_label = make_string("Open");
    Widget open_button = XmCreatePushButtonGadget(button_row, xm_name("bookmarkManagerOpen"), NULL, 0);
    XtVaSetValues(open_button, XmNlabelString, open_label, NULL);
    XmStringFree(open_label);
    XtSetSensitive(open_button, False);
    XtAddCallback(open_button, XmNactivateCallback, on_bookmark_manager_open, ctx);
    ctx->open_button = open_button;
    XtManageChild(open_button);

    XmString edit_label = make_string("Edit");
    Widget edit_button = XmCreatePushButtonGadget(button_row, xm_name("bookmarkManagerEdit"), NULL, 0);
    XtVaSetValues(edit_button, XmNlabelString, edit_label, NULL);
    XmStringFree(edit_label);
    XtSetSensitive(edit_button, False);
    XtAddCallback(edit_button, XmNactivateCallback, on_bookmark_manager_edit, ctx);
    ctx->edit_button = edit_button;
    XtManageChild(edit_button);

    XmString delete_label = make_string("Delete");
    Widget delete_button = XmCreatePushButtonGadget(button_row, xm_name("bookmarkManagerDelete"), NULL, 0);
    XtVaSetValues(delete_button, XmNlabelString, delete_label, NULL);
    XmStringFree(delete_label);
    XtSetSensitive(delete_button, False);
    XtAddCallback(delete_button, XmNactivateCallback, on_bookmark_manager_delete, ctx);
    ctx->delete_button = delete_button;
    XtManageChild(delete_button);

    XmString cancel_label = make_string("Cancel");
    Widget cancel_button = XmCreatePushButtonGadget(button_row, xm_name("bookmarkManagerCancel"), NULL, 0);
    XtVaSetValues(cancel_button, XmNlabelString, cancel_label, NULL);
    XmStringFree(cancel_label);
    XtAddCallback(cancel_button, XmNactivateCallback, on_bookmark_manager_cancel, ctx);
    XtManageChild(cancel_button);

    XmString show_label = make_string("Show Bookmarks");
    Widget show_button = XmCreatePushButtonGadget(button_row, xm_name("bookmarkManagerShowBookmarks"), NULL, 0);
    XtVaSetValues(show_button, XmNlabelString, show_label, NULL);
    XmStringFree(show_label);
    XtAddCallback(show_button, XmNactivateCallback, on_bookmark_manager_show_bookmarks, ctx);
    XtManageChild(show_button);

    Widget lists_area = XmCreateRowColumn(dialog, xm_name("bookmarkManagerLists"), NULL, 0);
    XtVaSetValues(lists_area,
                  XmNorientation, XmHORIZONTAL,
                  XmNpacking, XmPACK_TIGHT,
                  XmNspacing, 12,
                  XmNmarginWidth, 4,
                  XmNmarginHeight, 4,
                  XmNtopAttachment, XmATTACH_FORM,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNbottomAttachment, XmATTACH_WIDGET,
                  XmNbottomWidget, button_row,
                  NULL);
    XtManageChild(lists_area);

    Widget group_frame = XmCreateFrame(lists_area, xm_name("bookmarkManagerGroupFrame"), NULL, 0);
    XtManageChild(group_frame);
    Widget group_list = XmCreateScrolledList(group_frame, xm_name("bookmarkManagerGroupList"), NULL, 0);
    ck_browser_apply_unicode_font(group_list);
    XtVaSetValues(group_list,
                  XmNscrollingPolicy, XmAUTOMATIC,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNtopAttachment, XmATTACH_FORM,
                  XmNbottomAttachment, XmATTACH_FORM,
                  XmNwidth, 260,
                  XmNheight, 240,
                  NULL);
    XtAddCallback(group_list, XmNbrowseSelectionCallback, bookmark_manager_group_selection_cb, ctx);
    XtManageChild(group_list);
    ctx->group_list = group_list;

    Widget bookmark_frame = XmCreateFrame(lists_area, xm_name("bookmarkManagerBookmarkFrame"), NULL, 0);
    XtManageChild(bookmark_frame);
    Widget bookmark_scroll = XmCreateScrolledWindow(bookmark_frame, xm_name("bookmarkManagerBookmarkScroll"), NULL, 0);
    XtVaSetValues(bookmark_scroll,
                  XmNscrollingPolicy, XmAUTOMATIC,
                  XmNwidth, 360,
                  XmNheight, 240,
                  NULL);
    XtManageChild(bookmark_scroll);
    Widget bookmark_list = XmCreateRowColumn(bookmark_scroll, xm_name("bookmarkManagerBookmarkList"), NULL, 0);
    XtVaSetValues(bookmark_list,
                  XmNorientation, XmVERTICAL,
                  XmNpacking, XmPACK_TIGHT,
                  XmNrowColumnType, XmWORK_AREA,
                  XmNspacing, 4,
                  NULL);
    XtManageChild(bookmark_list);
    ctx->bookmark_list = bookmark_list;

    ctx->group_list = group_list;
    ctx->selected_group = ctx->selected_group ? ctx->selected_group : root;
    bookmark_manager_refresh_group_list(ctx, ctx->selected_group);

    ck_browser_configure_dialog(dialog, open_button, cancel_button, on_bookmark_manager_cancel, ctx);
    XtManageChild(dialog);
}

static void
collect_bookmark_groups(BookmarkGroup *group,
                        std::vector<BookmarkGroup *> &entries,
                        std::vector<std::string> &labels,
                        int depth)
{
    if (!group) return;
    std::string indent(depth * 2, ' ');
    entries.push_back(group);
    labels.emplace_back(indent + group->name);
    for (const auto &child : group->children) {
        collect_bookmark_groups(child.get(), entries, labels, depth + 1);
    }
}

static void
clear_bookmark_group_submenus()
{
    for (Widget widget : g_bookmark_group_cascade_widgets) {
        if (widget) {
            XtDestroyWidget(widget);
        }
    }
    g_bookmark_group_cascade_widgets.clear();
    for (Widget widget : g_bookmark_group_submenu_widgets) {
        if (widget) {
            XtDestroyWidget(widget);
        }
    }
    g_bookmark_group_submenu_widgets.clear();
    for (Widget widget : g_bookmark_group_separator_widgets) {
        if (widget) {
            XtDestroyWidget(widget);
        }
    }
    g_bookmark_group_separator_widgets.clear();
}

static Widget
add_bookmark_menu_entry(Widget parent,
                        BookmarkEntry *entry,
                        Pixel menu_bg,
                        const char *accel,
                        const char *accel_text)
{
    if (!parent || !entry) return NULL;
    char name_buf[64];
    snprintf(name_buf, sizeof(name_buf), "bookmarkEntry%p", (void *)entry);
    std::string label = entry->name.empty() ? entry->url : entry->name;
    if (label.empty()) {
        label = "Bookmark";
    }
    Pixmap icon_pix = create_bookmark_icon_pixmap(entry, desired_favicon_size(), menu_bg);
    if (icon_pix != None) {
        g_bookmark_menu_icon_pixmaps.push_back(icon_pix);
    }
    Widget item = create_menu_item(parent, name_buf, label.c_str(), icon_pix);
    ck_browser_apply_unicode_font(item);
    if (!item) return NULL;
    XtAddCallback(item, XmNactivateCallback, on_bookmark_menu_activate, entry);
    if (accel || accel_text) {
        set_menu_accelerator(item, accel, accel_text);
    }
    g_bookmark_menu_items.push_back(item);
    return item;
}

static void
build_bookmark_group_menu_recursive(BookmarkGroup *group,
                                    Widget parent_menu,
                                    Pixel menu_bg)
{
    if (!group || !parent_menu) return;
    char submenu_name[64];
    char cascade_name[64];
    snprintf(submenu_name, sizeof(submenu_name), "bookmarkGroupPulldown%p", (void *)group);
    snprintf(cascade_name, sizeof(cascade_name), "bookmarkGroupCascade%p", (void *)group);
    Widget submenu = XmCreatePulldownMenu(parent_menu, submenu_name, NULL, 0);
    g_bookmark_group_submenu_widgets.push_back(submenu);
    std::string menu_label = group->name.empty() ? "Bookmarks" : group->name;
    XmString label_str = make_string(menu_label.c_str());
    Widget cascade = XtVaCreateManagedWidget(
        cascade_name,
        xmCascadeButtonGadgetClass, parent_menu,
        XmNlabelString, label_str,
        XmNsubMenuId, submenu,
        NULL);
    XmStringFree(label_str);
    g_bookmark_group_cascade_widgets.push_back(cascade);
    for (const auto &entry : group->entries) {
        add_bookmark_menu_entry(submenu, entry.get(), menu_bg, NULL, NULL);
    }
    for (const auto &child : group->children) {
        build_bookmark_group_menu_recursive(child.get(), submenu, menu_bg);
    }
}

static void
create_bookmark_group_submenus(BookmarkGroup *root, Pixel menu_bg)
{
    if (!root || !g_bookmarks_menu) return;
    for (const auto &child : root->children) {
        build_bookmark_group_menu_recursive(child.get(), g_bookmarks_menu, menu_bg);
    }
}

static time_t
get_file_mtime(const char *path)
{
    if (!path || path[0] == '\0') return 0;
    struct stat st;
    if (stat(path, &st) == 0) {
        return st.st_mtime;
    }
    return 0;
}

static void
refresh_bookmarks_file_mtime()
{
    const char *path = get_bookmarks_file_path();
    if (!path || path[0] == '\0') {
        g_bookmarks_file_mtime = 0;
        return;
    }
    g_bookmarks_file_mtime = get_file_mtime(path);
}

static void
save_bookmarks_and_refresh_mtime()
{
    save_bookmarks_to_file();
    refresh_bookmarks_file_mtime();
}

static void
bookmark_file_monitor_timer_cb(XtPointer client_data, XtIntervalId *id)
{
    (void)client_data;
    (void)id;
    const char *path = get_bookmarks_file_path();
    if (path && path[0]) {
        time_t current = get_file_mtime(path);
        if (current == 0) {
            current = g_bookmarks_file_mtime;
        }
        if (current != g_bookmarks_file_mtime) {
            fprintf(stderr, "[ck-browser] bookmark monitor detected change (current=%ld prior=%ld)\n",
                    (long)current, (long)g_bookmarks_file_mtime);
            std::unique_ptr<BookmarkGroup> loaded = load_bookmarks_from_file();
            if (!loaded) {
                loaded = create_default_bookmark_tree();
            }
            if (loaded) {
                replace_bookmark_root(std::move(loaded));
                rebuild_bookmarks_menu_items();
            }
            g_bookmarks_file_mtime = current;
        }
    } else if (g_bookmarks_file_mtime != 0) {
        g_bookmarks_file_mtime = 0;
        std::unique_ptr<BookmarkGroup> fallback = create_default_bookmark_tree();
        if (fallback) {
            replace_bookmark_root(std::move(fallback));
            rebuild_bookmarks_menu_items();
        }
    }
    if (g_app) {
        XtAppAddTimeOut(g_app, 1000, bookmark_file_monitor_timer_cb, NULL);
    }
}

static bool
bookmark_entry_set_icon_png(BookmarkEntry *entry, const unsigned char *png_data, size_t png_size)
{
    if (!entry || !png_data || png_size == 0) return false;
    CefRefPtr<CefImage> image = CefImage::CreateImage();
    if (!image) return false;
    if (!image->AddPNG(1.0f, png_data, png_size)) return false;
    int pixel_w = 0;
    int pixel_h = 0;
    CefRefPtr<CefBinaryValue> raw = image->GetAsBitmap(1.0f,
                                                      CEF_COLOR_TYPE_BGRA_8888,
                                                      CEF_ALPHA_TYPE_PREMULTIPLIED,
                                                      pixel_w,
                                                      pixel_h);
    if (!raw || pixel_w <= 0 || pixel_h <= 0) return false;
    const unsigned char *raw_bytes = (const unsigned char *)raw->GetRawData();
    if (!raw_bytes) return false;
    size_t raw_size = raw->GetSize();
    entry->icon_png.assign(png_data, png_data + png_size);
    entry->icon_raw.assign(raw_bytes, raw_bytes + raw_size);
    entry->icon_width = pixel_w;
    entry->icon_height = pixel_h;
    return true;
}

static void
bookmark_entry_copy_icon_from_cache(BookmarkEntry *entry, const char *url)
{
    if (!entry || !url) return;
    std::vector<unsigned char> raw_data;
    std::vector<unsigned char> png_data;
    int width = 0;
    int height = 0;
    if (!TabManager::instance().getCachedFavicon(url, &raw_data, &width, &height, &png_data)) {
        return;
    }
    if (width > 0 && height > 0) {
        size_t expected_size = (size_t)width * (size_t)height * 4u;
        if (raw_data.size() >= expected_size) {
            entry->icon_raw = raw_data;
            entry->icon_width = width;
            entry->icon_height = height;
        }
    }
    if (!png_data.empty()) {
        entry->icon_png = png_data;
    }
}

static Pixmap
create_bookmark_icon_pixmap(BookmarkEntry *entry, int target_size, Pixel bg_pixel)
{
    if (!entry || target_size <= 0) {
        fprintf(stderr, "[ck-browser] create_bookmark_icon_pixmap skipped (entry=%p target=%d)\n",
                (void *)entry, target_size);
        return None;
    }
    if (entry->icon_raw.empty() && g_cef_initialized && !entry->icon_png.empty()) {
        if (bookmark_entry_set_icon_png(entry, entry->icon_png.data(), entry->icon_png.size())) {
            fprintf(stderr,
                    "[ck-browser] bookmark icon converted post-CEF for entry='%s'\n",
                    entry->name.empty() ? "(none)" : entry->name.c_str());
        }
    }
    if (entry->icon_raw.empty() || entry->icon_width <= 0 || entry->icon_height <= 0) {
        fprintf(stderr, "[ck-browser] create_bookmark_icon_pixmap aborted (raw=%zu w=%d h=%d)\n",
                entry->icon_raw.size(), entry->icon_width, entry->icon_height);
        return None;
    }
    if (!g_toplevel) return None;
    Display *display = XtDisplay(g_toplevel);
    if (!display) return None;
    int screen = DefaultScreen(display);
    return create_scaled_toolbar_pixmap_from_bgra(display,
                                                  screen,
                                                  entry->icon_raw.data(),
                                                  entry->icon_width,
                                                  entry->icon_height,
                                                  target_size,
                                                  bg_pixel);
}

static void
clear_bookmark_menu_icon_pixmaps()
{
    Display *display = g_toplevel ? XtDisplay(g_toplevel) : NULL;
    for (Pixmap pix : g_bookmark_menu_icon_pixmaps) {
        if (pix != None && display) {
            XFreePixmap(display, pix);
        }
    }
    g_bookmark_menu_icon_pixmaps.clear();
}

static void
bookmark_dialog_populate_group_list(BookmarkDialogContext *ctx, Widget list, BookmarkGroup *group, int depth)
{
    if (!ctx || !list || !group) return;
    std::string indent(depth * 2, ' ');
    std::string label = indent + (group->name.empty() ? "Bookmarks" : group->name);
    XmString xm_label = make_string(label.c_str());
    XmListAddItemUnselected(list, xm_label, (int)ctx->group_entries.size() + 1);
    XmStringFree(xm_label);
    ctx->group_entries.push_back(group);
    for (const auto &child : group->children) {
        bookmark_dialog_populate_group_list(ctx, list, child.get(), depth + 1);
    }
}

static void
bookmark_dialog_group_list_selection_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    BookmarkDialogContext *ctx = (BookmarkDialogContext *)client_data;
    if (!ctx || !call_data) return;
    XmListCallbackStruct *cbs = (XmListCallbackStruct *)call_data;
    if (!cbs) return;
    int pos = cbs->item_position - 1;
    if (pos < 0 || pos >= (int)ctx->group_entries.size()) return;
    ctx->selected_group = ctx->group_entries[pos];
    set_selected_bookmark_group(ctx->selected_group);
}

static void
rebuild_bookmarks_menu_items()
{
    if (!g_bookmarks_menu) return;
    for (Widget item : g_bookmark_menu_items) {
        if (item) {
            XtDestroyWidget(item);
        }
    }
    g_bookmark_menu_items.clear();
    clear_bookmark_group_submenus();
    clear_bookmark_menu_icon_pixmaps();
    BookmarkGroup *root = ensure_bookmark_groups();
    if (!root) return;
    std::vector<BookmarkEntry *> favorites;
    collect_bookmark_menu_entries(root, favorites);
    fprintf(stderr,
            "[ck-browser] rebuild_bookmarks_menu_items found %zu favorites\n",
            favorites.size());
    static const char *kFavoriteAccelerators[] = {
        "Ctrl<Key>1", "Ctrl<Key>2", "Ctrl<Key>3", "Ctrl<Key>4", "Ctrl<Key>5",
        "Ctrl<Key>6", "Ctrl<Key>7", "Ctrl<Key>8", "Ctrl<Key>9"};
    static const char *kFavoriteAccelTexts[] = {
        "Ctrl+1", "Ctrl+2", "Ctrl+3", "Ctrl+4", "Ctrl+5",
        "Ctrl+6", "Ctrl+7", "Ctrl+8", "Ctrl+9"};
    Pixel menu_bg = 0;
    if (g_bookmarks_menu) {
        XtVaGetValues(g_bookmarks_menu, XmNbackground, &menu_bg, NULL);
    } else if (g_toplevel) {
        XtVaGetValues(g_toplevel, XmNbackground, &menu_bg, NULL);
    }
    create_bookmark_group_submenus(root, menu_bg);
    if (!root->children.empty()) {
        Widget separator = XmCreateSeparatorGadget(g_bookmarks_menu, xm_name("bookmarkGroupSeparator"), NULL, 0);
        if (separator) {
            XtManageChild(separator);
            g_bookmark_group_separator_widgets.push_back(separator);
        }
    }
    for (size_t i = 0; i < favorites.size(); ++i) {
        BookmarkEntry *entry = favorites[i];
        if (!entry) continue;
        fprintf(stderr,
                "[ck-browser] bookmark menu entry %zu: name='%s' url='%s'\n",
                i,
                entry->name.empty() ? "(no name)" : entry->name.c_str(),
                entry->url.empty() ? "(no url)" : entry->url.c_str());
        const char *accel = NULL;
        const char *accel_text = NULL;
        size_t accel_count = sizeof(kFavoriteAccelerators) / sizeof(kFavoriteAccelerators[0]);
        if (i < accel_count) {
            accel = kFavoriteAccelerators[i];
            accel_text = kFavoriteAccelTexts[i];
        }
        add_bookmark_menu_entry(g_bookmarks_menu, entry, menu_bg, accel, accel_text);
    }
    rebuild_bookmarks_bar_items();
    TabManager::instance().updateBookmarkStar(get_selected_tab());
}

static void
bookmark_manager_free_entry_pixmaps(BookmarkManagerContext *ctx)
{
    if (!ctx) return;
    Display *display = NULL;
    if (ctx->bookmark_list) {
        display = XtDisplay(ctx->bookmark_list);
    } else if (g_toplevel) {
        display = XtDisplay(g_toplevel);
    }
    for (Pixmap pix : ctx->bookmark_entry_pixmaps) {
        if (pix != None && display) {
            XFreePixmap(display, pix);
        }
    }
    ctx->bookmark_entry_pixmaps.clear();
}

static void
bookmark_manager_clear_entry_widgets(BookmarkManagerContext *ctx)
{
    if (!ctx) return;
    for (Widget w : ctx->bookmark_entry_widgets) {
        if (w) {
            XtDestroyWidget(w);
        }
    }
    ctx->bookmark_entry_widgets.clear();
    bookmark_manager_free_entry_pixmaps(ctx);
    ctx->entry_items.clear();
    ctx->selected_entry = NULL;
    ctx->selected_entry_widget = NULL;
    if (ctx->open_button) {
        XtSetSensitive(ctx->open_button, False);
    }
    if (ctx->edit_button) {
        XtSetSensitive(ctx->edit_button, False);
    }
    if (ctx->delete_button) {
        XtSetSensitive(ctx->delete_button, False);
    }
}

static void
bookmark_manager_entry_activate_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)call_data;
    BookmarkManagerContext *ctx = (BookmarkManagerContext *)client_data;
    if (!ctx || !w) return;
    BookmarkEntry *entry = NULL;
    XtVaGetValues(w, XmNuserData, &entry, NULL);
    if (!entry) return;
    ctx->selected_entry = entry;
    ctx->selected_entry_widget = w;
    Boolean enabled = True;
    if (ctx->open_button) {
        XtSetSensitive(ctx->open_button, enabled);
    }
    if (ctx->edit_button) {
        XtSetSensitive(ctx->edit_button, enabled);
    }
    if (ctx->delete_button) {
        XtSetSensitive(ctx->delete_button, enabled);
    }
}

static void
on_bookmark_menu_activate(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    BookmarkEntry *entry = (BookmarkEntry *)client_data;
    if (!entry || entry->url.empty()) {
        return;
    }
    BrowserTab *tab = get_selected_tab();
    if (!tab) {
        open_url_in_new_tab(entry->url, true);
        return;
    }
    set_current_tab(tab);
    load_url_for_tab(tab, entry->url);
}

static void
on_bookmark_dialog_cancel(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    BookmarkDialogContext *ctx = (BookmarkDialogContext *)client_data;
    if (!ctx) return;
    if (ctx->dialog) {
        ck_browser_destroy_dialog_widget(ctx->dialog);
    }
    delete ctx;
}

static void
on_bookmark_dialog_save(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    BookmarkDialogContext *ctx = (BookmarkDialogContext *)client_data;
    if (!ctx) return;
    char *name_value = NULL;
    if (ctx->name_field) {
        name_value = XmTextFieldGetString(ctx->name_field);
    }
    std::string bookmark_name = name_value ? name_value : "";
    BrowserTab *tab = get_selected_tab();
    BookmarkEntry *entry_ptr = ctx->editing_entry;
    std::string field_url;
    if (ctx->url_field) {
        char *url_value = XmTextFieldGetString(ctx->url_field);
        if (url_value) {
            field_url = url_value;
            XtFree(url_value);
        }
    }
    std::string bookmark_url;
    if (!field_url.empty()) {
        std::string normalized = normalize_url(field_url.c_str());
        bookmark_url = normalized.empty() ? field_url : normalized;
    } else if (entry_ptr) {
        bookmark_url = entry_ptr->url;
    } else {
        const char *tab_url = display_url_for_tab(tab);
        if (tab_url && tab_url[0]) {
            bookmark_url = normalize_url(tab_url);
            if (bookmark_url.empty()) {
                bookmark_url = tab_url;
            }
        }
    }
    bool add_to_menu = false;
    if (ctx->add_to_menu_checkbox) {
        Boolean set = False;
        XtVaGetValues(ctx->add_to_menu_checkbox, XmNset, &set, NULL);
        add_to_menu = set;
    }
    BookmarkGroup *root_group = ensure_bookmark_groups();
    BookmarkGroup *selected_group = get_selected_bookmark_group();
    BookmarkGroup *target_group = ctx->selected_group ? ctx->selected_group :
                                   (selected_group ? selected_group : root_group);
    if (!target_group && root_group) {
        target_group = root_group;
    }
    if (entry_ptr) {
        BookmarkGroup *source_group = ctx->editing_group;
        if (!source_group && entry_ptr && root_group) {
            source_group = find_bookmark_parent_group(root_group, entry_ptr);
        }
        if (source_group && target_group && source_group != target_group) {
            std::unique_ptr<BookmarkEntry> moved_entry = detach_bookmark_entry_from_group(source_group, entry_ptr);
            if (moved_entry) {
                if (target_group) {
                    target_group->entries.emplace_back(std::move(moved_entry));
                    entry_ptr = target_group->entries.back().get();
                } else if (root_group) {
                    root_group->entries.emplace_back(std::move(moved_entry));
                    entry_ptr = root_group->entries.back().get();
                }
            }
        }
        if (entry_ptr) {
            entry_ptr->name = bookmark_name;
            entry_ptr->url = bookmark_url;
            entry_ptr->show_in_menu = add_to_menu;
        }
    } else {
        auto entry = std::make_unique<BookmarkEntry>();
        entry->name = bookmark_name;
        entry->url = bookmark_url;
        entry->show_in_menu = add_to_menu;
        entry_ptr = entry.get();
        if (target_group) {
            target_group->entries.emplace_back(std::move(entry));
        } else if (root_group) {
            root_group->entries.emplace_back(std::move(entry));
        }
    }
    if (!ctx->editing_entry && tab && tab->favicon_url.c_str()) {
        bookmark_entry_copy_icon_from_cache(entry_ptr, tab->favicon_url.c_str());
    }
    const char *log_url = entry_ptr && !entry_ptr->url.empty() ? entry_ptr->url.c_str() : "(none)";
    fprintf(stderr,
            "[ck-browser] Add Bookmark dialog Save name='%s' target='%s' show_in_menu=%d url='%s'\n",
            entry_ptr ? entry_ptr->name.c_str() : "(none)",
            target_group ? target_group->name.c_str() : "(none)",
            entry_ptr && entry_ptr->show_in_menu ? 1 : 0,
            log_url);
    if (name_value) XtFree(name_value);
    if (ctx->dialog) {
        ck_browser_destroy_dialog_widget(ctx->dialog);
    }
    delete ctx;
    BookmarkGroup *final_selection = target_group ? target_group : root_group;
    set_selected_bookmark_group(final_selection);
    rebuild_bookmarks_menu_items();
    save_bookmarks_and_refresh_mtime();
}

static void
show_add_bookmark_dialog(BrowserTab *tab, BookmarkEntry *entry, BookmarkGroup *entry_group)
{
    if (!g_toplevel) return;
    BookmarkGroup *root = ensure_bookmark_groups();
    if (!root) return;
    if (!entry && tab) {
        const char *tab_url = display_url_for_tab(tab);
        if (tab_url && tab_url[0]) {
            std::string normalized_url = normalize_url(tab_url);
            if (!normalized_url.empty()) {
                BookmarkGroup *found_group = NULL;
                BookmarkEntry *found_entry = find_bookmark_by_url(root, normalized_url, &found_group);
                if (found_entry) {
                    entry = found_entry;
                    entry_group = found_group;
                }
            }
        }
    }
    BookmarkGroup *initial_group = entry_group ? entry_group : get_selected_bookmark_group();
    if (!initial_group) {
        initial_group = root;
    }
    set_selected_bookmark_group(initial_group);
    BookmarkDialogContext *ctx = new BookmarkDialogContext();
    ctx->editing_entry = entry;
    ctx->editing_group = entry_group;
    const char *dialog_title = entry ? "Edit Bookmark" : "Add Bookmark";
    Widget dialog = XmCreateFormDialog(g_toplevel, xm_name("bookmarkAddDialog"), NULL, 0);
    XmString dialog_title_str = make_string(dialog_title);
    XtVaSetValues(dialog,
                  XmNautoUnmanage, False,
                  XmNmarginWidth, 10,
                  XmNmarginHeight, 10,
                  XmNwidth, 440,
                  XmNheight, 420,
                  XmNtitle, dialog_title,
                  XmNdialogTitle, dialog_title_str,
                  NULL);
    XmStringFree(dialog_title_str);
    ctx->dialog = dialog;

    Widget column = XmCreateRowColumn(dialog, xm_name("bookmarkDialogColumn"), NULL, 0);
    XtVaSetValues(column,
                  XmNorientation, XmVERTICAL,
                  XmNpacking, XmPACK_TIGHT,
                  XmNspacing, 6,
                  XmNtopAttachment, XmATTACH_FORM,
                  XmNbottomAttachment, XmATTACH_FORM,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNtopOffset, 4,
                  XmNbottomOffset, 4,
                  XmNleftOffset, 4,
                  XmNrightOffset, 4,
                  NULL);
    XtManageChild(column);

    Widget name_label = XmCreateLabelGadget(column, xm_name("bookmarkNameLabel"), NULL, 0);
    XmString name_label_text = make_string("Name:");
    XtVaSetValues(name_label,
                  XmNlabelString, name_label_text,
                  XmNalignment, XmALIGNMENT_BEGINNING,
                  NULL);
    XmStringFree(name_label_text);
    XtManageChild(name_label);

    Widget name_field = XmCreateTextField(column, xm_name("bookmarkNameField"), NULL, 0);
    ck_browser_apply_unicode_font(name_field);
    XtVaSetValues(name_field,
                  XmNcolumns, 60,
                  XmNeditable, True,
                  XmNresizable, True,
                  XmNvalue, "",
                  NULL);
    XtManageChild(name_field);
    const char *name_prefill = NULL;
    if (entry) {
        if (!entry->name.empty()) {
            name_prefill = entry->name.c_str();
        } else if (!entry->url.empty()) {
            name_prefill = entry->url.c_str();
        }
    } else if (tab) {
        name_prefill = tab->title_full.empty() ? display_url_for_tab(tab) : tab->title_full.c_str();
    }
    if (name_prefill) {
        XmTextFieldSetString(name_field, const_cast<char *>(name_prefill));
    }
    ctx->name_field = name_field;
    Widget url_label = XmCreateLabelGadget(column, xm_name("bookmarkUrlLabel"), NULL, 0);
    XmString url_label_text = make_string("URL:");
    XtVaSetValues(url_label,
                  XmNlabelString, url_label_text,
                  XmNalignment, XmALIGNMENT_BEGINNING,
                  NULL);
    XmStringFree(url_label_text);
    XtManageChild(url_label);

    Widget url_field = XmCreateTextField(column, xm_name("bookmarkUrlField"), NULL, 0);
    ck_browser_apply_unicode_font(url_field);
    XtVaSetValues(url_field,
                  XmNcolumns, 60,
                  XmNeditable, True,
                  XmNresizable, True,
                  XmNvalue, "",
                  NULL);
    XtManageChild(url_field);
    ctx->url_field = url_field;
    const char *url_prefill = entry && !entry->url.empty() ? entry->url.c_str() :
                             (tab ? display_url_for_tab(tab) : NULL);
    if (url_prefill) {
        XmTextFieldSetString(url_field, const_cast<char *>(url_prefill));
    }

    XmString target_label = make_string("Target Folder:");
    Widget target_label_widget = XmCreateLabelGadget(column, xm_name("bookmarkTargetLabel"), NULL, 0);
    XtVaSetValues(target_label_widget,
                  XmNlabelString, target_label,
                  XmNalignment, XmALIGNMENT_BEGINNING,
                  NULL);
    XmStringFree(target_label);
    XtManageChild(target_label_widget);

    Widget target_frame = XmCreateFrame(column, xm_name("bookmarkTargetFrame"), NULL, 0);
    XtVaSetValues(target_frame,
                  XmNshadowType, XmSHADOW_ETCHED_IN,
                  XmNshadowThickness, 2,
                  XmNmarginWidth, 2,
                  XmNmarginHeight, 2,
                  XmNresizePolicy, XmRESIZE_ANY,
                  NULL);
    XtManageChild(target_frame);

    Widget group_list = XmCreateScrolledList(target_frame, xm_name("bookmarkTargetGroupList"), NULL, 0);
    ck_browser_apply_unicode_font(group_list);
    XtVaSetValues(group_list,
                  XmNscrollingPolicy, XmAUTOMATIC,
                  XmNselectionPolicy, XmBROWSE_SELECT,
                  XmNlistSizePolicy, XmCONSTANT,
                  XmNvisibleItemCount, 6,
                  NULL);
    XtAddCallback(group_list, XmNbrowseSelectionCallback, bookmark_dialog_group_list_selection_cb, ctx);
    XtManageChild(group_list);
    ctx->group_list = group_list;

    Widget bottom_column = XmCreateRowColumn(column, xm_name("bookmarkBottomColumn"), NULL, 0);
    XtVaSetValues(bottom_column,
                  XmNorientation, XmVERTICAL,
                  XmNpacking, XmPACK_TIGHT,
                  XmNspacing, 6,
                  XmNalignment, XmALIGNMENT_BEGINNING,
                  NULL);
    XtManageChild(bottom_column);

    XmString toggle_label = make_string("Add to Bookmarks Menu");
    Widget add_to_menu_toggle = XtVaCreateManagedWidget(
        "bookmarkDialogAddToMenu",
        xmToggleButtonWidgetClass,
        bottom_column,
        XmNlabelString, toggle_label,
        XmNalignment, XmALIGNMENT_BEGINNING,
        NULL);
    XmStringFree(toggle_label);
    Boolean toggle_state = False;
    if (entry && entry->show_in_menu) {
        toggle_state = True;
    }
    XmToggleButtonSetState(add_to_menu_toggle, toggle_state, False);
    ctx->add_to_menu_checkbox = add_to_menu_toggle;
    Widget button_row = XmCreateRowColumn(bottom_column, xm_name("bookmarkButtonRow"), NULL, 0);
    XtVaSetValues(button_row,
                  XmNorientation, XmHORIZONTAL,
                  XmNpacking, XmPACK_TIGHT,
                  XmNspacing, 10,
                  XmNalignment, XmALIGNMENT_CENTER,
                  NULL);
    XtManageChild(button_row);

    ctx->group_entries.clear();
    bookmark_dialog_populate_group_list(ctx, group_list, root, 0);
    if (!ctx->group_entries.empty()) {
        int selected_index = 0;
        BookmarkGroup *preferred_group = entry_group ? entry_group : initial_group;
        for (size_t i = 0; i < ctx->group_entries.size(); ++i) {
            if (ctx->group_entries[i] == preferred_group) {
                selected_index = (int)i;
                break;
            }
        }
        ctx->selected_group = ctx->group_entries[selected_index];
        set_selected_bookmark_group(ctx->selected_group);
        XmListSelectPos(group_list, selected_index + 1, False);
    }

    XmString save_label = make_string("Save");
    Widget save_button = XmCreatePushButtonGadget(button_row, xm_name("bookmarkDialogSave"), NULL, 0);
    XmString cancel_label = make_string("Cancel");
    Widget cancel_button = XmCreatePushButtonGadget(button_row, xm_name("bookmarkDialogCancel"), NULL, 0);
    XtVaSetValues(save_button, XmNlabelString, save_label, NULL);
    XtVaSetValues(cancel_button, XmNlabelString, cancel_label, NULL);
    XmStringFree(save_label);
    XmStringFree(cancel_label);
    XtAddCallback(save_button, XmNactivateCallback, on_bookmark_dialog_save, ctx);
    XtAddCallback(cancel_button, XmNactivateCallback, on_bookmark_dialog_cancel, ctx);
    XtManageChild(save_button);
    XtManageChild(cancel_button);

    ck_browser_configure_dialog(dialog, save_button, cancel_button, on_bookmark_dialog_cancel, ctx);
    XtManageChild(dialog);
}

void on_menu_exit(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    (void)client_data;
    capture_session_state("menu exit");
    if (g_session_data && g_toplevel) {
        session_save(g_toplevel, g_session_data, g_subprocess_path);
    }
    save_last_session_file("menu exit");
    begin_shutdown_sequence("menu exit");
}

char *xm_name(const char *name)
{
    return const_cast<char *>(name ? name : "");
}

bool parse_startup_url_arg(int argc, char *argv[], std::string *out_url)
{
    if (!out_url) return false;
    out_url->clear();
    const char *prefix = "--ck-open-url=";
    for (int i = 1; i < argc; ++i) {
        const char *arg = argv[i];
        if (!arg) continue;
        if (strncmp(arg, prefix, strlen(prefix)) == 0) {
            *out_url = std::string(arg + strlen(prefix));
            break;
        }
        if (strcmp(arg, "--ck-open-url") == 0 && i + 1 < argc && argv[i + 1]) {
            *out_url = std::string(argv[i + 1]);
            break;
        }
    }
    if (out_url->empty()) return false;
    *out_url = normalize_url(out_url->c_str());
    return !out_url->empty();
}

static void surface_new_tab_handler_impl(const std::string &url, bool select)
{
    if (url.empty()) return;
    fprintf(stderr,
            "[ck-browser] surface event: new tab request url=%s select=%d\n",
            url.c_str(),
            select ? 1 : 0);
    std::string label = select ? "Opening new tab" : "Opening background tab";
    set_status_label_text(label.c_str());
    TabManager::instance().updateNavigationButtons(TabManager::instance().currentTab());
    (void)select;
}

static void surface_tab_load_finished_handler_impl(BrowserTab *tab)
{
    if (!tab) return;
    fprintf(stderr,
            "[ck-browser] surface event: tab load finished tab=%s url=%s\n",
            tab->base_title.empty() ? "Tab" : tab->base_title.c_str(),
            tab->current_url.empty() ? "(none)" : tab->current_url.c_str());
    std::string label = tab->current_url.empty() ? "Tab load finished" : tab->current_url;
    set_status_label_text(label.c_str());
    TabManager::instance().updateNavigationButtons(tab);
    TabManager::instance().updateReloadButton(tab);
    TabManager::instance().updateFaviconControls(tab);
}

static void clear_bookmarks_bar_pixmaps()
{
    Display *display = get_browser_display();
    for (Pixmap pix : g_bookmarks_bar_pixmaps) {
        if (pix != None && display) {
            XFreePixmap(display, pix);
        }
    }
    g_bookmarks_bar_pixmaps.clear();
}

static void on_bookmarks_bar_ctx_open_new_tab(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    if (g_bookmarks_bar_context_entry && !g_bookmarks_bar_context_entry->url.empty()) {
        open_url_in_new_tab(g_bookmarks_bar_context_entry->url, true);
    }
}

static void on_bookmarks_bar_ctx_edit(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    if (!g_bookmarks_bar_context_entry) return;
    BookmarkGroup *root = ensure_bookmark_groups();
    BookmarkGroup *parent = find_bookmark_parent_group(root, g_bookmarks_bar_context_entry);
    show_add_bookmark_dialog(get_selected_tab(), g_bookmarks_bar_context_entry, parent);
}

static void on_bookmarks_bar_ctx_remove_from_bar(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    if (!g_bookmarks_bar_context_entry) return;
    g_bookmarks_bar_context_entry->show_in_menu = false;
    save_bookmarks_and_refresh_mtime();
    rebuild_bookmarks_menu_items();
}

static void on_bookmarks_bar_ctx_delete(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    if (!g_bookmarks_bar_context_entry) return;
    BookmarkGroup *root = ensure_bookmark_groups();
    BookmarkGroup *parent = find_bookmark_parent_group(root, g_bookmarks_bar_context_entry);
    if (parent) {
        detach_bookmark_entry_from_group(parent, g_bookmarks_bar_context_entry);
        g_bookmarks_bar_context_entry = NULL;
        save_bookmarks_and_refresh_mtime();
        rebuild_bookmarks_menu_items();
    }
}

static void ensure_bookmarks_bar_context_menu()
{
    if (g_bookmarks_bar_context_menu || !g_bookmarks_bar_frame) return;
    g_bookmarks_bar_context_menu = XmCreatePopupMenu(g_bookmarks_bar_frame, xm_name("bookmarksBarContextMenu"), NULL, 0);
    Widget open_tab = UiBuilder::create_menu_item(g_bookmarks_bar_context_menu, "bmBarCtxOpenTab", "Open in New Tab");
    Widget edit_item = UiBuilder::create_menu_item(g_bookmarks_bar_context_menu, "bmBarCtxEdit", "Edit Bookmark...");
    Widget remove_bar = UiBuilder::create_menu_item(g_bookmarks_bar_context_menu, "bmBarCtxRemoveBar", "Remove from Bookmarks Bar");
    XtVaCreateManagedWidget("bmBarCtxSep", xmSeparatorGadgetClass, g_bookmarks_bar_context_menu, NULL);
    Widget delete_item = UiBuilder::create_menu_item(g_bookmarks_bar_context_menu, "bmBarCtxDelete", "Delete Bookmark");
    XtAddCallback(open_tab, XmNactivateCallback, on_bookmarks_bar_ctx_open_new_tab, NULL);
    XtAddCallback(edit_item, XmNactivateCallback, on_bookmarks_bar_ctx_edit, NULL);
    XtAddCallback(remove_bar, XmNactivateCallback, on_bookmarks_bar_ctx_remove_from_bar, NULL);
    XtAddCallback(delete_item, XmNactivateCallback, on_bookmarks_bar_ctx_delete, NULL);
}

static void on_bookmarks_bar_button_press(Widget w, XtPointer client_data, XEvent *event, Boolean *continue_to_dispatch)
{
    (void)w;
    if (!event || event->type != ButtonPress) return;
    XButtonEvent *bev = (XButtonEvent *)event;
    BookmarkEntry *entry = (BookmarkEntry *)client_data;
    if (!entry) return;
    if (bev->button == Button2) {
        if (!entry->url.empty()) {
            open_url_in_new_tab(entry->url, true);
        }
        if (continue_to_dispatch) *continue_to_dispatch = False;
        return;
    }
    if (bev->button == Button3) {
        ensure_bookmarks_bar_context_menu();
        if (g_bookmarks_bar_context_menu) {
            g_bookmarks_bar_context_entry = entry;
            XmMenuPosition(g_bookmarks_bar_context_menu, bev);
            XtManageChild(g_bookmarks_bar_context_menu);
            if (continue_to_dispatch) *continue_to_dispatch = False;
        }
    }
}

static void populate_bookmarks_bar_folder_menu(Widget menu, BookmarkGroup *group, Pixel bg_pixel)
{
    if (!menu || !group) return;
    bool added = false;
    for (const auto &entry_ptr : group->entries) {
        BookmarkEntry *entry = entry_ptr.get();
        if (!entry) continue;
        std::string label = entry->name.empty() ? entry->url : entry->name;
        if (label.size() > 36) label = label.substr(0, 33) + "...";
        XmString xm_label = make_string(label.c_str());
        Widget item = XtVaCreateManagedWidget("bmBarFolderEntry",
                                              xmPushButtonWidgetClass, menu,
                                              XmNlabelString, xm_label,
                                              NULL);
        XmStringFree(xm_label);
        Pixmap pix = create_bookmark_icon_pixmap(entry, 16, bg_pixel);
        if (pix != None) {
            XtVaSetValues(item, XmNlabelType, XmPIXMAP_AND_STRING, XmNlabelPixmap, pix, NULL);
            g_bookmarks_bar_pixmaps.push_back(pix);
        }
        XtAddCallback(item, XmNactivateCallback, on_bookmark_menu_activate, entry);
        added = true;
    }
    for (const auto &child_ptr : group->children) {
        BookmarkGroup *child = child_ptr.get();
        if (!child) continue;
        Widget sub = XmCreatePulldownMenu(menu, xm_name("bmBarSubFolder"), NULL, 0);
        XmString xm_name_str = make_string(child->name.empty() ? "Folder" : child->name.c_str());
        XtVaCreateManagedWidget("bmBarSubFolderCascade",
                                xmCascadeButtonGadgetClass, menu,
                                XmNlabelString, xm_name_str,
                                XmNsubMenuId, sub,
                                NULL);
        XmStringFree(xm_name_str);
        populate_bookmarks_bar_folder_menu(sub, child, bg_pixel);
        added = true;
    }
    if (!added) {
        XmString empty_xm = make_string("(Empty)");
        Widget item = XtVaCreateManagedWidget("bmBarFolderEmpty",
                                              xmPushButtonGadgetClass, menu,
                                              XmNlabelString, empty_xm,
                                              XmNsensitive, False,
                                              NULL);
        XmStringFree(empty_xm);
        (void)item;
    }
}

static void on_bookmarks_bar_folder_click(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)call_data;
    Widget menu = (Widget)client_data;
    if (!w || !menu || !XtIsRealized(w)) return;
    Position rx = 0, ry = 0;
    Dimension h = 0;
    XtTranslateCoords(w, 0, 0, &rx, &ry);
    XtVaGetValues(w, XmNheight, &h, NULL);
    XButtonEvent fake;
    memset(&fake, 0, sizeof(fake));
    fake.type = ButtonPress;
    fake.display = XtDisplay(w);
    fake.window = XtWindow(w);
    fake.root = RootWindowOfScreen(XtScreen(w));
    fake.x_root = rx;
    fake.y_root = ry + h;
    fake.button = Button1;
    XmMenuPosition(menu, &fake);
    XtManageChild(menu);
}

static void rebuild_bookmarks_bar_items()
{
    if (!g_bookmarks_bar_row) return;
    for (Widget item : g_bookmarks_bar_items) {
        if (item) {
            XtDestroyWidget(item);
        }
    }
    g_bookmarks_bar_items.clear();
    clear_bookmarks_bar_pixmaps();

    BookmarkGroup *root = ensure_bookmark_groups();
    if (!root) return;

    Pixel bar_bg = 0;
    XtVaGetValues(g_bookmarks_bar_row, XmNbackground, &bar_bg, NULL);

    std::vector<BookmarkEntry *> favorites;
    collect_bookmark_menu_entries(root, favorites);

    const size_t kMaxDirectButtons = 12;
    size_t shown_buttons = 0;

    for (BookmarkEntry *entry : favorites) {
        if (!entry) continue;
        if (shown_buttons >= kMaxDirectButtons) break;
        std::string label = entry->name.empty() ? entry->url : entry->name;
        if (label.size() > 22) label = label.substr(0, 19) + "...";
        XmString xm_label = make_string(label.c_str());
        Widget btn = XtVaCreateManagedWidget("bmBarItem",
                                             xmPushButtonWidgetClass,
                                             g_bookmarks_bar_row,
                                             XmNlabelString, xm_label,
                                             XmNmarginWidth, 6,
                                             XmNmarginHeight, 2,
                                             XmNshadowThickness, 1,
                                             NULL);
        ck_browser_apply_unicode_font(btn);
        XmStringFree(xm_label);
        Pixmap pix = create_bookmark_icon_pixmap(entry, 16, bar_bg);
        if (pix != None) {
            XtVaSetValues(btn, XmNlabelType, XmPIXMAP_AND_STRING, XmNlabelPixmap, pix, NULL);
            g_bookmarks_bar_pixmaps.push_back(pix);
        }
        XtAddCallback(btn, XmNactivateCallback, on_bookmark_menu_activate, entry);
        XtAddEventHandler(btn, ButtonPressMask, False, on_bookmarks_bar_button_press, entry);
        g_bookmarks_bar_items.push_back(btn);
        shown_buttons++;
    }

    for (const auto &group_ptr : root->children) {
        BookmarkGroup *grp = group_ptr.get();
        if (!grp) continue;
        std::string label = (grp->name.empty() ? "Folder" : grp->name) + " v";
        XmString xm_label = make_string(label.c_str());
        Widget btn = XtVaCreateManagedWidget("bmBarFolderBtn",
                                             xmPushButtonWidgetClass,
                                             g_bookmarks_bar_row,
                                             XmNlabelString, xm_label,
                                             XmNmarginWidth, 6,
                                             XmNmarginHeight, 2,
                                             XmNshadowThickness, 1,
                                             NULL);
        ck_browser_apply_unicode_font(btn);
        XmStringFree(xm_label);
        Widget popup = XmCreatePopupMenu(g_bookmarks_bar_row, xm_name("bmBarFolderPopup"), NULL, 0);
        populate_bookmarks_bar_folder_menu(popup, grp, bar_bg);
        XtAddCallback(btn, XmNactivateCallback, on_bookmarks_bar_folder_click, popup);
        g_bookmarks_bar_items.push_back(btn);
        g_bookmarks_bar_items.push_back(popup);
    }

    if (favorites.size() > kMaxDirectButtons) {
        XmString more_xm = make_string(">>");
        Widget more_btn = XtVaCreateManagedWidget("bmBarOverflowBtn",
                                                  xmPushButtonWidgetClass,
                                                  g_bookmarks_bar_row,
                                                  XmNlabelString, more_xm,
                                                  XmNmarginWidth, 6,
                                                  XmNmarginHeight, 2,
                                                  XmNshadowThickness, 1,
                                                  NULL);
        XmStringFree(more_xm);
        Widget overflow_popup = XmCreatePopupMenu(g_bookmarks_bar_row, xm_name("bmBarOverflowPopup"), NULL, 0);
        for (size_t i = kMaxDirectButtons; i < favorites.size(); ++i) {
            BookmarkEntry *entry = favorites[i];
            if (!entry) continue;
            std::string label = entry->name.empty() ? entry->url : entry->name;
            if (label.size() > 36) label = label.substr(0, 33) + "...";
            XmString xm_label = make_string(label.c_str());
            Widget item = XtVaCreateManagedWidget("bmBarOverflowItem",
                                                  xmPushButtonWidgetClass, overflow_popup,
                                                  XmNlabelString, xm_label,
                                                  NULL);
            ck_browser_apply_unicode_font(item);
            XmStringFree(xm_label);
            XtAddCallback(item, XmNactivateCallback, on_bookmark_menu_activate, entry);
        }
        XtAddCallback(more_btn, XmNactivateCallback, on_bookmarks_bar_folder_click, overflow_popup);
        g_bookmarks_bar_items.push_back(more_btn);
        g_bookmarks_bar_items.push_back(overflow_popup);
    }

    if (favorites.empty() && root->children.empty()) {
        XmString hint = make_string("Bookmarks Bar (Use Bookmarks -> Add Page... or Bookmark button to pin sites)");
        Widget lbl = XtVaCreateManagedWidget("bmBarEmptyHint",
                                             xmLabelGadgetClass,
                                             g_bookmarks_bar_row,
                                             XmNlabelString, hint,
                                             NULL);
        XmStringFree(hint);
        g_bookmarks_bar_items.push_back(lbl);
    }
}

static void update_reopen_tab_controls()
{
    bool has_closed = TabManager::instance().hasClosedTabs();
    if (g_menu_reopen_tab) {
        XtSetSensitive(g_menu_reopen_tab, has_closed ? True : False);
    }
    if (g_empty_reopen_button) {
        XtSetSensitive(g_empty_reopen_button, has_closed ? True : False);
    }
    if (g_empty_info_label) {
        std::string info = "Homepage: " + (g_homepage_url.empty() ? std::string(kInitialBrowserUrl) : g_homepage_url);
        if (has_closed) {
            std::string last = TabManager::instance().lastClosedTabTitle();
            if (last.size() > 48) last = last.substr(0, 45) + "...";
            info += "   |   Last closed: " + last;
        }
        XmString xm = make_string(info.c_str());
        XtVaSetValues(g_empty_info_label, XmNlabelString, xm, NULL);
        XmStringFree(xm);
    }
}

static void relayout_main_content_area()
{
    Widget top_anchor = g_toolbar_widget;
    if (g_bookmarks_bar_frame) {
        if (g_show_bookmarks_bar) {
            if (!XtIsManaged(g_bookmarks_bar_frame)) XtManageChild(g_bookmarks_bar_frame);
            top_anchor = g_bookmarks_bar_frame;
        } else {
            if (XtIsManaged(g_bookmarks_bar_frame)) XtUnmanageChild(g_bookmarks_bar_frame);
        }
    }

    bool status_visible = g_show_status_bar && g_status_bar_widget != NULL;
    if (g_status_bar_widget) {
        if (g_show_status_bar) {
            if (!XtIsManaged(g_status_bar_widget)) XtManageChild(g_status_bar_widget);
        } else {
            if (XtIsManaged(g_status_bar_widget)) XtUnmanageChild(g_status_bar_widget);
        }
    }

    Widget bottom_anchor = status_visible ? g_status_bar_widget : NULL;
    if (g_find_bar_frame) {
        if (g_find_bar_visible) {
            if (bottom_anchor) {
                XtVaSetValues(g_find_bar_frame,
                              XmNbottomAttachment, XmATTACH_WIDGET,
                              XmNbottomWidget, bottom_anchor,
                              XmNbottomOffset, 4,
                              NULL);
            } else {
                XtVaSetValues(g_find_bar_frame,
                              XmNbottomAttachment, XmATTACH_FORM,
                              XmNbottomOffset, 6,
                              NULL);
            }
            if (!XtIsManaged(g_find_bar_frame)) XtManageChild(g_find_bar_frame);
            bottom_anchor = g_find_bar_frame;
        } else {
            if (XtIsManaged(g_find_bar_frame)) XtUnmanageChild(g_find_bar_frame);
        }
    }

    auto attach_content = [&](Widget content) {
        if (!content) return;
        if (bottom_anchor) {
            XtVaSetValues(content,
                          XmNtopAttachment, XmATTACH_WIDGET,
                          XmNtopWidget, top_anchor,
                          XmNtopOffset, 8,
                          XmNbottomAttachment, XmATTACH_WIDGET,
                          XmNbottomWidget, bottom_anchor,
                          XmNbottomOffset, 8,
                          NULL);
        } else {
            XtVaSetValues(content,
                          XmNtopAttachment, XmATTACH_WIDGET,
                          XmNtopWidget, top_anchor,
                          XmNtopOffset, 8,
                          XmNbottomAttachment, XmATTACH_FORM,
                          XmNbottomOffset, 8,
                          NULL);
        }
    };

    attach_content(g_tab_stack);
    attach_content(g_empty_panel_frame);

    BrowserTab *active = get_selected_tab();
    if (active) {
        resize_cef_browser_to_area(active, "relayout");
    }
}

static void on_empty_quick_link_activate(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    std::string *url = (std::string *)client_data;
    if (url && !url->empty()) {
        open_url_in_new_tab(*url, true);
    }
}

static void on_empty_quick_link_destroy(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    delete (std::string *)client_data;
}

static void rebuild_empty_quick_links()
{
    if (!g_empty_quick_links_row) return;
    for (Widget w : g_empty_quick_link_buttons) {
        if (w) XtDestroyWidget(w);
    }
    g_empty_quick_link_buttons.clear();

    std::vector<std::pair<std::string, std::string>> links;
    BookmarkGroup *root = get_bookmark_root();
    if (root) {
        std::vector<BookmarkEntry *> favs;
        collect_bookmark_menu_entries(root, favs);
        for (BookmarkEntry *e : favs) {
            if (!e || e->url.empty()) continue;
            links.push_back({e->name.empty() ? e->url : e->name, e->url});
            if (links.size() >= 4) break;
        }
    }
    const auto &hist = ck_browser_history().entries();
    for (const auto &h : hist) {
        if (links.size() >= 6) break;
        bool dup = false;
        for (const auto &l : links) {
            if (l.second == h.url) { dup = true; break; }
        }
        if (dup) continue;
        links.push_back({h.title.empty() ? h.url : h.title, h.url});
    }

    for (const auto &l : links) {
        std::string lbl = l.first;
        if (lbl.size() > 24) lbl = lbl.substr(0, 21) + "...";
        XmString xm = make_string(lbl.c_str());
        Widget btn = XtVaCreateManagedWidget("emptyQuickLinkBtn",
                                             xmPushButtonWidgetClass,
                                             g_empty_quick_links_row,
                                             XmNlabelString, xm,
                                             XmNmarginWidth, 10,
                                             XmNmarginHeight, 5,
                                             NULL);
        XmStringFree(xm);
        std::string *url_copy = new std::string(l.second);
        XtAddCallback(btn, XmNactivateCallback, on_empty_quick_link_activate, url_copy);
        XtAddCallback(btn, XmNdestroyCallback, on_empty_quick_link_destroy, url_copy);
        g_empty_quick_link_buttons.push_back(btn);
    }
}

static void on_ipc_input(XtPointer client_data, int *source, XtInputId *id)
{
    (void)client_data;
    (void)id;
    if (!source || *source < 0) return;
    std::string url;
    while (ck_browser_ipc_accept_message(*source, &url)) {
        if (!url.empty()) {
            open_url_in_new_tab(url, true);
        }
        if (g_toplevel && XtIsRealized(g_toplevel)) {
            Display *dpy = XtDisplay(g_toplevel);
            Window win = XtWindow(g_toplevel);
            XMapRaised(dpy, win);
            Atom net_active = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);
            XEvent xev;
            memset(&xev, 0, sizeof(xev));
            xev.xclient.type = ClientMessage;
            xev.xclient.window = win;
            xev.xclient.message_type = net_active;
            xev.xclient.format = 32;
            xev.xclient.data.l[0] = 2;
            xev.xclient.data.l[1] = CurrentTime;
            XSendEvent(dpy, DefaultRootWindow(dpy), False,
                       SubstructureRedirectMask | SubstructureNotifyMask, &xev);
            XFlush(dpy);
        }
    }
}

static void update_empty_state_ui()
{
    bool empty = TabManager::instance().tabs().empty();
    if (g_tab_stack) {
        if (empty && XtIsManaged(g_tab_stack)) {
            XtUnmanageChild(g_tab_stack);
        } else if (!empty && !XtIsManaged(g_tab_stack)) {
            XtManageChild(g_tab_stack);
        }
    }
    if (g_empty_panel_frame) {
        if (empty && !XtIsManaged(g_empty_panel_frame)) {
            rebuild_empty_quick_links();
            XtManageChild(g_empty_panel_frame);
        } else if (!empty && XtIsManaged(g_empty_panel_frame)) {
            XtUnmanageChild(g_empty_panel_frame);
        }
    }
    if (empty) {
        TabManager::instance().updateNavigationButtons(NULL);
        TabManager::instance().updateReloadButton(NULL);
        TabManager::instance().updateBookmarkStar(NULL);
        TabManager::instance().updateZoomControls(NULL);
        update_security_controls(NULL);
        set_status_label_text("No open tabs");
    }
    update_reopen_tab_controls();
    relayout_main_content_area();
}

void update_loading_progress_ui(BrowserTab *tab, double progress)
{
    if (!tab || tab != get_current_tab()) return;
    if (progress <= 0.0 || progress >= 1.0) {
        if (!tab->loading) {
            std::string label = tab->status_message.empty() ? tab->current_url : tab->status_message;
            set_status_label_text(label.c_str());
        }
        return;
    }
    int pct = (int)(progress * 100.0 + 0.5);
    if (pct < 1) pct = 1;
    if (pct > 99) pct = 99;
    char buf[128];
    snprintf(buf, sizeof(buf), "Loading... %d%%", pct);
    set_status_label_text(buf);
}

void set_window_fullscreen_state(bool fullscreen)
{
    g_is_fullscreen = fullscreen;
    if (g_menu_view_fullscreen) {
        XmToggleButtonGadgetSetState(g_menu_view_fullscreen, fullscreen ? True : False, False);
    }
    if (!g_toplevel || !XtIsRealized(g_toplevel)) return;
    Display *dpy = XtDisplay(g_toplevel);
    Window win = XtWindow(g_toplevel);
    if (!dpy || !win) return;
    Atom wm_state = XInternAtom(dpy, "_NET_WM_STATE", False);
    Atom wm_fs = XInternAtom(dpy, "_NET_WM_STATE_FULLSCREEN", False);
    if (wm_state == None || wm_fs == None) return;
    XEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.xclient.type = ClientMessage;
    ev.xclient.window = win;
    ev.xclient.message_type = wm_state;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = fullscreen ? 1 : 0;
    ev.xclient.data.l[1] = (long)wm_fs;
    ev.xclient.data.l[2] = 0;
    ev.xclient.data.l[3] = 1;
    XSendEvent(dpy, DefaultRootWindow(dpy), False,
               SubstructureRedirectMask | SubstructureNotifyMask, &ev);
    XFlush(dpy);
}

void on_toggle_bookmarks_bar(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    XmToggleButtonCallbackStruct *cbs = (XmToggleButtonCallbackStruct *)call_data;
    g_show_bookmarks_bar = cbs ? (cbs->set != False) : !g_show_bookmarks_bar;
    config_write_int_map("ck-browser.conf", "show_bookmarks_bar", g_show_bookmarks_bar ? 1 : 0);
    relayout_main_content_area();
}

void on_toggle_status_bar(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    XmToggleButtonCallbackStruct *cbs = (XmToggleButtonCallbackStruct *)call_data;
    g_show_status_bar = cbs ? (cbs->set != False) : !g_show_status_bar;
    config_write_int_map("ck-browser.conf", "show_status_bar", g_show_status_bar ? 1 : 0);
    relayout_main_content_area();
}

void on_toggle_fullscreen(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    XmToggleButtonCallbackStruct *cbs = (XmToggleButtonCallbackStruct *)call_data;
    bool next = cbs ? (cbs->set != False) : !g_is_fullscreen;
    set_window_fullscreen_state(next);
}

void on_view_page_source(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    BrowserTab *tab = get_selected_tab();
    if (!tab) return;
    std::string url = tab->current_url.empty() ? tab->pending_url : tab->current_url;
    if (url.empty()) return;
    if (url.rfind("view-source:", 0) == 0) return;
    open_url_in_new_tab("view-source:" + url, true);
}

void on_view_devtools(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    BrowserTab *tab = get_selected_tab();
    if (!tab) return;
    BrowserApp::instance().show_devtools_for_tab(tab, 0, 0);
}

void on_bookmark_star_activate(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    BrowserTab *tab = get_selected_tab();
    if (!tab) return;
    std::string url = tab->current_url.empty() ? tab->pending_url : tab->current_url;
    BookmarkGroup *root = ensure_bookmark_groups();
    BookmarkGroup *found_group = NULL;
    BookmarkEntry *existing = (!url.empty() && root) ? find_bookmark_by_url(root, url, &found_group) : NULL;
    show_add_bookmark_dialog(tab, existing, found_group);
}

static bool url_field_has_focus()
{
    if (!g_toplevel || !g_url_field) return false;
    return XmGetFocusWidget(g_toplevel) == g_url_field;
}

void on_edit_cut(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    if (url_field_has_focus()) {
        XmTextFieldCut(g_url_field, CurrentTime);
        return;
    }
    BrowserTab *tab = get_selected_tab();
    if (tab && tab->browser && tab->browser->GetFocusedFrame()) {
        tab->browser->GetFocusedFrame()->Cut();
    }
}

void on_edit_copy(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    if (url_field_has_focus()) {
        XmTextFieldCopy(g_url_field, CurrentTime);
        return;
    }
    BrowserTab *tab = get_selected_tab();
    if (tab && tab->browser && tab->browser->GetFocusedFrame()) {
        tab->browser->GetFocusedFrame()->Copy();
    }
}

void on_edit_paste(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    if (url_field_has_focus()) {
        XmTextFieldPaste(g_url_field);
        return;
    }
    BrowserTab *tab = get_selected_tab();
    if (tab && tab->browser && tab->browser->GetFocusedFrame()) {
        tab->browser->GetFocusedFrame()->Paste();
    }
}

void on_edit_select_all(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    if (url_field_has_focus()) {
        char *text = XmTextFieldGetString(g_url_field);
        if (text) {
            XmTextFieldSetSelection(g_url_field, 0, (XmTextPosition)strlen(text), CurrentTime);
            XtFree(text);
        }
        return;
    }
    BrowserTab *tab = get_selected_tab();
    if (tab && tab->browser && tab->browser->GetFocusedFrame()) {
        tab->browser->GetFocusedFrame()->SelectAll();
    }
}

void on_print_menu(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    BrowserTab *tab = get_selected_tab();
    if (tab && tab->browser && tab->browser->GetHost()) {
        tab->browser->GetHost()->Print();
    }
}

class SaveSourceVisitor : public CefStringVisitor {
public:
    explicit SaveSourceVisitor(std::string path) : path_(std::move(path)) {}
    void Visit(const CefString &string) override {
        FILE *fp = fopen(path_.c_str(), "wb");
        if (fp) {
            std::string data = string.ToString();
            fwrite(data.data(), 1, data.size(), fp);
            fclose(fp);
            set_status_label_text(("Saved page to " + path_).c_str());
        } else {
            set_status_label_text(("Failed to save page to " + path_).c_str());
        }
    }
private:
    std::string path_;
    IMPLEMENT_REFCOUNTING(SaveSourceVisitor);
};

static void on_save_page_dialog_ok(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)client_data;
    XmFileSelectionBoxCallbackStruct *cbs = (XmFileSelectionBoxCallbackStruct *)call_data;
    char *path = NULL;
    if (cbs && cbs->value && XmStringGetLtoR(cbs->value, XmFONTLIST_DEFAULT_TAG, &path) && path && path[0]) {
        std::string out_path(path);
        BrowserTab *tab = get_selected_tab();
        if (tab && tab->browser && tab->browser->GetMainFrame()) {
            tab->browser->GetMainFrame()->GetSource(new SaveSourceVisitor(out_path));
        }
    }
    if (path) XtFree(path);
    ck_browser_destroy_dialog_widget(w);
}

void on_save_page_menu(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    if (!g_toplevel || !get_selected_tab()) return;
    Widget dialog = XmCreateFileSelectionDialog(g_toplevel, xm_name("savePageDialog"), NULL, 0);
    XmString title = make_string("Save Page As");
    XmString pattern = make_string("*.html");
    XtVaSetValues(dialog, XmNdialogTitle, title, XmNpattern, pattern, NULL);
    XmStringFree(title);
    XmStringFree(pattern);
    XtAddCallback(dialog, XmNokCallback, on_save_page_dialog_ok, NULL);
    XtAddCallback(dialog, XmNcancelCallback, ck_browser_destroy_dialog_cb, dialog);
    ck_browser_configure_dialog(dialog,
                                XmFileSelectionBoxGetChild(dialog, XmDIALOG_OK_BUTTON),
                                XmFileSelectionBoxGetChild(dialog, XmDIALOG_CANCEL_BUTTON));
    XtManageChild(dialog);
}

void on_copy_page_link(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    BrowserTab *tab = get_selected_tab();
    if (!tab || !g_url_field) return;
    std::string url = tab->current_url.empty() ? tab->pending_url : tab->current_url;
    if (url.empty()) return;
    /* Copy via urlField selection to X11 CLIPBOARD cleanly */
    char *old_val = XmTextFieldGetString(g_url_field);
    XmTextFieldSetString(g_url_field, const_cast<char *>(url.c_str()));
    XmTextFieldSetSelection(g_url_field, 0, (XmTextPosition)url.size(), CurrentTime);
    XmTextFieldCopy(g_url_field, CurrentTime);
    XmTextFieldClearSelection(g_url_field, CurrentTime);
    if (old_val) {
        XmTextFieldSetString(g_url_field, old_val);
        XtFree(old_val);
    }
    set_status_label_text("Page link copied to clipboard");
}

void on_toggle_reader_mode(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    BrowserTab *tab = get_selected_tab();
    if (!tab || !tab->browser || !tab->browser->GetMainFrame()) return;
    tab->reader_mode = !tab->reader_mode;
    if (tab->reader_mode) {
        const char *js =
            "(function(){"
            "if(document.getElementById('ck-reader-style')) return;"
            "var s=document.createElement('style');"
            "s.id='ck-reader-style';"
            "s.textContent='html,body{background:#f4efe6 !important;color:#1f1f1f !important;"
            "max-width:740px !important;margin:24px auto !important;padding:0 24px !important;"
            "font-family:Georgia,serif !important;font-size:19px !important;line-height:1.7 !important;}"
            "nav,aside,footer,header,iframe,[role=\"banner\"],[role=\"navigation\"],[role=\"complementary\"]{display:none !important;}"
            "img{max-width:100% !important;height:auto !important;}';"
            "document.head.appendChild(s);"
            "})();";
        tab->browser->GetMainFrame()->ExecuteJavaScript(js, tab->browser->GetMainFrame()->GetURL(), 0);
        set_status_label_text("Reader Mode enabled (Alt+R to exit)");
    } else {
        const char *js =
            "(function(){var s=document.getElementById('ck-reader-style');if(s)s.remove();})();";
        tab->browser->GetMainFrame()->ExecuteJavaScript(js, tab->browser->GetMainFrame()->GetURL(), 0);
        set_status_label_text("Reader Mode disabled");
    }
}

class PdfPrintCallback : public CefPdfPrintCallback {
public:
    void OnPdfPrintFinished(const CefString &path, bool ok) override {
        std::string msg = ok ? ("Saved PDF: " + path.ToString()) : "Failed to save PDF";
        set_status_label_text(msg.c_str());
    }
private:
    IMPLEMENT_REFCOUNTING(PdfPrintCallback);
};

static void on_print_pdf_dialog_ok(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)client_data;
    XmFileSelectionBoxCallbackStruct *cbs = (XmFileSelectionBoxCallbackStruct *)call_data;
    char *path = NULL;
    if (cbs && cbs->value && XmStringGetLtoR(cbs->value, XmFONTLIST_DEFAULT_TAG, &path) && path && path[0]) {
        std::string out_path(path);
        if (out_path.size() < 4 || strcasecmp(out_path.c_str() + out_path.size() - 4, ".pdf") != 0) {
            out_path += ".pdf";
        }
        BrowserTab *tab = get_selected_tab();
        if (tab && tab->browser && tab->browser->GetHost()) {
            CefPdfPrintSettings settings;
            settings.print_background = 1;
            tab->browser->GetHost()->PrintToPDF(out_path, settings, new PdfPrintCallback());
            set_status_label_text(("Printing PDF to " + out_path + "...").c_str());
        }
    }
    if (path) XtFree(path);
    ck_browser_destroy_dialog_widget(w);
}

void on_print_pdf_menu(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    if (!g_toplevel || !get_selected_tab()) return;
    Widget dialog = XmCreateFileSelectionDialog(g_toplevel, xm_name("printPdfDialog"), NULL, 0);
    XmString title = make_string("Print to PDF");
    XmString pattern = make_string("*.pdf");
    XtVaSetValues(dialog, XmNdialogTitle, title, XmNpattern, pattern, NULL);
    XmStringFree(title);
    XmStringFree(pattern);
    XtAddCallback(dialog, XmNokCallback, on_print_pdf_dialog_ok, NULL);
    XtAddCallback(dialog, XmNcancelCallback, ck_browser_destroy_dialog_cb, dialog);
    ck_browser_configure_dialog(dialog,
                                XmFileSelectionBoxGetChild(dialog, XmDIALOG_OK_BUTTON),
                                XmFileSelectionBoxGetChild(dialog, XmDIALOG_CANCEL_BUTTON));
    XtManageChild(dialog);
}

static void set_find_count_text(const char *text)
{
    if (!g_find_count_label) return;
    XmString xm = make_string(text ? text : "");
    XtVaSetValues(g_find_count_label, XmNlabelString, xm, NULL);
    XmStringFree(xm);
}

static void run_find_query(bool forward, bool find_next)
{
    BrowserTab *tab = get_selected_tab();
    if (!tab || !tab->browser || !tab->browser->GetHost() || !g_find_field) return;
    char *raw = XmTextFieldGetString(g_find_field);
    std::string query = raw ? raw : "";
    if (raw) XtFree(raw);
    if (query.empty()) {
        tab->browser->GetHost()->StopFinding(true);
        set_find_count_text("");
        g_find_last_query.clear();
        return;
    }
    bool match_case = g_find_match_case_toggle && XmToggleButtonGetState(g_find_match_case_toggle);
    bool is_same = (query == g_find_last_query);
    g_find_last_query = query;
    tab->browser->GetHost()->Find(query, forward, match_case, find_next && is_same);
}

static void show_find_bar()
{
    if (!g_find_bar_frame) return;
    g_find_bar_visible = true;
    relayout_main_content_area();
    if (g_find_field) {
        BrowserTab *tab = get_selected_tab();
        if (tab) browser_set_focus(tab, false);
        focus_motif_widget(g_find_field);
        char *text = XmTextFieldGetString(g_find_field);
        if (text) {
            size_t len = strlen(text);
            if (len > 0) {
                XmTextFieldSetSelection(g_find_field, 0, (XmTextPosition)len, CurrentTime);
            }
            XtFree(text);
        }
    }
}

static void hide_find_bar()
{
    if (!g_find_bar_visible) return;
    g_find_bar_visible = false;
    BrowserTab *tab = get_selected_tab();
    if (tab && tab->browser && tab->browser->GetHost()) {
        tab->browser->GetHost()->StopFinding(true);
    }
    set_find_count_text("");
    relayout_main_content_area();
    if (tab) {
        focus_browser_area(tab);
    }
}

void update_find_result_ui(BrowserTab *tab, int count, int active_ordinal, bool final_update)
{
    (void)final_update;
    if (!tab || tab != get_selected_tab() || !g_find_bar_visible) return;
    if (count <= 0) {
        set_find_count_text("No matches");
    } else {
        char buf[64];
        snprintf(buf, sizeof(buf), "%d / %d", active_ordinal, count);
        set_find_count_text(buf);
    }
}

void on_find_in_page_menu(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    show_find_bar();
}

void on_find_text_changed(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    run_find_query(true, false);
}

void on_find_activate(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    run_find_query(true, true);
}

void on_find_key_press(Widget w, XtPointer client_data, XEvent *event, Boolean *continue_to_dispatch)
{
    (void)w;
    (void)client_data;
    if (!event || event->type != KeyPress) return;
    XKeyEvent *kev = &event->xkey;
    KeySym ks = XLookupKeysym(kev, 0);
    if (ks == XK_Escape) {
        hide_find_bar();
        if (continue_to_dispatch) *continue_to_dispatch = False;
    } else if ((ks == XK_Return || ks == XK_KP_Enter) && (kev->state & ShiftMask)) {
        run_find_query(false, true);
        if (continue_to_dispatch) *continue_to_dispatch = False;
    }
}

void on_find_next(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    run_find_query(true, true);
}

void on_find_prev(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    run_find_query(false, true);
}

void on_find_match_case(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    g_find_last_query.clear();
    run_find_query(true, false);
}

void on_find_close(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    hide_find_bar();
}

static void switch_relative_tab(int delta)
{
    auto &tabs = TabManager::instance().tabs();
    if (tabs.size() <= 1 || !g_tab_stack) return;
    BrowserTab *cur = get_selected_tab();
    int idx = -1;
    for (size_t i = 0; i < tabs.size(); ++i) {
        if (tabs[i].get() == cur) {
            idx = (int)i;
            break;
        }
    }
    if (idx < 0) idx = 0;
    int next = (idx + delta + (int)tabs.size()) % (int)tabs.size();
    BrowserTab *target = tabs[(size_t)next].get();
    if (target && target->page) {
        XmTabStackSelectTab(target->page, True);
        set_current_tab(target);
    }
}

void on_open_downloads_menu(Widget w, XtPointer client_data, XtPointer call_data);
void on_open_history_menu(Widget w, XtPointer client_data, XtPointer call_data);
void on_open_preferences_menu(Widget w, XtPointer client_data, XtPointer call_data);

bool handle_browser_keyboard_shortcut(int vk, uint32_t modifiers)
{
    bool ctrl = (modifiers & EVENTFLAG_CONTROL_DOWN) != 0;
    bool shift = (modifiers & EVENTFLAG_SHIFT_DOWN) != 0;
    bool alt = (modifiers & EVENTFLAG_ALT_DOWN) != 0;

    if (!ctrl && !alt && !shift) {
        if (vk == 0x1B && g_find_bar_visible) { /* Escape */
            hide_find_bar();
            return true;
        }
        if (vk == 0x74) { /* F5 */
            on_reload(NULL, NULL, NULL);
            return true;
        }
        if (vk == 0x7A) { /* F11 */
            set_window_fullscreen_state(!g_is_fullscreen);
            return true;
        }
        if (vk == 0x7B) { /* F12 */
            on_view_devtools(NULL, NULL, NULL);
            return true;
        }
    }

    if (alt && !ctrl && !shift) {
        if (vk == 0x25) { /* Alt+Left */
            on_back(NULL, NULL, NULL);
            return true;
        }
        if (vk == 0x27) { /* Alt+Right */
            on_forward(NULL, NULL, NULL);
            return true;
        }
        if (vk == 'R') { /* Alt+R */
            on_toggle_reader_mode(NULL, NULL, NULL);
            return true;
        }
    }

    if (ctrl && !alt) {
        if (vk == 0x09) { /* Ctrl+Tab / Ctrl+Shift+Tab */
            switch_relative_tab(shift ? -1 : 1);
            return true;
        }
        if (shift) {
            if (vk == 'N') {
                on_new_private_window(NULL, NULL, NULL);
                return true;
            }
            if (vk == 'T') {
                on_reopen_closed_tab(NULL, NULL, NULL);
                return true;
            }
            if (vk == 'C') {
                on_copy_page_link(NULL, NULL, NULL);
                return true;
            }
            if (vk == 'B') {
                g_show_bookmarks_bar = !g_show_bookmarks_bar;
                if (g_menu_view_bookmarks_bar) {
                    XmToggleButtonGadgetSetState(g_menu_view_bookmarks_bar, g_show_bookmarks_bar ? True : False, False);
                }
                config_write_int_map("ck-browser.conf", "show_bookmarks_bar", g_show_bookmarks_bar ? 1 : 0);
                relayout_main_content_area();
                return true;
            }
            if (vk == 'I') {
                on_view_devtools(NULL, NULL, NULL);
                return true;
            }
        } else {
            switch (vk) {
                case 'F': show_find_bar(); return true;
                case 'T': on_new_tab(NULL, NULL, NULL); return true;
                case 'W': on_close_tab(NULL, NULL, NULL); return true;
                case 'L': on_enter_url(NULL, NULL, NULL); return true;
                case 'R': on_reload(NULL, NULL, NULL); return true;
                case 'S': on_save_page_menu(NULL, NULL, NULL); return true;
                case 'D': on_add_bookmark_menu(NULL, NULL, NULL); return true;
                case 'H': on_open_history_menu(NULL, NULL, NULL); return true;
                case 'J': on_open_downloads_menu(NULL, NULL, NULL); return true;
                case 'P': on_print_menu(NULL, NULL, NULL); return true;
                case 'U': on_view_page_source(NULL, NULL, NULL); return true;
                case 'O': on_open_file_menu(NULL, NULL, NULL); return true;
                case 'N': on_new_window(NULL, NULL, NULL); return true;
                case '0': on_zoom_reset(NULL, NULL, NULL); return true;
                case 0xBB: /* '+' / '=' */
                case 0x6B: /* Numpad '+' */
                    on_zoom_in(NULL, NULL, NULL); return true;
                case 0xBD: /* '-' */
                case 0x6D: /* Numpad '-' */
                    on_zoom_out(NULL, NULL, NULL); return true;
                default: break;
            }
        }
    }
    return false;
}

void on_open_downloads_menu(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    ck_browser_show_downloads_dialog();
}

void on_open_history_menu(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    ck_browser_show_history_dialog(g_toplevel);
}

void on_security_status_activate(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    BrowserTab *tab = get_selected_tab();
    if (tab) {
        ck_browser_show_ssl_certificate_dialog(g_toplevel, tab);
    }
}

void on_open_preferences_menu(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    PreferencesCallbacks cbs;
    cbs.get_homepage = []() {
        return g_homepage_url.empty() ? std::string(kInitialBrowserUrl) : g_homepage_url;
    };
    cbs.get_current_page_url = []() {
        BrowserTab *tab = get_selected_tab();
        if (!tab) return std::string();
        return tab->current_url.empty() ? tab->pending_url : tab->current_url;
    };
    cbs.set_homepage = [](const std::string &url) {
        std::string norm = normalize_url(url.c_str());
        if (!norm.empty()) {
            g_homepage_url = norm;
            save_homepage_file(norm, "preferences");
            update_reopen_tab_controls();
        }
    };
    cbs.get_show_bookmarks_bar = []() { return g_show_bookmarks_bar; };
    cbs.set_show_bookmarks_bar = [](bool show) {
        g_show_bookmarks_bar = show;
        if (g_menu_view_bookmarks_bar) {
            XmToggleButtonGadgetSetState(g_menu_view_bookmarks_bar, show ? True : False, False);
        }
        config_write_int_map("ck-browser.conf", "show_bookmarks_bar", show ? 1 : 0);
        relayout_main_content_area();
    };
    cbs.get_show_status_bar = []() { return g_show_status_bar; };
    cbs.set_show_status_bar = [](bool show) {
        g_show_status_bar = show;
        if (g_menu_view_status_bar) {
            XmToggleButtonGadgetSetState(g_menu_view_status_bar, show ? True : False, False);
        }
        config_write_int_map("ck-browser.conf", "show_status_bar", show ? 1 : 0);
        relayout_main_content_area();
    };
    ck_browser_show_preferences_dialog(g_toplevel, cbs);
}

static XmRenderTable create_unicode_xft_render_table(Widget w)
{
    if (!w) return NULL;
    Arg args[4];
    int n = 0;
    XtSetArg(args[n], XmNfontType, XmFONT_IS_XFT); n++;
    XtSetArg(args[n], XmNfontName, const_cast<char *>("sans-serif")); n++;
    XtSetArg(args[n], XmNfontSize, 10); n++;
    XmRendition rend = XmRenditionCreate(w, const_cast<char *>(XmFONTLIST_DEFAULT_TAG), args, n);
    if (!rend) return NULL;
    XmRenderTable rt = XmRenderTableAddRenditions(NULL, &rend, 1, XmMERGE_NEW);
    XmRenditionFree(rend);
    return rt;
}

int run_browser_ui_loop(int argc, char *argv[], const BrowserPreflightState &preflight)
{
    g_homepage_url = preflight.homepage_url;
    if (g_homepage_url.empty()) {
        g_homepage_url = kInitialBrowserUrl;
    }
    fprintf(stderr, "[ck-browser] homepage URL=%s\n",
            g_homepage_url.empty() ? "(empty)" : g_homepage_url.c_str());

    set_surface_new_tab_handler(surface_new_tab_handler_impl);
    set_surface_tab_load_finished_handler(surface_tab_load_finished_handler_impl);

    g_session_data = preflight.session_data;
    bool has_startup_url = preflight.has_startup_url;
    std::string startup_url = preflight.startup_url;

    XtSetLanguageProc(NULL, NULL, NULL);
    XtAppContext app;
    Widget toplevel = XtVaAppInitialize(&app, "CkBrowser", NULL, 0,
                                        &argc, argv, NULL, NULL);
    fprintf(stderr, "[ck-browser] XtAppInitialize returned with toplevel=%p\n", (void *)toplevel);
    g_app = app;
    TabScheduler::instance().set_app_context(app);
    g_toplevel = toplevel;
    DtInitialize(XtDisplay(toplevel), toplevel, xm_name("CkBrowser"), xm_name("CkBrowser"));
    g_unicode_render_table = create_unicode_xft_render_table(toplevel);
    XtVaSetValues(toplevel,
                  XmNtitle, preflight.private_mode ? "Internet Web Browser [Private]" : "Internet Web Browser",
                  XmNiconName, preflight.private_mode ? "Browser [Private]" : "Browser",
                  XmNwidth, 1280,
                  XmNheight, 900,
                  NULL);

    Widget main_form = XmCreateForm(toplevel, xm_name("browserMainForm"), NULL, 0);
    XtVaSetValues(main_form,
                  XmNmarginWidth, 0,
                  XmNmarginHeight, 0,
                  XmNfractionBase, 100,
                  NULL);
    XtManageChild(main_form);
    g_main_form = main_form;

    g_show_bookmarks_bar = config_read_int_map("ck-browser.conf", "show_bookmarks_bar", 1) != 0;
    g_show_status_bar = config_read_int_map("ck-browser.conf", "show_status_bar", 1) != 0;

    UiBuilder::MenuHandles menu_handles;
    Widget menu_bar = UiBuilder::createMenuBar(main_form, &menu_handles);
    g_bookmarks_menu = menu_handles.bookmarks_menu;
    g_menu_reopen_tab = menu_handles.file_reopen_tab;
    g_menu_view_bookmarks_bar = menu_handles.view_bookmarks_bar;
    g_menu_view_status_bar = menu_handles.view_status_bar;
    g_menu_view_fullscreen = menu_handles.view_fullscreen;
    if (g_menu_view_bookmarks_bar) {
        XmToggleButtonGadgetSetState(g_menu_view_bookmarks_bar, g_show_bookmarks_bar ? True : False, False);
    }
    if (g_menu_view_status_bar) {
        XmToggleButtonGadgetSetState(g_menu_view_status_bar, g_show_status_bar ? True : False, False);
    }

    UiBuilder::ToolbarHandles toolbar_handles;
    Widget toolbar = UiBuilder::createToolbar(main_form, menu_bar, &menu_handles, &toolbar_handles);
    g_toolbar_widget = toolbar;
    g_url_field = toolbar_handles.url_field;
    g_home_button = toolbar_handles.home_button;
    if (g_url_field) {
        const char *initial_value = g_homepage_url.empty() ? kInitialBrowserUrl : g_homepage_url.c_str();
        XmTextFieldSetString(g_url_field, const_cast<char *>(initial_value));
    }

    g_bookmarks_bar_frame = UiBuilder::createBookmarksBar(main_form, toolbar, &g_bookmarks_bar_row);

    UiBuilder::StatusBarHandles status_handles;
    Widget status_bar = UiBuilder::createStatusBar(main_form, &status_handles);
    g_status_bar_widget = status_bar;
    g_security_label = status_handles.security_label;
    ck_browser_dialogs_init(toplevel);
    ck_browser_dialogs_register_downloads_button(status_handles.downloads_button);
    ck_browser_history_init();
    ck_browser_attach_url_autocomplete(toplevel, g_url_field);

    UiBuilder::FindBarHandles find_handles;
    g_find_bar_frame = UiBuilder::createFindBar(main_form, status_bar, &find_handles);
    g_find_field = find_handles.text_field;
    g_find_match_case_toggle = find_handles.match_case_toggle;
    g_find_count_label = find_handles.count_label;

    UiBuilder::EmptyStateHandles empty_handles;
    g_empty_panel_frame = UiBuilder::createEmptyStatePanel(main_form,
                                                           g_show_bookmarks_bar ? g_bookmarks_bar_frame : toolbar,
                                                           status_bar,
                                                           &empty_handles);
    g_empty_info_label = empty_handles.info_label;
    g_empty_reopen_button = empty_handles.reopen_button;
    g_empty_quick_links_row = empty_handles.quick_links_row;

    Widget tab_stack = XmCreateTabStack(main_form, xm_name("browserTabStack"), NULL, 0);
    XtVaSetValues(tab_stack,
                  XmNtabMode, XmTABS_SCROLLED,
                  XmNtabArrowPlacement, XmTAB_ARROWS_ON_RIGHT,
                  XmNtabOverflowMenu, True,
                  XmNuniformTabSize, False,
                  XmNtopAttachment, XmATTACH_WIDGET,
                  XmNtopWidget, g_show_bookmarks_bar ? g_bookmarks_bar_frame : toolbar,
                  XmNbottomAttachment, XmATTACH_WIDGET,
                  XmNbottomWidget, status_bar,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNleftOffset, 16,
                  XmNrightOffset, 16,
                  XmNtopOffset, 8,
                  XmNbottomOffset, 8,
                  XmNmarginWidth, 0,
                  XmNmarginHeight, 0,
                  NULL);
    if (g_unicode_render_table) {
        XtVaSetValues(tab_stack, XmNfontList, g_unicode_render_table, NULL);
        Widget tb = find_tab_stack_tabbox(tab_stack);
        if (tb) {
            XtVaSetValues(tb, XmNfontList, g_unicode_render_table, NULL);
        }
    }
    XtManageChild(tab_stack);
    g_tab_stack = tab_stack;
    TabManager::instance().setTabStack(tab_stack);
    relayout_main_content_area();
    update_reopen_tab_controls();
    // Register tab selection handling after realize; some Motif builds don't
    // create callback lists/widgets until then.
    XtAddCallback(tab_stack, XmNresizeCallback, on_tab_stack_resize, NULL);
    // We still add a handler on the TabStack (best-effort) but finalize wiring in attach_tab_handlers_cb().
    long tab_mask = ButtonPressMask | ButtonReleaseMask | KeyPressMask | KeyReleaseMask;
    XtInsertEventHandler(tab_stack, tab_mask, False, on_tabbox_input, NULL, XtListHead);

    TabManager::instance().set_selection_handler(tab_selection_handler);

    if (g_session_data) {
        g_session_loaded = session_load(toplevel, g_session_data) ? true : false;
        if (g_session_loaded) {
            fprintf(stderr, "[ck-browser] session restored (Dt) id=%s\n",
                    g_session_data->session_id ? g_session_data->session_id : "(null)");
        }
    }

    if (g_session_loaded && g_session_data && session_data_get_int(g_session_data, "tab_count", 0) > 0) {
        restore_tabs_from_session_data(g_session_data);
    } else {
        const char *first_url = has_startup_url ? startup_url.c_str()
                                                : (g_homepage_url.empty() ? kInitialBrowserUrl : g_homepage_url.c_str());
        BrowserTab *tab_home = TabManager::instance().createTab(tab_stack, "tabWelcome", "Welcome", "Welcome", first_url);
        TabManager::instance().scheduleBrowserCreation(tab_home);
        XmTabStackSelectTab(tab_home->page, False);
        set_current_tab(tab_home);
    }

    Atom wm_delete = XmInternAtom(XtDisplay(toplevel), xm_name("WM_DELETE_WINDOW"), False);
    XmAddWMProtocolCallback(toplevel, wm_delete, wm_delete_cb, (XtPointer)app);
    XmActivateWMProtocol(toplevel, wm_delete);
    Atom wm_save = XmInternAtom(XtDisplay(toplevel), xm_name("WM_SAVE_YOURSELF"), False);
    XmAddWMProtocolCallback(toplevel, wm_save, wm_save_yourself_cb, NULL);
    XmActivateWMProtocol(toplevel, wm_save);
    XtAddCallback(toplevel, XmNresizeCallback, on_main_window_resize, NULL);

    XtRealizeWidget(toplevel);
    fprintf(stderr, "[ck-browser] XtRealizeWidget completed\n");
    XtAppAddTimeOut(app, 0, attach_tab_handlers_cb, NULL);
    XtAppAddTimeOut(app, 1000, bookmark_file_monitor_timer_cb, NULL);

    if (g_session_loaded && g_session_data) {
        session_apply_geometry(toplevel, g_session_data, "x", "y", "w", "h");
    }
    g_cef_initialized = true;
    fprintf(stderr, "[ck-browser] CEF initialized, refreshing bookmark icons\n");
    rebuild_bookmarks_menu_items();

    if (!preflight.private_mode && !preflight.force_new_window) {
        g_ipc_socket_path = ck_browser_ipc_default_socket_path();
        g_ipc_listen_fd = ck_browser_ipc_start_server(g_ipc_socket_path);
        if (g_ipc_listen_fd >= 0) {
            g_ipc_input_id = XtAppAddInput(app, g_ipc_listen_fd,
                                           (XtPointer)XtInputReadMask,
                                           on_ipc_input, NULL);
        }
    }

    XtAppMainLoop(app);
    if (g_ipc_input_id) {
        XtRemoveInput(g_ipc_input_id);
        g_ipc_input_id = 0;
    }
    if (g_ipc_listen_fd >= 0) {
        ck_browser_ipc_stop_server(g_ipc_listen_fd, g_ipc_socket_path);
        g_ipc_listen_fd = -1;
    }
    LOG_ENTER("main loop finished, beginning shutdown");
    if (!preflight.private_mode) {
        save_last_session_file("main loop exit");
    }
    LOG_ENTER("saved session; shutdown requested=%d pending=%d",
              g_shutdown_requested ? 1 : 0,
              g_shutdown_pending_browsers);
    TabManager::instance().setCurrentTab(nullptr);
    LOG_ENTER("freeing session data %p", (void *)g_session_data);
    session_data_free(g_session_data);
    g_session_data = NULL;
    TabManager::instance().clearTabs();
    return 0;
}
void update_security_controls(BrowserTab *tab);
void update_tab_security_status(BrowserTab *tab);
void focus_browser_area(BrowserTab *tab);
