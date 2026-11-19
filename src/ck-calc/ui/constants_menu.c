#include "constants_menu.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include <Xm/CascadeB.h>
#include <Xm/PushB.h>
#include <Xm/RowColumn.h>
#include <Xm/SelectioB.h>
#include <Xm/SeparatoG.h>

#include "history_panel.h"
#include "../../shared/config_utils.h"
#include "../logic/display_api.h"

#define CONSTANTS_FILENAME "ck-calc.constants"

static void rebuild(AppState *app);

static void constants_path(char *out, size_t out_size)
{
    config_build_path(out, out_size, CONSTANTS_FILENAME);
}

void constants_menu_load(AppState *app)
{
    if (!app) return;
    char path[1024];
    constants_path(path, sizeof(path));
    constants_init(&app->constants);
    constants_load(&app->constants, path);     /* no file yet: an empty table */
}

static void save(AppState *app)
{
    char path[1024];
    constants_path(path, sizeof(path));
    constants_save(&app->constants, path);
}

/* The widget's own name is the name of the constant. */
static void cb_use(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)call_data;
    AppState *app = (AppState *)client_data;
    const Constant *entry = constants_find(&app->constants, XtName(w));
    if (!entry) return;
    if (app->mode == 1) {
        ck_calc_insert_name(app, entry->name);
    } else {
        ck_calc_use_value(app, entry->value);
    }
    ck_calc_ensure_keyboard_focus(app);
}

static void cb_remove(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)call_data;
    AppState *app = (AppState *)client_data;
    if (constants_remove(&app->constants, XtName(w))) {
        save(app);
        rebuild(app);
    }
    ck_calc_ensure_keyboard_focus(app);
}

static void set_prompt(Widget dialog, const char *text)
{
    XmString label = XmStringCreateLocalized((char *)text);
    XtVaSetValues(dialog, XmNselectionLabelString, label, NULL);
    XmStringFree(label);
}

static void cb_store_ok(Widget dialog, XtPointer client_data, XtPointer call_data)
{
    AppState *app = (AppState *)client_data;
    XmSelectionBoxCallbackStruct *cbs = (XmSelectionBoxCallbackStruct *)call_data;
    char *typed = NULL;
    if (!cbs || !XmStringGetLtoR(cbs->value, XmFONTLIST_DEFAULT_TAG, &typed) || !typed) return;

    /* blanks around the name are not part of it; capitals are accepted and lowered */
    char name[64];
    size_t n = 0;
    for (const char *p = typed; *p && n + 1 < sizeof(name); ++p) {
        if (*p == ' ' || *p == '\t') continue;
        name[n++] = (char)tolower((unsigned char)*p);
    }
    name[n] = '\0';
    XtFree(typed);

    DD value;
    if (!constant_name_valid(name)) {
        set_prompt(dialog, "A name is letters and digits, begins with a letter, has at most 12\n"
                           "characters and is not one the calculator uses itself (pi, e, sin, ...).\n"
                           "Name:");
        return;                                  /* the dialog stays for another try */
    }
    if (!ck_calc_current_value(app, &value)) {
        set_prompt(dialog, "The display holds no value to store.\nName:");
        return;
    }
    if (!constants_set(&app->constants, name, value)) {
        set_prompt(dialog, "The list is full. Remove a constant first.\nName:");
        return;
    }
    save(app);
    rebuild(app);
    XtUnmanageChild(dialog);
    ck_calc_ensure_keyboard_focus(app);
}

static void cb_store_cancel(Widget dialog, XtPointer client_data, XtPointer call_data)
{
    (void)call_data;
    XtUnmanageChild(dialog);
    ck_calc_ensure_keyboard_focus((AppState *)client_data);
}

static void cb_store(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    AppState *app = (AppState *)client_data;
    static Widget dialog = NULL;
    if (!dialog) {
        Arg args[4];
        int n = 0;
        XmString title = XmStringCreateLocalized("Store Value");
        XtSetArg(args[n], XmNdialogTitle, title); n++;
        XtSetArg(args[n], XmNautoUnmanage, False); n++;
        XtSetArg(args[n], XmNdialogStyle, XmDIALOG_PRIMARY_APPLICATION_MODAL); n++;
        dialog = XmCreatePromptDialog(app->shell, "storeDialog", args, n);
        XmStringFree(title);
        XtUnmanageChild(XmSelectionBoxGetChild(dialog, XmDIALOG_HELP_BUTTON));
        XtAddCallback(dialog, XmNokCallback, cb_store_ok, app);
        XtAddCallback(dialog, XmNcancelCallback, cb_store_cancel, app);
    }
    set_prompt(dialog, "Store the value on the display under a name.\nName:");
    XmString empty = XmStringCreateLocalized("");
    XtVaSetValues(dialog, XmNtextString, empty, NULL);
    XmStringFree(empty);
    XtManageChild(dialog);
}

static void rebuild(AppState *app)
{
    Widget pane = app->constants_menu;
    if (!pane) return;
    /* empty the pane, then fill it from the table */
    WidgetList children = NULL;
    Cardinal count = 0;
    XtVaGetValues(pane, XmNchildren, &children, XmNnumChildren, &count, NULL);
    for (Cardinal i = count; i > 0; --i) {
        XtDestroyWidget(children[i - 1]);
    }

    for (size_t i = 0; i < app->constants.count; ++i) {
        const Constant *c = &app->constants.items[i];
        char value[MAX_DISPLAY_LEN], line[MAX_DISPLAY_LEN + 32];
        ck_calc_format_value(app, c->value, value, sizeof(value));
        snprintf(line, sizeof(line), "%s = %s", c->name, value);
        XmString label = XmStringCreateLocalized(line);
        Widget item = XtVaCreateManagedWidget(c->name, xmPushButtonWidgetClass, pane,
                                              XmNlabelString, label, NULL);
        XmStringFree(label);
        XtAddCallback(item, XmNactivateCallback, cb_use, app);
    }
    if (app->constants.count > 0) {
        XtVaCreateManagedWidget("separator", xmSeparatorGadgetClass, pane, NULL);
    }

    XmString store = XmStringCreateLocalized("Store Value As...");
    Widget store_item = XtVaCreateManagedWidget("storeItem", xmPushButtonWidgetClass, pane,
                                                XmNlabelString, store, XmNmnemonic, 'S', NULL);
    XmStringFree(store);
    XtAddCallback(store_item, XmNactivateCallback, cb_store, app);

    if (app->constants.count > 0) {
        Widget remove_pane = XmCreatePulldownMenu(pane, "removeMenu", NULL, 0);
        XmString remove = XmStringCreateLocalized("Remove");
        XtVaCreateManagedWidget("removeCascade", xmCascadeButtonWidgetClass, pane,
                                XmNlabelString, remove, XmNmnemonic, 'R',
                                XmNsubMenuId, remove_pane, NULL);
        XmStringFree(remove);
        for (size_t i = 0; i < app->constants.count; ++i) {
            XmString label = XmStringCreateLocalized(app->constants.items[i].name);
            Widget item = XtVaCreateManagedWidget(app->constants.items[i].name, xmPushButtonWidgetClass,
                                                  remove_pane, XmNlabelString, label, NULL);
            XmStringFree(label);
            XtAddCallback(item, XmNactivateCallback, cb_remove, app);
        }
    }
}

void constants_menu_create(AppState *app, Widget menubar)
{
    if (!app || !menubar) return;
    app->constants_menu = XmCreatePulldownMenu(menubar, "constantsMenu", NULL, 0);
    XmString title = XmStringCreateLocalized("Constants");
    XtVaCreateManagedWidget("constantsCascade", xmCascadeButtonWidgetClass, menubar,
                            XmNlabelString, title, XmNmnemonic, 'C',
                            XmNsubMenuId, app->constants_menu, NULL);
    XmStringFree(title);
    rebuild(app);
}
