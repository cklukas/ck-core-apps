#include "bookmark_ui.h"

#include <Xm/CascadeBG.h>
#include <Xm/Form.h>
#include <Xm/Frame.h>
#include <Xm/LabelG.h>
#include <Xm/List.h>
#include <Xm/PushB.h>
#include <Xm/PushBG.h>
#include <Xm/RowColumn.h>
#include <Xm/ScrolledW.h>
#include <Xm/SeparatoG.h>
#include <Xm/TextF.h>
#include <Xm/ToggleB.h>

#include <include/cef_image.h>
#include <include/cef_values.h>

#include <cstdio>
#include <cstring>
#include <ctime>
#include <memory>
#include <set>
#include <string>
#include <sys/stat.h>
#include <vector>

#include "browser_app.h"
#include "browser_ui_bridge.h"
#include "tab_manager.h"
#include "ui_builder.h"
#include "url_utils.h"

namespace {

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
    Widget move_up_button = NULL;
    Widget move_down_button = NULL;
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

struct BookmarkUiState {
    XtAppContext app = NULL;
    Widget toplevel = NULL;
    Widget bookmarks_menu = NULL;
    Widget bookmarks_bar_frame = NULL;
    Widget bookmarks_bar_row = NULL;
    bool cef_ready = false;

    std::vector<Widget> bookmarks_bar_items;
    std::vector<Pixmap> bookmarks_bar_pixmaps;
    Widget bookmarks_bar_context_menu = NULL;
    BookmarkEntry *bookmarks_bar_context_entry = NULL;

    std::vector<Widget> bookmark_menu_items;
    std::vector<Widget> bookmark_group_cascade_widgets;
    std::vector<Widget> bookmark_group_submenu_widgets;
    std::vector<Widget> bookmark_group_separator_widgets;
    std::vector<Pixmap> bookmark_menu_icon_pixmaps;
    time_t bookmarks_file_mtime = 0;
    XtIntervalId file_monitor_timer_id = 0;
    std::set<BookmarkManagerContext *> live_manager_contexts;
};

BookmarkUiState g_state;

void bookmark_manager_clear_entry_widgets(BookmarkManagerContext *ctx);
void bookmark_manager_entry_activate_cb(Widget w, XtPointer client_data, XtPointer call_data);
void bookmark_manager_group_selection_cb(Widget w, XtPointer client_data, XtPointer call_data);
void update_bookmark_manager_group_controls(BookmarkManagerContext *ctx);
void bookmark_manager_refresh_group_list(BookmarkManagerContext *ctx, BookmarkGroup *preferred_group);
void on_bookmark_manager_open(Widget w, XtPointer client_data, XtPointer call_data);
void on_bookmark_manager_edit(Widget w, XtPointer client_data, XtPointer call_data);
void on_bookmark_manager_delete(Widget w, XtPointer client_data, XtPointer call_data);
void on_bookmark_manager_move_up(Widget w, XtPointer client_data, XtPointer call_data);
void on_bookmark_manager_move_down(Widget w, XtPointer client_data, XtPointer call_data);
void on_bookmark_manager_new_group(Widget w, XtPointer client_data, XtPointer call_data);
void bookmark_manager_new_group_confirm_cb(Widget button, XtPointer client_data, XtPointer call_data);
void bookmark_manager_new_group_cancel_cb(Widget button, XtPointer client_data, XtPointer call_data);
void on_bookmark_manager_rename_group(Widget w, XtPointer client_data, XtPointer call_data);
void bookmark_manager_rename_group_confirm_cb(Widget button, XtPointer client_data, XtPointer call_data);
void bookmark_manager_rename_group_cancel_cb(Widget button, XtPointer client_data, XtPointer call_data);
void on_bookmark_manager_delete_group(Widget w, XtPointer client_data, XtPointer call_data);
void bookmark_manager_delete_group_confirm_cb(Widget button, XtPointer client_data, XtPointer call_data);
void bookmark_manager_delete_group_cancel_cb(Widget button, XtPointer client_data, XtPointer call_data);
void on_bookmark_manager_cancel(Widget w, XtPointer client_data, XtPointer call_data);
void on_bookmark_manager_show_bookmarks(Widget w, XtPointer client_data, XtPointer call_data);
void collect_bookmark_groups(BookmarkGroup *group,
                             std::vector<BookmarkGroup *> &entries,
                             std::vector<std::string> &labels,
                             int depth);
void on_bookmark_menu_activate(Widget w, XtPointer client_data, XtPointer call_data);
void rebuild_bookmarks_bar_items();

time_t get_file_mtime(const char *path)
{
    if (!path || path[0] == '\0') return 0;
    struct stat st;
    if (stat(path, &st) == 0) {
        return st.st_mtime;
    }
    return 0;
}

void refresh_bookmarks_file_mtime()
{
    const char *path = get_bookmarks_file_path();
    if (!path || path[0] == '\0') {
        g_state.bookmarks_file_mtime = 0;
        return;
    }
    g_state.bookmarks_file_mtime = get_file_mtime(path);
}

void save_bookmarks_and_refresh_mtime()
{
    save_bookmarks_to_file();
    refresh_bookmarks_file_mtime();
}

void bookmark_file_monitor_timer_cb(XtPointer client_data, XtIntervalId *id)
{
    (void)client_data;
    (void)id;
    g_state.file_monitor_timer_id = 0;
    const char *path = get_bookmarks_file_path();
    if (path && path[0]) {
        time_t current = get_file_mtime(path);
        if (current == 0) {
            current = g_state.bookmarks_file_mtime;
        }
        if (current != g_state.bookmarks_file_mtime) {
            fprintf(stderr, "[ck-browser] bookmark monitor detected change (current=%ld prior=%ld)\n",
                    (long)current, (long)g_state.bookmarks_file_mtime);
            std::unique_ptr<BookmarkGroup> loaded = load_bookmarks_from_file();
            if (!loaded) {
                loaded = create_default_bookmark_tree();
            }
            if (loaded) {
                replace_bookmark_root(std::move(loaded));
                ck_browser_bookmark_ui_rebuild();
            }
            g_state.bookmarks_file_mtime = current;
        }
    } else if (g_state.bookmarks_file_mtime != 0) {
        g_state.bookmarks_file_mtime = 0;
        std::unique_ptr<BookmarkGroup> fallback = create_default_bookmark_tree();
        if (fallback) {
            replace_bookmark_root(std::move(fallback));
            ck_browser_bookmark_ui_rebuild();
        }
    }
    if (g_state.app) {
        g_state.file_monitor_timer_id = XtAppAddTimeOut(g_state.app, 1000, bookmark_file_monitor_timer_cb, NULL);
    }
}

bool bookmark_entry_set_icon_png(BookmarkEntry *entry, const unsigned char *png_data, size_t png_size)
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

void bookmark_entry_copy_icon_from_cache(BookmarkEntry *entry, const char *url)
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

Pixmap create_bookmark_icon_pixmap(BookmarkEntry *entry, int target_size, Pixel bg_pixel)
{
    if (!entry || target_size <= 0) {
        fprintf(stderr, "[ck-browser] create_bookmark_icon_pixmap skipped (entry=%p target=%d)\n",
                (void *)entry, target_size);
        return None;
    }
    if (entry->icon_raw.empty() && g_state.cef_ready && !entry->icon_png.empty()) {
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
    Display *display = get_browser_display();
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

void clear_bookmark_menu_icon_pixmaps()
{
    Display *display = get_browser_display();
    for (Pixmap pix : g_state.bookmark_menu_icon_pixmaps) {
        if (pix != None && display) {
            XFreePixmap(display, pix);
        }
    }
    g_state.bookmark_menu_icon_pixmaps.clear();
}

void clear_bookmark_group_submenus()
{
    for (Widget widget : g_state.bookmark_group_cascade_widgets) {
        if (widget) {
            XtDestroyWidget(widget);
        }
    }
    g_state.bookmark_group_cascade_widgets.clear();
    for (Widget widget : g_state.bookmark_group_submenu_widgets) {
        if (widget) {
            XtDestroyWidget(widget);
        }
    }
    g_state.bookmark_group_submenu_widgets.clear();
    for (Widget widget : g_state.bookmark_group_separator_widgets) {
        if (widget) {
            XtDestroyWidget(widget);
        }
    }
    g_state.bookmark_group_separator_widgets.clear();
}

Widget add_bookmark_menu_entry(Widget parent,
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
        g_state.bookmark_menu_icon_pixmaps.push_back(icon_pix);
    }
    Widget item = UiBuilder::create_menu_item(parent, name_buf, label.c_str(), icon_pix);
    ck_browser_apply_unicode_font(item);
    if (!item) return NULL;
    XtAddCallback(item, XmNactivateCallback, on_bookmark_menu_activate, entry);
    if (accel || accel_text) {
        UiBuilder::set_menu_accelerator(item, accel, accel_text);
    }
    g_state.bookmark_menu_items.push_back(item);
    return item;
}

void build_bookmark_group_menu_recursive(BookmarkGroup *group, Widget parent_menu, Pixel menu_bg)
{
    if (!group || !parent_menu) return;
    char submenu_name[64];
    char cascade_name[64];
    snprintf(submenu_name, sizeof(submenu_name), "bookmarkGroupPulldown%p", (void *)group);
    snprintf(cascade_name, sizeof(cascade_name), "bookmarkGroupCascade%p", (void *)group);
    Widget submenu = XmCreatePulldownMenu(parent_menu, submenu_name, NULL, 0);
    g_state.bookmark_group_submenu_widgets.push_back(submenu);
    std::string menu_label = group->name.empty() ? "Bookmarks" : group->name;
    XmString label_str = UiBuilder::make_string(menu_label.c_str());
    Widget cascade = XtVaCreateManagedWidget(
        cascade_name,
        xmCascadeButtonGadgetClass, parent_menu,
        XmNlabelString, label_str,
        XmNsubMenuId, submenu,
        NULL);
    XmStringFree(label_str);
    g_state.bookmark_group_cascade_widgets.push_back(cascade);
    for (const auto &entry : group->entries) {
        add_bookmark_menu_entry(submenu, entry.get(), menu_bg, NULL, NULL);
    }
    for (const auto &child : group->children) {
        build_bookmark_group_menu_recursive(child.get(), submenu, menu_bg);
    }
}

void create_bookmark_group_submenus(BookmarkGroup *root, Pixel menu_bg)
{
    if (!root || !g_state.bookmarks_menu) return;
    for (const auto &child : root->children) {
        build_bookmark_group_menu_recursive(child.get(), g_state.bookmarks_menu, menu_bg);
    }
}

void clear_bookmarks_bar_pixmaps()
{
    Display *display = get_browser_display();
    for (Pixmap pix : g_state.bookmarks_bar_pixmaps) {
        if (pix != None && display) {
            XFreePixmap(display, pix);
        }
    }
    g_state.bookmarks_bar_pixmaps.clear();
}

void on_bookmarks_bar_ctx_open_new_tab(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    if (g_state.bookmarks_bar_context_entry && !g_state.bookmarks_bar_context_entry->url.empty()) {
        open_url_in_new_tab(g_state.bookmarks_bar_context_entry->url, true);
    }
}

void on_bookmarks_bar_ctx_edit(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    if (!g_state.bookmarks_bar_context_entry) return;
    BookmarkGroup *root = ensure_bookmark_groups();
    BookmarkGroup *parent = find_bookmark_parent_group(root, g_state.bookmarks_bar_context_entry);
    ck_browser_show_add_bookmark_dialog(get_selected_tab(), g_state.bookmarks_bar_context_entry, parent);
}

void on_bookmarks_bar_ctx_remove_from_bar(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    if (!g_state.bookmarks_bar_context_entry) return;
    g_state.bookmarks_bar_context_entry->show_in_menu = false;
    save_bookmarks_and_refresh_mtime();
    ck_browser_bookmark_ui_rebuild();
}

void on_bookmarks_bar_ctx_delete(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    if (!g_state.bookmarks_bar_context_entry) return;
    BookmarkGroup *root = ensure_bookmark_groups();
    BookmarkGroup *parent = find_bookmark_parent_group(root, g_state.bookmarks_bar_context_entry);
    if (parent) {
        detach_bookmark_entry_from_group(parent, g_state.bookmarks_bar_context_entry);
        g_state.bookmarks_bar_context_entry = NULL;
        save_bookmarks_and_refresh_mtime();
        ck_browser_bookmark_ui_rebuild();
    }
}

void ensure_bookmarks_bar_context_menu()
{
    if (g_state.bookmarks_bar_context_menu || !g_state.bookmarks_bar_frame) return;
    g_state.bookmarks_bar_context_menu =
        XmCreatePopupMenu(g_state.bookmarks_bar_frame, xm_name("bookmarksBarContextMenu"), NULL, 0);
    Widget open_tab = UiBuilder::create_menu_item(g_state.bookmarks_bar_context_menu, "bmBarCtxOpenTab", "Open in New Tab");
    Widget edit_item = UiBuilder::create_menu_item(g_state.bookmarks_bar_context_menu, "bmBarCtxEdit", "Edit Bookmark...");
    Widget remove_bar = UiBuilder::create_menu_item(g_state.bookmarks_bar_context_menu, "bmBarCtxRemoveBar", "Remove from Bookmarks Bar");
    XtVaCreateManagedWidget("bmBarCtxSep", xmSeparatorGadgetClass, g_state.bookmarks_bar_context_menu, NULL);
    Widget delete_item = UiBuilder::create_menu_item(g_state.bookmarks_bar_context_menu, "bmBarCtxDelete", "Delete Bookmark");
    XtAddCallback(open_tab, XmNactivateCallback, on_bookmarks_bar_ctx_open_new_tab, NULL);
    XtAddCallback(edit_item, XmNactivateCallback, on_bookmarks_bar_ctx_edit, NULL);
    XtAddCallback(remove_bar, XmNactivateCallback, on_bookmarks_bar_ctx_remove_from_bar, NULL);
    XtAddCallback(delete_item, XmNactivateCallback, on_bookmarks_bar_ctx_delete, NULL);
}

void on_bookmarks_bar_button_press(Widget w, XtPointer client_data, XEvent *event, Boolean *continue_to_dispatch)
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
        if (g_state.bookmarks_bar_context_menu) {
            g_state.bookmarks_bar_context_entry = entry;
            XmMenuPosition(g_state.bookmarks_bar_context_menu, bev);
            XtManageChild(g_state.bookmarks_bar_context_menu);
            if (continue_to_dispatch) *continue_to_dispatch = False;
        }
    }
}

void populate_bookmarks_bar_folder_menu(Widget menu, BookmarkGroup *group, Pixel bg_pixel)
{
    if (!menu || !group) return;
    bool added = false;
    for (const auto &entry_ptr : group->entries) {
        BookmarkEntry *entry = entry_ptr.get();
        if (!entry) continue;
        std::string label = entry->name.empty() ? entry->url : entry->name;
        if (label.size() > 36) label = label.substr(0, 33) + "...";
        XmString xm_label = UiBuilder::make_string(label.c_str());
        Widget item = XtVaCreateManagedWidget("bmBarFolderEntry",
                                              xmPushButtonWidgetClass, menu,
                                              XmNlabelString, xm_label,
                                              NULL);
        XmStringFree(xm_label);
        Pixmap pix = create_bookmark_icon_pixmap(entry, 16, bg_pixel);
        if (pix != None) {
            XtVaSetValues(item, XmNlabelType, XmPIXMAP_AND_STRING, XmNlabelPixmap, pix, NULL);
            g_state.bookmarks_bar_pixmaps.push_back(pix);
        }
        XtAddCallback(item, XmNactivateCallback, on_bookmark_menu_activate, entry);
        added = true;
    }
    for (const auto &child_ptr : group->children) {
        BookmarkGroup *child = child_ptr.get();
        if (!child) continue;
        Widget sub = XmCreatePulldownMenu(menu, xm_name("bmBarSubFolder"), NULL, 0);
        XmString xm_name_str = UiBuilder::make_string(child->name.empty() ? "Folder" : child->name.c_str());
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
        XmString empty_xm = UiBuilder::make_string("(Empty)");
        Widget item = XtVaCreateManagedWidget("bmBarFolderEmpty",
                                              xmPushButtonGadgetClass, menu,
                                              XmNlabelString, empty_xm,
                                              XmNsensitive, False,
                                              NULL);
        XmStringFree(empty_xm);
        (void)item;
    }
}

void on_bookmarks_bar_folder_click(Widget w, XtPointer client_data, XtPointer call_data)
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

void rebuild_bookmarks_bar_items()
{
    if (!g_state.bookmarks_bar_row) return;
    for (Widget item : g_state.bookmarks_bar_items) {
        if (item) {
            XtDestroyWidget(item);
        }
    }
    g_state.bookmarks_bar_items.clear();
    clear_bookmarks_bar_pixmaps();

    BookmarkGroup *root = ensure_bookmark_groups();
    if (!root) return;

    Pixel bar_bg = 0;
    XtVaGetValues(g_state.bookmarks_bar_row, XmNbackground, &bar_bg, NULL);

    std::vector<BookmarkEntry *> favorites;
    collect_bookmark_menu_entries(root, favorites);

    const size_t kMaxDirectButtons = 12;
    size_t shown_buttons = 0;

    for (BookmarkEntry *entry : favorites) {
        if (!entry) continue;
        if (shown_buttons >= kMaxDirectButtons) break;
        std::string label = entry->name.empty() ? entry->url : entry->name;
        if (label.size() > 22) label = label.substr(0, 19) + "...";
        XmString xm_label = UiBuilder::make_string(label.c_str());
        Widget btn = XtVaCreateManagedWidget("bmBarItem",
                                             xmPushButtonWidgetClass,
                                             g_state.bookmarks_bar_row,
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
            g_state.bookmarks_bar_pixmaps.push_back(pix);
        }
        XtAddCallback(btn, XmNactivateCallback, on_bookmark_menu_activate, entry);
        XtAddEventHandler(btn, ButtonPressMask, False, on_bookmarks_bar_button_press, entry);
        g_state.bookmarks_bar_items.push_back(btn);
        shown_buttons++;
    }

    for (const auto &group_ptr : root->children) {
        BookmarkGroup *grp = group_ptr.get();
        if (!grp) continue;
        std::string label = (grp->name.empty() ? "Folder" : grp->name) + " v";
        XmString xm_label = UiBuilder::make_string(label.c_str());
        Widget btn = XtVaCreateManagedWidget("bmBarFolderBtn",
                                             xmPushButtonWidgetClass,
                                             g_state.bookmarks_bar_row,
                                             XmNlabelString, xm_label,
                                             XmNmarginWidth, 6,
                                             XmNmarginHeight, 2,
                                             XmNshadowThickness, 1,
                                             NULL);
        ck_browser_apply_unicode_font(btn);
        XmStringFree(xm_label);
        Widget popup = XmCreatePopupMenu(g_state.bookmarks_bar_row, xm_name("bmBarFolderPopup"), NULL, 0);
        populate_bookmarks_bar_folder_menu(popup, grp, bar_bg);
        XtAddCallback(btn, XmNactivateCallback, on_bookmarks_bar_folder_click, popup);
        g_state.bookmarks_bar_items.push_back(btn);
        g_state.bookmarks_bar_items.push_back(popup);
    }

    if (favorites.size() > kMaxDirectButtons) {
        XmString more_xm = UiBuilder::make_string(">>");
        Widget more_btn = XtVaCreateManagedWidget("bmBarOverflowBtn",
                                                  xmPushButtonWidgetClass,
                                                  g_state.bookmarks_bar_row,
                                                  XmNlabelString, more_xm,
                                                  XmNmarginWidth, 6,
                                                  XmNmarginHeight, 2,
                                                  XmNshadowThickness, 1,
                                                  NULL);
        XmStringFree(more_xm);
        Widget overflow_popup = XmCreatePopupMenu(g_state.bookmarks_bar_row, xm_name("bmBarOverflowPopup"), NULL, 0);
        for (size_t i = kMaxDirectButtons; i < favorites.size(); ++i) {
            BookmarkEntry *entry = favorites[i];
            if (!entry) continue;
            std::string label = entry->name.empty() ? entry->url : entry->name;
            if (label.size() > 36) label = label.substr(0, 33) + "...";
            XmString xm_label = UiBuilder::make_string(label.c_str());
            Widget item = XtVaCreateManagedWidget("bmBarOverflowItem",
                                                  xmPushButtonWidgetClass, overflow_popup,
                                                  XmNlabelString, xm_label,
                                                  NULL);
            ck_browser_apply_unicode_font(item);
            XmStringFree(xm_label);
            XtAddCallback(item, XmNactivateCallback, on_bookmark_menu_activate, entry);
        }
        XtAddCallback(more_btn, XmNactivateCallback, on_bookmarks_bar_folder_click, overflow_popup);
        g_state.bookmarks_bar_items.push_back(more_btn);
        g_state.bookmarks_bar_items.push_back(overflow_popup);
    }

    if (favorites.empty() && root->children.empty()) {
        XmString hint = UiBuilder::make_string("Bookmarks Bar (Use Bookmarks -> Add Page... or Bookmark button to pin sites)");
        Widget lbl = XtVaCreateManagedWidget("bmBarEmptyHint",
                                             xmLabelGadgetClass,
                                             g_state.bookmarks_bar_row,
                                             XmNlabelString, hint,
                                             NULL);
        XmStringFree(hint);
        g_state.bookmarks_bar_items.push_back(lbl);
    }
}

void collect_bookmark_groups(BookmarkGroup *group,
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

void close_bookmark_manager_dialog(BookmarkManagerContext *ctx)
{
    if (!ctx) return;
    g_state.live_manager_contexts.erase(ctx);
    bookmark_manager_clear_entry_widgets(ctx);
    if (ctx->dialog) {
        ck_browser_destroy_dialog_widget(ctx->dialog);
    }
    delete ctx;
}

void bookmark_manager_free_entry_pixmaps(BookmarkManagerContext *ctx)
{
    if (!ctx) return;
    Display *display = NULL;
    if (ctx->bookmark_list) {
        display = XtDisplay(ctx->bookmark_list);
    } else if (g_state.toplevel) {
        display = XtDisplay(g_state.toplevel);
    }
    for (Pixmap pix : ctx->bookmark_entry_pixmaps) {
        if (pix != None && display) {
            XFreePixmap(display, pix);
        }
    }
    ctx->bookmark_entry_pixmaps.clear();
}

void bookmark_manager_clear_entry_widgets(BookmarkManagerContext *ctx)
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
    if (ctx->move_up_button) {
        XtSetSensitive(ctx->move_up_button, False);
    }
    if (ctx->move_down_button) {
        XtSetSensitive(ctx->move_down_button, False);
    }
}

void update_bookmark_manager_move_buttons(BookmarkManagerContext *ctx)
{
    if (!ctx) return;
    Boolean can_up = False;
    Boolean can_down = False;
    if (ctx->selected_entry && !ctx->entry_items.empty()) {
        for (size_t i = 0; i < ctx->entry_items.size(); ++i) {
            if (ctx->entry_items[i] == ctx->selected_entry) {
                can_up = (i > 0) ? True : False;
                can_down = (i + 1 < ctx->entry_items.size()) ? True : False;
                break;
            }
        }
    }
    if (ctx->move_up_button) {
        XtSetSensitive(ctx->move_up_button, can_up);
    }
    if (ctx->move_down_button) {
        XtSetSensitive(ctx->move_down_button, can_down);
    }
}

void bookmark_manager_entry_activate_cb(Widget w, XtPointer client_data, XtPointer call_data)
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
    update_bookmark_manager_move_buttons(ctx);
}

void bookmark_manager_update_entry_list(BookmarkManagerContext *ctx, BookmarkEntry *preferred_entry = NULL)
{
    if (!ctx || !ctx->bookmark_list) return;
    bookmark_manager_clear_entry_widgets(ctx);
    if (!ctx->selected_group) return;
    Pixel bg = 0;
    XtVaGetValues(ctx->bookmark_list, XmNbackground, &bg, NULL);
    Widget preferred_widget = NULL;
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
        Widget item = UiBuilder::create_menu_item(ctx->bookmark_list, item_name, label.c_str(), icon_pix);
        ck_browser_apply_unicode_font(item);
        XtVaSetValues(item,
                      XmNalignment, XmALIGNMENT_BEGINNING,
                      XmNuserData, entry.get(),
                      NULL);
        XtAddCallback(item, XmNactivateCallback, bookmark_manager_entry_activate_cb, ctx);
        ctx->bookmark_entry_widgets.push_back(item);
        ctx->entry_items.push_back(entry.get());
        if (preferred_entry && entry.get() == preferred_entry) {
            preferred_widget = item;
        }
    }
    Widget target = preferred_widget ? preferred_widget
                                     : (!ctx->bookmark_entry_widgets.empty() ? ctx->bookmark_entry_widgets[0] : NULL);
    if (target) {
        bookmark_manager_entry_activate_cb(target, ctx, NULL);
    }
}

void bookmark_manager_group_selection_cb(Widget w, XtPointer client_data, XtPointer call_data)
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

void update_bookmark_manager_group_controls(BookmarkManagerContext *ctx)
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

void bookmark_manager_refresh_group_list(BookmarkManagerContext *ctx, BookmarkGroup *preferred_group)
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
        XmString xm_label = UiBuilder::make_string(labels[i].c_str());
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

void on_bookmark_manager_open(Widget w, XtPointer client_data, XtPointer call_data)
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

void on_bookmark_manager_edit(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    BookmarkManagerContext *ctx = (BookmarkManagerContext *)client_data;
    if (!ctx || !ctx->selected_entry) return;
    BookmarkEntry *entry = ctx->selected_entry;
    BookmarkGroup *group = ctx->selected_group ? ctx->selected_group : ensure_bookmark_groups();
    close_bookmark_manager_dialog(ctx);
    ck_browser_show_add_bookmark_dialog(get_selected_tab(), entry, group);
}

void on_bookmark_manager_new_group(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    BookmarkManagerContext *ctx = (BookmarkManagerContext *)client_data;
    Widget toplevel = g_state.toplevel ? g_state.toplevel : get_toplevel_widget();
    if (!ctx || !toplevel) return;
    Widget dialog = XmCreateFormDialog(toplevel, xm_name("bookmarkManagerNewFolderDialog"), NULL, 0);
    XmString title = UiBuilder::make_string("New Bookmark Folder");
    XtVaSetValues(dialog,
                  XmNtitle, "New Bookmark Folder",
                  XmNdialogTitle, title,
                  XmNautoUnmanage, False,
                  XmNmarginWidth, 12,
                  XmNmarginHeight, 12,
                  NULL);
    XmStringFree(title);

    XmString label_text = UiBuilder::make_string("Folder name:");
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

    XmString ok_label = UiBuilder::make_string("Create");
    Widget ok_button = XmCreatePushButtonGadget(button_row, xm_name("bookmarkManagerNewFolderOk"), NULL, 0);
    XtVaSetValues(ok_button, XmNlabelString, ok_label, NULL);
    XmStringFree(ok_label);
    XtAddCallback(ok_button, XmNactivateCallback, bookmark_manager_new_group_confirm_cb, data);
    XtManageChild(ok_button);

    XmString cancel_label = UiBuilder::make_string("Cancel");
    Widget cancel_button = XmCreatePushButtonGadget(button_row, xm_name("bookmarkManagerNewFolderCancel"), NULL, 0);
    XtVaSetValues(cancel_button, XmNlabelString, cancel_label, NULL);
    XmStringFree(cancel_label);
    XtAddCallback(cancel_button, XmNactivateCallback, bookmark_manager_new_group_cancel_cb, data);
    XtManageChild(cancel_button);

    ck_browser_configure_dialog(dialog, ok_button, cancel_button, bookmark_manager_new_group_cancel_cb, data);
    XtManageChild(dialog);
}

void bookmark_manager_new_group_confirm_cb(Widget button, XtPointer client_data, XtPointer call_data)
{
    (void)button;
    (void)call_data;
    BookmarkManagerNewGroupDialogData *data = (BookmarkManagerNewGroupDialogData *)client_data;
    if (!data) return;
    if (data->ctx && g_state.live_manager_contexts.count(data->ctx) > 0 && data->text_field) {
        char *value = XmTextFieldGetString(data->text_field);
        std::string name = value ? value : "";
        if (value) XtFree(value);
        if (!name.empty()) {
            BookmarkGroup *parent = data->ctx->selected_group ? data->ctx->selected_group : ensure_bookmark_groups();
            BookmarkGroup *new_group = add_bookmark_group(parent, name.c_str());
            BookmarkGroup *selected = new_group ? new_group : parent;
            set_selected_bookmark_group(selected);
            fprintf(stderr,
                    "[ck-browser] bookmark manager created new group name='%s' parent='%s'\n",
                    name.c_str(),
                    parent ? parent->name.c_str() : "(root)");
            ck_browser_bookmark_ui_rebuild();
            save_bookmarks_and_refresh_mtime();
            bookmark_manager_refresh_group_list(data->ctx, selected);
        }
    }
    if (data->dialog) {
        ck_browser_destroy_dialog_widget(data->dialog);
    }
    delete data;
}

void bookmark_manager_new_group_cancel_cb(Widget button, XtPointer client_data, XtPointer call_data)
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

void on_bookmark_manager_delete(Widget w, XtPointer client_data, XtPointer call_data)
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
    ck_browser_bookmark_ui_rebuild();
    save_bookmarks_and_refresh_mtime();
}

void on_bookmark_manager_move_up(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    BookmarkManagerContext *ctx = (BookmarkManagerContext *)client_data;
    if (!ctx || !ctx->selected_group || !ctx->selected_entry) return;
    BookmarkEntry *kept = ctx->selected_entry;
    if (!move_bookmark_entry_up(ctx->selected_group, kept)) return;
    bookmark_manager_update_entry_list(ctx, kept);
    ck_browser_bookmark_ui_rebuild();
    save_bookmarks_and_refresh_mtime();
}

void on_bookmark_manager_move_down(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    BookmarkManagerContext *ctx = (BookmarkManagerContext *)client_data;
    if (!ctx || !ctx->selected_group || !ctx->selected_entry) return;
    BookmarkEntry *kept = ctx->selected_entry;
    if (!move_bookmark_entry_down(ctx->selected_group, kept)) return;
    bookmark_manager_update_entry_list(ctx, kept);
    ck_browser_bookmark_ui_rebuild();
    save_bookmarks_and_refresh_mtime();
}

void on_bookmark_manager_rename_group(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    BookmarkManagerContext *ctx = (BookmarkManagerContext *)client_data;
    BookmarkGroup *root = get_bookmark_root();
    Widget toplevel = g_state.toplevel ? g_state.toplevel : get_toplevel_widget();
    if (!ctx || !toplevel || !ctx->selected_group || ctx->selected_group == root) return;
    BookmarkManagerRenameGroupDialogData *data = new BookmarkManagerRenameGroupDialogData();
    data->ctx = ctx;
    data->group = ctx->selected_group;
    Widget dialog = XmCreateFormDialog(toplevel, xm_name("bookmarkManagerRenameFolderDialog"), NULL, 0);
    XmString title = UiBuilder::make_string("Rename Bookmark Folder");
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

    XmString label_text = UiBuilder::make_string("Folder Name:");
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

    XmString rename_label = UiBuilder::make_string("Rename");
    Widget rename_button = XmCreatePushButtonGadget(button_row, xm_name("bookmarkManagerRenameConfirm"), NULL, 0);
    XtVaSetValues(rename_button, XmNlabelString, rename_label, NULL);
    XmStringFree(rename_label);
    XtAddCallback(rename_button, XmNactivateCallback, bookmark_manager_rename_group_confirm_cb, data);
    XtManageChild(rename_button);

    XmString cancel_label = UiBuilder::make_string("Cancel");
    Widget cancel_button = XmCreatePushButtonGadget(button_row, xm_name("bookmarkManagerRenameCancel"), NULL, 0);
    XtVaSetValues(cancel_button, XmNlabelString, cancel_label, NULL);
    XmStringFree(cancel_label);
    XtAddCallback(cancel_button, XmNactivateCallback, bookmark_manager_rename_group_cancel_cb, data);
    XtManageChild(cancel_button);

    ck_browser_configure_dialog(dialog, rename_button, cancel_button, bookmark_manager_rename_group_cancel_cb, data);
    XtManageChild(dialog);
}

void bookmark_manager_rename_group_confirm_cb(Widget button, XtPointer client_data, XtPointer call_data)
{
    (void)button;
    (void)call_data;
    BookmarkManagerRenameGroupDialogData *data = (BookmarkManagerRenameGroupDialogData *)client_data;
    if (!data) return;
    if (data->ctx && g_state.live_manager_contexts.count(data->ctx) > 0 && data->group) {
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
            ck_browser_bookmark_ui_rebuild();
            save_bookmarks_and_refresh_mtime();
            bookmark_manager_refresh_group_list(data->ctx, data->group);
        }
    }
    if (data->dialog) {
        ck_browser_destroy_dialog_widget(data->dialog);
    }
    delete data;
}

void bookmark_manager_rename_group_cancel_cb(Widget button, XtPointer client_data, XtPointer call_data)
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

void bookmark_manager_populate_move_target_list(BookmarkManagerDeleteGroupDialogData *data,
                                                BookmarkGroup *group,
                                                int depth)
{
    if (!data || !group) return;
    if (is_group_descendant_or_same(group, data->group)) return;
    std::string indent(depth * 2, ' ');
    std::string label = indent + (group->name.empty() ? "Bookmarks" : group->name);
    XmString xm_label = UiBuilder::make_string(label.c_str());
    XmListAddItemUnselected(data->move_target_list, xm_label, (int)data->target_entries.size() + 1);
    XmStringFree(xm_label);
    data->target_entries.push_back(group);
    for (const auto &child : group->children) {
        bookmark_manager_populate_move_target_list(data, child.get(), depth + 1);
    }
}

void bookmark_manager_delete_group_toggle_cb(Widget widget, XtPointer client_data, XtPointer call_data)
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

void bookmark_manager_delete_group_target_selection_cb(Widget widget, XtPointer client_data, XtPointer call_data)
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

void bookmark_manager_delete_group_confirm_cb(Widget button, XtPointer client_data, XtPointer call_data)
{
    (void)button;
    (void)call_data;
    BookmarkManagerDeleteGroupDialogData *data = (BookmarkManagerDeleteGroupDialogData *)client_data;
    if (!data) return;
    BookmarkGroup *group = data->group;
    BookmarkGroup *root = ensure_bookmark_groups();
    BookmarkGroup *parent = (root && group) ? find_parent_group(root, group) : NULL;
    if (data->ctx && g_state.live_manager_contexts.count(data->ctx) > 0 && parent) {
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
        std::string deleted_name = group->name.empty() ? "(unnamed)" : group->name;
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
                deleted_name.c_str());
        ck_browser_bookmark_ui_rebuild();
        save_bookmarks_and_refresh_mtime();
        bookmark_manager_refresh_group_list(data->ctx, new_selected);
    }
    if (data->dialog) {
        ck_browser_destroy_dialog_widget(data->dialog);
    }
    delete data;
}

void bookmark_manager_delete_group_cancel_cb(Widget button, XtPointer client_data, XtPointer call_data)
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

void on_bookmark_manager_delete_group(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    BookmarkManagerContext *ctx = (BookmarkManagerContext *)client_data;
    BookmarkGroup *root = ensure_bookmark_groups();
    Widget toplevel = g_state.toplevel ? g_state.toplevel : get_toplevel_widget();
    if (!ctx || !toplevel || !ctx->selected_group || ctx->selected_group == root) return;
    BookmarkManagerDeleteGroupDialogData *data = new BookmarkManagerDeleteGroupDialogData();
    data->ctx = ctx;
    data->group = ctx->selected_group;
    Widget dialog = XmCreateFormDialog(toplevel, xm_name("bookmarkManagerDeleteFolderDialog"), NULL, 0);
    XmString title = UiBuilder::make_string("Delete Bookmark Folder");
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
    XmString prompt_str = UiBuilder::make_string(prompt.c_str());
    Widget prompt_label = XmCreateLabelGadget(column, xm_name("bookmarkManagerDeletePrompt"), NULL, 0);
    XtVaSetValues(prompt_label,
                  XmNlabelString, prompt_str,
                  XmNalignment, XmALIGNMENT_BEGINNING,
                  NULL);
    XmStringFree(prompt_str);
    XtManageChild(prompt_label);

    Widget radio_box = XmCreateRadioBox(column, xm_name("bookmarkManagerDeleteRadio"), NULL, 0);
    XtManageChild(radio_box);

    XmString delete_label = UiBuilder::make_string("Delete folder and all bookmarks");
    Widget delete_toggle = XmCreateToggleButton(radio_box, xm_name("bookmarkManagerDeleteOption"), NULL, 0);
    XtVaSetValues(delete_toggle,
                  XmNlabelString, delete_label,
                  XmNset, True,
                  NULL);
    XmStringFree(delete_label);
    XtAddCallback(delete_toggle, XmNvalueChangedCallback, bookmark_manager_delete_group_toggle_cb, data);
    data->delete_option = delete_toggle;
    XtManageChild(delete_toggle);

    XmString move_label = UiBuilder::make_string("Move bookmarks to another folder");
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

    XmString confirm_label = UiBuilder::make_string("Delete");
    Widget confirm_button = XmCreatePushButtonGadget(button_row, xm_name("bookmarkManagerDeleteConfirm"), NULL, 0);
    XtVaSetValues(confirm_button, XmNlabelString, confirm_label, NULL);
    XmStringFree(confirm_label);
    XtAddCallback(confirm_button, XmNactivateCallback, bookmark_manager_delete_group_confirm_cb, data);
    XtManageChild(confirm_button);

    XmString cancel_label = UiBuilder::make_string("Cancel");
    Widget cancel_button = XmCreatePushButtonGadget(button_row, xm_name("bookmarkManagerDeleteCancel"), NULL, 0);
    XtVaSetValues(cancel_button, XmNlabelString, cancel_label, NULL);
    XmStringFree(cancel_label);
    XtAddCallback(cancel_button, XmNactivateCallback, bookmark_manager_delete_group_cancel_cb, data);
    XtManageChild(cancel_button);

    ck_browser_configure_dialog(dialog, confirm_button, cancel_button, bookmark_manager_delete_group_cancel_cb, data);
    XtManageChild(dialog);
}

void on_bookmark_manager_cancel(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    BookmarkManagerContext *ctx = (BookmarkManagerContext *)client_data;
    close_bookmark_manager_dialog(ctx);
}

void on_bookmark_manager_show_bookmarks(Widget w, XtPointer client_data, XtPointer call_data)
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
    open_url_in_new_tab(url, true);
}

void bookmark_dialog_populate_group_list(BookmarkDialogContext *ctx, Widget list, BookmarkGroup *group, int depth)
{
    if (!ctx || !list || !group) return;
    std::string indent(depth * 2, ' ');
    std::string label = indent + (group->name.empty() ? "Bookmarks" : group->name);
    XmString xm_label = UiBuilder::make_string(label.c_str());
    XmListAddItemUnselected(list, xm_label, (int)ctx->group_entries.size() + 1);
    XmStringFree(xm_label);
    ctx->group_entries.push_back(group);
    for (const auto &child : group->children) {
        bookmark_dialog_populate_group_list(ctx, list, child.get(), depth + 1);
    }
}

void bookmark_dialog_group_list_selection_cb(Widget w, XtPointer client_data, XtPointer call_data)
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

void on_bookmark_menu_activate(Widget w, XtPointer client_data, XtPointer call_data)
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

void on_bookmark_dialog_cancel(Widget w, XtPointer client_data, XtPointer call_data)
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

void on_bookmark_dialog_save(Widget w, XtPointer client_data, XtPointer call_data)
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
    if (!ctx->editing_entry && tab && !tab->favicon_url.empty()) {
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
    ck_browser_bookmark_ui_rebuild();
    save_bookmarks_and_refresh_mtime();
}

} // namespace

void ck_browser_bookmark_ui_init(XtAppContext app,
                                 Widget toplevel,
                                 Widget bookmarks_menu,
                                 Widget bookmarks_bar_frame,
                                 Widget bookmarks_bar_row)
{
    g_state.app = app;
    g_state.toplevel = toplevel;
    g_state.bookmarks_menu = bookmarks_menu;
    g_state.bookmarks_bar_frame = bookmarks_bar_frame;
    g_state.bookmarks_bar_row = bookmarks_bar_row;
    refresh_bookmarks_file_mtime();
}

void ck_browser_bookmark_ui_set_cef_ready(bool ready)
{
    g_state.cef_ready = ready;
}

void ck_browser_bookmark_ui_start_file_monitor()
{
    if (g_state.app && g_state.file_monitor_timer_id == 0) {
        g_state.file_monitor_timer_id = XtAppAddTimeOut(g_state.app, 1000, bookmark_file_monitor_timer_cb, NULL);
    }
}

void ck_browser_bookmark_ui_shutdown()
{
    if (g_state.file_monitor_timer_id != 0) {
        XtRemoveTimeOut(g_state.file_monitor_timer_id);
        g_state.file_monitor_timer_id = 0;
    }
    g_state.bookmarks_bar_context_entry = NULL;
    clear_bookmark_menu_icon_pixmaps();
    clear_bookmarks_bar_pixmaps();
    g_state.live_manager_contexts.clear();
}

void ck_browser_bookmark_ui_rebuild()
{
    g_state.bookmarks_bar_context_entry = NULL;
    if (!g_state.bookmarks_menu) return;
    for (Widget item : g_state.bookmark_menu_items) {
        if (item) {
            XtDestroyWidget(item);
        }
    }
    g_state.bookmark_menu_items.clear();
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
    if (g_state.bookmarks_menu) {
        XtVaGetValues(g_state.bookmarks_menu, XmNbackground, &menu_bg, NULL);
    } else if (g_state.toplevel) {
        XtVaGetValues(g_state.toplevel, XmNbackground, &menu_bg, NULL);
    }
    create_bookmark_group_submenus(root, menu_bg);
    if (!root->children.empty()) {
        Widget separator = XmCreateSeparatorGadget(g_state.bookmarks_menu, xm_name("bookmarkGroupSeparator"), NULL, 0);
        if (separator) {
            XtManageChild(separator);
            g_state.bookmark_group_separator_widgets.push_back(separator);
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
        add_bookmark_menu_entry(g_state.bookmarks_menu, entry, menu_bg, accel, accel_text);
    }
    rebuild_bookmarks_bar_items();
    TabManager::instance().updateBookmarkStar(get_selected_tab());
}

void ck_browser_show_bookmark_manager_dialog()
{
    Widget toplevel = g_state.toplevel ? g_state.toplevel : get_toplevel_widget();
    if (!toplevel) return;
    BookmarkGroup *root = ensure_bookmark_groups();
    if (!root) return;
    BookmarkManagerContext *ctx = new BookmarkManagerContext();
    g_state.live_manager_contexts.insert(ctx);
    Widget dialog = XmCreateFormDialog(toplevel, xm_name("bookmarkManagerDialog"), NULL, 0);
    XmString manager_title = UiBuilder::make_string("Bookmark Manager");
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

    XmString new_label = UiBuilder::make_string("New Folder");
    Widget new_button = XmCreatePushButtonGadget(button_row, xm_name("bookmarkManagerNewFolder"), NULL, 0);
    XtVaSetValues(new_button, XmNlabelString, new_label, NULL);
    XmStringFree(new_label);
    XtAddCallback(new_button, XmNactivateCallback, on_bookmark_manager_new_group, ctx);
    XtManageChild(new_button);

    XmString rename_label = UiBuilder::make_string("Rename Folder");
    Widget rename_button = XmCreatePushButtonGadget(button_row, xm_name("bookmarkManagerRenameFolder"), NULL, 0);
    XtVaSetValues(rename_button, XmNlabelString, rename_label, NULL);
    XmStringFree(rename_label);
    XtSetSensitive(rename_button, False);
    XtAddCallback(rename_button, XmNactivateCallback, on_bookmark_manager_rename_group, ctx);
    ctx->rename_group_button = rename_button;
    XtManageChild(rename_button);

    XmString delete_folder_label = UiBuilder::make_string("Delete Folder");
    Widget delete_folder_button =
        XmCreatePushButtonGadget(button_row, xm_name("bookmarkManagerDeleteFolder"), NULL, 0);
    XtVaSetValues(delete_folder_button, XmNlabelString, delete_folder_label, NULL);
    XmStringFree(delete_folder_label);
    XtSetSensitive(delete_folder_button, False);
    XtAddCallback(delete_folder_button, XmNactivateCallback, on_bookmark_manager_delete_group, ctx);
    ctx->delete_group_button = delete_folder_button;
    XtManageChild(delete_folder_button);

    XmString open_label = UiBuilder::make_string("Open");
    Widget open_button = XmCreatePushButtonGadget(button_row, xm_name("bookmarkManagerOpen"), NULL, 0);
    XtVaSetValues(open_button, XmNlabelString, open_label, NULL);
    XmStringFree(open_label);
    XtSetSensitive(open_button, False);
    XtAddCallback(open_button, XmNactivateCallback, on_bookmark_manager_open, ctx);
    ctx->open_button = open_button;
    XtManageChild(open_button);

    XmString edit_label = UiBuilder::make_string("Edit");
    Widget edit_button = XmCreatePushButtonGadget(button_row, xm_name("bookmarkManagerEdit"), NULL, 0);
    XtVaSetValues(edit_button, XmNlabelString, edit_label, NULL);
    XmStringFree(edit_label);
    XtSetSensitive(edit_button, False);
    XtAddCallback(edit_button, XmNactivateCallback, on_bookmark_manager_edit, ctx);
    ctx->edit_button = edit_button;
    XtManageChild(edit_button);

    XmString delete_label = UiBuilder::make_string("Delete");
    Widget delete_button = XmCreatePushButtonGadget(button_row, xm_name("bookmarkManagerDelete"), NULL, 0);
    XtVaSetValues(delete_button, XmNlabelString, delete_label, NULL);
    XmStringFree(delete_label);
    XtSetSensitive(delete_button, False);
    XtAddCallback(delete_button, XmNactivateCallback, on_bookmark_manager_delete, ctx);
    ctx->delete_button = delete_button;
    XtManageChild(delete_button);

    XmString move_up_label = UiBuilder::make_string("Move Up");
    Widget move_up_button = XmCreatePushButtonGadget(button_row, xm_name("bookmarkManagerMoveUp"), NULL, 0);
    XtVaSetValues(move_up_button, XmNlabelString, move_up_label, NULL);
    XmStringFree(move_up_label);
    XtSetSensitive(move_up_button, False);
    XtAddCallback(move_up_button, XmNactivateCallback, on_bookmark_manager_move_up, ctx);
    ctx->move_up_button = move_up_button;
    XtManageChild(move_up_button);

    XmString move_down_label = UiBuilder::make_string("Move Down");
    Widget move_down_button = XmCreatePushButtonGadget(button_row, xm_name("bookmarkManagerMoveDown"), NULL, 0);
    XtVaSetValues(move_down_button, XmNlabelString, move_down_label, NULL);
    XmStringFree(move_down_label);
    XtSetSensitive(move_down_button, False);
    XtAddCallback(move_down_button, XmNactivateCallback, on_bookmark_manager_move_down, ctx);
    ctx->move_down_button = move_down_button;
    XtManageChild(move_down_button);

    XmString cancel_label = UiBuilder::make_string("Cancel");
    Widget cancel_button = XmCreatePushButtonGadget(button_row, xm_name("bookmarkManagerCancel"), NULL, 0);
    XtVaSetValues(cancel_button, XmNlabelString, cancel_label, NULL);
    XmStringFree(cancel_label);
    XtAddCallback(cancel_button, XmNactivateCallback, on_bookmark_manager_cancel, ctx);
    XtManageChild(cancel_button);

    XmString show_label = UiBuilder::make_string("Show Bookmarks");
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

    ctx->selected_group = ctx->selected_group ? ctx->selected_group : root;
    bookmark_manager_refresh_group_list(ctx, ctx->selected_group);

    ck_browser_configure_dialog(dialog, open_button, cancel_button, on_bookmark_manager_cancel, ctx);
    XtManageChild(dialog);
}

void ck_browser_show_add_bookmark_dialog(BrowserTab *tab, BookmarkEntry *entry, BookmarkGroup *entry_group)
{
    Widget toplevel = g_state.toplevel ? g_state.toplevel : get_toplevel_widget();
    if (!toplevel) return;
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
    Widget dialog = XmCreateFormDialog(toplevel, xm_name("bookmarkAddDialog"), NULL, 0);
    XmString dialog_title_str = UiBuilder::make_string(dialog_title);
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
    XmString name_label_text = UiBuilder::make_string("Name:");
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
    XmString url_label_text = UiBuilder::make_string("URL:");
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

    XmString target_label = UiBuilder::make_string("Target Folder:");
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

    XmString toggle_label = UiBuilder::make_string("Add to Bookmarks Menu");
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

    XmString save_label = UiBuilder::make_string("Save");
    Widget save_button = XmCreatePushButtonGadget(button_row, xm_name("bookmarkDialogSave"), NULL, 0);
    XmString cancel_label = UiBuilder::make_string("Cancel");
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

void on_add_bookmark_menu(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    fprintf(stderr, "[ck-browser] Add Page menu selected\n");
    ck_browser_show_add_bookmark_dialog(get_selected_tab());
}

void on_open_bookmark_manager_menu(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    fprintf(stderr, "[ck-browser] Open Bookmark Manager menu selected\n");
    ck_browser_show_bookmark_manager_dialog();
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
    ck_browser_show_add_bookmark_dialog(tab, existing, found_group);
}
