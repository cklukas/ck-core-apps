#include "ck-tasks-tabs.h"
#include "ck-tasks-ctrl.h"
#include "ck-tasks-ui-helpers.h"
#include "ck-tasks-ui.h"

#include <Xm/DrawingA.h>
#include <Xm/Form.h>
#include <Xm/Frame.h>
#include <Xm/LabelG.h>
#include <Xm/RowColumn.h>
#include <Xm/ToggleBG.h>
#include <cairo/cairo.h>
#include <cairo/cairo-xlib.h>

#include <math.h>
#include <stdio.h>

#include "../ck-load/vertical_meter.h"

static void perf_draw_history_canvas(TasksUi *ui)
{
    if (!ui || !ui->perf_history_canvas || !XtIsRealized(ui->perf_history_canvas)) return;
    Display *dpy = XtDisplay(ui->perf_history_canvas);
    Window win = XtWindow(ui->perf_history_canvas);
    if (!dpy || !win) return;

    Dimension w_dim = 0, h_dim = 0;
    XtVaGetValues(ui->perf_history_canvas, XmNwidth, &w_dim, XmNheight, &h_dim, NULL);
    int w = (int)w_dim;
    int h = (int)h_dim;
    if (w < 16 || h < 16) return;

    int screen = DefaultScreen(dpy);
    Visual *visual = DefaultVisual(dpy, screen);
    int depth = DefaultDepth(dpy, screen);

    Pixmap pix = XCreatePixmap(dpy, win, (unsigned int)w, (unsigned int)h, (unsigned int)depth);
    cairo_surface_t *surf = cairo_xlib_surface_create(dpy, pix, visual, w, h);
    cairo_t *cr = cairo_create(surf);

    /* Dark oscilloscope recess */
    cairo_set_source_rgb(cr, 0.045, 0.085, 0.085);
    cairo_paint(cr);

    const TasksPerfHistory *hist = &ui->perf_history_snapshot;
    int nsamples = hist->sample_count;

    if (!ui->perf_per_core_mode) {
        double pad_l = 8.0, pad_r = 8.0, pad_t = 24.0, pad_b = 8.0;
        double pw = (double)w - pad_l - pad_r;
        double ph = (double)h - pad_t - pad_b;
        if (pw < 10.0) pw = 10.0;
        if (ph < 10.0) ph = 10.0;

        /* Gridlines */
        cairo_set_source_rgba(cr, 0.14, 0.34, 0.28, 0.85);
        cairo_set_line_width(cr, 1.0);
        for (int g = 0; g <= 4; ++g) {
            double gy = floor(pad_t + (ph * g) / 4.0) + 0.5;
            cairo_move_to(cr, pad_l, gy);
            cairo_line_to(cr, pad_l + pw, gy);
        }
        for (int gx = 0; gx <= 12; ++gx) {
            double x = floor(pad_l + (pw * gx) / 12.0) + 0.5;
            cairo_move_to(cr, x, pad_t);
            cairo_line_to(cr, x, pad_t + ph);
        }
        cairo_stroke(cr);

        /* Memory curve (cyan) */
        if (nsamples > 0) {
            int offset = TASKS_HISTORY_LEN - nsamples;
            cairo_new_path(cr);
            for (int i = 0; i < nsamples; ++i) {
                double x = pad_l + ((double)(offset + i) / (double)(TASKS_HISTORY_LEN - 1)) * pw;
                double v = (double)hist->mem_samples[i] / 100.0;
                if (v < 0.0) v = 0.0;
                if (v > 1.0) v = 1.0;
                double y = pad_t + ph * (1.0 - v);
                if (i == 0) cairo_move_to(cr, x, y);
                else cairo_line_to(cr, x, y);
            }
            cairo_set_source_rgb(cr, 0.27, 0.77, 1.0);
            cairo_set_line_width(cr, 1.8);
            cairo_stroke(cr);

            /* CPU curve (phosphor green with soft fill) */
            double first_x = pad_l + ((double)offset / (double)(TASKS_HISTORY_LEN - 1)) * pw;
            double last_x = pad_l + pw;
            cairo_new_path(cr);
            for (int i = 0; i < nsamples; ++i) {
                double x = pad_l + ((double)(offset + i) / (double)(TASKS_HISTORY_LEN - 1)) * pw;
                double v = (double)hist->cpu_samples[i] / 100.0;
                if (v < 0.0) v = 0.0;
                if (v > 1.0) v = 1.0;
                double y = pad_t + ph * (1.0 - v);
                if (i == 0) cairo_move_to(cr, x, y);
                else cairo_line_to(cr, x, y);
            }
            cairo_stroke_preserve(cr);
            cairo_line_to(cr, last_x, pad_t + ph);
            cairo_line_to(cr, first_x, pad_t + ph);
            cairo_close_path(cr);
            cairo_set_source_rgba(cr, 0.18, 0.90, 0.40, 0.16);
            cairo_fill(cr);

            cairo_new_path(cr);
            for (int i = 0; i < nsamples; ++i) {
                double x = pad_l + ((double)(offset + i) / (double)(TASKS_HISTORY_LEN - 1)) * pw;
                double v = (double)hist->cpu_samples[i] / 100.0;
                if (v < 0.0) v = 0.0;
                if (v > 1.0) v = 1.0;
                double y = pad_t + ph * (1.0 - v);
                if (i == 0) cairo_move_to(cr, x, y);
                else cairo_line_to(cr, x, y);
            }
            cairo_set_source_rgb(cr, 0.18, 0.92, 0.40);
            cairo_set_line_width(cr, 2.0);
            cairo_stroke(cr);
        }

        /* Header legend */
        int last_cpu = nsamples > 0 ? hist->cpu_samples[nsamples - 1] : 0;
        int last_mem = nsamples > 0 ? hist->mem_samples[nsamples - 1] : 0;
        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, 11.5);
        char cpu_lbl[64];
        snprintf(cpu_lbl, sizeof(cpu_lbl), "CPU History: %d%%", last_cpu);
        cairo_set_source_rgb(cr, 0.25, 0.95, 0.48);
        cairo_move_to(cr, pad_l + 2.0, 16.0);
        cairo_show_text(cr, cpu_lbl);

        char mem_lbl[64];
        snprintf(mem_lbl, sizeof(mem_lbl), "RAM History: %d%%", last_mem);
        cairo_set_source_rgb(cr, 0.35, 0.80, 1.0);
        cairo_move_to(cr, pad_l + 150.0, 16.0);
        cairo_show_text(cr, mem_lbl);
    } else {
        int cores = hist->cpu_count > 0 ? hist->cpu_count : 1;
        if (cores > TASKS_MAX_CPUS) cores = TASKS_MAX_CPUS;
        int cols = 1;
        while (cols * cols < cores && cols < 8) cols++;
        int rows = (cores + cols - 1) / cols;
        if (rows < 1) rows = 1;

        double gap = 6.0;
        double cw = ((double)w - gap * (cols + 1)) / (double)cols;
        double ch = ((double)h - gap * (rows + 1)) / (double)rows;
        if (cw < 20.0) cw = 20.0;
        if (ch < 20.0) ch = 20.0;

        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, 10.5);

        for (int c = 0; c < cores; ++c) {
            int r = c / cols;
            int col = c % cols;
            double x0 = gap + col * (cw + gap);
            double y0 = gap + r * (ch + gap);

            cairo_set_source_rgba(cr, 0.14, 0.34, 0.28, 0.9);
            cairo_set_line_width(cr, 1.0);
            cairo_rectangle(cr, floor(x0) + 0.5, floor(y0) + 0.5, floor(cw), floor(ch));
            cairo_stroke(cr);

            double mid_y = floor(y0 + ch * 0.5) + 0.5;
            cairo_set_source_rgba(cr, 0.12, 0.28, 0.22, 0.7);
            cairo_move_to(cr, x0 + 1.0, mid_y);
            cairo_line_to(cr, x0 + cw - 1.0, mid_y);
            cairo_stroke(cr);

            if (nsamples > 0) {
                int offset = TASKS_HISTORY_LEN - nsamples;
                cairo_new_path(cr);
                for (int i = 0; i < nsamples; ++i) {
                    double px = x0 + 2.0 + ((double)(offset + i) / (double)(TASKS_HISTORY_LEN - 1)) * (cw - 4.0);
                    double v = (double)hist->core_samples[c][i] / 100.0;
                    if (v < 0.0) v = 0.0;
                    if (v > 1.0) v = 1.0;
                    double py = y0 + 16.0 + (ch - 18.0) * (1.0 - v);
                    if (i == 0) cairo_move_to(cr, px, py);
                    else cairo_line_to(cr, px, py);
                }
                cairo_set_source_rgb(cr, 0.20, 0.92, 0.42);
                cairo_set_line_width(cr, 1.6);
                cairo_stroke(cr);
            }

            int last_v = nsamples > 0 ? hist->core_samples[c][nsamples - 1] : 0;
            char clbl[32];
            snprintf(clbl, sizeof(clbl), "CPU %d: %d%%", c, last_v);
            cairo_set_source_rgb(cr, 0.78, 0.95, 0.84);
            cairo_move_to(cr, x0 + 5.0, y0 + 12.0);
            cairo_show_text(cr, clbl);
        }
    }

    cairo_destroy(cr);
    cairo_surface_flush(surf);
    cairo_surface_destroy(surf);

    GC gc = DefaultGC(dpy, screen);
    XCopyArea(dpy, pix, win, gc, 0, 0, (unsigned int)w, (unsigned int)h, 0, 0);
    XFreePixmap(dpy, pix);
}

static void on_perf_canvas_expose(Widget w, XtPointer client, XtPointer call)
{
    (void)w;
    (void)call;
    perf_draw_history_canvas((TasksUi *)client);
}

static void on_perf_canvas_button(Widget w, XtPointer client, XEvent *event, Boolean *cont)
{
    (void)w;
    (void)cont;
    if (!event || event->type != ButtonPress || event->xbutton.button != Button1) return;
    TasksUi *ui = (TasksUi *)client;
    if (!ui) return;
    Time now = event->xbutton.time;
    if (ui->perf_last_click_time != 0 && (now - ui->perf_last_click_time) <= 350) {
        ui->perf_last_click_time = 0;
        tasks_ui_set_perf_mode(ui, ui->perf_per_core_mode ? False : True);
        return;
    }
    ui->perf_last_click_time = now;
}

static void on_perf_mode_toggled(Widget widget, XtPointer client, XtPointer call)
{
    (void)call;
    TasksUi *ui = (TasksUi *)client;
    if (!ui || !widget) return;
    if (!XmToggleButtonGadgetGetState(widget)) return;
    Boolean per_core = (widget == ui->perf_per_core_toggle) ? True : False;
    tasks_ui_set_perf_mode(ui, per_core);
}

void tasks_ui_set_perf_mode(TasksUi *ui, Boolean per_core)
{
    if (!ui) return;
    ui->perf_per_core_mode = per_core ? True : False;
    if (ui->perf_overall_toggle) {
        XmToggleButtonGadgetSetState(ui->perf_overall_toggle, !ui->perf_per_core_mode, False);
    }
    if (ui->perf_per_core_toggle) {
        XmToggleButtonGadgetSetState(ui->perf_per_core_toggle, ui->perf_per_core_mode, False);
    }
    perf_draw_history_canvas(ui);
    if (ui->controller) {
        tasks_ctrl_publish_state(ui->controller);
    }
}

static Widget create_meter_column(Widget parent, const char *label_text,
                                  Widget *out_meter, Widget *out_value_label)
{
    Widget col_form = XmCreateForm(parent, "meterColumn", NULL, 0);
    XtVaSetValues(col_form,
                  XmNfractionBase, 100,
                  XmNmarginWidth, 4,
                  XmNmarginHeight, 4,
                  NULL);
    XtManageChild(col_form);

    XmString label = tasks_ui_make_string(label_text);
    Widget label_widget = XtVaCreateManagedWidget(
        "meterLabel",
        xmLabelGadgetClass, col_form,
        XmNlabelString, label,
        XmNalignment, XmALIGNMENT_CENTER,
        XmNtopAttachment, XmATTACH_FORM,
        XmNleftAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM,
        XmNtopOffset, 2,
        NULL);
    XmStringFree(label);

    XmString initial = tasks_ui_make_string("-");
    Widget value_label = XtVaCreateManagedWidget(
        "meterValueLabel",
        xmLabelGadgetClass, col_form,
        XmNlabelString, initial,
        XmNalignment, XmALIGNMENT_CENTER,
        XmNbottomAttachment, XmATTACH_FORM,
        XmNleftAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM,
        XmNbottomOffset, 2,
        NULL);
    XmStringFree(initial);

    Arg args[8];
    int n = 0;
    XtSetArg(args[n], XmNwidth, 40); n++;
    XtSetArg(args[n], XmNheight, 84); n++;
    Widget meter = VerticalMeterCreate(col_form, "verticalMeter", args, n);
    XtVaSetValues(meter,
                  XmNtopAttachment, XmATTACH_WIDGET,
                  XmNtopWidget, label_widget,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNbottomAttachment, XmATTACH_WIDGET,
                  XmNbottomWidget, value_label,
                  XmNbottomOffset, 4,
                  NULL);
    VerticalMeterSetMaximum(meter, 100);
    VerticalMeterSetDefaultMaximum(meter, 100);
    VerticalMeterSetCellHeight(meter, 4);
    if (out_meter) *out_meter = meter;
    if (out_value_label) *out_value_label = value_label;
    XtManageChild(meter);
    return col_form;
}

static void add_performance_tab_content(TasksUi *ui, Widget page)
{
    XtVaSetValues(page, XmNfractionBase, 100, NULL);
    Widget mode_box = XmCreateRowColumn(page, "cpuModeBox", NULL, 0);
    XtVaSetValues(mode_box,
                  XmNorientation, XmHORIZONTAL,
                  XmNpacking, XmPACK_COLUMN,
                  XmNspacing, 12,
                  XmNtopAttachment, XmATTACH_FORM,
                  XmNtopOffset, 12,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNleftOffset, 12,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNrightOffset, 12,
                  XmNradioBehavior, True,
                  NULL);
    XmString overall = tasks_ui_make_string("Overall chart");
    ui->perf_overall_toggle = XtVaCreateManagedWidget(
        "cpuOverallMode",
        xmToggleButtonGadgetClass, mode_box,
        XmNlabelString, overall,
        XmNset, True,
        XmNindicatorType, XmONE_OF_MANY,
        NULL);
    XmStringFree(overall);
    XtAddCallback(ui->perf_overall_toggle, XmNvalueChangedCallback, on_perf_mode_toggled, ui);

    XmString divided = tasks_ui_make_string("Divided per-core chart");
    ui->perf_per_core_toggle = XtVaCreateManagedWidget(
        "cpuPerCoreMode",
        xmToggleButtonGadgetClass, mode_box,
        XmNlabelString, divided,
        XmNindicatorType, XmONE_OF_MANY,
        NULL);
    XmStringFree(divided);
    XtAddCallback(ui->perf_per_core_toggle, XmNvalueChangedCallback, on_perf_mode_toggled, ui);
    XtManageChild(mode_box);

    Widget meter_row = XmCreateForm(page, "performanceMeters", NULL, 0);
    XtVaSetValues(meter_row,
                  XmNfractionBase, 100,
                  XmNtopAttachment, XmATTACH_WIDGET,
                  XmNtopWidget, mode_box,
                  XmNtopOffset, 6,
                  XmNbottomAttachment, XmATTACH_POSITION,
                  XmNbottomPosition, 54,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNleftOffset, 12,
                  XmNrightOffset, 12,
                  NULL);
    XtManageChild(meter_row);

    Widget columns[5];
    columns[0] = create_meter_column(meter_row, "CPU", &ui->perf_cpu_meter, &ui->perf_cpu_value_label);
    columns[1] = create_meter_column(meter_row, "Memory", &ui->perf_mem_meter, &ui->perf_mem_value_label);
    columns[2] = create_meter_column(meter_row, "Load 1m", &ui->perf_load1_meter, &ui->perf_load1_value_label);
    columns[3] = create_meter_column(meter_row, "Load 5m", &ui->perf_load5_meter, &ui->perf_load5_value_label);
    columns[4] = create_meter_column(meter_row, "Load 15m", &ui->perf_load15_meter, &ui->perf_load15_value_label);

    for (int i = 0; i < 5; ++i) {
        if (!columns[i]) continue;
        XtVaSetValues(columns[i],
                      XmNtopAttachment, XmATTACH_FORM,
                      XmNbottomAttachment, XmATTACH_FORM,
                      XmNleftAttachment, XmATTACH_POSITION,
                      XmNleftPosition, i * 20,
                      XmNrightAttachment, XmATTACH_POSITION,
                      XmNrightPosition, (i + 1) * 20,
                      NULL);
    }

    Widget history_frame = XmCreateFrame(page, "historyFrame", NULL, 0);
    XtVaSetValues(history_frame,
                  XmNshadowType, XmSHADOW_IN,
                  XmNshadowThickness, 2,
                  XmNtopAttachment, XmATTACH_POSITION,
                  XmNtopPosition, 56,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNleftOffset, 10,
                  XmNrightOffset, 10,
                  XmNbottomAttachment, XmATTACH_FORM,
                  XmNbottomOffset, 8,
                  NULL);
    XtManageChild(history_frame);

    ui->perf_history_canvas = XtVaCreateManagedWidget(
        "perfHistoryCanvas",
        xmDrawingAreaWidgetClass, history_frame,
        XmNresizePolicy, XmRESIZE_NONE,
        XmNheight, 120,
        XmNmarginWidth, 0,
        XmNmarginHeight, 0,
        NULL);
    XtAddCallback(ui->perf_history_canvas, XmNexposeCallback, on_perf_canvas_expose, ui);
    XtAddCallback(ui->perf_history_canvas, XmNresizeCallback, on_perf_canvas_expose, ui);
    XtAddEventHandler(ui->perf_history_canvas, ButtonPressMask, False, on_perf_canvas_button, ui);
}

Widget tasks_ui_create_performance_tab(TasksUi *ui)
{
    Widget page = tasks_ui_create_page(ui, "performancePage", TASKS_TAB_PERFORMANCE,
                                       "Performance", "CPU / memory meters and graphs will live here.");
    add_performance_tab_content(ui, page);
    return page;
}

void tasks_ui_update_system_stats(TasksUi *ui, const TasksSystemStats *stats)
{
    if (!ui || !stats) return;
    char buffer[32];
    if (ui->perf_cpu_meter) {
        VerticalMeterSetValue(ui->perf_cpu_meter, stats->cpu_percent);
    }
    if (ui->perf_cpu_value_label) {
        snprintf(buffer, sizeof(buffer), "%d%%", stats->cpu_percent);
        tasks_ui_set_label_text(ui->perf_cpu_value_label, buffer);
    }
    if (ui->perf_mem_meter) {
        VerticalMeterSetValue(ui->perf_mem_meter, stats->memory_percent);
    }
    if (ui->perf_mem_value_label) {
        snprintf(buffer, sizeof(buffer), "%d%%", stats->memory_percent);
        tasks_ui_set_label_text(ui->perf_mem_value_label, buffer);
    }
    if (ui->status_cpu_label) {
        snprintf(buffer, sizeof(buffer), "CPU Usage: %d%%", stats->cpu_percent);
        Boolean changed = tasks_ui_status_set_label_text(ui->status_cpu_label, ui->status_cpu_text,
                                                         sizeof(ui->status_cpu_text), buffer);
        if (changed) {
            tasks_ui_statusbar_maybe_resize(ui);
        }
    }
    if (ui->status_memory_label) {
        double used_gb = (double)stats->mem_used_kb / (1024.0 * 1024.0);
        double total_gb = (double)stats->mem_total_kb / (1024.0 * 1024.0);
        char mem_buffer[128];
        snprintf(mem_buffer, sizeof(mem_buffer),
                 "Physical Memory: %d%% (%.1f GB/%.1f GB)",
                 stats->memory_percent, used_gb, total_gb);
        Boolean changed = tasks_ui_status_set_label_text(ui->status_memory_label, ui->status_memory_text,
                                                         sizeof(ui->status_memory_text), mem_buffer);
        if (changed) {
            tasks_ui_statusbar_maybe_resize(ui);
        }
    }
    int load_max = 100;
    if (stats->load1_percent > load_max) load_max = stats->load1_percent;
    if (stats->load5_percent > load_max) load_max = stats->load5_percent;
    if (stats->load15_percent > load_max) load_max = stats->load15_percent;
    if (ui->perf_load1_meter) {
        VerticalMeterSetMaximum(ui->perf_load1_meter, load_max);
        VerticalMeterSetValue(ui->perf_load1_meter, stats->load1_percent);
    }
    if (ui->perf_load1_value_label) {
        snprintf(buffer, sizeof(buffer), "%d%%", stats->load1_percent);
        tasks_ui_set_label_text(ui->perf_load1_value_label, buffer);
    }
    if (ui->perf_load5_meter) {
        VerticalMeterSetMaximum(ui->perf_load5_meter, load_max);
        VerticalMeterSetValue(ui->perf_load5_meter, stats->load5_percent);
    }
    if (ui->perf_load5_value_label) {
        snprintf(buffer, sizeof(buffer), "%d%%", stats->load5_percent);
        tasks_ui_set_label_text(ui->perf_load5_value_label, buffer);
    }
    if (ui->perf_load15_meter) {
        VerticalMeterSetMaximum(ui->perf_load15_meter, load_max);
        VerticalMeterSetValue(ui->perf_load15_meter, stats->load15_percent);
    }
    if (ui->perf_load15_value_label) {
        snprintf(buffer, sizeof(buffer), "%d%%", stats->load15_percent);
        tasks_ui_set_label_text(ui->perf_load15_value_label, buffer);
    }
    if (tasks_model_get_perf_history(&ui->perf_history_snapshot) == 0) {
        perf_draw_history_canvas(ui);
    }
}
