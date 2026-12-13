#ifndef CK_BROWSER_BOOKMARK_UI_H
#define CK_BROWSER_BOOKMARK_UI_H

#include <Xm/Xm.h>

#include "bookmark_manager.h"
#include "browser_tab.h"

void ck_browser_bookmark_ui_init(XtAppContext app,
                                 Widget toplevel,
                                 Widget bookmarks_menu,
                                 Widget bookmarks_bar_frame,
                                 Widget bookmarks_bar_row);
void ck_browser_bookmark_ui_set_cef_ready(bool ready);
void ck_browser_bookmark_ui_start_file_monitor();
void ck_browser_bookmark_ui_rebuild();
void ck_browser_bookmark_ui_shutdown();

void ck_browser_show_add_bookmark_dialog(BrowserTab *tab,
                                         BookmarkEntry *entry = NULL,
                                         BookmarkGroup *entry_group = NULL);
void ck_browser_show_bookmark_manager_dialog();

void on_add_bookmark_menu(Widget w, XtPointer client_data, XtPointer call_data);
void on_open_bookmark_manager_menu(Widget w, XtPointer client_data, XtPointer call_data);
void on_bookmark_star_activate(Widget w, XtPointer client_data, XtPointer call_data);

#endif // CK_BROWSER_BOOKMARK_UI_H
