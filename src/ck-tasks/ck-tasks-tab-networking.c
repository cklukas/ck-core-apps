#include "ck-tasks-tabs.h"
#include "ck-tasks-ui-helpers.h"

#include <Xm/DrawingA.h>
#include <Xm/Form.h>
#include <Xm/Frame.h>
#include <Xm/LabelG.h>
#include <cairo/cairo.h>
#include <cairo/cairo-xlib.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const TableColumnDef net_columns[] = {
    {"netIf", "Interface", TABLE_ALIGN_LEFT, False, True, 0},
    {"netState", "State", TABLE_ALIGN_LEFT, False, True, 0},
    {"netIp", "IPv4 Address", TABLE_ALIGN_LEFT, False, True, 0},
    {"netRxRate", "RX Rate", TABLE_ALIGN_RIGHT, True, True, 0},
    {"netTxRate", "TX Rate", TABLE_ALIGN_RIGHT, True, True, 0},
    {"netRxTotal", "Total RX", TABLE_ALIGN_RIGHT, True, True, 0},
    {"netTxTotal", "Total TX", TABLE_ALIGN_RIGHT, True, True, 0},
};

#define NET_COLUMN_COUNT (sizeof(net_columns) / sizeof(net_columns[0]))

static void ensure_net_row_capacity(TasksUi *ui, int needed)
{
    if (!ui || needed <= ui->net_row_capacity) return;
    int new_cap = ui->net_row_capacity ? ui->net_row_capacity : 16;
    while (new_cap < needed) new_cap *= 2;
    TableRow **expanded = (TableRow **)realloc(ui->net_rows, sizeof(TableRow *) * (size_t)new_cap);
    if (!expanded) return;
    memset(expanded + ui->net_row_capacity, 0,
           sizeof(TableRow *) * (size_t)(new_cap - ui->net_row_capacity));
    ui->net_rows = expanded;
    ui->net_row_capacity = new_cap;
}

static void net_draw_history_canvas(TasksUi *ui)
{
    if (!ui || !ui->net_history_canvas || !XtIsRealized(ui->net_history_canvas)) return;
    Display *dpy = XtDisplay(ui->net_history_canvas);
    Window win = XtWindow(ui->net_history_canvas);
    if (!dpy || !win) return;

    Dimension w_dim = 0, h_dim = 0;
    XtVaGetValues(ui->net_history_canvas, XmNwidth, &w_dim, XmNheight, &h_dim, NULL);
    int w = (int)w_dim;
    int h = (int)h_dim;
    if (w < 16 || h < 16) return;

    int screen = DefaultScreen(dpy);
    Visual *visual = DefaultVisual(dpy, screen);
    int depth = DefaultDepth(dpy, screen);

    Pixmap pix = XCreatePixmap(dpy, win, (unsigned int)w, (unsigned int)h, (unsigned int)depth);
    cairo_surface_t *surf = cairo_xlib_surface_create(dpy, pix, visual, w, h);
    cairo_t *cr = cairo_create(surf);

    cairo_set_source_rgb(cr, 0.045, 0.085, 0.085);
    cairo_paint(cr);

    double pad_l = 8.0, pad_r = 8.0, pad_t = 24.0, pad_b = 8.0;
    double pw = (double)w - pad_l - pad_r;
    double ph = (double)h - pad_t - pad_b;
    if (pw < 10.0) pw = 10.0;
    if (ph < 10.0) ph = 10.0;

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

    const TasksNetHistory *hist = &ui->net_history_snapshot;
    int nsamples = hist->sample_count;
    double peak = hist->peak_bps > 1024.0 ? hist->peak_bps : 65536.0;

    if (nsamples > 0) {
        int offset = TASKS_HISTORY_LEN - nsamples;

        /* TX curve (amber) */
        cairo_new_path(cr);
        for (int i = 0; i < nsamples; ++i) {
            double x = pad_l + ((double)(offset + i) / (double)(TASKS_HISTORY_LEN - 1)) * pw;
            double v = hist->tx_bps_samples[i] / peak;
            if (v < 0.0) v = 0.0;
            if (v > 1.0) v = 1.0;
            double y = pad_t + ph * (1.0 - v);
            if (i == 0) cairo_move_to(cr, x, y);
            else cairo_line_to(cr, x, y);
        }
        cairo_set_source_rgb(cr, 1.0, 0.72, 0.22);
        cairo_set_line_width(cr, 1.8);
        cairo_stroke(cr);

        /* RX curve (green) */
        cairo_new_path(cr);
        for (int i = 0; i < nsamples; ++i) {
            double x = pad_l + ((double)(offset + i) / (double)(TASKS_HISTORY_LEN - 1)) * pw;
            double v = hist->rx_bps_samples[i] / peak;
            if (v < 0.0) v = 0.0;
            if (v > 1.0) v = 1.0;
            double y = pad_t + ph * (1.0 - v);
            if (i == 0) cairo_move_to(cr, x, y);
            else cairo_line_to(cr, x, y);
        }
        cairo_set_source_rgb(cr, 0.22, 0.94, 0.45);
        cairo_set_line_width(cr, 2.0);
        cairo_stroke(cr);
    }

    char peak_str[64];
    tasks_model_format_rate(peak, peak_str, sizeof(peak_str));
    char rx_str[64] = "0 B/s";
    char tx_str[64] = "0 B/s";
    if (nsamples > 0) {
        tasks_model_format_rate(hist->rx_bps_samples[nsamples - 1], rx_str, sizeof(rx_str));
        tasks_model_format_rate(hist->tx_bps_samples[nsamples - 1], tx_str, sizeof(tx_str));
    }

    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 11.5);

    char lbl[96];
    snprintf(lbl, sizeof(lbl), "RX: %s", rx_str);
    cairo_set_source_rgb(cr, 0.25, 0.95, 0.48);
    cairo_move_to(cr, pad_l + 2.0, 16.0);
    cairo_show_text(cr, lbl);

    snprintf(lbl, sizeof(lbl), "TX: %s", tx_str);
    cairo_set_source_rgb(cr, 1.0, 0.76, 0.28);
    cairo_move_to(cr, pad_l + 150.0, 16.0);
    cairo_show_text(cr, lbl);

    snprintf(lbl, sizeof(lbl), "Scale: %s", peak_str);
    cairo_set_source_rgb(cr, 0.72, 0.88, 0.80);
    cairo_move_to(cr, pad_l + 300.0, 16.0);
    cairo_show_text(cr, lbl);

    cairo_destroy(cr);
    cairo_surface_flush(surf);
    cairo_surface_destroy(surf);

    GC gc = DefaultGC(dpy, screen);
    XCopyArea(dpy, pix, win, gc, 0, 0, (unsigned int)w, (unsigned int)h, 0, 0);
    XFreePixmap(dpy, pix);
}

static void on_net_canvas_expose(Widget w, XtPointer client, XtPointer call)
{
    (void)w;
    (void)call;
    net_draw_history_canvas((TasksUi *)client);
}

Widget tasks_ui_create_networking_tab(TasksUi *ui)
{
    Widget page = tasks_ui_create_page(ui, "networkingPage", TASKS_TAB_NETWORKING,
                                       "Networking", "Live network adapters and throughput.");
    if (!page) return NULL;
    XtVaSetValues(page, XmNfractionBase, 100, NULL);

    ui->net_summary_label = XtVaCreateManagedWidget(
        "netSummaryLabel",
        xmLabelGadgetClass, page,
        XmNalignment, XmALIGNMENT_BEGINNING,
        XmNtopAttachment, XmATTACH_FORM,
        XmNleftAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM,
        XmNtopOffset, 8,
        XmNleftOffset, 10,
        XmNrightOffset, 10,
        NULL);
    ui->net_summary_text[0] = '\0';
    tasks_ui_status_set_label_text(ui->net_summary_label, ui->net_summary_text,
                                   sizeof(ui->net_summary_text),
                                   "Network Throughput — RX: 0 B/s   TX: 0 B/s");

    Widget chart_frame = XmCreateFrame(page, "netHistoryFrame", NULL, 0);
    XtVaSetValues(chart_frame,
                  XmNshadowType, XmSHADOW_IN,
                  XmNshadowThickness, 2,
                  XmNtopAttachment, XmATTACH_WIDGET,
                  XmNtopWidget, ui->net_summary_label,
                  XmNtopOffset, 6,
                  XmNbottomAttachment, XmATTACH_POSITION,
                  XmNbottomPosition, 48,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNleftOffset, 10,
                  XmNrightOffset, 10,
                  NULL);
    XtManageChild(chart_frame);

    ui->net_history_canvas = XtVaCreateManagedWidget(
        "netHistoryCanvas",
        xmDrawingAreaWidgetClass, chart_frame,
        XmNresizePolicy, XmRESIZE_NONE,
        XmNheight, 120,
        XmNmarginWidth, 0,
        XmNmarginHeight, 0,
        NULL);
    XtAddCallback(ui->net_history_canvas, XmNexposeCallback, on_net_canvas_expose, ui);
    XtAddCallback(ui->net_history_canvas, XmNresizeCallback, on_net_canvas_expose, ui);

    ui->net_table = ck_table_create_standard(page, "netAdaptersTable",
                                             net_columns, NET_COLUMN_COUNT);
    if (ui->net_table) {
        Widget table_w = ck_table_get_widget(ui->net_table);
        if (table_w) {
            XtVaSetValues(table_w,
                          XmNtopAttachment, XmATTACH_WIDGET,
                          XmNtopWidget, chart_frame,
                          XmNtopOffset, 10,
                          XmNleftAttachment, XmATTACH_FORM,
                          XmNrightAttachment, XmATTACH_FORM,
                          XmNbottomAttachment, XmATTACH_FORM,
                          XmNleftOffset, 10,
                          XmNrightOffset, 10,
                          XmNbottomOffset, 10,
                          NULL);
        }
        ck_table_set_grid(ui->net_table, True);
        ck_table_set_alternate_row_colors(ui->net_table, True);
    }

    return page;
}

void tasks_ui_destroy_networking_tab(TasksUi *ui)
{
    if (!ui) return;
    if (ui->net_table) {
        ck_table_destroy(ui->net_table);
        ui->net_table = NULL;
    }
    free(ui->net_rows);
    ui->net_rows = NULL;
    ui->net_row_count = 0;
    ui->net_row_capacity = 0;
}

void tasks_ui_set_networking_data(TasksUi *ui, const TasksNetInterfaceEntry *entries, int count,
                                  const TasksNetHistory *history)
{
    if (!ui) return;
    if (history) {
        ui->net_history_snapshot = *history;
    }

    double total_rx = 0.0;
    double total_tx = 0.0;
    int active_ifaces = 0;
    for (int i = 0; entries && i < count; ++i) {
        if (!entries[i].is_loopback) {
            total_rx += entries[i].rx_bytes_per_sec;
            total_tx += entries[i].tx_bytes_per_sec;
            if (strcmp(entries[i].operstate, "up") == 0 ||
                strcmp(entries[i].operstate, "unknown") == 0) {
                active_ifaces++;
            }
        }
    }

    if (ui->net_summary_label) {
        char rx_buf[48], tx_buf[48], summary[256];
        tasks_model_format_rate(total_rx, rx_buf, sizeof(rx_buf));
        tasks_model_format_rate(total_tx, tx_buf, sizeof(tx_buf));
        snprintf(summary, sizeof(summary),
                 "Adapters: %d (%d active)   |   Total RX: %s   |   Total TX: %s",
                 count > 0 ? count : 0, active_ifaces, rx_buf, tx_buf);
        tasks_ui_status_set_label_text(ui->net_summary_label, ui->net_summary_text,
                                       sizeof(ui->net_summary_text), summary);
    }

    net_draw_history_canvas(ui);

    if (!ui->net_table) return;
    int desired = (entries && count > 0) ? count : 0;
    ensure_net_row_capacity(ui, desired);

    int old_count = ui->net_row_count;
    int common = old_count < desired ? old_count : desired;

    for (int i = 0; i < desired; ++i) {
        char rx_rate[48], tx_rate[48], rx_tot[48], tx_tot[48];
        char rx_rate_sort[48], tx_rate_sort[48], rx_tot_sort[48], tx_tot_sort[48];
        tasks_model_format_rate(entries[i].rx_bytes_per_sec, rx_rate, sizeof(rx_rate));
        tasks_model_format_rate(entries[i].tx_bytes_per_sec, tx_rate, sizeof(tx_rate));
        tasks_model_format_bytes(entries[i].rx_bytes_total, rx_tot, sizeof(rx_tot));
        tasks_model_format_bytes(entries[i].tx_bytes_total, tx_tot, sizeof(tx_tot));
        snprintf(rx_rate_sort, sizeof(rx_rate_sort), "%.2f", entries[i].rx_bytes_per_sec);
        snprintf(tx_rate_sort, sizeof(tx_rate_sort), "%.2f", entries[i].tx_bytes_per_sec);
        snprintf(rx_tot_sort, sizeof(rx_tot_sort), "%llu", entries[i].rx_bytes_total);
        snprintf(tx_tot_sort, sizeof(tx_tot_sort), "%llu", entries[i].tx_bytes_total);

        const char *values[] = {
            entries[i].name,
            entries[i].operstate,
            entries[i].ipv4,
            rx_rate,
            tx_rate,
            rx_tot,
            tx_tot,
        };
        const char *sort_values[] = {
            NULL,
            NULL,
            NULL,
            rx_rate_sort,
            tx_rate_sort,
            rx_tot_sort,
            tx_tot_sort,
        };
        if (i < common && ui->net_rows && ui->net_rows[i]) {
            ck_table_update_row_with_sort_values(ui->net_rows[i], values, sort_values);
        } else {
            TableRow *row = ck_table_add_row_with_sort_values(ui->net_table, values, sort_values);
            if (ui->net_rows) ui->net_rows[i] = row;
        }
    }

    for (int i = desired; i < old_count; ++i) {
        if (ui->net_rows && ui->net_rows[i]) {
            ck_table_remove_row(ui->net_table, ui->net_rows[i]);
            ui->net_rows[i] = NULL;
        }
    }
    ui->net_row_count = desired;
}
