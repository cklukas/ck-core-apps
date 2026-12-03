#include "ck-tasks-tabs.h"
#include "ck-tasks-ctrl.h"
#include "ck-tasks-ui-helpers.h"

#include <Xm/Form.h>
#include <Xm/Frame.h>
#include <Xm/LabelG.h>
#include <Xm/PanedW.h>
#include <Xm/PushBG.h>
#include <Xm/ToggleBG.h>
#include <Xm/Separator.h>

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

static const TableColumnDef services_columns[] = {
    {"serviceOrder", "Order", TABLE_ALIGN_RIGHT, True, True, 0},
    {"serviceName", "Service", TABLE_ALIGN_LEFT, False, True, 0},
    {"serviceState", "State", TABLE_ALIGN_LEFT, False, True, 0},
};

#define SERVICE_COLUMN_COUNT (sizeof(services_columns) / sizeof(services_columns[0]))

static const TableColumnDef services_info_columns[] = {
    {"serviceInfoField", "Field", TABLE_ALIGN_LEFT, False, False, 0},
    {"serviceInfoValue", "Value", TABLE_ALIGN_LEFT, False, False, 0},
};

#define SERVICE_INFO_COLUMN_COUNT (sizeof(services_info_columns) / sizeof(services_info_columns[0]))

static void services_set_info_visible(TasksUi *ui, Boolean visible);
static void services_update_info_panel(TasksUi *ui, const TasksServiceEntry *entry);
static void services_set_selection(TasksUi *ui, Widget row_widget, int index);
static void services_clear_selection(TasksUi *ui);
static void on_services_row_press(Widget widget, XtPointer client, XEvent *event, Boolean *continue_to_dispatch);
static void on_services_info_frame_configure(Widget widget, XtPointer client, XEvent *event, Boolean *continue_to_dispatch);

static Dimension services_get_pane_available_height(TasksUi *ui, Dimension *out_pane_height,
                                                    Dimension *out_spacing);

static Boolean services_debug_split_enabled(void)
{
    static int services_debug = -1;
    if (services_debug < 0) {
        const char *env = getenv("CK_TASKS_DEBUG_SERVICES_SPLIT");
        services_debug = (env && env[0] && strcmp(env, "0") != 0) ? 1 : 0;
    }
    return services_debug ? True : False;
}

static Dimension services_clamp_info_height(TasksUi *ui, Dimension desired, Dimension *out_max)
{
    if (!ui || !ui->services_info_frame) return desired;
    Dimension pane_height = 0;
    Dimension spacing = 0;
    Dimension split_height = 0;
    Dimension table_min = 120;
    Dimension info_min = 96;
    XtVaGetValues(ui->services_info_frame, XmNpaneMinimum, &info_min, NULL);
    if (ui->services_pane) {
        XtVaGetValues(ui->services_pane, XmNheight, &pane_height, XmNspacing, &spacing, NULL);
    }
    if (ui->services_split_line && XtIsManaged(ui->services_split_line)) {
        XtVaGetValues(ui->services_split_line, XmNheight, &split_height, NULL);
    }
    if (ui->services_table) {
        Widget table_widget = ck_table_get_widget(ui->services_table);
        if (table_widget) {
            XtVaGetValues(table_widget, XmNpaneMinimum, &table_min, NULL);
        }
    }
    Dimension max_height = 0;
    Dimension reserved = spacing + split_height;
    if (pane_height > 0 && pane_height > table_min + reserved + info_min) {
        max_height = pane_height - table_min - reserved;
    }
    if (desired < info_min) desired = info_min;
    if (max_height > 0 && desired > max_height) desired = max_height;
    if (out_max) {
        *out_max = max_height;
    }
    return desired;
}

static Dimension services_get_pane_available_height(TasksUi *ui, Dimension *out_pane_height,
                                                    Dimension *out_spacing)
{
    Dimension pane_height = 0;
    Dimension spacing = 0;
    Dimension split_height = 0;
    if (ui && ui->services_pane) {
        XtVaGetValues(ui->services_pane, XmNheight, &pane_height, XmNspacing, &spacing, NULL);
    }
    if (ui && ui->services_split_line && XtIsManaged(ui->services_split_line)) {
        XtVaGetValues(ui->services_split_line, XmNheight, &split_height, NULL);
    }
    Dimension available = 0;
    Dimension reserved = spacing + split_height;
    if (pane_height > reserved) {
        available = pane_height - reserved;
    } else if (pane_height > 0) {
        available = pane_height;
    }
    if (out_pane_height) *out_pane_height = pane_height;
    if (out_spacing) *out_spacing = spacing;
    return available;
}

static void on_services_show_disabled_changed(Widget widget, XtPointer client, XtPointer call)
{
    (void)call;
    TasksUi *ui = (TasksUi *)client;
    if (!ui || !widget) return;
    Boolean state = XmToggleButtonGadgetGetState(widget);
    if (ui->services_show_disabled == state) return;
    services_clear_selection(ui);
    ui->services_show_disabled = state;
    if (ui->controller) {
        tasks_ctrl_set_show_disabled_services(ui->controller, state);
    }
}

static void ensure_services_row_capacity(TasksUi *ui, int needed)
{
    if (!ui || needed <= ui->services_row_capacity) return;
    int new_cap = ui->services_row_capacity ? ui->services_row_capacity : 32;
    while (new_cap < needed) {
        new_cap *= 2;
    }
    TableRow **expanded = (TableRow **)realloc(ui->services_rows, sizeof(TableRow *) * new_cap);
    if (!expanded) return;
    if (new_cap > ui->services_row_capacity) {
        memset(expanded + ui->services_row_capacity, 0, sizeof(TableRow *) * (new_cap - ui->services_row_capacity));
    }
    ui->services_rows = expanded;
    ui->services_row_capacity = new_cap;
}

static void services_set_info_visible(TasksUi *ui, Boolean visible)
{
    if (!ui || !ui->services_table || !ui->services_info_frame) return;
    ui->services_info_visible = visible;
    if (visible) {
        if (ui->services_split_line) {
            XtManageChild(ui->services_split_line);
        }
        XtManageChild(ui->services_info_frame);
    } else {
        XtUnmanageChild(ui->services_info_frame);
        if (ui->services_split_line) {
            XtUnmanageChild(ui->services_split_line);
        }
        Dimension pane_height = 0;
        Dimension spacing = 0;
        Dimension available = services_get_pane_available_height(ui, &pane_height, &spacing);
        if (ui->services_table && available > 0) {
            Widget table_widget = ck_table_get_widget(ui->services_table);
            if (table_widget) {
                XtVaSetValues(table_widget, XmNheight, available, NULL);
            }
        }
    }
}

static void services_update_info_panel(TasksUi *ui, const TasksServiceEntry *entry)
{
    if (!ui || !ui->services_info_table || !entry) return;
    ck_table_clear(ui->services_info_table);

    const char *file_path = entry->filename_path[0] ? entry->filename_path : "(none)";
    const char *link_path = entry->symlink_path[0] ? entry->symlink_path : "(none)";
    const char *values_path[] = {"File path", file_path};
    ck_table_add_row(ui->services_info_table, values_path);
    const char *values_link[] = {"Symlink path", link_path};
    ck_table_add_row(ui->services_info_table, values_link);

    for (int i = 0; i < entry->info_count; ++i) {
        const char *field_values[] = {
            entry->info_fields[i].key,
            entry->info_fields[i].value,
        };
        ck_table_add_row(ui->services_info_table, field_values);
    }
}

static void services_apply_info_pane_height(TasksUi *ui)
{
    if (!ui || !ui->services_info_frame) return;
    Dimension desired = ui->services_info_height;
    Dimension max_height = 0;
    if (!ui->services_info_height_set) {
        Dimension pane_height = 0;
        Dimension spacing = 0;
        Dimension available = services_get_pane_available_height(ui, &pane_height, &spacing);
        if (services_debug_split_enabled()) {
            fprintf(stderr,
                    "[ck-tasks] services pane detected height=%u spacing=%u available=%u\n",
                    (unsigned)pane_height, (unsigned)spacing, (unsigned)available);
        }
        if (available > 0) {
            desired = available / 2;
        } else {
            desired = 180;
        }
    }
    desired = services_clamp_info_height(ui, desired, &max_height);
    Dimension pane_height = 0;
    Dimension spacing = 0;
    Dimension available = services_get_pane_available_height(ui, &pane_height, &spacing);
    Dimension table_height = 0;
    if (available > desired) {
        table_height = available - desired;
    }
    if (services_debug_split_enabled()) {
        fprintf(stderr,
                "[ck-tasks] services split final=%u max=%u table=%u\n",
                (unsigned)desired,
                (unsigned)max_height,
                (unsigned)table_height);
    }
    ui->services_info_height = desired;
    ui->services_info_ignore_configure = 2;
    XtVaSetValues(ui->services_info_frame,
                  XmNpaneMaximum, max_height ? max_height : (Dimension)(desired * 4),
                  XmNheight, desired,
                  XmNallowResize, True,
                  NULL);
    if (ui->services_table && table_height > 0) {
        Widget table_widget = ck_table_get_widget(ui->services_table);
        if (table_widget) {
            XtVaSetValues(table_widget,
                          XmNheight, table_height,
                          NULL);
        }
    }
}

static void on_services_info_frame_configure(Widget widget, XtPointer client, XEvent *event, Boolean *continue_to_dispatch)
{
    (void)continue_to_dispatch;
    if (!widget || !client || !event) return;
    if (event->type != ConfigureNotify) return;
    TasksUi *ui = (TasksUi *)client;
    if (!ui || widget != ui->services_info_frame) return;
    if (!ui->services_info_visible) return;
    if (!XtIsManaged(widget)) return;
    Dimension height = 0;
    XtVaGetValues(widget, XmNheight, &height, NULL);
    if (height == 0) return;
    Dimension info_min = 96;
    XtVaGetValues(widget, XmNpaneMinimum, &info_min, NULL);
    if (ui->services_info_ignore_configure > 0 &&
        (height == ui->services_info_height || height == info_min)) {
        ui->services_info_ignore_configure--;
        return;
    }
    Dimension pane_height = 0;
    Dimension spacing = 0;
    Dimension available = services_get_pane_available_height(ui, &pane_height, &spacing);
    if (services_debug_split_enabled()) {
        fprintf(stderr,
                "[ck-tasks] services info resize height=%u pane=%u spacing=%u available=%u\n",
                (unsigned)height, (unsigned)pane_height, (unsigned)spacing, (unsigned)available);
    }
    Dimension table_height = 0;
    if (available > height) {
        table_height = available - height;
    }
    if (ui->services_table && table_height > 0) {
        Widget table_widget = ck_table_get_widget(ui->services_table);
        if (table_widget) {
            XtVaSetValues(table_widget, XmNheight, table_height, NULL);
        }
    }
    if (!ui->services_info_height_set) {
        if (height == info_min) {
            return;
        }
    } else if (height < info_min) {
        return;
    }
    if (ui->services_info_height_set) {
        Dimension delta = (ui->services_info_height > height)
                              ? (ui->services_info_height - height)
                              : (height - ui->services_info_height);
        if (delta < 8) {
            return;
        }
    }
    ui->services_info_height = height;
    ui->services_info_height_set = True;
}

static void services_update_action_buttons(TasksUi *ui)
{
    if (!ui) return;
    Boolean has_sel = (ui->services_selected_index >= 0 &&
                       ui->services_entries &&
                       ui->services_selected_index < ui->services_entries_count);
    if (ui->services_start_button) XtSetSensitive(ui->services_start_button, has_sel);
    if (ui->services_stop_button) XtSetSensitive(ui->services_stop_button, has_sel);
    if (ui->services_restart_button) XtSetSensitive(ui->services_restart_button, has_sel);
}

static void on_service_action_clicked(Widget widget, XtPointer client, XtPointer call)
{
    (void)call;
    TasksUi *ui = (TasksUi *)client;
    if (!ui || !ui->controller || !ui->services_selected_name[0]) return;
    const char *action = NULL;
    if (widget == ui->services_start_button) action = "start";
    else if (widget == ui->services_stop_button) action = "stop";
    else if (widget == ui->services_restart_button) action = "restart";
    if (!action) return;
    tasks_ctrl_request_service_action(ui->controller, ui->services_selected_name, action);
}

static void services_set_selection(TasksUi *ui, Widget row_widget, int index)
{
    if (!ui || !row_widget || index < 0) return;
    if (ui->services_selected_row && ui->services_selected_row != row_widget) {
        XtVaSetValues(ui->services_selected_row,
                      XmNshadowThickness, 1,
                      XmNshadowType, XmSHADOW_ETCHED_IN,
                      NULL);
    }
    ui->services_selected_row = row_widget;
    ui->services_selected_index = index;
    XtVaSetValues(row_widget,
                  XmNshadowThickness, 2,
                  XmNshadowType, XmSHADOW_ETCHED_IN,
                  NULL);
    if (ui->services_entries && index < ui->services_entries_count) {
        const TasksServiceEntry *entry = &ui->services_entries[index];
        snprintf(ui->services_selected_name, sizeof(ui->services_selected_name), "%s", entry->name);
        if (ui->services_info_title) {
            char title[192];
            snprintf(title, sizeof(title), "Service details: %s (%s)", entry->name, entry->state);
            tasks_ui_set_label_text(ui->services_info_title, title);
        }
        services_set_info_visible(ui, True);
        services_apply_info_pane_height(ui);
        services_update_info_panel(ui, entry);
    }
    services_update_action_buttons(ui);
    if (ui->controller) {
        tasks_ctrl_publish_state(ui->controller);
    }
}

static void services_clear_selection(TasksUi *ui)
{
    if (!ui) return;
    if (ui->services_selected_row) {
        XtVaSetValues(ui->services_selected_row,
                      XmNshadowThickness, 1,
                      XmNshadowType, XmSHADOW_ETCHED_IN,
                      NULL);
    }
    ui->services_selected_row = NULL;
    ui->services_selected_index = -1;
    ui->services_selected_name[0] = '\0';
    ui->services_updates_paused = False;
    services_set_info_visible(ui, False);
    services_update_action_buttons(ui);
    if (ui->controller) {
        tasks_ctrl_publish_state(ui->controller);
    }
}

Boolean tasks_ui_select_service_by_name(TasksUi *ui, const char *name)
{
    if (!ui || !name || !name[0] || !ui->services_entries) return False;
    for (int i = 0; i < ui->services_entries_count && i < ui->services_row_count; ++i) {
        if (strcmp(ui->services_entries[i].name, name) == 0 && ui->services_rows && ui->services_rows[i]) {
            Widget row_w = ck_table_row_get_widget(ui->services_rows[i]);
            if (row_w) {
                services_set_selection(ui, row_w, i);
                return True;
            }
        }
    }
    return False;
}

static void on_services_row_press(Widget widget, XtPointer client, XEvent *event, Boolean *continue_to_dispatch)
{
    (void)continue_to_dispatch;
    if (!widget || !client || !event) return;
    if (event->type != ButtonPress) return;
    TasksUi *ui = (TasksUi *)client;
    if (!ui) return;
    XtPointer user_data = NULL;
    XtVaGetValues(widget, XmNuserData, &user_data, NULL);
    int index = (int)(intptr_t)user_data - 1;
    if (index < 0) return;
    if (ui->services_selected_row == widget && ui->services_selected_index == index) {
        services_clear_selection(ui);
        return;
    }
    services_set_selection(ui, widget, index);
}

Widget tasks_ui_create_services_tab(TasksUi *ui)
{
    if (!ui) return NULL;
    Widget page = tasks_ui_create_page(ui, "servicesPage", TASKS_TAB_SERVICES,
                                       "Services", "Service status, start/stop controls, and dependencies.");
    if (!page) return NULL;

    ui->services_controls_form = XmCreateForm(page, "servicesControlsForm", NULL, 0);
    XtVaSetValues(ui->services_controls_form,
                  XmNfractionBase, 100,
                  XmNtopAttachment, XmATTACH_FORM,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNtopOffset, 4,
                  XmNleftOffset, 8,
                  XmNrightOffset, 8,
                  NULL);
    XtManageChild(ui->services_controls_form);

    XmString show_disabled_label = tasks_ui_make_string("Show disabled");
    ui->services_show_disabled_toggle = XtVaCreateManagedWidget(
        "servicesShowDisabledToggle",
        xmToggleButtonGadgetClass, ui->services_controls_form,
        XmNlabelString, show_disabled_label,
        XmNrightAttachment, XmATTACH_FORM,
        XmNtopAttachment, XmATTACH_FORM,
        XmNbottomAttachment, XmATTACH_FORM,
        XmNset, ui->services_show_disabled,
        NULL);
    XmStringFree(show_disabled_label);
    XtAddCallback(ui->services_show_disabled_toggle, XmNvalueChangedCallback,
                  on_services_show_disabled_changed, (XtPointer)ui);

    XmString restart_lbl = tasks_ui_make_string("Restart");
    ui->services_restart_button = XtVaCreateManagedWidget(
        "servicesRestartButton",
        xmPushButtonGadgetClass, ui->services_controls_form,
        XmNlabelString, restart_lbl,
        XmNrightAttachment, XmATTACH_WIDGET,
        XmNrightWidget, ui->services_show_disabled_toggle,
        XmNrightOffset, 10,
        XmNtopAttachment, XmATTACH_FORM,
        XmNbottomAttachment, XmATTACH_FORM,
        XmNmarginWidth, 8,
        XmNsensitive, False,
        NULL);
    XmStringFree(restart_lbl);
    XtAddCallback(ui->services_restart_button, XmNactivateCallback,
                  on_service_action_clicked, (XtPointer)ui);

    XmString stop_lbl = tasks_ui_make_string("Stop");
    ui->services_stop_button = XtVaCreateManagedWidget(
        "servicesStopButton",
        xmPushButtonGadgetClass, ui->services_controls_form,
        XmNlabelString, stop_lbl,
        XmNrightAttachment, XmATTACH_WIDGET,
        XmNrightWidget, ui->services_restart_button,
        XmNrightOffset, 6,
        XmNtopAttachment, XmATTACH_FORM,
        XmNbottomAttachment, XmATTACH_FORM,
        XmNmarginWidth, 8,
        XmNsensitive, False,
        NULL);
    XmStringFree(stop_lbl);
    XtAddCallback(ui->services_stop_button, XmNactivateCallback,
                  on_service_action_clicked, (XtPointer)ui);

    XmString start_lbl = tasks_ui_make_string("Start");
    ui->services_start_button = XtVaCreateManagedWidget(
        "servicesStartButton",
        xmPushButtonGadgetClass, ui->services_controls_form,
        XmNlabelString, start_lbl,
        XmNrightAttachment, XmATTACH_WIDGET,
        XmNrightWidget, ui->services_stop_button,
        XmNrightOffset, 6,
        XmNtopAttachment, XmATTACH_FORM,
        XmNbottomAttachment, XmATTACH_FORM,
        XmNmarginWidth, 8,
        XmNsensitive, False,
        NULL);
    XmStringFree(start_lbl);
    XtAddCallback(ui->services_start_button, XmNactivateCallback,
                  on_service_action_clicked, (XtPointer)ui);

    ui->services_info_label = XtVaCreateManagedWidget(
        "servicesInitInfoLabel",
        xmLabelGadgetClass, ui->services_controls_form,
        XmNalignment, XmALIGNMENT_BEGINNING,
        XmNleftAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_WIDGET,
        XmNrightWidget, ui->services_start_button,
        XmNleftOffset, 0,
        XmNrightOffset, 10,
        XmNtopAttachment, XmATTACH_FORM,
        XmNbottomAttachment, XmATTACH_FORM,
        NULL);
    ui->services_info_text[0] = '\0';
    tasks_ui_status_set_label_text(ui->services_info_label, ui->services_info_text,
                                   sizeof(ui->services_info_text),
                                   "Init system: detecting...");

    ui->services_pane = XmCreatePanedWindow(page, "servicesPane", NULL, 0);
    XtVaSetValues(ui->services_pane,
                  XmNtopAttachment, XmATTACH_WIDGET,
                  XmNtopWidget, ui->services_controls_form,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNbottomAttachment, XmATTACH_FORM,
                  XmNtopOffset, 8,
                  XmNbottomOffset, 8,
                  XmNleftOffset, 6,
                  XmNrightOffset, 6,
                  XmNspacing, 0,
                  NULL);
    XtManageChild(ui->services_pane);

    ui->services_table = ck_table_create_standard(ui->services_pane, "servicesTable",
                                                  services_columns, SERVICE_COLUMN_COUNT);
    if (!ui->services_table) {
        XmString message = tasks_ui_make_string("Unable to display services.");
        XtVaCreateManagedWidget(
            "servicesFallbackLabel",
            xmLabelGadgetClass, page,
            XmNlabelString, message,
            XmNalignment, XmALIGNMENT_CENTER,
            XmNtopAttachment, XmATTACH_WIDGET,
            XmNtopWidget, ui->services_controls_form,
            XmNbottomAttachment, XmATTACH_FORM,
            XmNleftAttachment, XmATTACH_FORM,
            XmNrightAttachment, XmATTACH_FORM,
            XmNmarginWidth, 8,
            XmNmarginHeight, 8,
            XmNtopOffset, 10,
            NULL);
        XmStringFree(message);
        return page;
    }

    Widget table_widget = ck_table_get_widget(ui->services_table);
    if (table_widget) {
        XtVaSetValues(table_widget,
                      XmNpaneMinimum, 120,
                      XmNmarginHeight, 0,
                      XmNmarginWidth, 0,
                      XmNallowResize, True,
                      NULL);
    }
    ck_table_set_grid(ui->services_table, True);
    ck_table_set_alternate_row_colors(ui->services_table, True);

    ui->services_split_line = XtVaCreateManagedWidget(
        "servicesSplitLine",
        xmSeparatorWidgetClass, ui->services_pane,
        XmNorientation, XmHORIZONTAL,
        XmNseparatorType, XmSINGLE_LINE,
        XmNmargin, 0,
        XmNheight, 10,
        NULL);
    XtVaSetValues(ui->services_split_line,
                  XmNpaneMinimum, 10,
                  XmNpaneMaximum, 10,
                  XmNallowResize, False,
                  NULL);

    ui->services_info_frame = XmCreateFrame(ui->services_pane, "servicesInfoFrame", NULL, 0);
    XtVaSetValues(ui->services_info_frame,
                  XmNshadowType, XmSHADOW_ETCHED_IN,
                  XmNshadowThickness, 0,
                  XmNheight, 180,
                  XmNpaneMinimum, 96,
                  XmNallowResize, True,
                  NULL);
    XtAddEventHandler(ui->services_info_frame, StructureNotifyMask, False,
                      on_services_info_frame_configure, (XtPointer)ui);
    Widget info_form = XmCreateForm(ui->services_info_frame, "servicesInfoForm", NULL, 0);
    XtVaSetValues(info_form,
                  XmNfractionBase, 100,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNtopAttachment, XmATTACH_FORM,
                  XmNbottomAttachment, XmATTACH_FORM,
                  XmNmarginWidth, 6,
                  XmNmarginHeight, 6,
                  NULL);
    XtManageChild(info_form);

    ui->services_info_title = XtVaCreateManagedWidget(
        "servicesInfoTitle",
        xmLabelGadgetClass, info_form,
        XmNalignment, XmALIGNMENT_BEGINNING,
        /* The form sizes the title; a title that resized itself made the
         * whole details pane as narrow as the service name. */
        XmNrecomputeSize, False,
        XmNleftAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM,
        XmNtopAttachment, XmATTACH_FORM,
        NULL);
    tasks_ui_set_label_text(ui->services_info_title, "Service details");

    ui->services_info_table = ck_table_create_standard(info_form, "servicesInfoTable",
                                                       services_info_columns, SERVICE_INFO_COLUMN_COUNT);
    if (ui->services_info_table) {
        Widget info_table_widget = ck_table_get_widget(ui->services_info_table);
        if (info_table_widget) {
            XtVaSetValues(info_table_widget,
                          XmNtopAttachment, XmATTACH_WIDGET,
                          XmNtopWidget, ui->services_info_title,
                          XmNleftAttachment, XmATTACH_FORM,
                          XmNrightAttachment, XmATTACH_FORM,
                          XmNbottomAttachment, XmATTACH_FORM,
                          XmNtopOffset, 6,
                          NULL);
        }
        ck_table_set_grid(ui->services_info_table, True);
        ck_table_set_alternate_row_colors(ui->services_info_table, True);
    }

    ui->services_row_count = 0;
    ui->services_row_capacity = 0;
    ui->services_entries = NULL;
    ui->services_entries_count = 0;
    ui->services_selected_row = NULL;
    ui->services_selected_index = -1;
    ui->services_updates_paused = False;
    ui->services_info_height = 0;
    ui->services_info_height_set = False;
    ui->services_info_visible = False;
    ui->services_info_ignore_configure = 0;
    services_set_info_visible(ui, False);
    return page;
}

void tasks_ui_destroy_services_tab(TasksUi *ui)
{
    if (!ui) return;
    if (ui->services_table) {
        ck_table_destroy(ui->services_table);
        ui->services_table = NULL;
    }
    if (ui->services_info_table) {
        ck_table_destroy(ui->services_info_table);
        ui->services_info_table = NULL;
    }
    free(ui->services_rows);
    ui->services_rows = NULL;
    ui->services_row_count = 0;
    ui->services_row_capacity = 0;
    ui->services_entries = NULL;
    ui->services_entries_count = 0;
    ui->services_controls_form = NULL;
    ui->services_show_disabled_toggle = NULL;
    ui->services_info_label = NULL;
    ui->services_pane = NULL;
    ui->services_info_frame = NULL;
    ui->services_info_title = NULL;
    ui->services_selected_row = NULL;
    ui->services_selected_index = -1;
    ui->services_updates_paused = False;
    ui->services_info_height = 0;
    ui->services_info_height_set = False;
    ui->services_info_visible = False;
    ui->services_info_ignore_configure = 0;
}

void tasks_ui_set_services_table(TasksUi *ui, const TasksServiceEntry *entries, int count,
                                 const TasksInitInfo *init_info)
{
    if (!ui || !ui->services_table) return;
    if (ui->services_updates_paused) return;
    ui->services_entries = entries;
    ui->services_entries_count = (entries && count > 0) ? count : 0;
    int desired = (entries && count > 0) ? count : 0;
    ensure_services_row_capacity(ui, desired);

    if (ui->services_info_label) {
        char info[160];
        const char *name = (init_info && init_info->init_name[0]) ? init_info->init_name : "unknown";
        const char *detail = (init_info && init_info->init_detail[0]) ? init_info->init_detail : NULL;
        if (detail && detail[0]) {
            snprintf(info, sizeof(info), "Init system: %s (%s)", name, detail);
        } else {
            snprintf(info, sizeof(info), "Init system: %s", name);
        }
        tasks_ui_status_set_label_text(ui->services_info_label, ui->services_info_text,
                                       sizeof(ui->services_info_text), info);
    }

    int old_count = ui->services_row_count;
    int common = (old_count < desired) ? old_count : desired;

    for (int i = 0; i < common; ++i) {
        const char *values[] = {
            entries[i].order,
            entries[i].name,
            entries[i].state,
        };
        const char *sort_values[] = {
            entries[i].order,
            NULL,
            NULL,
        };
        if (ui->services_rows && ui->services_rows[i]) {
            ck_table_update_row_with_sort_values(ui->services_rows[i], values, sort_values);
            Widget row_widget = table_row_get_widget(ui->services_rows[i]);
            if (row_widget) {
                XtVaSetValues(row_widget, XmNuserData, (XtPointer)(intptr_t)(i + 1), NULL);
            }
        }
    }

    for (int i = common; i < desired; ++i) {
        const char *values[] = {
            entries[i].order,
            entries[i].name,
            entries[i].state,
        };
        const char *sort_values[] = {
            entries[i].order,
            NULL,
            NULL,
        };
        TableRow *row = ck_table_add_row_with_sort_values(ui->services_table, values, sort_values);
        if (ui->services_rows) {
            ui->services_rows[i] = row;
        }
        Widget row_widget = ck_table_row_get_widget(row);
        if (row_widget) {
            XtVaSetValues(row_widget, XmNuserData, (XtPointer)(intptr_t)(i + 1), NULL);
            XtAddEventHandler(row_widget, ButtonPressMask, False, on_services_row_press, (XtPointer)ui);
        }
    }

    for (int i = desired; i < old_count; ++i) {
        if (ui->services_rows && ui->services_rows[i]) {
            ck_table_remove_row(ui->services_table, ui->services_rows[i]);
            ui->services_rows[i] = NULL;
        }
    }
    ui->services_row_count = desired;

    if (ui->services_selected_name[0]) {
        char saved_name[128];
        snprintf(saved_name, sizeof(saved_name), "%s", ui->services_selected_name);
        if (!tasks_ui_select_service_by_name(ui, saved_name)) {
            services_clear_selection(ui);
        }
    }
}
