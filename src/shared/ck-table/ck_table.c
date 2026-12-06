#include "ck_table.h"

#include <X11/Xlib.h>
#include <X11/Intrinsic.h>
#include <X11/StringDefs.h>
#include <Xm/ArrowBG.h>
#include <Xm/Accessible.h>
#include <Xm/Frame.h>
#include <Xm/Form.h>
#include <Xm/LabelG.h>
#include <Xm/PushBG.h>
#include <Xm/ScrolledW.h>

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#include "../gridlayout/gridlayout.h"

#define CK_TABLE_VIRTUAL_DEFAULT_ROWS 32
#define CK_TABLE_VIRTUAL_DEFAULT_ROW_HEIGHT 24
#define CK_TABLE_MAX_A11Y_ROWS 96

typedef struct CkTableA11yCell {
    CkTable *table;
    int row_index;
    int col_index;
    XmAccessibleId cell_id;
} CkTableA11yCell;

typedef struct CkTableA11yRow {
    CkTable *table;
    int row_index;
    XmAccessibleId row_id;
    CkTableA11yCell *cells;
} CkTableA11yRow;

typedef struct {
    Widget row_form;
    Widget *cells;
    char **cell_text;
    Pixel *cell_fg;
    Pixel default_fg;
    int row_id;
    int entry_index;
    Boolean selected;
    Pixel normal_bg;
    Pixel select_bg;
    Boolean colors_init;
} CkTableVirtualRow;

struct CkTable {
    CkTableMode mode;
    TableColumnDef *columns;
    int column_count;

    TableWidget *table_widget;

    Widget scroll_window;
    GridLayout *grid;
    Widget header_form;
    Widget *header_buttons;
    Widget *header_indicators;
    CkTableVirtualRow *rows;
    int rows_alloc;
    int *row_order;
    int row_count;
    int row_start;
    int row_page_size;
    int row_height;
    TableSortDirection sort_direction;
    int sort_column;
    int selected_entry_index;

    const void *entries;
    CkTableCellTextFn text_fn;
    CkTableCellNumberFn number_fn;
    CkTableSortCompareFn compare_fn;
    void *callback_context;

    CkTableViewportChangedFn viewport_callback;
    void *viewport_context;

    CkTableVirtualSelectFn select_callback;
    void *select_context;

    CkTableVirtualActivateFn activate_callback;
    void *activate_context;

    CkTableVirtualContextFn context_callback;
    void *context_context;

    CkTableCellColorFn cell_color_fn;
    void *cell_color_context;

    int last_click_entry;
    Time last_click_time;

    char *table_name;
    int standard_selected_row;
    XmAccessibility *a11y;
    XmAccessibleId a11y_table_id;
    CkTableA11yRow *a11y_rows;
    int a11y_row_count;
    int a11y_row_cap;
};

static void ck_table_sync_a11y(CkTable *table);
static void ck_table_teardown_a11y(CkTable *table);

static XmString ck_table_make_string(const char *text)
{
    return XmStringCreateLocalized((String)(text ? text : ""));
}

static void ck_table_set_label_text(Widget widget, const char *text)
{
    if (!widget) return;
    XmString label = ck_table_make_string(text);
    XtVaSetValues(widget, XmNlabelString, label, NULL);
    XmStringFree(label);
}

static int ck_table_alignment_to_motif(TableAlignment alignment)
{
    switch (alignment) {
    case TABLE_ALIGN_CENTER:
        return XmALIGNMENT_CENTER;
    case TABLE_ALIGN_RIGHT:
        return XmALIGNMENT_END;
    case TABLE_ALIGN_LEFT:
    default:
        return XmALIGNMENT_BEGINNING;
    }
}

static void ck_table_virtual_update_viewport_metrics(CkTable *table)
{
    if (!table || !table->scroll_window) return;
    Dimension scroll_height = 0;
    XtVaGetValues(table->scroll_window, XmNheight, &scroll_height, NULL);
    int header_height = 0;
    if (table->header_form) {
        Dimension header_value = 0;
        XtVaGetValues(table->header_form, XmNheight, &header_value, NULL);
        header_height = (int)header_value;
    }
    if (table->rows_alloc > 0 && table->rows[0].row_form) {
        Dimension row_height = 0;
        XtVaGetValues(table->rows[0].row_form, XmNheight, &row_height, NULL);
        if (row_height > 0) {
            table->row_height = (int)row_height;
        }
    }
    int available_height = (int)scroll_height - header_height;
    if (available_height <= 0) {
        available_height = table->row_height;
    }
    int row_height = table->row_height > 0 ? table->row_height : CK_TABLE_VIRTUAL_DEFAULT_ROW_HEIGHT;
    int row_spacing = 0;
    if (table->grid) {
        row_spacing = gridlayout_get_row_spacing(table->grid);
    }
    int effective_row_height = row_height + row_spacing;
    if (effective_row_height <= 0) {
        effective_row_height = row_height;
    }
    int rows = available_height / effective_row_height;
    if (rows <= 0) rows = 1;
    table->row_page_size = rows;
}

static void ck_table_virtual_scroll_resize_cb(Widget widget,
                                              XtPointer client,
                                              XEvent *event,
                                              Boolean *continue_to_dispatch)
{
    (void)widget;
    (void)continue_to_dispatch;
    if (!event || event->type != ConfigureNotify) return;
    CkTable *table = (CkTable *)client;
    if (!table) return;
    ck_table_virtual_update_viewport_metrics(table);
    if (table->viewport_callback) {
        table->viewport_callback(table->viewport_context);
    }
}

static void ck_table_virtual_refresh_header(CkTable *table)
{
    if (!table || !table->header_buttons || !table->header_indicators) return;
    for (int col = 0; col < table->column_count; ++col) {
        Widget button = table->header_buttons[col];
        if (!button) continue;
        const char *label = table->columns[col].label ? table->columns[col].label : "";
        ck_table_set_label_text(button, label);

        Widget indicator = table->header_indicators[col];
        if (indicator) {
            Boolean active = (table->sort_column == col && table->sort_direction != TABLE_SORT_NONE);
            if (active) {
                Cardinal direction = (table->sort_direction == TABLE_SORT_DESCENDING)
                                         ? XmARROW_DOWN
                                         : XmARROW_UP;
                XtVaSetValues(indicator, XmNarrowDirection, direction, NULL);
                XtManageChild(indicator);
            } else {
                XtUnmanageChild(indicator);
            }
        }
    }
}

static const char *ck_table_virtual_get_text(CkTable *table, int row, int column,
                                            char *buffer, size_t buffer_len)
{
    if (!table || !table->text_fn) return "";
    return table->text_fn(table->callback_context, table->entries, row, column, buffer, buffer_len);
}

static double ck_table_virtual_get_number(CkTable *table, int row, int column, Boolean *has_value)
{
    if (!table || !table->number_fn) {
        if (has_value) *has_value = False;
        return 0.0;
    }
    return table->number_fn(table->callback_context, table->entries, row, column, has_value);
}

static CkTable *g_ck_table_sort_context = NULL;

static int ck_table_virtual_compare_rows(const void *a, const void *b)
{
    CkTable *table = g_ck_table_sort_context;
    int ia = *(const int *)a;
    int ib = *(const int *)b;
    if (!table || table->sort_direction == TABLE_SORT_NONE || table->sort_column < 0) {
        return ia - ib;
    }
    int column = table->sort_column;
    int cmp = 0;
    if (table->compare_fn) {
        cmp = table->compare_fn(table->callback_context, table->entries, ia, ib,
                                column, table->sort_direction);
    } else {
        if (column >= 0 && column < table->column_count && table->columns[column].numeric) {
            Boolean has_a = False;
            Boolean has_b = False;
            double da = ck_table_virtual_get_number(table, ia, column, &has_a);
            double db = ck_table_virtual_get_number(table, ib, column, &has_b);
            if (!has_a && !has_b) {
                cmp = 0;
            } else if (!has_a) {
                cmp = -1;
            } else if (!has_b) {
                cmp = 1;
            } else if (da < db) {
                cmp = -1;
            } else if (da > db) {
                cmp = 1;
            } else {
                cmp = 0;
            }
        } else {
            char va[128] = {0};
            char vb[128] = {0};
            const char *sa = ck_table_virtual_get_text(table, ia, column, va, sizeof(va));
            const char *sb = ck_table_virtual_get_text(table, ib, column, vb, sizeof(vb));
            if (!sa) sa = "";
            if (!sb) sb = "";
            cmp = strcoll(sa, sb);
        }
        if (table->sort_direction == TABLE_SORT_DESCENDING) cmp = -cmp;
    }
    if (cmp == 0) cmp = ia - ib;
    return cmp;
}

static void ck_table_virtual_apply_sort(CkTable *table)
{
    if (!table) return;
    if (!table->row_order || table->row_count <= 0) {
        ck_table_virtual_refresh_header(table);
        return;
    }
    for (int i = 0; i < table->row_count; ++i) {
        table->row_order[i] = i;
    }
    if (table->sort_direction != TABLE_SORT_NONE) {
        g_ck_table_sort_context = table;
        qsort(table->row_order, table->row_count, sizeof(int), ck_table_virtual_compare_rows);
        g_ck_table_sort_context = NULL;
    }
    ck_table_virtual_refresh_header(table);
}

static void ck_table_virtual_apply_row_selection(CkTableVirtualRow *row, Boolean selected)
{
    if (!row || !row->row_form) return;
    if (!row->colors_init) {
        /* The row is an XmForm: managers have no XmNselectColor resource, so
         * derive the select color from the background the way Motif does for
         * primitives.  Reading the missing resource left 0 (black on most
         * visuals) and hid the black cell text of the selected row. */
        Pixel bg = 0, fg = 0, ts = 0, bs = 0, sel = 0;
        XtVaGetValues(row->row_form,
                      XmNbackground, &bg,
                      XmNforeground, &fg,
                      XmNtopShadowColor, &ts,
                      NULL);
        Pixel row_fg = fg;
        Colormap cmap = 0;
        XtVaGetValues(row->row_form, XmNcolormap, &cmap, NULL);
        XmGetColors(XtScreen(row->row_form), cmap, bg, &fg, &ts, &bs, &sel);
        row->normal_bg = bg;
        row->select_bg = (sel != bg && sel != row_fg) ? sel : ts;
        row->colors_init = True;
    }
    if (row->selected == selected) return;
    row->selected = selected;
    XtVaSetValues(row->row_form,
                  XmNbackground, selected ? row->select_bg : row->normal_bg,
                  XmNshadowThickness, selected ? 2 : 0,
                  XmNshadowType, selected ? XmSHADOW_ETCHED_IN : XmSHADOW_OUT,
                  NULL);
    if (row->cells) {
        for (int col = 0; row->cells[col] != NULL; ++col) {
            /* handled in loop with column_count in caller if needed */
            break;
        }
    }
    if (XtIsRealized(row->row_form)) {
        XClearArea(XtDisplay(row->row_form), XtWindow(row->row_form), 0, 0, 0, 0, True);
    }
}

static void ck_table_virtual_handle_wheel(CkTable *table, unsigned int button)
{
    if (!table || table->mode != CK_TABLE_MODE_VIRTUAL) return;
    int delta = (button == Button4) ? -3 : (button == Button5 ? 3 : 0);
    if (delta == 0) return;
    int prev = table->row_start;
    ck_table_set_virtual_row_window(table, prev + delta);
    if (table->row_start != prev && table->viewport_callback) {
        table->viewport_callback(table->viewport_context);
    }
}

static void ck_table_virtual_on_wheel_press(Widget widget,
                                            XtPointer client,
                                            XEvent *event,
                                            Boolean *continue_to_dispatch)
{
    (void)widget;
    (void)continue_to_dispatch;
    if (!event || event->type != ButtonPress) return;
    if (event->xbutton.button == Button4 || event->xbutton.button == Button5) {
        ck_table_virtual_handle_wheel((CkTable *)client, event->xbutton.button);
    }
}

static void ck_table_virtual_on_row_press(Widget widget,
                                          XtPointer client,
                                          XEvent *event,
                                          Boolean *continue_to_dispatch)
{
    (void)continue_to_dispatch;
    if (!event || event->type != ButtonPress) return;
    CkTable *table = (CkTable *)client;
    if (!table) return;
    if (event->xbutton.button == Button4 || event->xbutton.button == Button5) {
        ck_table_virtual_handle_wheel(table, event->xbutton.button);
        return;
    }
    if (event->xbutton.button != Button1 && event->xbutton.button != Button3) return;
    if (!table->rows) return;
    int clicked_entry = -1;
    for (int i = 0; i < table->rows_alloc; ++i) {
        if (table->rows[i].row_form == widget && XtIsManaged(widget)) {
            clicked_entry = table->rows[i].entry_index;
            break;
        }
    }
    if (clicked_entry < 0 || clicked_entry >= table->row_count) return;

    Boolean is_double = False;
    if (event->xbutton.button == Button1) {
        if (table->last_click_entry == clicked_entry &&
            (event->xbutton.time - table->last_click_time) <= 400U) {
            is_double = True;
            table->last_click_entry = -1;
            table->last_click_time = 0;
        } else {
            table->last_click_entry = clicked_entry;
            table->last_click_time = event->xbutton.time;
        }
    } else {
        table->last_click_entry = -1;
        table->last_click_time = 0;
    }

    table->selected_entry_index = clicked_entry;
    for (int i = 0; i < table->rows_alloc; ++i) {
        if (!table->rows[i].row_form || !XtIsManaged(table->rows[i].row_form)) continue;
        Boolean is_sel = (table->rows[i].entry_index == table->selected_entry_index);
        ck_table_virtual_apply_row_selection(&table->rows[i], is_sel);
    }
    if (table->select_callback) {
        table->select_callback(table->select_context, clicked_entry);
    }
    if (event->xbutton.button == Button3) {
        if (table->context_callback) {
            table->context_callback(table->context_context, clicked_entry, &event->xbutton);
        }
    } else if (is_double && table->activate_callback) {
        table->activate_callback(table->activate_context, clicked_entry);
    }
}

static void ck_table_virtual_update_row(CkTable *table, CkTableVirtualRow *row, int entry_index)
{
    if (!table || !row || !table->entries) return;
    row->entry_index = entry_index;
    Boolean is_sel = (table->selected_entry_index >= 0 && entry_index == table->selected_entry_index);
    ck_table_virtual_apply_row_selection(row, is_sel);
    for (int col = 0; col < table->column_count; ++col) {
        char buffer[128];
        const char *value = ck_table_virtual_get_text(table, entry_index, col, buffer, sizeof(buffer));
        if (!value) value = "";
        const char *current = row->cell_text[col] ? row->cell_text[col] : "";
        if (strcmp(current, value) != 0) {
            free(row->cell_text[col]);
            row->cell_text[col] = strdup(value);
            ck_table_set_label_text(row->cells[col], value);
        }
        if (row->cell_fg && row->cells[col]) {
            Pixel target_fg = row->default_fg;
            if (table->cell_color_fn) {
                Pixel custom_fg = target_fg;
                if (table->cell_color_fn(table->cell_color_context, table->entries,
                                         entry_index, col, &custom_fg)) {
                    target_fg = custom_fg;
                }
            }
            if (row->cell_fg[col] != target_fg) {
                row->cell_fg[col] = target_fg;
                XtVaSetValues(row->cells[col], XmNforeground, target_fg, NULL);
            }
        }
    }
}

static void ck_table_virtual_refresh_rows(CkTable *table)
{
    if (!table || !table->grid) return;
    ck_table_virtual_update_viewport_metrics(table);
    int total_rows = table->row_count;
    int page_size = table->row_page_size;
    if (page_size <= 0) page_size = CK_TABLE_VIRTUAL_DEFAULT_ROWS;
    int max_start = total_rows > page_size ? total_rows - page_size : 0;
    if (table->row_start < 0) table->row_start = 0;
    if (table->row_start > max_start) table->row_start = max_start;
    int visible_rows = page_size;
    if (visible_rows <= 0) visible_rows = CK_TABLE_VIRTUAL_DEFAULT_ROWS;
    if (table->rows_alloc < visible_rows) {
        int needed = visible_rows;
        CkTableVirtualRow *expanded = (CkTableVirtualRow *)realloc(table->rows,
                                                                    sizeof(CkTableVirtualRow) * needed);
        if (!expanded) return;
        table->rows = expanded;
        for (int i = table->rows_alloc; i < needed; ++i) {
            CkTableVirtualRow *row = &table->rows[i];
            memset(row, 0, sizeof(*row));
            row->row_id = gridlayout_add_row(table->grid);
            row->row_form = gridlayout_get_row_form(table->grid, row->row_id);
            row->entry_index = -1;
            row->selected = False;
            if (!row->row_form) continue;
            XtAddEventHandler(row->row_form, ButtonPressMask, False,
                              ck_table_virtual_on_row_press, (XtPointer)table);
            row->cells = (Widget *)calloc(table->column_count, sizeof(Widget));
            row->cell_text = (char **)calloc(table->column_count, sizeof(char *));
            row->cell_fg = (Pixel *)calloc(table->column_count, sizeof(Pixel));
            if (!row->cells || !row->cell_text || !row->cell_fg) continue;
            XtVaGetValues(row->row_form, XmNforeground, &row->default_fg, NULL);
            for (int col = 0; col < table->column_count; ++col) {
                Widget cell = XmCreateLabelGadget(row->row_form, "ckTableCell", NULL, 0);
                XtVaSetValues(cell,
                              XmNalignment, ck_table_alignment_to_motif(table->columns[col].alignment),
                              XmNrecomputeSize, False,
                              XmNmarginWidth, 6,
                              XmNmarginHeight, 3,
                              XmNborderWidth, 1,
                              XmNshadowThickness, 1,
                              XmNshadowType, XmSHADOW_OUT,
                              NULL);
                gridlayout_add_cell(table->grid, row->row_id, col, cell, 1);
                row->cells[col] = cell;
                if (col == 0) {
                    XtVaGetValues(cell, XmNforeground, &row->default_fg, NULL);
                }
                row->cell_fg[col] = row->default_fg;
            }
            XtUnmanageChild(row->row_form);
        }
        table->rows_alloc = needed;
    }

    int available_rows = total_rows - table->row_start;
    if (available_rows < 0) available_rows = 0;
    if (visible_rows > available_rows) {
        visible_rows = available_rows;
    }

    for (int i = 0; i < visible_rows; ++i) {
        CkTableVirtualRow *row = &table->rows[i];
        if (!row || !row->row_form) continue;
        int dataset_index = table->row_start + i;
        if (dataset_index >= total_rows) break;
        int entry_index = table->row_order ? table->row_order[dataset_index] : dataset_index;
        ck_table_virtual_update_row(table, row, entry_index);
        if (!XtIsManaged(row->row_form)) {
            XtManageChild(row->row_form);
        }
    }
    for (int i = visible_rows; i < table->rows_alloc; ++i) {
        if (table->rows[i].row_form && XtIsManaged(table->rows[i].row_form)) {
            XtUnmanageChild(table->rows[i].row_form);
        }
    }
}

static void ck_table_virtual_release_rows(CkTable *table)
{
    if (!table || !table->rows) return;
    for (int i = 0; i < table->rows_alloc; ++i) {
        for (int col = 0; col < table->column_count; ++col) {
            free(table->rows[i].cell_text ? table->rows[i].cell_text[col] : NULL);
        }
        free(table->rows[i].cell_text);
        free(table->rows[i].cell_fg);
        free(table->rows[i].cells);
        if (table->rows[i].row_form && XtIsManaged(table->rows[i].row_form)) {
            XtUnmanageChild(table->rows[i].row_form);
        }
    }
    free(table->rows);
    table->rows = NULL;
    table->rows_alloc = 0;
}

static void ck_table_virtual_toggle_sort(CkTable *table, int column)
{
    if (!table || column < 0 || column >= table->column_count) return;
    if (table->sort_column != column) {
        table->sort_column = column;
        table->sort_direction = TABLE_SORT_ASCENDING;
    } else if (table->sort_direction == TABLE_SORT_ASCENDING) {
        table->sort_direction = TABLE_SORT_DESCENDING;
    } else if (table->sort_direction == TABLE_SORT_DESCENDING) {
        table->sort_direction = TABLE_SORT_NONE;
    } else {
        table->sort_direction = TABLE_SORT_ASCENDING;
    }
    ck_table_virtual_apply_sort(table);
    ck_table_virtual_refresh_rows(table);
}

static void ck_table_virtual_on_header_activate(Widget widget, XtPointer client, XtPointer call)
{
    (void)widget;
    (void)call;
    CkTable *table = (CkTable *)client;
    if (!table) return;
    XtPointer data = NULL;
    XtVaGetValues(widget, XmNuserData, &data, NULL);
    int column = (int)(intptr_t)data;
    if (column < 0 || column >= table->column_count) return;
    if (!table->columns[column].sortable) return;
    ck_table_virtual_toggle_sort(table, column);
}

static void ck_table_virtual_create_header(CkTable *table)
{
    if (!table || !table->grid) return;
    int header_row = gridlayout_add_row(table->grid);
    Widget header_form = gridlayout_get_row_form(table->grid, header_row);
    table->header_form = header_form;
    table->header_buttons = (Widget *)calloc(table->column_count, sizeof(Widget));
    table->header_indicators = (Widget *)calloc(table->column_count, sizeof(Widget));
    if (!header_form || !table->header_buttons || !table->header_indicators) return;

    for (int col = 0; col < table->column_count; ++col) {
        Widget header_frame = XmCreateFrame(header_form, "ckTableHeaderFrame", NULL, 0);
        XtVaSetValues(header_frame,
                      XmNshadowThickness, 2,
                      XmNshadowType, XmSHADOW_IN,
                      XmNmarginWidth, 0,
                      XmNmarginHeight, 2,
                      XmNborderWidth, 1,
                      XmNborderColor, BlackPixel(XtDisplay(header_frame),
                                                 DefaultScreen(XtDisplay(header_frame))),
                      NULL);

        Widget header_cell = XmCreateForm(header_frame, "ckTableHeaderCell", NULL, 0);
        XtVaSetValues(header_cell,
                      XmNfractionBase, 100,
                      XmNmarginWidth, 0,
                      XmNmarginHeight, 0,
                      XmNshadowThickness, 0,
                      XmNshadowType, XmSHADOW_OUT,
                      NULL);
        XtManageChild(header_cell);

        Widget indicator_form = XmCreateForm(header_cell, "ckTableHeaderIndicatorForm", NULL, 0);
        XtVaSetValues(indicator_form,
                      XmNrightAttachment, XmATTACH_FORM,
                      XmNtopAttachment, XmATTACH_FORM,
                      XmNbottomAttachment, XmATTACH_FORM,
                      XmNwidth, 18,
                      XmNborderWidth, 0,
                      XmNmarginWidth, 0,
                      XmNmarginHeight, 0,
                      XmNfractionBase, 100,
                      XmNshadowThickness, 0,
                      NULL);
        XtManageChild(indicator_form);

        Widget cell = XmCreatePushButtonGadget(header_cell, "ckTableHeaderButton", NULL, 0);
        XmString label = ck_table_make_string(table->columns[col].label);
        XtVaSetValues(cell,
                      XmNlabelString, label,
                      XmNalignment, ck_table_alignment_to_motif(table->columns[col].alignment),
                      XmNrecomputeSize, True,
                      XmNmarginWidth, 0,
                      XmNmarginLeft, 4,
                      XmNmarginRight, 2,
                      XmNmarginHeight, 0,
                      XmNmarginTop, 2,
                      XmNmarginBottom, 2,
                      XmNhighlightThickness, 0,
                      XmNborderWidth, 0,
                      XmNshadowThickness, 0,
                      XmNshadowType, XmSHADOW_OUT,
                      XmNleftAttachment, XmATTACH_FORM,
                      XmNrightAttachment, XmATTACH_WIDGET,
                      XmNrightWidget, indicator_form,
                      XmNtopAttachment, XmATTACH_FORM,
                      XmNbottomAttachment, XmATTACH_FORM,
                      XmNuserData, (XtPointer)(intptr_t)col,
                      NULL);
        XmStringFree(label);
        XtAddCallback(cell, XmNactivateCallback, ck_table_virtual_on_header_activate, table);
        table->header_buttons[col] = cell;

        Widget indicator = XtVaCreateManagedWidget(
            "ckTableHeaderSortIndicator",
            xmArrowButtonGadgetClass,
            indicator_form,
            XmNleftAttachment, XmATTACH_FORM,
            XmNrightAttachment, XmATTACH_FORM,
            XmNtopAttachment, XmATTACH_POSITION,
            XmNtopPosition, 25,
            XmNbottomAttachment, XmATTACH_POSITION,
            XmNbottomPosition, 75,
            XmNborderWidth, 0,
            XmNmarginWidth, 0,
            XmNmarginHeight, 0,
            XmNshadowThickness, 0,
            XmNtraversalOn, False,
            XmNuserData, (XtPointer)(intptr_t)col,
            NULL);
        XtAddCallback(indicator, XmNactivateCallback, ck_table_virtual_on_header_activate, table);
        XtUnmanageChild(indicator);
        table->header_indicators[col] = indicator;

        XtManageChild(cell);
        gridlayout_add_cell(table->grid, header_row, col, header_frame, 1);
    }
}

static TableColumnDef *ck_table_copy_columns(const TableColumnDef *columns, int column_count)
{
    if (!columns || column_count <= 0) return NULL;
    TableColumnDef *copy = (TableColumnDef *)calloc((size_t)column_count, sizeof(TableColumnDef));
    if (!copy) return NULL;
    for (int i = 0; i < column_count; ++i) {
        copy[i] = columns[i];
    }
    return copy;
}

static size_t ck_utf8_step(const unsigned char *p, size_t rem)
{
    if (!rem || *p < 0x80) return 1;
    if (rem >= 2 && *p >= 0xc2 && *p <= 0xdf && (p[1] & 0xc0) == 0x80) return 2;
    if (rem >= 3 && *p >= 0xe0 && *p <= 0xef &&
        (p[1] & 0xc0) == 0x80 && (p[2] & 0xc0) == 0x80 &&
        !(*p == 0xe0 && p[1] < 0xa0) && !(*p == 0xed && p[1] >= 0xa0)) return 3;
    if (rem >= 4 && *p >= 0xf0 && *p <= 0xf4 &&
        (p[1] & 0xc0) == 0x80 && (p[2] & 0xc0) == 0x80 && (p[3] & 0xc0) == 0x80 &&
        !(*p == 0xf0 && p[1] < 0x90) && !(*p == 0xf4 && p[1] >= 0x90)) return 4;
    return 1;
}

static char *ck_sanitize_utf8(const char *raw)
{
    const unsigned char *p = (const unsigned char *)(raw ? raw : "");
    size_t rem = strlen((const char *)p);
    char *out = XtMalloc((Cardinal)(rem * 3 + 1));
    char *dst = out;
    if (!out) return NULL;
    while (rem > 0) {
        size_t w = ck_utf8_step(p, rem);
        if (w == 1 && *p >= 0x80) {
            *dst++ = '?';
        } else {
            memcpy(dst, p, w);
            dst += w;
        }
        p += w;
        rem -= w;
    }
    *dst = '\0';
    return out;
}

static int ck_utf8_scalar_count(const char *utf8)
{
    const unsigned char *p = (const unsigned char *)(utf8 ? utf8 : "");
    size_t rem = strlen((const char *)p);
    int count = 0;
    while (rem > 0) {
        size_t w = ck_utf8_step(p, rem);
        p += w;
        rem -= w;
        ++count;
    }
    return count;
}

static char *ck_utf8_scalar_slice(const char *raw, int start, int end)
{
    char *clean = ck_sanitize_utf8(raw);
    if (!clean) return NULL;
    const unsigned char *p = (const unsigned char *)clean;
    size_t rem = strlen(clean);
    int idx = 0;
    const unsigned char *s_ptr = NULL;
    const unsigned char *e_ptr = NULL;
    if (start < 0 || end < start) {
        XtFree(clean);
        return NULL;
    }
    while (rem > 0) {
        if (idx == start) s_ptr = p;
        if (idx == end) { e_ptr = p; break; }
        size_t w = ck_utf8_step(p, rem);
        p += w;
        rem -= w;
        ++idx;
    }
    if (idx == start) s_ptr = p;
    if (idx == end) e_ptr = p;
    if (!s_ptr || !e_ptr || end > idx) {
        XtFree(clean);
        return NULL;
    }
    size_t bytes = (size_t)(e_ptr - s_ptr);
    char *res = XtMalloc((Cardinal)(bytes + 1));
    if (res) {
        memcpy(res, s_ptr, bytes);
        res[bytes] = '\0';
    }
    XtFree(clean);
    return res;
}

static int ck_table_projected_row_count(const CkTable *table)
{
    if (!table) return 0;
    int total = 0;
    if (table->mode == CK_TABLE_MODE_STANDARD && table->table_widget) {
        total = table_widget_get_row_count(table->table_widget);
    } else if (table->mode == CK_TABLE_MODE_VIRTUAL) {
        int avail = table->row_count - table->row_start;
        if (avail < 0) avail = 0;
        int page = table->row_page_size > 0 ? table->row_page_size : CK_TABLE_VIRTUAL_DEFAULT_ROWS;
        total = avail < page ? avail : page;
    }
    if (total > CK_TABLE_MAX_A11Y_ROWS) total = CK_TABLE_MAX_A11Y_ROWS;
    return total < 0 ? 0 : total;
}

static int ck_table_entry_for_projected_row(const CkTable *table, int r)
{
    if (!table || r < 0) return -1;
    if (table->mode == CK_TABLE_MODE_STANDARD) return r;
    int ds_idx = table->row_start + r;
    if (ds_idx < 0 || ds_idx >= table->row_count) return -1;
    return table->row_order ? table->row_order[ds_idx] : ds_idx;
}

static void ck_table_format_cell(CkTable *table, int r, int col, char *buf, size_t len)
{
    if (!buf || len == 0) return;
    buf[0] = '\0';
    if (!table || col < 0 || col >= table->column_count) return;
    if (table->mode == CK_TABLE_MODE_STANDARD && table->table_widget) {
        TableRow *tr = table_widget_get_row_at(table->table_widget, r);
        const char *v = tr ? table_row_get_cell_value(tr, col) : "";
        snprintf(buf, len, "%s", v ? v : "");
    } else if (table->mode == CK_TABLE_MODE_VIRTUAL) {
        int entry = ck_table_entry_for_projected_row(table, r);
        if (entry >= 0) {
            char tmp[256] = {0};
            const char *v = ck_table_virtual_get_text(table, entry, col, tmp, sizeof(tmp));
            snprintf(buf, len, "%s", v ? v : "");
        }
    }
}

static void ck_table_format_row(CkTable *table, int r, char *buf, size_t len)
{
    if (!buf || len == 0) return;
    buf[0] = '\0';
    if (!table) return;
    size_t used = 0;
    for (int c = 0; c < table->column_count && used + 4 < len; ++c) {
        char cell[256];
        ck_table_format_cell(table, r, c, cell, sizeof(cell));
        const char *hdr = (table->columns && table->columns[c].label) ? table->columns[c].label : "";
        int n = snprintf(buf + used, len - used, "%s%s%s%s",
                         c > 0 ? " | " : "",
                         hdr, hdr[0] ? ": " : "", cell);
        if (n > 0) {
            used += (size_t)n;
            if (used >= len) used = len - 1;
        }
    }
}

static Boolean ck_table_is_projected_row_selected(const CkTable *table, int r)
{
    if (!table || r < 0 || r >= table->a11y_row_count) return False;
    if (table->mode == CK_TABLE_MODE_STANDARD) {
        return table->standard_selected_row == r ? True : False;
    }
    int entry = ck_table_entry_for_projected_row(table, r);
    return (entry >= 0 && entry == table->selected_entry_index) ? True : False;
}

static Boolean ck_table_select_projected_row(CkTable *table, int r, Boolean invoke_cb)
{
    if (!table || r < 0 || r >= table->a11y_row_count) return False;
    if (table->mode == CK_TABLE_MODE_STANDARD) {
        table->standard_selected_row = r;
        return True;
    }
    int entry = ck_table_entry_for_projected_row(table, r);
    if (entry < 0 || entry >= table->row_count) return False;
    table->selected_entry_index = entry;
    if (table->rows) {
        for (int i = 0; i < table->rows_alloc; ++i) {
            if (!table->rows[i].row_form || !XtIsManaged(table->rows[i].row_form)) continue;
            Boolean is_sel = (table->rows[i].entry_index == entry);
            ck_table_virtual_apply_row_selection(&table->rows[i], is_sel);
        }
    }
    if (invoke_cb && table->select_callback) {
        table->select_callback(table->select_context, entry);
    }
    return True;
}

static Boolean ck_a11y_table_query(XtPointer data, XmAccessibleInfo *info)
{
    CkTable *table = (CkTable *)data;
    Widget w = ck_table_get_widget(table);
    if (!table || !w) return False;
    info->role = XmACCESSIBLE_TABLE;
    info->name = ck_sanitize_utf8(table->table_name ? table->table_name : XtName(w));
    if (!info->name) return False;
    info->rows = table->a11y_row_count;
    info->columns = table->column_count;
    info->has_selection = True;
    info->states = XmACCESSIBLE_STATE(8) | XmACCESSIBLE_STATE(24) | XmACCESSIBLE_STATE(30);
    if (XtIsRealized(w) && XtIsManaged(w)) {
        Position sx = 0, sy = 0;
        Dimension ww = 0, hh = 0;
        XtTranslateCoords(w, 0, 0, &sx, &sy);
        XtVaGetValues(w, XmNwidth, &ww, XmNheight, &hh, NULL);
        info->has_extents = True;
        info->screen_x = sx;
        info->screen_y = sy;
        info->width = ww;
        info->height = hh;
        info->states |= XmACCESSIBLE_STATE(25);
    }
    return True;
}

static XmAccessibleId ck_a11y_table_cell(XtPointer data, int row, int col)
{
    CkTable *table = (CkTable *)data;
    if (!table || row < 0 || row >= table->a11y_row_count ||
        col < 0 || col >= table->column_count || !table->a11y_rows) {
        return 0;
    }
    return table->a11y_rows[row].cells ? table->a11y_rows[row].cells[col].cell_id : 0;
}

static int ck_a11y_sel_count(XtPointer data)
{
    CkTable *table = (CkTable *)data;
    if (!table) return 0;
    for (int r = 0; r < table->a11y_row_count; ++r) {
        if (ck_table_is_projected_row_selected(table, r)) return 1;
    }
    return 0;
}

static XmAccessibleId ck_a11y_sel_child(XtPointer data, int idx)
{
    CkTable *table = (CkTable *)data;
    if (!table || idx != 0) return 0;
    for (int r = 0; r < table->a11y_row_count; ++r) {
        if (ck_table_is_projected_row_selected(table, r)) {
            return table->a11y_rows[r].row_id;
        }
    }
    return 0;
}

static Boolean ck_a11y_child_selected(XtPointer data, XmAccessibleId child_id)
{
    CkTable *table = (CkTable *)data;
    if (!table) return False;
    for (int r = 0; r < table->a11y_row_count; ++r) {
        if (table->a11y_rows[r].row_id == child_id) {
            return ck_table_is_projected_row_selected(table, r);
        }
    }
    return False;
}

static Boolean ck_a11y_change_selection(XtPointer data,
                                        XmAccessibleSelectionOperation op,
                                        XmAccessibleId child_id)
{
    CkTable *table = (CkTable *)data;
    if (!table) return False;
    if (op == XmACCESSIBLE_CLEAR_SELECTION) {
        if (table->mode == CK_TABLE_MODE_STANDARD) table->standard_selected_row = -1;
        else table->selected_entry_index = -1;
        return True;
    }
    if (op == XmACCESSIBLE_SELECT_ALL) {
        if (table->a11y_row_count <= 0) return True;
        return ck_table_select_projected_row(table, 0, False);
    }
    for (int r = 0; r < table->a11y_row_count; ++r) {
        if (table->a11y_rows[r].row_id == child_id) {
            if (op == XmACCESSIBLE_SELECT_CHILD) {
                return ck_table_select_projected_row(table, r, False);
            }
            if (op == XmACCESSIBLE_DESELECT_CHILD) {
                if (ck_table_is_projected_row_selected(table, r)) {
                    if (table->mode == CK_TABLE_MODE_STANDARD) table->standard_selected_row = -1;
                    else table->selected_entry_index = -1;
                }
                return True;
            }
        }
    }
    return False;
}

static Boolean ck_a11y_row_query(XtPointer data, XmAccessibleInfo *info)
{
    CkTableA11yRow *rn = (CkTableA11yRow *)data;
    if (!rn || !rn->table || rn->row_index < 0 || rn->row_index >= rn->table->a11y_row_count)
        return False;
    char formatted[1024];
    ck_table_format_row(rn->table, rn->row_index, formatted, sizeof(formatted));
    info->role = XmACCESSIBLE_LIST_ITEM;
    info->rows = info->columns = -1;
    info->name = ck_sanitize_utf8(formatted);
    if (!info->name) return False;
    info->has_text = True;
    info->text_length = ck_utf8_scalar_count(info->name);
    info->action_count = 1;
    info->states = XmACCESSIBLE_STATE(8) | XmACCESSIBLE_STATE(22) |
                   XmACCESSIBLE_STATE(24) | XmACCESSIBLE_STATE(30) | XmACCESSIBLE_STATE(25);
    if (ck_table_is_projected_row_selected(rn->table, rn->row_index)) {
        info->states |= XmACCESSIBLE_STATE(23);
    }
    return True;
}

static char *ck_a11y_row_text(XtPointer data, int start, int end)
{
    CkTableA11yRow *rn = (CkTableA11yRow *)data;
    if (!rn || !rn->table) return NULL;
    char formatted[1024];
    ck_table_format_row(rn->table, rn->row_index, formatted, sizeof(formatted));
    return ck_utf8_scalar_slice(formatted, start, end);
}

static Boolean ck_a11y_row_action(XtPointer data, unsigned int action)
{
    CkTableA11yRow *rn = (CkTableA11yRow *)data;
    if (!rn || !rn->table || action != 0) return False;
    CkTable *table = rn->table;
    if (!ck_table_select_projected_row(table, rn->row_index, True)) return False;
    if (table->a11y && table->a11y_table_id) {
        XmAccessibilityChanged(table->a11y, rn->row_id);
        XmAccessibilityChanged(table->a11y, table->a11y_table_id);
    }
    return True;
}

static char *ck_a11y_action_name(XtPointer data, unsigned int action)
{
    (void)data;
    return action == 0 ? XtNewString("select") : NULL;
}

static Boolean ck_a11y_cell_query(XtPointer data, XmAccessibleInfo *info)
{
    CkTableA11yCell *cn = (CkTableA11yCell *)data;
    if (!cn || !cn->table || cn->row_index < 0 || cn->row_index >= cn->table->a11y_row_count ||
        cn->col_index < 0 || cn->col_index >= cn->table->column_count)
        return False;
    char val[512], labeled[640];
    ck_table_format_cell(cn->table, cn->row_index, cn->col_index, val, sizeof(val));
    const char *hdr = (cn->table->columns && cn->table->columns[cn->col_index].label)
                          ? cn->table->columns[cn->col_index].label : "";
    snprintf(labeled, sizeof(labeled), "%s%s%s", hdr, hdr[0] ? ": " : "", val);
    info->role = XmACCESSIBLE_TABLE_CELL;
    info->rows = info->columns = -1;
    info->name = ck_sanitize_utf8(labeled);
    char *clean_val = ck_sanitize_utf8(val);
    if (!info->name || !clean_val) {
        XtFree(clean_val);
        return False;
    }
    info->has_text = True;
    info->text_length = ck_utf8_scalar_count(clean_val);
    XtFree(clean_val);
    info->action_count = 1;
    info->states = XmACCESSIBLE_STATE(8) | XmACCESSIBLE_STATE(24) |
                   XmACCESSIBLE_STATE(30) | XmACCESSIBLE_STATE(25);
    if (ck_table_is_projected_row_selected(cn->table, cn->row_index)) {
        info->states |= XmACCESSIBLE_STATE(23);
    }
    return True;
}

static char *ck_a11y_cell_text(XtPointer data, int start, int end)
{
    CkTableA11yCell *cn = (CkTableA11yCell *)data;
    if (!cn || !cn->table) return NULL;
    char val[512];
    ck_table_format_cell(cn->table, cn->row_index, cn->col_index, val, sizeof(val));
    return ck_utf8_scalar_slice(val, start, end);
}

static Boolean ck_a11y_cell_action(XtPointer data, unsigned int action)
{
    CkTableA11yCell *cn = (CkTableA11yCell *)data;
    if (!cn || !cn->table || action != 0) return False;
    CkTable *table = cn->table;
    if (!ck_table_select_projected_row(table, cn->row_index, True)) return False;
    if (table->a11y && table->a11y_table_id) {
        XmAccessibilityChanged(table->a11y, cn->cell_id);
        XmAccessibilityChanged(table->a11y, table->a11y_table_id);
    }
    return True;
}

static void ck_table_a11y_map_cb(Widget w, XtPointer client, XEvent *ev, Boolean *cont)
{
    (void)w;
    (void)cont;
    if (!ev || (ev->type != MapNotify && ev->type != ConfigureNotify)) return;
    CkTable *table = (CkTable *)client;
    if (table && !table->a11y_table_id) {
        ck_table_sync_a11y(table);
    }
}

static void ck_table_sync_a11y(CkTable *table)
{
    if (!table) return;
    Widget w = ck_table_get_widget(table);
    if (!w) return;
    if (!table->a11y) {
        table->a11y = XmAccessibilityGetDefault(w);
    }
    if (!table->a11y) return;
    if (!table->a11y_table_id) {
        XmAccessibleId parent_id = XmAccessibilityWidget(table->a11y, w);
        if (!parent_id) return;
        XmAccessibleProvider tp;
        memset(&tp, 0, sizeof(tp));
        tp.query = ck_a11y_table_query;
        tp.cell = ck_a11y_table_cell;
        tp.selection_count = ck_a11y_sel_count;
        tp.selected_child = ck_a11y_sel_child;
        tp.child_selected = ck_a11y_child_selected;
        tp.change_selection = ck_a11y_change_selection;
        table->a11y_table_id = XmAccessibilityAdd(table->a11y, parent_id, &tp, table);
        if (!table->a11y_table_id) return;
    }

    int target_rows = ck_table_projected_row_count(table);
    while (table->a11y_row_count > target_rows) {
        int idx = --table->a11y_row_count;
        if (table->a11y_rows[idx].row_id) {
            XmAccessibilityRemove(table->a11y, table->a11y_rows[idx].row_id);
            table->a11y_rows[idx].row_id = 0;
        }
        free(table->a11y_rows[idx].cells);
        table->a11y_rows[idx].cells = NULL;
    }

    if (target_rows > table->a11y_row_cap) {
        /* Note: CkTableA11yRow pointers are passed as XtPointer data to Motif,
         * so allocate CK_TABLE_MAX_A11Y_ROWS once so addresses never move! */
        int cap = CK_TABLE_MAX_A11Y_ROWS;
        if (!table->a11y_rows) {
            table->a11y_rows = (CkTableA11yRow *)calloc((size_t)cap, sizeof(CkTableA11yRow));
            if (!table->a11y_rows) return;
            table->a11y_row_cap = cap;
        }
    }

    XmAccessibleProvider rp, cp;
    memset(&rp, 0, sizeof(rp));
    rp.query = ck_a11y_row_query;
    rp.text = ck_a11y_row_text;
    rp.action = ck_a11y_row_action;
    rp.action_name = ck_a11y_action_name;

    memset(&cp, 0, sizeof(cp));
    cp.query = ck_a11y_cell_query;
    cp.text = ck_a11y_cell_text;
    cp.action = ck_a11y_cell_action;
    cp.action_name = ck_a11y_action_name;

    while (table->a11y_row_count < target_rows && table->a11y_row_count < table->a11y_row_cap) {
        int r = table->a11y_row_count++;
        CkTableA11yRow *rn = &table->a11y_rows[r];
        memset(rn, 0, sizeof(*rn));
        rn->table = table;
        rn->row_index = r;
        rn->row_id = XmAccessibilityAdd(table->a11y, table->a11y_table_id, &rp, rn);
        if (rn->row_id && table->column_count > 0) {
            rn->cells = (CkTableA11yCell *)calloc((size_t)table->column_count, sizeof(CkTableA11yCell));
            if (rn->cells) {
                for (int c = 0; c < table->column_count; ++c) {
                    rn->cells[c].table = table;
                    rn->cells[c].row_index = r;
                    rn->cells[c].col_index = c;
                    rn->cells[c].cell_id = XmAccessibilityAdd(table->a11y, rn->row_id, &cp, &rn->cells[c]);
                }
            }
        }
    }

    XmAccessibilityChanged(table->a11y, table->a11y_table_id);
    for (int r = 0; r < table->a11y_row_count; ++r) {
        if (table->a11y_rows[r].row_id) {
            XmAccessibilityChanged(table->a11y, table->a11y_rows[r].row_id);
        }
    }
}

static void ck_table_teardown_a11y(CkTable *table)
{
    if (!table) return;
    if (table->a11y && table->a11y_table_id) {
        XmAccessibilityRemove(table->a11y, table->a11y_table_id);
    }
    table->a11y_table_id = 0;
    if (table->a11y_rows) {
        for (int r = 0; r < table->a11y_row_cap; ++r) {
            free(table->a11y_rows[r].cells);
        }
        free(table->a11y_rows);
        table->a11y_rows = NULL;
    }
    table->a11y_row_count = 0;
    table->a11y_row_cap = 0;
    table->a11y = NULL;
}

CkTable *ck_table_create_standard(Widget parent, const char *name,
                                 const TableColumnDef *columns,
                                 int column_count)
{
    if (!parent || !columns || column_count <= 0) return NULL;
    CkTable *table = (CkTable *)calloc(1, sizeof(CkTable));
    if (!table) return NULL;
    table->mode = CK_TABLE_MODE_STANDARD;
    table->table_name = strdup(name ? name : "ckTable");
    table->standard_selected_row = -1;
    table->columns = ck_table_copy_columns(columns, column_count);
    table->column_count = column_count;
    table->table_widget = table_widget_create(parent, name, columns, column_count);
    if (!table->table_widget) {
        ck_table_destroy(table);
        return NULL;
    }
    Widget w = table_widget_get_widget(table->table_widget);
    if (w) {
        XtAddEventHandler(w, StructureNotifyMask, False, ck_table_a11y_map_cb, (XtPointer)table);
    }
    ck_table_sync_a11y(table);
    return table;
}

CkTable *ck_table_create_virtual(Widget parent, const char *name,
                                 const TableColumnDef *columns,
                                 int column_count)
{
    if (!parent || !columns || column_count <= 0) return NULL;
    CkTable *table = (CkTable *)calloc(1, sizeof(CkTable));
    if (!table) return NULL;
    table->mode = CK_TABLE_MODE_VIRTUAL;
    table->table_name = strdup(name ? name : "ckTableScroll");
    table->standard_selected_row = -1;
    table->columns = ck_table_copy_columns(columns, column_count);
    table->column_count = column_count;
    table->row_height = CK_TABLE_VIRTUAL_DEFAULT_ROW_HEIGHT;
    table->row_page_size = CK_TABLE_VIRTUAL_DEFAULT_ROWS;
    table->sort_direction = TABLE_SORT_NONE;
    table->sort_column = -1;
    table->selected_entry_index = -1;
    table->last_click_entry = -1;
    table->last_click_time = 0;

    Arg scroll_args[8];
    int sn = 0;
    XtSetArg(scroll_args[sn], XmNscrollingPolicy, XmAPPLICATION_DEFINED); sn++;
    XtSetArg(scroll_args[sn], XmNvisualPolicy, XmVARIABLE); sn++;
    XtSetArg(scroll_args[sn], XmNshadowThickness, 0); sn++;
    Widget scroll = XmCreateScrolledWindow(parent, (String)(name ? name : "ckTableScroll"),
                                           scroll_args, sn);
    XtManageChild(scroll);
    table->scroll_window = scroll;

    GridLayout *grid = gridlayout_create(scroll, "ckTableGrid", column_count);
    if (grid) {
        table->grid = grid;
        Boolean has_weights = False;
        for (int i = 0; i < column_count; ++i) {
            if (columns[i].width > 0) {
                has_weights = True;
                break;
            }
        }
        if (has_weights) {
            int *weights = (int *)calloc((size_t)column_count, sizeof(int));
            if (weights) {
                for (int i = 0; i < column_count; ++i) {
                    weights[i] = columns[i].width > 0 ? columns[i].width : 10;
                }
                gridlayout_set_column_weights(grid, weights, column_count);
                free(weights);
            }
        }
        gridlayout_set_row_spacing(grid, 4);
        Widget grid_widget = gridlayout_get_widget(grid);
        XtVaSetValues(scroll, XmNworkWindow, grid_widget, NULL);
        if (grid_widget) {
            XtAddEventHandler(grid_widget, ButtonPressMask, False,
                              ck_table_virtual_on_wheel_press, (XtPointer)table);
        }
        ck_table_virtual_create_header(table);
    }
    XtAddEventHandler(scroll, ButtonPressMask, False,
                      ck_table_virtual_on_wheel_press, (XtPointer)table);
    XtAddEventHandler(scroll, StructureNotifyMask, False,
                      ck_table_virtual_scroll_resize_cb, (XtPointer)table);
    XtAddEventHandler(scroll, StructureNotifyMask, False,
                      ck_table_a11y_map_cb, (XtPointer)table);
    ck_table_sync_a11y(table);

    return table;
}

void ck_table_destroy(CkTable *table)
{
    if (!table) return;
    ck_table_teardown_a11y(table);
    if (table->table_widget) {
        table_widget_destroy(table->table_widget);
        table->table_widget = NULL;
    }
    ck_table_virtual_release_rows(table);
    if (table->row_order) {
        free(table->row_order);
        table->row_order = NULL;
    }
    if (table->grid) {
        gridlayout_destroy(table->grid);
        table->grid = NULL;
    }
    free(table->table_name);
    free(table->header_buttons);
    free(table->header_indicators);
    free(table->columns);
    free(table);
}

Widget ck_table_get_widget(CkTable *table)
{
    if (!table) return NULL;
    if (table->mode == CK_TABLE_MODE_STANDARD && table->table_widget) {
        return table_widget_get_widget(table->table_widget);
    }
    if (table->mode == CK_TABLE_MODE_VIRTUAL) {
        return table->scroll_window;
    }
    return NULL;
}

CkTableMode ck_table_get_mode(const CkTable *table)
{
    return table ? table->mode : CK_TABLE_MODE_STANDARD;
}

TableRow *ck_table_add_row(CkTable *table, const char *const values[])
{
    if (!table || table->mode != CK_TABLE_MODE_STANDARD) return NULL;
    TableRow *r = table_widget_add_row(table->table_widget, values);
    ck_table_sync_a11y(table);
    return r;
}

TableRow *ck_table_add_row_with_sort_values(CkTable *table,
                                            const char *const values[],
                                            const char *const sort_values[])
{
    if (!table || table->mode != CK_TABLE_MODE_STANDARD) return NULL;
    TableRow *r = table_widget_add_row_with_sort_values(table->table_widget, values, sort_values);
    ck_table_sync_a11y(table);
    return r;
}

void ck_table_update_row(TableRow *row, const char *const values[])
{
    if (!row) return;
    table_widget_update_row(row, values);
}

void ck_table_update_row_with_sort_values(TableRow *row,
                                          const char *const values[],
                                          const char *const sort_values[])
{
    if (!row) return;
    table_widget_update_row_with_sort_values(row, values, sort_values);
}

void ck_table_remove_row(CkTable *table, TableRow *row)
{
    if (!table || table->mode != CK_TABLE_MODE_STANDARD || !row) return;
    table_widget_remove_row(table->table_widget, row);
    ck_table_sync_a11y(table);
}

void ck_table_clear(CkTable *table)
{
    if (!table || table->mode != CK_TABLE_MODE_STANDARD) return;
    table_widget_clear(table->table_widget);
    table->standard_selected_row = -1;
    ck_table_sync_a11y(table);
}

Widget ck_table_row_get_widget(TableRow *row)
{
    return table_row_get_widget(row);
}

void ck_table_set_grid(CkTable *table, Boolean enabled)
{
    if (!table || table->mode != CK_TABLE_MODE_STANDARD) return;
    table_widget_set_grid(table->table_widget, enabled);
}

void ck_table_set_header_font(CkTable *table, XmFontList font)
{
    if (!table || table->mode != CK_TABLE_MODE_STANDARD) return;
    table_widget_set_header_font(table->table_widget, font);
}

void ck_table_set_row_font(CkTable *table, XmFontList font)
{
    if (!table || table->mode != CK_TABLE_MODE_STANDARD) return;
    table_widget_set_row_font(table->table_widget, font);
}

void ck_table_set_row_colors(CkTable *table, Pixel even_row, Pixel odd_row)
{
    if (!table || table->mode != CK_TABLE_MODE_STANDARD) return;
    table_widget_set_row_colors(table->table_widget, even_row, odd_row);
}

void ck_table_set_column_color(CkTable *table, int column, Pixel color)
{
    if (!table || table->mode != CK_TABLE_MODE_STANDARD) return;
    table_widget_set_column_color(table->table_widget, column, color);
}

void ck_table_set_alternate_row_colors(CkTable *table, Boolean enabled)
{
    if (!table || table->mode != CK_TABLE_MODE_STANDARD) return;
    table_widget_set_alternate_row_colors(table->table_widget, enabled);
}

void ck_table_sort_by_column(CkTable *table, int column,
                             TableSortDirection direction)
{
    if (!table) return;
    if (table->mode == CK_TABLE_MODE_STANDARD) {
        table_widget_sort_by_column(table->table_widget, column, direction);
        return;
    }
    if (table->mode == CK_TABLE_MODE_VIRTUAL) {
        table->sort_column = column;
        table->sort_direction = direction;
        ck_table_virtual_apply_sort(table);
        ck_table_virtual_refresh_rows(table);
    }
}

void ck_table_toggle_sorting(CkTable *table, int column)
{
    if (!table) return;
    if (table->mode == CK_TABLE_MODE_STANDARD) {
        table_widget_toggle_sorting(table->table_widget, column);
        return;
    }
    if (table->mode == CK_TABLE_MODE_VIRTUAL) {
        ck_table_virtual_toggle_sort(table, column);
    }
}

Boolean ck_table_suspend_updates(CkTable *table)
{
    if (!table || table->mode != CK_TABLE_MODE_STANDARD) return False;
    return table_widget_suspend_updates(table->table_widget);
}

void ck_table_resume_updates(CkTable *table, Boolean suspended)
{
    if (!table || table->mode != CK_TABLE_MODE_STANDARD) return;
    table_widget_resume_updates(table->table_widget, suspended);
    ck_table_sync_a11y(table);
}

void ck_table_set_virtual_callbacks(CkTable *table,
                                    CkTableCellTextFn text_fn,
                                    CkTableCellNumberFn number_fn,
                                    CkTableSortCompareFn compare_fn,
                                    void *context)
{
    if (!table || table->mode != CK_TABLE_MODE_VIRTUAL) return;
    table->text_fn = text_fn;
    table->number_fn = number_fn;
    table->compare_fn = compare_fn;
    table->callback_context = context;
}

void ck_table_set_virtual_data(CkTable *table, const void *entries, int count)
{
    if (!table || table->mode != CK_TABLE_MODE_VIRTUAL) return;
    table->entries = entries;
    table->row_count = (entries && count > 0) ? count : 0;
    table->last_click_entry = -1;
    table->last_click_time = 0;
    if (table->row_order) {
        free(table->row_order);
        table->row_order = NULL;
    }
    if (table->row_count > 0) {
        table->row_order = (int *)calloc((size_t)table->row_count, sizeof(int));
        if (!table->row_order) {
            table->row_count = 0;
            return;
        }
    }
    ck_table_virtual_apply_sort(table);
    ck_table_virtual_refresh_rows(table);
    ck_table_sync_a11y(table);
}

void ck_table_set_virtual_row_window(CkTable *table, int start)
{
    if (!table || table->mode != CK_TABLE_MODE_VIRTUAL) return;
    int total = table->row_count;
    int page = table->row_page_size;
    if (page <= 0) page = CK_TABLE_VIRTUAL_DEFAULT_ROWS;
    int max_start = total > page ? total - page : 0;
    if (max_start < 0) max_start = 0;
    if (start < 0) start = 0;
    if (start > max_start) start = max_start;
    table->row_start = start;
    ck_table_virtual_refresh_rows(table);
    ck_table_sync_a11y(table);
}

int ck_table_get_virtual_row_window(const CkTable *table)
{
    if (!table || table->mode != CK_TABLE_MODE_VIRTUAL) return 0;
    return table->row_start;
}

int ck_table_get_virtual_row_page_size(const CkTable *table)
{
    if (!table || table->mode != CK_TABLE_MODE_VIRTUAL) return 0;
    return table->row_page_size;
}

int ck_table_get_sort_column(const CkTable *table)
{
    if (!table) return -1;
    return table->sort_column;
}

TableSortDirection ck_table_get_sort_direction(const CkTable *table)
{
    if (!table) return TABLE_SORT_NONE;
    return table->sort_direction;
}

void ck_table_set_virtual_row_spacing(CkTable *table, int pixels)
{
    if (!table || table->mode != CK_TABLE_MODE_VIRTUAL || !table->grid) return;
    gridlayout_set_row_spacing(table->grid, pixels);
}

void ck_table_set_virtual_viewport_changed_callback(CkTable *table,
                                                    CkTableViewportChangedFn callback,
                                                    void *context)
{
    if (!table || table->mode != CK_TABLE_MODE_VIRTUAL) return;
    table->viewport_callback = callback;
    table->viewport_context = context;
}

void ck_table_set_virtual_selection_callback(CkTable *table,
                                             CkTableVirtualSelectFn callback,
                                             void *context)
{
    if (!table || table->mode != CK_TABLE_MODE_VIRTUAL) return;
    table->select_callback = callback;
    table->select_context = context;
}

void ck_table_set_virtual_activate_callback(CkTable *table,
                                            CkTableVirtualActivateFn callback,
                                            void *context)
{
    if (!table || table->mode != CK_TABLE_MODE_VIRTUAL) return;
    table->activate_callback = callback;
    table->activate_context = context;
}

void ck_table_set_virtual_context_callback(CkTable *table,
                                           CkTableVirtualContextFn callback,
                                           void *context)
{
    if (!table || table->mode != CK_TABLE_MODE_VIRTUAL) return;
    table->context_callback = callback;
    table->context_context = context;
}

void ck_table_set_virtual_cell_color_callback(CkTable *table,
                                              CkTableCellColorFn callback,
                                              void *context)
{
    if (!table || table->mode != CK_TABLE_MODE_VIRTUAL) return;
    table->cell_color_fn = callback;
    table->cell_color_context = context;
    if (table->entries && table->row_count > 0) {
        ck_table_virtual_refresh_rows(table);
    }
}

void ck_table_set_virtual_selected_entry(CkTable *table, int entry_index)
{
    if (!table || table->mode != CK_TABLE_MODE_VIRTUAL) return;
    if (entry_index < 0 || entry_index >= table->row_count) {
        entry_index = -1;
    }
    table->selected_entry_index = entry_index;
    if (table->rows) {
        for (int i = 0; i < table->rows_alloc; ++i) {
            if (!table->rows[i].row_form || !XtIsManaged(table->rows[i].row_form)) continue;
            Boolean is_sel = (entry_index >= 0 && table->rows[i].entry_index == entry_index);
            ck_table_virtual_apply_row_selection(&table->rows[i], is_sel);
        }
    }
    ck_table_sync_a11y(table);
}

int ck_table_get_virtual_selected_entry(const CkTable *table)
{
    if (!table || table->mode != CK_TABLE_MODE_VIRTUAL) return -1;
    return table->selected_entry_index;
}

int ck_table_get_virtual_entry_at_display_row(const CkTable *table, int display_row)
{
    if (!table || table->mode != CK_TABLE_MODE_VIRTUAL) return -1;
    if (display_row < 0 || display_row >= table->row_count) return -1;
    return table->row_order ? table->row_order[display_row] : display_row;
}

int ck_table_find_virtual_display_row(const CkTable *table, int entry_index)
{
    if (!table || table->mode != CK_TABLE_MODE_VIRTUAL) return -1;
    if (entry_index < 0 || entry_index >= table->row_count) return -1;
    if (!table->row_order) return entry_index;
    for (int i = 0; i < table->row_count; ++i) {
        if (table->row_order[i] == entry_index) return i;
    }
    return -1;
}
