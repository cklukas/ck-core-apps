#include "gridlayout.h"

#include <Xm/Form.h>
#include <Xm/LabelG.h>

#include <stdlib.h>
#include <string.h>

typedef struct {
    Widget child;
    int column;
    int colspan;
} GridCell;

typedef struct {
    Widget form;
    GridCell *cells;
    int cell_count;
    int cell_capacity;
} GridRow;

struct GridLayout {
    Widget container;
    GridRow *rows;
    int row_count;
    int row_capacity;
    int columns;
    int row_spacing;
    int *col_offsets;
    int fraction_base;
};

static void ensure_row_capacity(GridLayout *layout)
{
    if (layout->row_count >= layout->row_capacity) {
        int new_cap = layout->row_capacity > 0 ? layout->row_capacity * 2 : 16;
        GridRow *new_rows = (GridRow *)realloc(layout->rows, new_cap * sizeof(GridRow));
        if (new_rows) {
            layout->rows = new_rows;
            layout->row_capacity = new_cap;
        }
    }
}

GridLayout *gridlayout_create(Widget parent, const char *name, int columns)
{
    if (!parent || columns <= 0) return NULL;
    GridLayout *layout = (GridLayout *)calloc(1, sizeof(GridLayout));
    if (!layout) return NULL;
    layout->columns = columns;
    layout->col_offsets = (int *)calloc((size_t)(columns + 1), sizeof(int));
    if (!layout->col_offsets) {
        free(layout);
        return NULL;
    }
    for (int i = 0; i <= columns; ++i) {
        layout->col_offsets[i] = i * 10;
    }
    layout->fraction_base = columns * 10;
    layout->container = XmCreateForm(parent, name ? (String)name : "gridLayout", NULL, 0);
    XtVaSetValues(layout->container,
                  XmNfractionBase, layout->fraction_base,
                  XmNautoUnmanage, False,
                  XmNresizePolicy, XmRESIZE_ANY,
                  XmNshadowThickness, 0,
                  NULL);
    XtManageChild(layout->container);
    return layout;
}

static void gridlayout_attach_cell_positions(GridLayout *layout, Widget child,
                                             int column, int colspan)
{
    int base = layout->fraction_base;
    int left = layout->col_offsets ? layout->col_offsets[column] : (column * 10);
    int right = layout->col_offsets ? layout->col_offsets[column + colspan] : ((column + colspan) * 10);
    if (right > base) right = base;
    XtVaSetValues(child,
                  XmNleftAttachment, XmATTACH_POSITION,
                  XmNleftPosition, left,
                  XmNrightAttachment, XmATTACH_POSITION,
                  XmNrightPosition, right,
                  NULL);
}

void gridlayout_set_column_weights(GridLayout *layout, const int *weights, int count)
{
    if (!layout || !weights || count <= 0 || !layout->col_offsets) return;
    layout->col_offsets[0] = 0;
    for (int i = 0; i < layout->columns; ++i) {
        int w = (i < count && weights[i] > 0) ? weights[i] : 10;
        if (w > 10000) w = 10000;
        layout->col_offsets[i + 1] = layout->col_offsets[i] + w;
    }
    layout->fraction_base = layout->col_offsets[layout->columns];
    if (layout->container) {
        XtVaSetValues(layout->container, XmNfractionBase, layout->fraction_base, NULL);
    }
    for (int i = 0; i < layout->row_count; ++i) {
        if (layout->rows[i].form) {
            XtVaSetValues(layout->rows[i].form, XmNfractionBase, layout->fraction_base, NULL);
        }
        for (int c = 0; c < layout->rows[i].cell_count; ++c) {
            GridCell *cell = &layout->rows[i].cells[c];
            if (cell->child) {
                gridlayout_attach_cell_positions(layout, cell->child, cell->column, cell->colspan);
            }
        }
    }
}

void gridlayout_destroy(GridLayout *layout)
{
    if (!layout) return;
    if (layout->rows) {
        for (int i = 0; i < layout->row_count; ++i) {
            free(layout->rows[i].cells);
            if (layout->rows[i].form) {
                XtDestroyWidget(layout->rows[i].form);
            }
        }
        free(layout->rows);
    }
    if (layout->container) {
        XtDestroyWidget(layout->container);
    }
    free(layout->col_offsets);
    free(layout);
}

Widget gridlayout_get_widget(GridLayout *layout)
{
    return layout ? layout->container : NULL;
}

int gridlayout_add_row(GridLayout *layout)
{
    if (!layout) return -1;
    ensure_row_capacity(layout);
    Widget prev = layout->row_count > 0 ? layout->rows[layout->row_count - 1].form : NULL;
    Widget row_form = XmCreateForm(layout->container, "gridRow", NULL, 0);
    XtVaSetValues(row_form,
                  XmNfractionBase, layout->fraction_base,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNtopAttachment, prev ? XmATTACH_WIDGET : XmATTACH_FORM,
                  XmNtopWidget, prev ? prev : NULL,
                  XmNtopOffset, layout->row_spacing,
                  XmNbottomAttachment, XmATTACH_NONE,
                  XmNmarginHeight, 2,
                  XmNmarginWidth, 2,
                  NULL);
    if (!prev) {
        XtVaSetValues(row_form, XmNtopOffset, layout->row_spacing, NULL);
    }

    XtManageChild(row_form);
    layout->rows[layout->row_count].form = row_form;
    layout->rows[layout->row_count].cells = NULL;
    layout->rows[layout->row_count].cell_count = 0;
    layout->rows[layout->row_count].cell_capacity = 0;
    return layout->row_count++;
}

Widget gridlayout_add_cell(GridLayout *layout, int row, int column,
                           Widget child, int colspan)
{
    if (!layout || row < 0 || column < 0 || column >= layout->columns ||
        !child || row >= layout->row_count) {
        return NULL;
    }
    if (colspan <= 0) colspan = 1;
    if (column + colspan > layout->columns) {
        colspan = layout->columns - column;
    }
    GridRow *gr = &layout->rows[row];
    Widget row_form = gr->form;
    if (!row_form) return NULL;
    gridlayout_attach_cell_positions(layout, child, column, colspan);
    XtVaSetValues(child,
                  XmNtopAttachment, XmATTACH_FORM,
                  XmNbottomAttachment, XmATTACH_FORM,
                  XmNmarginHeight, 2,
                  XmNmarginWidth, 2,
                  NULL);
    if (gr->cell_count >= gr->cell_capacity) {
        int new_cap = gr->cell_capacity > 0 ? gr->cell_capacity * 2 : layout->columns;
        if (new_cap < 4) new_cap = 4;
        GridCell *expanded = (GridCell *)realloc(gr->cells, (size_t)new_cap * sizeof(GridCell));
        if (expanded) {
            gr->cells = expanded;
            gr->cell_capacity = new_cap;
        }
    }
    if (gr->cell_count < gr->cell_capacity) {
        gr->cells[gr->cell_count].child = child;
        gr->cells[gr->cell_count].column = column;
        gr->cells[gr->cell_count].colspan = colspan;
        gr->cell_count++;
    }
    XtManageChild(child);
    return child;
}

void gridlayout_set_row_spacing(GridLayout *layout, int pixels)
{
    if (!layout) return;
    layout->row_spacing = pixels;
}

int gridlayout_get_row_spacing(GridLayout *layout)
{
    return layout ? layout->row_spacing : 0;
}

Widget gridlayout_get_row_form(GridLayout *layout, int row)
{
    if (!layout || row < 0 || row >= layout->row_count) return NULL;
    return layout->rows[row].form;
}

void gridlayout_clear_rows(GridLayout *layout, int keep_rows)
{
    if (!layout) return;
    if (keep_rows < 0) keep_rows = 0;
    if (keep_rows >= layout->row_count) return;
    for (int i = layout->row_count - 1; i >= keep_rows; --i) {
        free(layout->rows[i].cells);
        layout->rows[i].cells = NULL;
        layout->rows[i].cell_count = 0;
        layout->rows[i].cell_capacity = 0;
        if (layout->rows[i].form) {
            XtDestroyWidget(layout->rows[i].form);
            layout->rows[i].form = NULL;
        }
    }
    layout->row_count = keep_rows;
}
