#include "history_panel.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <Xm/Display.h>
#include <Xm/Form.h>
#include <Xm/Label.h>
#include <Xm/List.h>

#include "../clipboard.h"
#include "../logic/display_api.h"

#define HISTORY_PANEL_WIDTH 230

static Dimension scaled_history_px(const AppState *app, int base_px)
{
    double s = 1.0;
    if (app && app->shell && XmGetWidgetScale(app->shell, &s) && s > 0.25) {
        long v = lround((double)base_px * s);
        return (Dimension)(v > 1 ? v : 1);
    }
    return (Dimension)base_px;
}

static void list_append(AppState *app, const HistoryEntry *entry)
{
    char line[2 * HISTORY_TEXT_MAX + 8];
    history_format_line(entry, line, sizeof(line));
    XmString item = XmStringCreateLocalized(line);
    XmListAddItemUnselected(app->history_list, item, 0);
    XmStringFree(item);
}

static void list_rebuild(AppState *app)
{
    if (!app->history_list) return;
    XmListDeleteAllItems(app->history_list);
    size_t count = history_count(&app->history);
    for (size_t i = 0; i < count; ++i) {
        list_append(app, history_get(&app->history, i));
    }
    if (count > 0) XmListSetBottomPos(app->history_list, 0);
}

static void cb_select(Widget w, XtPointer client_data, XtPointer call_data)
{
    AppState *app = (AppState *)client_data;
    XmListCallbackStruct *cbs = (XmListCallbackStruct *)call_data;
    if (!app || !cbs) return;
    const HistoryEntry *entry = history_get(&app->history, (size_t)(cbs->item_position - 1));
    if (entry) {
        ck_calc_use_value(app, entry->value);
    }
    XmListDeselectAllItems(w);       /* the same line can be clicked again */
    ck_calc_ensure_keyboard_focus(app);
}

void history_panel_create(AppState *app, Widget main_form)
{
    if (!app || !main_form) return;
    Widget panel = XtVaCreateWidget(
        "historyPanel", xmFormWidgetClass, main_form,
        XmNshadowThickness,  0,
        XmNwidth,            scaled_history_px(app, HISTORY_PANEL_WIDTH),
        XmNtopAttachment,    XmATTACH_FORM,
        XmNtopOffset,        6,
        XmNrightAttachment,  XmATTACH_FORM,
        XmNrightOffset,      8,
        XmNbottomAttachment, XmATTACH_FORM,
        XmNbottomOffset,     8,
        NULL);
    app->history_panel = panel;

    XmString title = XmStringCreateLocalized("History");
    Widget heading = XtVaCreateManagedWidget(
        "historyTitle", xmLabelWidgetClass, panel,
        XmNlabelString,     title,
        XmNalignment,       XmALIGNMENT_BEGINNING,
        XmNtopAttachment,   XmATTACH_FORM,
        XmNtopOffset,       8,
        XmNleftAttachment,  XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM,
        NULL);
    XmStringFree(title);

    Arg args[8];
    int n = 0;
    XtSetArg(args[n], XmNselectionPolicy, XmSINGLE_SELECT); n++;
    XtSetArg(args[n], XmNlistSizePolicy, XmCONSTANT); n++;
    XtSetArg(args[n], XmNscrollBarDisplayPolicy, XmAS_NEEDED); n++;
    XtSetArg(args[n], XmNtraversalOn, False); n++;
    app->history_list = XmCreateScrolledList(panel, "historyList", args, n);
    XtVaSetValues(XtParent(app->history_list),
                  XmNtopAttachment,    XmATTACH_WIDGET,
                  XmNtopWidget,        heading,
                  XmNtopOffset,        4,
                  XmNleftAttachment,   XmATTACH_FORM,
                  XmNrightAttachment,  XmATTACH_FORM,
                  XmNbottomAttachment, XmATTACH_FORM,
                  NULL);
    XtAddCallback(app->history_list, XmNsingleSelectionCallback, cb_select, app);
    XtManageChild(app->history_list);
}

Dimension history_panel_width(const AppState *app)
{
    return (app && app->show_history) ? scaled_history_px(app, HISTORY_PANEL_WIDTH + 8) : 0;
}

void history_panel_set_visible(AppState *app, bool visible)
{
    if (!app || !app->history_panel || !app->content_form) return;
    app->show_history = visible;
    if (visible) {
        XtVaSetValues(app->history_panel,
                      XmNwidth, scaled_history_px(app, HISTORY_PANEL_WIDTH),
                      NULL);
        list_rebuild(app);
        XtManageChild(app->history_panel);
        XtVaSetValues(app->content_form,
                      XmNrightAttachment, XmATTACH_WIDGET,
                      XmNrightWidget,     app->history_panel,
                      NULL);
    } else {
        XtVaSetValues(app->content_form, XmNrightAttachment, XmATTACH_FORM, NULL);
        XtUnmanageChild(app->history_panel);
    }
}

void history_panel_add(AppState *app, const char *expression, const char *result, DD value)
{
    if (!app) return;
    bool was_full = history_count(&app->history) == HISTORY_MAX;
    history_add(&app->history, expression, result, value);
    if (!app->history_list || !app->show_history) return;
    if (was_full) {
        list_rebuild(app);           /* the oldest line dropped off the top */
    } else {
        list_append(app, history_get(&app->history, history_count(&app->history) - 1));
        XmListSetBottomPos(app->history_list, 0);
    }
}

void history_panel_clear(AppState *app)
{
    if (!app) return;
    history_clear(&app->history);
    if (app->history_list) XmListDeleteAllItems(app->history_list);
}

void history_panel_copy(AppState *app)
{
    if (!app) return;
    char *text = history_to_text(&app->history);
    if (!text) return;
    if (text[0]) ck_calc_clipboard_copy_text(app, text);
    free(text);
}
