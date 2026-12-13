#ifndef CK_BROWSER_BROWSER_UI_BRIDGE_H
#define CK_BROWSER_BROWSER_UI_BRIDGE_H

#include <X11/Xlib.h>
#include <Xm/Xm.h>
#include <include/cef_browser.h>
#include <include/cef_client.h>
#include <functional>
#include <string>

#include "url_utils.h"

struct BrowserTab;

// Bridge header that documents the UI helpers shared across modules.
extern const char *kInitialBrowserUrl;
char *xm_name(const char *name);
std::string load_homepage_file();
bool parse_startup_url_arg(int argc, char *argv[], std::string *out_url);

void on_tab_destroyed(Widget w, XtPointer client_data, XtPointer call_data);
void on_browser_resize(Widget w, XtPointer client_data, XtPointer call_data);
void on_browser_area_button_press(Widget w, XtPointer client_data, XEvent *event, Boolean *continue_to_dispatch);

void on_new_window(Widget, XtPointer, XtPointer);
void on_new_private_window(Widget, XtPointer, XtPointer);
void on_allow_blocked_popups(Widget, XtPointer, XtPointer);
void on_new_tab(Widget, XtPointer, XtPointer);
void on_reopen_closed_tab(Widget, XtPointer, XtPointer);
void on_close_tab(Widget, XtPointer, XtPointer);
void on_open_file_menu(Widget, XtPointer, XtPointer);
void on_save_page_menu(Widget, XtPointer, XtPointer);
void on_print_menu(Widget, XtPointer, XtPointer);
void on_print_pdf_menu(Widget, XtPointer, XtPointer);
void on_open_downloads_menu(Widget, XtPointer, XtPointer);
void on_security_status_activate(Widget, XtPointer, XtPointer);
void on_edit_cut(Widget, XtPointer, XtPointer);
void on_edit_copy(Widget, XtPointer, XtPointer);
void on_edit_paste(Widget, XtPointer, XtPointer);
void on_edit_select_all(Widget, XtPointer, XtPointer);
void on_copy_page_link(Widget, XtPointer, XtPointer);
void on_toggle_reader_mode(Widget, XtPointer, XtPointer);
void on_find_in_page_menu(Widget, XtPointer, XtPointer);
void on_find_text_changed(Widget, XtPointer, XtPointer);
void on_find_activate(Widget, XtPointer, XtPointer);
void on_find_key_press(Widget, XtPointer, XEvent *, Boolean *);
void on_find_next(Widget, XtPointer, XtPointer);
void on_find_prev(Widget, XtPointer, XtPointer);
void on_find_match_case(Widget, XtPointer, XtPointer);
void on_find_close(Widget, XtPointer, XtPointer);
void on_open_preferences_menu(Widget, XtPointer, XtPointer);
void on_open_cookie_inspector_menu(Widget, XtPointer, XtPointer);
void on_quick_tab_switcher(Widget, XtPointer, XtPointer);
void on_open_history_menu(Widget, XtPointer, XtPointer);
void on_toggle_bookmarks_bar(Widget, XtPointer, XtPointer);
void on_toggle_status_bar(Widget, XtPointer, XtPointer);
void on_toggle_fullscreen(Widget, XtPointer, XtPointer);
void on_view_page_source(Widget, XtPointer, XtPointer);
void on_view_devtools(Widget, XtPointer, XtPointer);
void on_help_view(Widget, XtPointer, XtPointer);
void on_help_about(Widget, XtPointer, XtPointer);
void on_back(Widget, XtPointer, XtPointer);
void on_forward(Widget, XtPointer, XtPointer);
void on_back_button_press(Widget, XtPointer, XEvent *, Boolean *);
void on_forward_button_press(Widget, XtPointer, XEvent *, Boolean *);
void on_reload(Widget, XtPointer, XtPointer);
void on_home(Widget, XtPointer, XtPointer);
void on_home_button_press(Widget, XtPointer, XEvent *, Boolean *);
void on_url_activate(Widget, XtPointer, XtPointer);
void on_url_focus(Widget, XtPointer, XtPointer);
void on_url_button_press(Widget, XtPointer, XEvent *, Boolean *);
void on_zoom_in(Widget, XtPointer, XtPointer);
void on_zoom_out(Widget, XtPointer, XtPointer);
void on_zoom_reset(Widget, XtPointer, XtPointer);
void on_menu_exit(Widget, XtPointer, XtPointer);
void on_enter_url(Widget, XtPointer, XtPointer);
void on_go_back_menu(Widget, XtPointer, XtPointer);
void on_go_forward_menu(Widget, XtPointer, XtPointer);
void on_reload_menu(Widget, XtPointer, XtPointer);
void on_restore_session(Widget, XtPointer, XtPointer);

void open_url_in_new_tab(const std::string &url, bool select);
void schedule_theme_color_request(BrowserTab *tab, int delay_ms);
void apply_tab_theme_colors(BrowserTab *tab, bool active);
void update_tab_security_status(BrowserTab *tab);
void update_security_controls(BrowserTab *tab);
void update_url_field_for_tab(BrowserTab *tab);
void update_tab_label(BrowserTab *tab, const char *title);
void update_all_tab_labels(const char *reason);
void focus_browser_area(BrowserTab *tab);
void browser_set_focus(BrowserTab *tab, bool focus);
bool is_tab_selected(const BrowserTab *tab);
void set_current_tab(BrowserTab *tab);
void set_status_label_text(const char *text);
void update_loading_progress_ui(BrowserTab *tab, double progress);
void set_window_fullscreen_state(bool fullscreen);
void update_find_result_ui(BrowserTab *tab, int count, int active_ordinal, bool final_update);
bool handle_browser_keyboard_shortcut(int windows_key_code, uint32_t modifiers);
BrowserTab *get_selected_tab();
BrowserTab *get_current_tab();
void select_tab_page(BrowserTab *tab);
void load_url_for_tab(BrowserTab *tab, const std::string &url);
void resize_devtools_to_area(BrowserTab *tab, const char *reason);
void schedule_tab_browser_creation(BrowserTab *tab);
int get_url_field_height();
Widget get_toplevel_widget();
Display *get_browser_display();
XmRenderTable ck_browser_unicode_render_table();
void ck_browser_apply_unicode_font(Widget widget);
void ck_browser_destroy_dialog_widget(Widget dialog_or_shell);
void ck_browser_destroy_dialog_cb(Widget w, XtPointer client_data, XtPointer call_data);
void ck_browser_configure_dialog(Widget dialog_form,
                                 Widget default_button,
                                 Widget cancel_button,
                                 XtCallbackProc wm_delete_cb = NULL,
                                 XtPointer wm_delete_data = NULL);
using SurfaceNewTabCallback = std::function<void(const std::string &url, bool select)>;
using SurfaceTabCallback = std::function<void(BrowserTab *tab)>;
void set_surface_new_tab_handler(SurfaceNewTabCallback handler);
void set_surface_tab_load_finished_handler(SurfaceTabCallback handler);
void notify_surface_new_tab_request(const std::string &url, bool select);
void notify_surface_tab_load_finished(BrowserTab *tab);

#endif // CK_BROWSER_BROWSER_UI_BRIDGE_H
