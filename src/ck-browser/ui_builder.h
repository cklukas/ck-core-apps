#ifndef CK_BROWSER_UI_BUILDER_H
#define CK_BROWSER_UI_BUILDER_H

#include <Xm/Xm.h>

#include "browser_tab.h"

namespace UiBuilder {

struct ToolbarHandles {
    Widget url_field = NULL;
    Widget home_button = NULL;
    Widget bookmark_star_button = NULL;
    Widget new_tab_button = NULL;
};

struct StatusBarHandles {
    Widget status_form = NULL;
    Widget downloads_button = NULL;
    Widget security_label = NULL;
    Widget security_frame = NULL;
};

struct MenuHandles {
    Widget bookmarks_menu = NULL;
    Widget nav_back = NULL;
    Widget nav_forward = NULL;
    Widget file_reopen_tab = NULL;
    Widget view_bookmarks_bar = NULL;
    Widget view_status_bar = NULL;
    Widget view_fullscreen = NULL;
};

struct EmptyStateHandles {
    Widget root_frame = NULL;
    Widget info_label = NULL;
    Widget reopen_button = NULL;
    Widget quick_links_row = NULL;
};

struct FindBarHandles {
    Widget root_frame = NULL;
    Widget text_field = NULL;
    Widget match_case_toggle = NULL;
    Widget count_label = NULL;
};

XmString make_string(const char *text);

Widget create_menu_item(Widget parent, const char *name, const char *label, Pixmap icon = XmUNSPECIFIED_PIXMAP);
Widget create_cascade_menu(Widget menu_bar, const char *label, const char *name, char mnemonic);
void set_menu_accelerator(Widget menu_item, const char *accel, const char *accel_text);

Widget createMenuBar(Widget parent, MenuHandles *handles_out);
Widget createToolbar(Widget parent, Widget attach_top, const MenuHandles *menu_handles, ToolbarHandles *handles_out);
Widget createBookmarksBar(Widget parent, Widget attach_top, Widget *out_row);
Widget createEmptyStatePanel(Widget parent, Widget attach_top, Widget attach_bottom, EmptyStateHandles *handles_out);
Widget createFindBar(Widget parent, Widget attach_bottom, FindBarHandles *handles_out);
Widget createStatusBar(Widget parent, StatusBarHandles *handles_out);

void UiBuilderInit();

} // namespace UiBuilder

#endif // CK_BROWSER_UI_BUILDER_H
