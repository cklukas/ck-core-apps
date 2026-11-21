#include "ui_builder.h"

#include <Xm/ArrowB.h>
#include <Xm/CascadeBG.h>
#include <Xm/Frame.h>
#include <Xm/Form.h>
#include <Xm/LabelG.h>
#include <Xm/MenuShell.h>
#include <Xm/PushBG.h>
#include <Xm/PushB.h>
#include <Xm/RowColumn.h>
#include <Xm/SeparatoG.h>
#include <Xm/TextF.h>
#include <Xm/ToggleBG.h>
#include <Xm/ToggleB.h>

#include "tab_manager.h"
#include "browser_ui_bridge.h"
#include "../shared/toolbar_icons.h"

extern void on_new_window(Widget, XtPointer, XtPointer);
extern void on_new_private_window(Widget, XtPointer, XtPointer);
extern void on_allow_blocked_popups(Widget, XtPointer, XtPointer);
extern void on_new_tab(Widget, XtPointer, XtPointer);
extern void on_reopen_closed_tab(Widget, XtPointer, XtPointer);
extern void on_close_tab(Widget, XtPointer, XtPointer);
extern void on_open_file_menu(Widget, XtPointer, XtPointer);
extern void on_save_page_menu(Widget, XtPointer, XtPointer);
extern void on_print_menu(Widget, XtPointer, XtPointer);
extern void on_print_pdf_menu(Widget, XtPointer, XtPointer);
extern void on_open_downloads_menu(Widget, XtPointer, XtPointer);
extern void on_security_status_activate(Widget, XtPointer, XtPointer);
extern void on_edit_cut(Widget, XtPointer, XtPointer);
extern void on_edit_copy(Widget, XtPointer, XtPointer);
extern void on_edit_paste(Widget, XtPointer, XtPointer);
extern void on_edit_select_all(Widget, XtPointer, XtPointer);
extern void on_copy_page_link(Widget, XtPointer, XtPointer);
extern void on_toggle_reader_mode(Widget, XtPointer, XtPointer);
extern void on_find_in_page_menu(Widget, XtPointer, XtPointer);
extern void on_find_text_changed(Widget, XtPointer, XtPointer);
extern void on_find_activate(Widget, XtPointer, XtPointer);
extern void on_find_key_press(Widget, XtPointer, XEvent *, Boolean *);
extern void on_find_next(Widget, XtPointer, XtPointer);
extern void on_find_prev(Widget, XtPointer, XtPointer);
extern void on_find_match_case(Widget, XtPointer, XtPointer);
extern void on_find_close(Widget, XtPointer, XtPointer);
extern void on_open_preferences_menu(Widget, XtPointer, XtPointer);
extern void on_open_history_menu(Widget, XtPointer, XtPointer);
extern void on_add_bookmark_menu(Widget, XtPointer, XtPointer);
extern void on_open_bookmark_manager_menu(Widget, XtPointer, XtPointer);
extern void on_bookmark_star_activate(Widget, XtPointer, XtPointer);
extern void on_toggle_bookmarks_bar(Widget, XtPointer, XtPointer);
extern void on_toggle_status_bar(Widget, XtPointer, XtPointer);
extern void on_toggle_fullscreen(Widget, XtPointer, XtPointer);
extern void on_view_page_source(Widget, XtPointer, XtPointer);
extern void on_view_devtools(Widget, XtPointer, XtPointer);
extern void on_help_view(Widget, XtPointer, XtPointer);
extern void on_help_about(Widget, XtPointer, XtPointer);
extern void on_back(Widget, XtPointer, XtPointer);
extern void on_forward(Widget, XtPointer, XtPointer);
extern void on_back_button_press(Widget, XtPointer, XEvent *, Boolean *);
extern void on_forward_button_press(Widget, XtPointer, XEvent *, Boolean *);
extern void on_reload(Widget, XtPointer, XtPointer);
extern void on_home(Widget, XtPointer, XtPointer);
extern void on_home_button_press(Widget, XtPointer, XEvent *, Boolean *);
extern void on_url_activate(Widget, XtPointer, XtPointer);
extern void on_url_focus(Widget, XtPointer, XtPointer);
extern void on_url_button_press(Widget, XtPointer, XEvent *, Boolean *);
extern void on_zoom_in(Widget, XtPointer, XtPointer);
extern void on_zoom_out(Widget, XtPointer, XtPointer);
extern void on_zoom_reset(Widget, XtPointer, XtPointer);
extern void on_menu_exit(Widget, XtPointer, XtPointer);
extern void on_enter_url(Widget, XtPointer, XtPointer);
extern void on_go_back_menu(Widget, XtPointer, XtPointer);
extern void on_go_forward_menu(Widget, XtPointer, XtPointer);
extern void on_reload_menu(Widget, XtPointer, XtPointer);
extern void on_restore_session(Widget, XtPointer, XtPointer);
extern char *xm_name(const char *name);
extern const char *kInitialBrowserUrl;

namespace {
static XmString make_string_internal(const char *text)
{
    return XmStringCreateLocalized((String)(text ? text : ""));
}

static Widget create_menu_item_internal(Widget parent, const char *name, const char *label, Pixmap icon)
{
    if (!parent) return NULL;
    XmString xm_label = make_string_internal(label);
    Widget item = XtVaCreateManagedWidget(name,
                                          xmPushButtonGadgetClass,
                                          parent,
                                          XmNlabelString, xm_label,
                                          NULL);
    XmStringFree(xm_label);
    if (icon != XmUNSPECIFIED_PIXMAP) {
        XtVaSetValues(item, XmNlabelType, XmPIXMAP, XmNlabelPixmap, icon, NULL);
    }
    return item;
}

static Widget create_toggle_menu_item_internal(Widget parent, const char *name, const char *label, Boolean initial)
{
    if (!parent) return NULL;
    XmString xm_label = make_string_internal(label);
    Widget item = XtVaCreateManagedWidget(name,
                                          xmToggleButtonGadgetClass,
                                          parent,
                                          XmNlabelString, xm_label,
                                          XmNset, initial,
                                          XmNvisibleWhenOff, True,
                                          NULL);
    XmStringFree(xm_label);
    return item;
}

static Widget create_status_segment(Widget parent, const char *name, const char *text, Widget *out_label)
{
    Widget frame = XmCreateFrame(parent, (String)name, NULL, 0);
    XtVaSetValues(frame,
                  XmNshadowType, XmSHADOW_IN,
                  XmNmarginWidth, 4,
                  XmNmarginHeight, 2,
                  NULL);
    XtManageChild(frame);

    XmString xm_text = make_string_internal(text);
    Widget label = XtVaCreateManagedWidget(
        "statusLabel",
        xmLabelGadgetClass, frame,
        XmNlabelString, xm_text,
        XmNalignment, XmALIGNMENT_BEGINNING,
        XmNmarginLeft, 4,
        XmNmarginRight, 4,
        NULL);
    XmStringFree(xm_text);
    if (out_label) {
        *out_label = label;
    }
    return frame;
}

static Widget create_zoom_segment(Widget parent)
{
    Widget frame = XmCreateFrame(parent, (String)"statusZoom", NULL, 0);
    XtVaSetValues(frame,
                  XmNshadowType, XmSHADOW_IN,
                  XmNmarginWidth, 4,
                  XmNmarginHeight, 2,
                  NULL);
    XtManageChild(frame);

    Widget row = XmCreateRowColumn(frame, xm_name("statusZoomRow"), NULL, 0);
    XtVaSetValues(row,
                  XmNorientation, XmHORIZONTAL,
                  XmNpacking, XmPACK_TIGHT,
                  XmNspacing, 6,
                  XmNmarginWidth, 4,
                  XmNmarginHeight, 2,
                  NULL);
    XtManageChild(row);

    XmString minus_label = make_string_internal("-");
    Widget minus_btn = XtVaCreateManagedWidget("zoomMinus", xmPushButtonWidgetClass, row,
                                               XmNlabelString, minus_label,
                                               XmNmarginWidth, 4,
                                               XmNmarginHeight, 0,
                                               NULL);
    XmStringFree(minus_label);
    XtAddCallback(minus_btn, XmNactivateCallback, on_zoom_out, NULL);

    XmString zoom_label = make_string_internal("Zoom: 100%");
    Widget zoom_btn = XtVaCreateManagedWidget("zoomReset", xmPushButtonWidgetClass, row,
                                              XmNlabelString, zoom_label,
                                              XmNshadowThickness, 0,
                                              XmNmarginWidth, 4,
                                              XmNmarginHeight, 0,
                                              NULL);
    XmStringFree(zoom_label);
    XtAddCallback(zoom_btn, XmNactivateCallback, on_zoom_reset, NULL);

    XmString plus_label = make_string_internal("+");
    Widget plus_btn = XtVaCreateManagedWidget("zoomPlus", xmPushButtonWidgetClass, row,
                                              XmNlabelString, plus_label,
                                              XmNmarginWidth, 4,
                                              XmNmarginHeight, 0,
                                              NULL);
    XmStringFree(plus_label);
    XtAddCallback(plus_btn, XmNactivateCallback, on_zoom_in, NULL);

    TabManager::instance().registerZoomControls(zoom_btn, minus_btn, plus_btn);

    return frame;
}

static Widget create_empty_action_button(Widget parent, const char *name, const char *label, XtCallbackProc cb)
{
    XmString xm_label = make_string_internal(label);
    Widget btn = XtVaCreateManagedWidget(name,
                                         xmPushButtonWidgetClass,
                                         parent,
                                         XmNlabelString, xm_label,
                                         XmNmarginWidth, 16,
                                         XmNmarginHeight, 10,
                                         XmNalignment, XmALIGNMENT_CENTER,
                                         NULL);
    XmStringFree(xm_label);
    if (cb) {
        XtAddCallback(btn, XmNactivateCallback, cb, NULL);
    }
    return btn;
}
} // namespace

namespace UiBuilder {

XmString make_string(const char *text)
{
    return make_string_internal(text);
}

Widget create_menu_item(Widget parent, const char *name, const char *label, Pixmap icon)
{
    return create_menu_item_internal(parent, name, label, icon);
}

Widget create_cascade_menu(Widget menu_bar, const char *label, const char *name, char mnemonic)
{
    XmString xm_label = make_string(label);
    Widget menu = XmCreatePulldownMenu(menu_bar, const_cast<String>(name), NULL, 0);
    XtVaCreateManagedWidget(
        name,
        xmCascadeButtonGadgetClass,
        menu_bar,
        XmNlabelString, xm_label,
        XmNmnemonic, mnemonic,
        XmNsubMenuId, menu,
        NULL);
    XmStringFree(xm_label);
    return menu;
}

void set_menu_accelerator(Widget menu_item, const char *accel, const char *accel_text)
{
    if (!menu_item || (!accel && !accel_text)) return;
    XmString accel_label = accel_text ? make_string(accel_text) : XmStringCreateLocalized(const_cast<String>(accel));
    XtVaSetValues(menu_item, XmNaccelerator, const_cast<char *>(accel), XmNacceleratorText, accel_label, NULL);
    XmStringFree(accel_label);
}

Widget createMenuBar(Widget parent, MenuHandles *handles_out)
{
    Widget menu_bar = XmCreateMenuBar(parent, xm_name("browserMenuBar"), NULL, 0);
    XtVaSetValues(menu_bar,
                  XmNtopAttachment, XmATTACH_FORM,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  NULL);
    XtManageChild(menu_bar);

    /* File menu */
    Widget file_menu = create_cascade_menu(menu_bar, "File", "fileMenu", 'F');
    Widget file_new_window = create_menu_item(file_menu, "fileNewWindow", "New Window");
    Widget file_new_private = create_menu_item(file_menu, "fileNewPrivate", "New Private Window");
    Widget file_new_tab = create_menu_item(file_menu, "fileNewTab", "New Tab");
    Widget file_reopen_tab = create_menu_item(file_menu, "fileReopenTab", "Reopen Closed Tab");
    Widget file_close_tab = create_menu_item(file_menu, "fileCloseTab", "Close Tab");
    Widget file_open_file = create_menu_item(file_menu, "fileOpenFile", "Open File...");
    Widget file_save_page = create_menu_item(file_menu, "fileSavePage", "Save Page As...");
    XtVaCreateManagedWidget("fileSepPrint", xmSeparatorGadgetClass, file_menu, NULL);
    Widget file_print = create_menu_item(file_menu, "filePrint", "Print...");
    Widget file_print_pdf = create_menu_item(file_menu, "filePrintPdf", "Print to PDF...");
    Widget file_downloads = create_menu_item(file_menu, "fileDownloads", "Downloads...");
    XtVaCreateManagedWidget("fileSep", xmSeparatorGadgetClass, file_menu, NULL);
    Widget file_exit = create_menu_item(file_menu, "fileExit", "Exit");

    /* Edit menu */
    Widget edit_menu = create_cascade_menu(menu_bar, "Edit", "editMenu", 'E');
    Widget edit_cut = create_menu_item(edit_menu, "editCut", "Cut");
    Widget edit_copy = create_menu_item(edit_menu, "editCopy", "Copy");
    Widget edit_paste = create_menu_item(edit_menu, "editPaste", "Paste");
    Widget edit_select_all = create_menu_item(edit_menu, "editSelectAll", "Select All");
    Widget edit_copy_link = create_menu_item(edit_menu, "editCopyLink", "Copy Page Link");
    XtVaCreateManagedWidget("editSepFind", xmSeparatorGadgetClass, edit_menu, NULL);
    Widget edit_find = create_menu_item(edit_menu, "editFind", "Find in Page...");
    XtVaCreateManagedWidget("editSepPrefs", xmSeparatorGadgetClass, edit_menu, NULL);
    Widget edit_prefs = create_menu_item(edit_menu, "editPreferences", "Preferences...");

    /* Navigate menu */
    Widget nav_menu = create_cascade_menu(menu_bar, "Navigate", "navigateMenu", 'N');
    Widget nav_back = create_menu_item(nav_menu, "navBack", "Go Back");
    Widget nav_forward = create_menu_item(nav_menu, "navForward", "Go Forward");
    Widget nav_reload = create_menu_item(nav_menu, "navReload", "Reload Page");
    Widget nav_open_url = create_menu_item(nav_menu, "navOpenUrl", "Open URL");
    XtVaCreateManagedWidget("navSepHistory", xmSeparatorGadgetClass, nav_menu, NULL);
    Widget nav_history = create_menu_item(nav_menu, "navHistory", "History...");
    Widget nav_restore = create_menu_item(nav_menu, "navRestoreSession", "Restore Session");

    /* Bookmarks menu */
    Widget bookmarks_menu = create_cascade_menu(menu_bar, "Bookmarks", "bookmarksMenu", 'B');
    Widget bookmark_add = create_menu_item(bookmarks_menu, "bookmarkAdd", "Add Page...");
    Widget bookmark_open_manager = create_menu_item(bookmarks_menu, "bookmarkOpenManager", "Open Bookmark Manager...");
    XtVaCreateManagedWidget("bookmarkFavoritesSep", xmSeparatorGadgetClass, bookmarks_menu, NULL);

    /* View menu */
    Widget view_menu = create_cascade_menu(menu_bar, "View", "viewMenu", 'V');
    Widget view_zoom_in = create_menu_item(view_menu, "viewZoomIn", "Zoom In");
    Widget view_zoom_out = create_menu_item(view_menu, "viewZoomOut", "Zoom Out");
    Widget view_zoom_reset = create_menu_item(view_menu, "viewZoomReset", "Reset Zoom");
    XtVaCreateManagedWidget("viewSep1", xmSeparatorGadgetClass, view_menu, NULL);
    Widget view_bookmarks_bar = create_toggle_menu_item_internal(view_menu, "viewBookmarksBar", "Bookmarks Bar", True);
    Widget view_status_bar = create_toggle_menu_item_internal(view_menu, "viewStatusBar", "Status Bar", True);
    XtVaCreateManagedWidget("viewSep2", xmSeparatorGadgetClass, view_menu, NULL);
    Widget view_fullscreen = create_toggle_menu_item_internal(view_menu, "viewFullscreen", "Full Screen", False);
    Widget view_reader = create_menu_item(view_menu, "viewReaderMode", "Reader Mode");
    Widget view_source = create_menu_item(view_menu, "viewPageSource", "View Page Source");
    Widget view_devtools = create_menu_item(view_menu, "viewDevTools", "Developer Tools");
    Widget view_allow_popups = create_menu_item(view_menu, "viewAllowPopups", "Allow Blocked Popups");

    /* Help menu */
    Widget help_menu = XmCreatePulldownMenu(menu_bar, xm_name("helpMenu"), NULL, 0);
    XmString help_label = make_string("Help");
    Widget help_cascade = XtVaCreateManagedWidget(
        "helpCascade",
        xmCascadeButtonGadgetClass,
        menu_bar,
        XmNlabelString, help_label,
        XmNmnemonic, 'H',
        XmNsubMenuId, help_menu,
        NULL);
    XmStringFree(help_label);
    XtVaSetValues(menu_bar, XmNmenuHelpWidget, help_cascade, NULL);

    Widget help_view = create_menu_item(help_menu, "helpView", "View Help");
    Widget help_about = create_menu_item(help_menu, "helpAbout", "About");

    /* Accelerators */
    set_menu_accelerator(file_new_window, "Ctrl<Key>N", "Ctrl+N");
    set_menu_accelerator(file_new_private, "Ctrl Shift<Key>N", "Ctrl+Shift+N");
    set_menu_accelerator(file_new_tab, "Ctrl<Key>T", "Ctrl+T");
    set_menu_accelerator(file_reopen_tab, "Ctrl Shift<Key>T", "Ctrl+Shift+T");
    set_menu_accelerator(file_close_tab, "Ctrl<Key>W", "Ctrl+W");
    set_menu_accelerator(file_open_file, "Ctrl<Key>O", "Ctrl+O");
    set_menu_accelerator(file_save_page, "Ctrl<Key>S", "Ctrl+S");
    set_menu_accelerator(file_print, "Ctrl<Key>P", "Ctrl+P");
    set_menu_accelerator(file_downloads, "Ctrl<Key>J", "Ctrl+J");
    set_menu_accelerator(file_exit, "Alt<Key>F4", "Alt+F4");

    set_menu_accelerator(edit_cut, "Ctrl<Key>X", "Ctrl+X");
    set_menu_accelerator(edit_copy, "Ctrl<Key>C", "Ctrl+C");
    set_menu_accelerator(edit_paste, "Ctrl<Key>V", "Ctrl+V");
    set_menu_accelerator(edit_select_all, "Ctrl<Key>A", "Ctrl+A");
    set_menu_accelerator(edit_copy_link, "Ctrl Shift<Key>C", "Ctrl+Shift+C");
    set_menu_accelerator(edit_find, "Ctrl<Key>F", "Ctrl+F");

    set_menu_accelerator(nav_back, "Alt<Key>osfLeft", "Alt+Left");
    set_menu_accelerator(nav_forward, "Alt<Key>osfRight", "Alt+Right");
    set_menu_accelerator(nav_reload, "Ctrl<Key>R", "Ctrl+R");
    set_menu_accelerator(nav_open_url, "Ctrl<Key>L", "Ctrl+L");
    set_menu_accelerator(nav_history, "Ctrl<Key>H", "Ctrl+H");

    set_menu_accelerator(bookmark_add, "Ctrl<Key>D", "Ctrl+D");

    set_menu_accelerator(view_zoom_in, "Ctrl<Key>plus", "Ctrl+Plus");
    set_menu_accelerator(view_zoom_out, "Ctrl<Key>minus", "Ctrl+Minus");
    set_menu_accelerator(view_zoom_reset, "Ctrl<Key>0", "Ctrl+0");
    set_menu_accelerator(view_bookmarks_bar, "Ctrl Shift<Key>B", "Ctrl+Shift+B");
    set_menu_accelerator(view_fullscreen, "<Key>F11", "F11");
    set_menu_accelerator(view_reader, "Alt<Key>R", "Alt+R");
    set_menu_accelerator(view_source, "Ctrl<Key>U", "Ctrl+U");
    set_menu_accelerator(view_devtools, "<Key>F12", "F12");

    /* Mnemonics */
    XtVaSetValues(file_new_window, XmNmnemonic, 'N', NULL);
    XtVaSetValues(file_new_tab, XmNmnemonic, 'T', NULL);
    XtVaSetValues(file_reopen_tab, XmNmnemonic, 'R', NULL);
    XtVaSetValues(file_close_tab, XmNmnemonic, 'C', NULL);
    XtVaSetValues(file_open_file, XmNmnemonic, 'O', NULL);
    XtVaSetValues(file_print, XmNmnemonic, 'P', NULL);
    XtVaSetValues(file_downloads, XmNmnemonic, 'D', NULL);
    XtVaSetValues(file_exit, XmNmnemonic, 'X', NULL);
    XtVaSetValues(edit_cut, XmNmnemonic, 't', NULL);
    XtVaSetValues(edit_copy, XmNmnemonic, 'C', NULL);
    XtVaSetValues(edit_paste, XmNmnemonic, 'P', NULL);
    XtVaSetValues(edit_select_all, XmNmnemonic, 'A', NULL);
    XtVaSetValues(edit_find, XmNmnemonic, 'F', NULL);
    XtVaSetValues(nav_back, XmNmnemonic, 'B', NULL);
    XtVaSetValues(nav_forward, XmNmnemonic, 'F', NULL);
    XtVaSetValues(nav_reload, XmNmnemonic, 'R', NULL);
    XtVaSetValues(nav_open_url, XmNmnemonic, 'O', NULL);
    XtVaSetValues(nav_history, XmNmnemonic, 'H', NULL);

    XtSetSensitive(file_reopen_tab, False);

    /* Callbacks */
    XtAddCallback(file_new_window, XmNactivateCallback, on_new_window, NULL);
    XtAddCallback(file_new_private, XmNactivateCallback, on_new_private_window, NULL);
    XtAddCallback(file_new_tab, XmNactivateCallback, on_new_tab, NULL);
    XtAddCallback(file_reopen_tab, XmNactivateCallback, on_reopen_closed_tab, NULL);
    XtAddCallback(file_close_tab, XmNactivateCallback, on_close_tab, NULL);
    XtAddCallback(file_open_file, XmNactivateCallback, on_open_file_menu, NULL);
    XtAddCallback(file_save_page, XmNactivateCallback, on_save_page_menu, NULL);
    XtAddCallback(file_print, XmNactivateCallback, on_print_menu, NULL);
    XtAddCallback(file_print_pdf, XmNactivateCallback, on_print_pdf_menu, NULL);
    XtAddCallback(file_downloads, XmNactivateCallback, on_open_downloads_menu, NULL);
    XtAddCallback(file_exit, XmNactivateCallback, on_menu_exit, NULL);

    XtAddCallback(edit_cut, XmNactivateCallback, on_edit_cut, NULL);
    XtAddCallback(edit_copy, XmNactivateCallback, on_edit_copy, NULL);
    XtAddCallback(edit_paste, XmNactivateCallback, on_edit_paste, NULL);
    XtAddCallback(edit_select_all, XmNactivateCallback, on_edit_select_all, NULL);
    XtAddCallback(edit_copy_link, XmNactivateCallback, on_copy_page_link, NULL);
    XtAddCallback(edit_find, XmNactivateCallback, on_find_in_page_menu, NULL);
    XtAddCallback(edit_prefs, XmNactivateCallback, on_open_preferences_menu, NULL);

    XtAddCallback(nav_back, XmNactivateCallback, on_go_back_menu, NULL);
    XtAddCallback(nav_forward, XmNactivateCallback, on_go_forward_menu, NULL);
    XtAddCallback(nav_reload, XmNactivateCallback, on_reload_menu, NULL);
    XtAddCallback(nav_open_url, XmNactivateCallback, on_enter_url, NULL);
    XtAddCallback(nav_history, XmNactivateCallback, on_open_history_menu, NULL);
    XtAddCallback(nav_restore, XmNactivateCallback, on_restore_session, NULL);

    XtAddCallback(bookmark_add, XmNactivateCallback, on_add_bookmark_menu, NULL);
    XtAddCallback(bookmark_open_manager, XmNactivateCallback, on_open_bookmark_manager_menu, NULL);

    XtAddCallback(view_zoom_in, XmNactivateCallback, on_zoom_in, NULL);
    XtAddCallback(view_zoom_out, XmNactivateCallback, on_zoom_out, NULL);
    XtAddCallback(view_zoom_reset, XmNactivateCallback, on_zoom_reset, NULL);
    XtAddCallback(view_bookmarks_bar, XmNvalueChangedCallback, on_toggle_bookmarks_bar, NULL);
    XtAddCallback(view_status_bar, XmNvalueChangedCallback, on_toggle_status_bar, NULL);
    XtAddCallback(view_fullscreen, XmNvalueChangedCallback, on_toggle_fullscreen, NULL);
    XtAddCallback(view_reader, XmNactivateCallback, on_toggle_reader_mode, NULL);
    XtAddCallback(view_source, XmNactivateCallback, on_view_page_source, NULL);
    XtAddCallback(view_devtools, XmNactivateCallback, on_view_devtools, NULL);
    XtAddCallback(view_allow_popups, XmNactivateCallback, on_allow_blocked_popups, NULL);

    XtAddCallback(help_view, XmNactivateCallback, on_help_view, NULL);
    XtAddCallback(help_about, XmNactivateCallback, on_help_about, NULL);

    if (handles_out) {
        handles_out->bookmarks_menu = bookmarks_menu;
        handles_out->nav_back = nav_back;
        handles_out->nav_forward = nav_forward;
        handles_out->file_reopen_tab = file_reopen_tab;
        handles_out->view_bookmarks_bar = view_bookmarks_bar;
        handles_out->view_status_bar = view_status_bar;
        handles_out->view_fullscreen = view_fullscreen;
    }

    return menu_bar;
}

Widget createToolbar(Widget parent, Widget attach_top, const MenuHandles *menu_handles, ToolbarHandles *handles_out)
{
    Widget toolbar = XmCreateForm(parent, xm_name("browserToolbar"), NULL, 0);
    XtVaSetValues(toolbar,
                  XmNtopAttachment, XmATTACH_WIDGET,
                  XmNtopWidget, attach_top,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNtopOffset, 6,
                  XmNleftOffset, 10,
                  XmNrightOffset, 10,
                  NULL);
    XtManageChild(toolbar);

    Widget button_row = XmCreateRowColumn(toolbar, xm_name("toolbarButtons"), NULL, 0);
    XtVaSetValues(button_row,
                  XmNorientation, XmHORIZONTAL,
                  XmNpacking, XmPACK_TIGHT,
                  XmNspacing, 8,
                  XmNmarginWidth, 4,
                  XmNmarginHeight, 4,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNtopAttachment, XmATTACH_FORM,
                  XmNbottomAttachment, XmATTACH_FORM,
                  NULL);
    XtManageChild(button_row);

    XmString back_label = make_string("Back");
    Widget back_button = XtVaCreateManagedWidget("backButton", xmPushButtonWidgetClass, button_row,
                                                  XmNlabelString, back_label, NULL);
    XmStringFree(back_label);
    (void)ck_toolbar_apply_icon(back_button, "go-previous", "Back (Alt+Left, Right-click for history)", 24);
    XtAddCallback(back_button, XmNactivateCallback, on_back, NULL);
    XtAddEventHandler(back_button, ButtonPressMask, False, on_back_button_press, NULL);

    XmString forward_label = make_string("Forward");
    Widget forward_button = XtVaCreateManagedWidget("forwardButton", xmPushButtonWidgetClass, button_row,
                                                    XmNlabelString, forward_label, NULL);
    XmStringFree(forward_label);
    (void)ck_toolbar_apply_icon(forward_button, "go-next", "Forward (Alt+Right, Right-click for history)", 24);
    XtAddCallback(forward_button, XmNactivateCallback, on_forward, NULL);
    XtAddEventHandler(forward_button, ButtonPressMask, False, on_forward_button_press, NULL);

    Widget nav_back_widget = NULL;
    Widget nav_forward_widget = NULL;
    if (menu_handles) {
        nav_back_widget = menu_handles->nav_back;
        nav_forward_widget = menu_handles->nav_forward;
    }
    TabManager::instance().registerNavigationWidgets(back_button,
                                                     forward_button,
                                                     nav_back_widget,
                                                     nav_forward_widget);

    XmString reload_label = make_string("Reload");
    Widget reload_button = XtVaCreateManagedWidget("reloadButton", xmPushButtonWidgetClass, button_row,
                                                   XmNlabelString, reload_label, NULL);
    XmStringFree(reload_label);
    (void)ck_toolbar_apply_icon(reload_button, "view-refresh", "Reload Page (Ctrl+R)", 24);
    XtAddCallback(reload_button, XmNactivateCallback, on_reload, NULL);
    TabManager::instance().registerReloadButton(reload_button);

    XmString home_label = make_string("Home");
    Widget home_button = XtVaCreateManagedWidget("homeButton", xmPushButtonWidgetClass, button_row,
                                                 XmNlabelString, home_label, NULL);
    XmStringFree(home_label);
    (void)ck_toolbar_apply_icon(home_button, "go-home", "Home Page (Right-click to set)", 24);
    XtAddCallback(home_button, XmNactivateCallback, on_home, NULL);
    XtAddEventHandler(home_button, ButtonPressMask, False, on_home_button_press, NULL);

    int icon_size = desired_favicon_size();
    Widget favicon = XtVaCreateManagedWidget(
        "favicon",
        xmLabelGadgetClass, toolbar,
        XmNlabelType, XmPIXMAP,
        XmNlabelPixmap, XmUNSPECIFIED_PIXMAP,
        XmNrecomputeSize, False,
        XmNwidth, icon_size,
        XmNheight, icon_size,
        XmNalignment, XmALIGNMENT_CENTER,
        XmNleftAttachment, XmATTACH_WIDGET,
        XmNleftWidget, button_row,
        XmNleftOffset, 6,
        XmNtopAttachment, XmATTACH_FORM,
        XmNbottomAttachment, XmATTACH_FORM,
        NULL);
    TabManager::instance().registerFaviconLabel(favicon);

    Widget right_row = XmCreateRowColumn(toolbar, xm_name("toolbarRightButtons"), NULL, 0);
    XtVaSetValues(right_row,
                  XmNorientation, XmHORIZONTAL,
                  XmNpacking, XmPACK_TIGHT,
                  XmNspacing, 6,
                  XmNmarginWidth, 4,
                  XmNmarginHeight, 4,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNtopAttachment, XmATTACH_FORM,
                  XmNbottomAttachment, XmATTACH_FORM,
                  NULL);
    XtManageChild(right_row);

    XmString star_label = make_string("Bookmark");
    Widget bookmark_star = XtVaCreateManagedWidget("bookmarkStarButton",
                                                   xmPushButtonWidgetClass,
                                                   right_row,
                                                   XmNlabelString, star_label,
                                                   XmNmarginWidth, 8,
                                                   XmNmarginHeight, 2,
                                                   NULL);
    XmStringFree(star_label);
    XtAddCallback(bookmark_star, XmNactivateCallback, on_bookmark_star_activate, NULL);
    TabManager::instance().registerBookmarkStarButton(bookmark_star);

    XmString new_tab_label = make_string("+");
    Widget new_tab_button = XtVaCreateManagedWidget("newTabButton",
                                                    xmPushButtonWidgetClass,
                                                    right_row,
                                                    XmNlabelString, new_tab_label,
                                                    NULL);
    XmStringFree(new_tab_label);
    (void)ck_toolbar_apply_icon(new_tab_button, "tab-new", "New Tab (Ctrl+T)", 24);
    XtAddCallback(new_tab_button, XmNactivateCallback, on_new_tab, NULL);

    Widget url_field = XtVaCreateManagedWidget(
        "urlField",
        xmTextFieldWidgetClass, toolbar,
        XmNvalue, kInitialBrowserUrl,
        XmNresizable, True,
        XmNcolumns, 80,
        XmNeditable, True,
        XmNleftAttachment, XmATTACH_WIDGET,
        XmNleftWidget, favicon,
        XmNleftOffset, 8,
        XmNrightAttachment, XmATTACH_WIDGET,
        XmNrightWidget, right_row,
        XmNrightOffset, 6,
        XmNtopAttachment, XmATTACH_FORM,
        XmNbottomAttachment, XmATTACH_FORM,
        NULL);
    XtVaSetValues(url_field, XmNcursorPositionVisible, True, NULL);
    XtAddCallback(url_field, XmNactivateCallback, on_url_activate, NULL);
    XtAddCallback(url_field, XmNfocusCallback, on_url_focus, NULL);
    XtAddEventHandler(url_field, ButtonPressMask, False, on_url_button_press, NULL);
    XmProcessTraversal(url_field, XmTRAVERSE_CURRENT);
    TabManager::instance().registerUrlField(url_field);

    if (handles_out) {
        handles_out->url_field = url_field;
        handles_out->home_button = home_button;
        handles_out->bookmark_star_button = bookmark_star;
        handles_out->new_tab_button = new_tab_button;
    }

    return toolbar;
}

Widget createBookmarksBar(Widget parent, Widget attach_top, Widget *out_row)
{
    Widget frame = XmCreateFrame(parent, xm_name("bookmarksBarFrame"), NULL, 0);
    XtVaSetValues(frame,
                  XmNshadowType, XmSHADOW_ETCHED_IN,
                  XmNmarginWidth, 4,
                  XmNmarginHeight, 2,
                  XmNtopAttachment, XmATTACH_WIDGET,
                  XmNtopWidget, attach_top,
                  XmNtopOffset, 4,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNleftOffset, 10,
                  XmNrightOffset, 10,
                  NULL);
    XtManageChild(frame);

    Widget row = XmCreateRowColumn(frame, xm_name("bookmarksBarRow"), NULL, 0);
    XtVaSetValues(row,
                  XmNorientation, XmHORIZONTAL,
                  XmNpacking, XmPACK_TIGHT,
                  XmNspacing, 4,
                  XmNmarginWidth, 2,
                  XmNmarginHeight, 2,
                  NULL);
    XtManageChild(row);

    if (out_row) {
        *out_row = row;
    }
    return frame;
}

Widget createEmptyStatePanel(Widget parent, Widget attach_top, Widget attach_bottom, EmptyStateHandles *handles_out)
{
    Widget frame = XmCreateFrame(parent, xm_name("emptyStateFrame"), NULL, 0);
    XtVaSetValues(frame,
                  XmNshadowType, XmSHADOW_ETCHED_IN,
                  XmNtopAttachment, XmATTACH_WIDGET,
                  XmNtopWidget, attach_top,
                  XmNtopOffset, 10,
                  XmNbottomAttachment, XmATTACH_WIDGET,
                  XmNbottomWidget, attach_bottom,
                  XmNbottomOffset, 10,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNleftOffset, 16,
                  XmNrightOffset, 16,
                  NULL);

    Widget form = XmCreateForm(frame, xm_name("emptyStateForm"), NULL, 0);
    XtVaSetValues(form,
                  XmNfractionBase, 100,
                  XmNmarginWidth, 24,
                  XmNmarginHeight, 24,
                  NULL);
    XtManageChild(form);

    XmString title_xm = make_string("Internet Web Browser — No Open Tabs");
    Widget title_label = XtVaCreateManagedWidget("emptyStateTitle",
                                                 xmLabelGadgetClass, form,
                                                 XmNlabelString, title_xm,
                                                 XmNalignment, XmALIGNMENT_CENTER,
                                                 XmNtopAttachment, XmATTACH_POSITION,
                                                 XmNtopPosition, 18,
                                                 XmNleftAttachment, XmATTACH_FORM,
                                                 XmNrightAttachment, XmATTACH_FORM,
                                                 NULL);
    XmStringFree(title_xm);

    XmString info_xm = make_string("All tabs are closed. Choose an action below or enter a URL in the address bar.");
    Widget info_label = XtVaCreateManagedWidget("emptyStateInfo",
                                                xmLabelGadgetClass, form,
                                                XmNlabelString, info_xm,
                                                XmNalignment, XmALIGNMENT_CENTER,
                                                XmNtopAttachment, XmATTACH_WIDGET,
                                                XmNtopWidget, title_label,
                                                XmNtopOffset, 12,
                                                XmNleftAttachment, XmATTACH_FORM,
                                                XmNrightAttachment, XmATTACH_FORM,
                                                NULL);
    XmStringFree(info_xm);

    Widget actions_grid = XmCreateRowColumn(form, xm_name("emptyStateActions"), NULL, 0);
    XtVaSetValues(actions_grid,
                  XmNorientation, XmHORIZONTAL,
                  XmNpacking, XmPACK_COLUMN,
                  XmNnumColumns, 2,
                  XmNspacing, 14,
                  XmNmarginWidth, 16,
                  XmNmarginHeight, 12,
                  XmNtopAttachment, XmATTACH_WIDGET,
                  XmNtopWidget, info_label,
                  XmNtopOffset, 24,
                  XmNleftAttachment, XmATTACH_POSITION,
                  XmNleftPosition, 20,
                  XmNrightAttachment, XmATTACH_POSITION,
                  XmNrightPosition, 80,
                  NULL);
    XtManageChild(actions_grid);

    (void)create_empty_action_button(actions_grid, "emptyNewTabBtn", "Open New Tab (Ctrl+T)", on_new_tab);
    Widget reopen_btn = create_empty_action_button(actions_grid, "emptyReopenTabBtn", "Reopen Closed Tab (Ctrl+Shift+T)", on_reopen_closed_tab);
    XtSetSensitive(reopen_btn, False);
    (void)create_empty_action_button(actions_grid, "emptyRestoreSessionBtn", "Restore Previous Session", on_restore_session);
    (void)create_empty_action_button(actions_grid, "emptyBookmarksBtn", "Open Bookmark Manager...", on_open_bookmark_manager_menu);
    (void)create_empty_action_button(actions_grid, "emptyHistoryBtn", "Browse History... (Ctrl+H)", on_open_history_menu);
    (void)create_empty_action_button(actions_grid, "emptyOpenFileBtn", "Open Local File... (Ctrl+O)", on_open_file_menu);

    XmString ql_title_xm = make_string("Favorites & Recent Sites:");
    Widget ql_title = XtVaCreateManagedWidget("emptyQuickLinksTitle",
                                              xmLabelGadgetClass, form,
                                              XmNlabelString, ql_title_xm,
                                              XmNalignment, XmALIGNMENT_CENTER,
                                              XmNtopAttachment, XmATTACH_WIDGET,
                                              XmNtopWidget, actions_grid,
                                              XmNtopOffset, 20,
                                              XmNleftAttachment, XmATTACH_FORM,
                                              XmNrightAttachment, XmATTACH_FORM,
                                              NULL);
    XmStringFree(ql_title_xm);

    Widget quick_links_row = XmCreateRowColumn(form, xm_name("emptyQuickLinksRow"), NULL, 0);
    XtVaSetValues(quick_links_row,
                  XmNorientation, XmHORIZONTAL,
                  XmNpacking, XmPACK_TIGHT,
                  XmNspacing, 8,
                  XmNmarginWidth, 8,
                  XmNmarginHeight, 6,
                  XmNtopAttachment, XmATTACH_WIDGET,
                  XmNtopWidget, ql_title,
                  XmNtopOffset, 8,
                  XmNleftAttachment, XmATTACH_POSITION,
                  XmNleftPosition, 12,
                  XmNrightAttachment, XmATTACH_POSITION,
                  XmNrightPosition, 88,
                  NULL);
    XtManageChild(quick_links_row);

    if (handles_out) {
        handles_out->root_frame = frame;
        handles_out->info_label = info_label;
        handles_out->reopen_button = reopen_btn;
        handles_out->quick_links_row = quick_links_row;
    }
    return frame;
}

Widget createFindBar(Widget parent, Widget attach_bottom, FindBarHandles *handles_out)
{
    Widget frame = XmCreateFrame(parent, xm_name("findBarFrame"), NULL, 0);
    XtVaSetValues(frame,
                  XmNshadowType, XmSHADOW_ETCHED_IN,
                  XmNmarginWidth, 6,
                  XmNmarginHeight, 4,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNleftOffset, 10,
                  XmNrightOffset, 10,
                  XmNbottomAttachment, attach_bottom ? XmATTACH_WIDGET : XmATTACH_FORM,
                  XmNbottomWidget, attach_bottom,
                  XmNbottomOffset, 4,
                  NULL);

    Widget row = XmCreateRowColumn(frame, xm_name("findBarRow"), NULL, 0);
    XtVaSetValues(row,
                  XmNorientation, XmHORIZONTAL,
                  XmNpacking, XmPACK_TIGHT,
                  XmNspacing, 6,
                  XmNmarginWidth, 4,
                  XmNmarginHeight, 2,
                  NULL);
    XtManageChild(row);

    XmString find_lbl_xm = make_string("Find:");
    XtVaCreateManagedWidget("findBarLabel", xmLabelGadgetClass, row,
                            XmNlabelString, find_lbl_xm, NULL);
    XmStringFree(find_lbl_xm);

    Widget field = XtVaCreateManagedWidget("findBarField",
                                           xmTextFieldWidgetClass, row,
                                           XmNcolumns, 28,
                                           XmNeditable, True,
                                           XmNcursorPositionVisible, True,
                                           NULL);
    XtAddCallback(field, XmNvalueChangedCallback, on_find_text_changed, NULL);
    XtAddCallback(field, XmNactivateCallback, on_find_activate, NULL);
    XtAddEventHandler(field, KeyPressMask, False, on_find_key_press, NULL);

    XmString prev_xm = make_string("Prev");
    Widget prev_btn = XtVaCreateManagedWidget("findPrevButton", xmPushButtonWidgetClass, row,
                                              XmNlabelString, prev_xm, NULL);
    XmStringFree(prev_xm);
    (void)ck_toolbar_apply_icon(prev_btn, "find-previous", "Previous Match (Shift+Enter)", 16);
    XtAddCallback(prev_btn, XmNactivateCallback, on_find_prev, NULL);

    XmString next_xm = make_string("Next");
    Widget next_btn = XtVaCreateManagedWidget("findNextButton", xmPushButtonWidgetClass, row,
                                              XmNlabelString, next_xm, NULL);
    XmStringFree(next_xm);
    (void)ck_toolbar_apply_icon(next_btn, "find-next", "Next Match (Enter)", 16);
    XtAddCallback(next_btn, XmNactivateCallback, on_find_next, NULL);

    XmString case_xm = make_string("Match Case");
    Widget case_toggle = XtVaCreateManagedWidget("findMatchCase", xmToggleButtonWidgetClass, row,
                                                 XmNlabelString, case_xm,
                                                 XmNset, False,
                                                 NULL);
    XmStringFree(case_xm);
    XtAddCallback(case_toggle, XmNvalueChangedCallback, on_find_match_case, NULL);

    XmString count_xm = make_string("");
    Widget count_label = XtVaCreateManagedWidget("findCountLabel", xmLabelGadgetClass, row,
                                                 XmNlabelString, count_xm,
                                                 XmNrecomputeSize, True,
                                                 NULL);
    XmStringFree(count_xm);

    XmString close_xm = make_string("Close");
    Widget close_btn = XtVaCreateManagedWidget("findCloseButton", xmPushButtonWidgetClass, row,
                                               XmNlabelString, close_xm, NULL);
    XmStringFree(close_xm);
    (void)ck_toolbar_apply_icon(close_btn, "window-close", "Close Find Bar (Esc)", 16);
    XtAddCallback(close_btn, XmNactivateCallback, on_find_close, NULL);

    if (handles_out) {
        handles_out->root_frame = frame;
        handles_out->text_field = field;
        handles_out->match_case_toggle = case_toggle;
        handles_out->count_label = count_label;
    }
    return frame;
}

Widget createStatusBar(Widget parent, StatusBarHandles *handles_out)
{
    Widget status_form = XmCreateForm(parent, xm_name("browserStatusBar"), NULL, 0);
    XtVaSetValues(status_form,
                  XmNfractionBase, 100,
                  XmNbottomAttachment, XmATTACH_FORM,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNbottomOffset, 6,
                  XmNleftOffset, 10,
                  XmNrightOffset, 10,
                  NULL);
    XtManageChild(status_form);

    Widget status_left_label = NULL;
    Widget status_left = create_status_segment(status_form, "statusMain", "", &status_left_label);
    TabManager::instance().registerStatusLabel(status_left_label);

    Widget dl_frame = XmCreateFrame(status_form, xm_name("statusDownloads"), NULL, 0);
    XtVaSetValues(dl_frame,
                  XmNshadowType, XmSHADOW_IN,
                  XmNmarginWidth, 2,
                  XmNmarginHeight, 1,
                  NULL);
    XtManageChild(dl_frame);
    XmString dl_xm = make_string("Downloads");
    Widget dl_btn = XtVaCreateManagedWidget("statusDownloadsBtn",
                                            xmPushButtonWidgetClass, dl_frame,
                                            XmNlabelString, dl_xm,
                                            XmNshadowThickness, 0,
                                            XmNmarginWidth, 4,
                                            XmNmarginHeight, 0,
                                            NULL);
    XmStringFree(dl_xm);
    XtAddCallback(dl_btn, XmNactivateCallback, on_open_downloads_menu, NULL);

    Widget status_center = XmCreateFrame(status_form, xm_name("statusSecurity"), NULL, 0);
    XtVaSetValues(status_center,
                  XmNshadowType, XmSHADOW_IN,
                  XmNshadowThickness, 2,
                  XmNmarginWidth, 4,
                  XmNmarginHeight, 2,
                  NULL);
    XtManageChild(status_center);
    XmString sec_xm = make_string("Security: None");
    Widget sec_btn = XtVaCreateManagedWidget("statusSecurityBtn",
                                             xmPushButtonWidgetClass, status_center,
                                             XmNlabelString, sec_xm,
                                             XmNalignment, XmALIGNMENT_BEGINNING,
                                             XmNshadowThickness, 0,
                                             XmNmarginWidth, 4,
                                             XmNmarginHeight, 0,
                                             NULL);
    XmStringFree(sec_xm);
    XtAddCallback(sec_btn, XmNactivateCallback, on_security_status_activate, NULL);
    if (handles_out) {
        handles_out->security_label = sec_btn;
    }
    Widget status_right = create_zoom_segment(status_form);

    XtVaSetValues(status_left,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_POSITION,
                  XmNrightPosition, 48,
                  XmNtopAttachment, XmATTACH_FORM,
                  XmNbottomAttachment, XmATTACH_FORM,
                  NULL);
    XtVaSetValues(dl_frame,
                  XmNleftAttachment, XmATTACH_POSITION,
                  XmNleftPosition, 48,
                  XmNrightAttachment, XmATTACH_POSITION,
                  XmNrightPosition, 63,
                  XmNtopAttachment, XmATTACH_FORM,
                  XmNbottomAttachment, XmATTACH_FORM,
                  XmNleftOffset, 6,
                  NULL);
    XtVaSetValues(status_center,
                  XmNleftAttachment, XmATTACH_POSITION,
                  XmNleftPosition, 63,
                  XmNrightAttachment, XmATTACH_POSITION,
                  XmNrightPosition, 85,
                  XmNtopAttachment, XmATTACH_FORM,
                  XmNbottomAttachment, XmATTACH_FORM,
                  XmNleftOffset, 6,
                  NULL);
    XtVaSetValues(status_right,
                  XmNleftAttachment, XmATTACH_POSITION,
                  XmNleftPosition, 85,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNtopAttachment, XmATTACH_FORM,
                  XmNbottomAttachment, XmATTACH_FORM,
                  XmNleftOffset, 6,
                  NULL);

    if (handles_out) {
        handles_out->status_form = status_form;
        handles_out->downloads_button = dl_btn;
        handles_out->security_frame = status_center;
    }

    return status_form;
}

void UiBuilderInit()
{
}

} // namespace UiBuilder
