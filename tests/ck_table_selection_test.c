/* Regression test: the selected row of a virtual ck_table must stay readable.
 *
 * The row background is set from a select color.  It used to be read from the
 * row's XmForm, which has no XmNselectColor resource, so the selected row was
 * painted with pixel 0 (black) and hid the black cell text.  Needs an X
 * display; prints SKIP and succeeds without one. */
#include "../src/shared/ck-table/ck_table.h"
#include "../src/shared/dpi_utils.h"
#include "../src/shared/gridlayout/gridlayout.h"

#include <Xm/Xm.h>
#include <Xm/Form.h>
#include <Xm/LabelG.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *cell_text(void *ctx, const void *entries, int row, int column,
                             char *buf, size_t len)
{
    (void)ctx; (void)entries;
    snprintf(buf, len, "r%dc%d", row, column);
    return buf;
}

typedef struct {
    const char *label;
    int key; /* 0 = empty, should always sort to end */
} SortEntry;

static const char *sort_cell_text(void *ctx, const void *entries, int row, int column,
                                  char *buf, size_t len)
{
    (void)ctx;
    const SortEntry *se = (const SortEntry *)entries;
    if (column == 0) return se[row].label;
    snprintf(buf, len, "%d", se[row].key);
    return buf;
}

static int sort_compare_empty_last(void *ctx, const void *entries,
                                   int left, int right, int col,
                                   TableSortDirection dir)
{
    (void)ctx; (void)col;
    const SortEntry *se = (const SortEntry *)entries;
    int a = se[left].key;
    int b = se[right].key;
    if ((a == 0) != (b == 0)) return a == 0 ? 1 : -1;
    int cmp = (a < b) ? -1 : (a > b ? 1 : 0);
    return (dir == TABLE_SORT_DESCENDING) ? -cmp : cmp;
}

/* Find the XmForm holding the label gadget whose text is `want`. */
static Widget find_row_of(Widget w, const char *want)
{
    if (XmIsLabelGadget(w)) {
        XmString s = NULL;
        char *txt = NULL;
        XtVaGetValues(w, XmNlabelString, &s, NULL);
        if (s) {
            txt = (char *)XmStringUnparse(s, NULL, XmCHARSET_TEXT, XmCHARSET_TEXT,
                                          NULL, 0, XmOUTPUT_ALL);
            XmStringFree(s);
        }
        Boolean hit = txt && strcmp(txt, want) == 0;
        XtFree(txt);
        return hit ? XtParent(w) : NULL;
    }
    if (!XtIsComposite(w)) return NULL;
    WidgetList kids = NULL;
    Cardinal n = 0;
    XtVaGetValues(w, XmNchildren, &kids, XmNnumChildren, &n, NULL);
    for (Cardinal i = 0; i < n; ++i) {
        Widget r = find_row_of(kids[i], want);
        if (r) return r;
    }
    return NULL;
}

static void flush(XtAppContext app)
{
    for (int i = 0; i < 50 && XtAppPending(app); ++i) XtAppProcessEvent(app, XtIMAll);
}

typedef struct {
    int activate_count;
    int last_activated;
    int context_count;
    int last_context_entry;
    int viewport_count;
    Pixel accent_pixel;
} InteractionState;

static void on_test_activate(void *ctx, int entry_index)
{
    InteractionState *st = (InteractionState *)ctx;
    st->activate_count++;
    st->last_activated = entry_index;
}

static void on_test_context(void *ctx, int entry_index, XButtonEvent *ev)
{
    InteractionState *st = (InteractionState *)ctx;
    assert(ev != NULL);
    st->context_count++;
    st->last_context_entry = entry_index;
}

static void on_test_viewport(void *ctx)
{
    InteractionState *st = (InteractionState *)ctx;
    st->viewport_count++;
}

static Boolean on_test_cell_color(void *ctx, const void *entries, int row, int col, Pixel *out_fg)
{
    (void)entries;
    InteractionState *st = (InteractionState *)ctx;
    if (row == 1 && col == 0) {
        *out_fg = st->accent_pixel;
        return True;
    }
    return False;
}

static void dispatch_button_press(Widget w, unsigned int button, Time ts)
{
    XEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = ButtonPress;
    ev.xbutton.display = XtDisplay(w);
    ev.xbutton.window = XtWindow(w);
    ev.xbutton.root = RootWindowOfScreen(XtScreen(w));
    ev.xbutton.time = ts;
    ev.xbutton.button = button;
    ev.xbutton.x = 5;
    ev.xbutton.y = 5;
    ev.xbutton.x_root = 50;
    ev.xbutton.y_root = 50;
    ev.xbutton.same_screen = True;
    XtDispatchEvent(&ev);
}

int main(int argc, char **argv)
{
    if (!getenv("DISPLAY") || !*getenv("DISPLAY")) {
        printf("ck_table_selection_test: SKIP (no DISPLAY)\n");
        return 0;
    }
    XtAppContext app;
    XtSetLanguageProc(NULL, NULL, NULL);
    Widget top = XtVaOpenApplication(&app, "CkTableTest", NULL, 0, &argc, argv,
                                     NULL, sessionShellWidgetClass, NULL);
    double dpi_scale = ck_dpi_get_widget_scale(top);
    XtVaSetValues(top,
                  XmNwidth, ck_dpi_scale_dim(400, dpi_scale),
                  XmNheight, ck_dpi_scale_dim(300, dpi_scale),
                  NULL);
    Widget form = XmCreateForm(top, "form", NULL, 0);
    XtManageChild(form);

    static const TableColumnDef cols[] = {
        {"name", "Name", TABLE_ALIGN_LEFT, False, True, 0},
        {"pid", "PID", TABLE_ALIGN_RIGHT, True, True, 0},
    };
    CkTable *t = ck_table_create_virtual(form, "table", cols, 2);
    assert(t);
    Widget tw = ck_table_get_widget(t);
    XtVaSetValues(tw, XmNtopAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM,
                  XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM, NULL);
    XtManageChild(tw);
    static int entries[3];
    ck_table_set_virtual_callbacks(t, cell_text, NULL, NULL, NULL);
    ck_table_set_virtual_data(t, entries, 3);
    XtRealizeWidget(top);
    flush(app);
    /* The page size follows the realized viewport; refresh once it is known. */
    ck_table_set_virtual_data(t, entries, 3);
    flush(app);

    ck_table_set_virtual_selected_entry(t, 1);
    flush(app);
    assert(ck_table_get_virtual_selected_entry(t) == 1);

    Widget sel_row = find_row_of(tw, "r1c0");
    Widget other_row = find_row_of(tw, "r0c0");
    assert(sel_row && other_row && sel_row != other_row);

    Pixel sel_bg = 0, other_bg = 0, fg = 0, cell_fg = 0;
    XtVaGetValues(sel_row, XmNbackground, &sel_bg, XmNforeground, &fg, NULL);
    XtVaGetValues(other_row, XmNbackground, &other_bg, NULL);
    WidgetList kids = NULL;
    XtVaGetValues(sel_row, XmNchildren, &kids, NULL);
    XtVaGetValues(kids[0], XmNforeground, &cell_fg, NULL);

    /* Selected row is marked, and its text color differs from its fill. */
    assert(sel_bg != other_bg);
    assert(sel_bg != cell_fg);
    assert(sel_bg != fg);

    /* The fill is Motif's select color for the row background, not pixel 0. */
    Pixel xfg, xts, xbs, xsel;
    Colormap cmap = 0;
    XtVaGetValues(sel_row, XmNcolormap, &cmap, NULL);
    XmGetColors(XtScreen(sel_row), cmap, other_bg, &xfg, &xts, &xbs, &xsel);
    assert(sel_bg == xsel || sel_bg == xts);

    ck_table_destroy(t);

    /* Verify proportional column weights produce wider columns as requested. */
    static const TableColumnDef wcols[] = {
        {"id", "ID", TABLE_ALIGN_RIGHT, True, True, 10},
        {"title", "Title", TABLE_ALIGN_LEFT, False, True, 40},
    };
    CkTable *wt = ck_table_create_virtual(form, "weightedTable", wcols, 2);
    assert(wt);
    Widget wtw = ck_table_get_widget(wt);
    XtVaSetValues(wtw, XmNtopAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM,
                  XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM, NULL);
    XtManageChild(wtw);
    ck_table_set_virtual_callbacks(wt, cell_text, NULL, NULL, NULL);
    ck_table_set_virtual_data(wt, entries, 2);
    flush(app);
    ck_table_set_virtual_data(wt, entries, 2);
    flush(app);
    Widget wrow = find_row_of(wtw, "r0c0");
    assert(wrow);
    WidgetList wkids = NULL;
    Cardinal wn = 0;
    XtVaGetValues(wrow, XmNchildren, &wkids, XmNnumChildren, &wn, NULL);
    assert(wn >= 2);
    Dimension w0 = 0, w1 = 0;
    XtVaGetValues(wkids[0], XmNwidth, &w0, NULL);
    XtVaGetValues(wkids[1], XmNwidth, &w1, NULL);
    assert(w0 > 0 && w1 > w0 * 2);
    ck_table_destroy(wt);

    /* Verify custom virtual compare_fn owns sort direction (no double negation)
     * and can keep empty keys at the end for both ascending and descending. */
    static const SortEntry sentries[] = {
        {"empty", 0},
        {"low", 10},
        {"high", 30},
    };
    CkTable *st = ck_table_create_virtual(form, "sortedTable", wcols, 2);
    assert(st);
    Widget stw = ck_table_get_widget(st);
    XtVaSetValues(stw, XmNtopAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM,
                  XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM, NULL);
    XtManageChild(stw);
    ck_table_set_virtual_callbacks(st, sort_cell_text, NULL, sort_compare_empty_last, NULL);
    ck_table_set_virtual_data(st, sentries, 3);
    flush(app);
    ck_table_set_virtual_data(st, sentries, 3);
    flush(app);

    ck_table_sort_by_column(st, 0, TABLE_SORT_ASCENDING);
    flush(app);
    Widget r_low = find_row_of(stw, "low");
    Widget r_high = find_row_of(stw, "high");
    Widget r_empty = find_row_of(stw, "empty");
    assert(r_low && r_high && r_empty);
    Position y_low = 0, y_high = 0, y_empty = 0;
    XtVaGetValues(r_low, XmNy, &y_low, NULL);
    XtVaGetValues(r_high, XmNy, &y_high, NULL);
    XtVaGetValues(r_empty, XmNy, &y_empty, NULL);
    assert(y_low < y_high && y_high < y_empty);

    ck_table_sort_by_column(st, 0, TABLE_SORT_DESCENDING);
    flush(app);
    r_low = find_row_of(stw, "low");
    r_high = find_row_of(stw, "high");
    r_empty = find_row_of(stw, "empty");
    assert(r_low && r_high && r_empty);
    XtVaGetValues(r_low, XmNy, &y_low, NULL);
    XtVaGetValues(r_high, XmNy, &y_high, NULL);
    XtVaGetValues(r_empty, XmNy, &y_empty, NULL);
    assert(y_high < y_low && y_low < y_empty);
    ck_table_destroy(st);

    /* Verify gridlayout_set_column_weights updates existing rows/cells safely. */
    GridLayout *gl = gridlayout_create(form, "postWeightGrid", 2);
    assert(gl);
    Widget glw = gridlayout_get_widget(gl);
    XtVaSetValues(glw, XmNtopAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM,
                  XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM, NULL);
    int r0 = gridlayout_add_row(gl);
    Widget rf = gridlayout_get_row_form(gl, r0);
    Widget c0 = XmCreateLabelGadget(rf, "c0", NULL, 0);
    Widget c1 = XmCreateLabelGadget(rf, "c1", NULL, 0);
    gridlayout_add_cell(gl, r0, 0, c0, 1);
    gridlayout_add_cell(gl, r0, 1, c1, 1);
    flush(app);
    static const int late_weights[] = {10, 40};
    gridlayout_set_column_weights(gl, late_weights, 2);
    flush(app);
    Dimension gw0 = 0, gw1 = 0;
    XtVaGetValues(c0, XmNwidth, &gw0, NULL);
    XtVaGetValues(c1, XmNwidth, &gw1, NULL);
    assert(gw0 > 0 && gw1 > gw0 * 2);
    gridlayout_destroy(gl);

    /* Verify virtual CkTable double-click activation, Button3 context callback,
     * Button4/Button5 wheel scrolling, and per-cell foreground color callback. */
    static int many_entries[40];
    InteractionState ist;
    memset(&ist, 0, sizeof(ist));
    ist.last_activated = -1;
    ist.last_context_entry = -1;
    {
        XColor exact, screen;
        Colormap cm = DefaultColormapOfScreen(XtScreen(top));
        if (XAllocNamedColor(XtDisplay(top), cm, "#c82828", &screen, &exact)) {
            ist.accent_pixel = screen.pixel;
        } else {
            ist.accent_pixel = BlackPixelOfScreen(XtScreen(top));
        }
    }

    CkTable *it = ck_table_create_virtual(form, "interactTable", cols, 2);
    assert(it);
    Widget itw = ck_table_get_widget(it);
    XtVaSetValues(itw, XmNtopAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM,
                  XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM, NULL);
    XtManageChild(itw);
    ck_table_set_virtual_callbacks(it, cell_text, NULL, NULL, NULL);
    ck_table_set_virtual_viewport_changed_callback(it, on_test_viewport, &ist);
    ck_table_set_virtual_activate_callback(it, on_test_activate, &ist);
    ck_table_set_virtual_context_callback(it, on_test_context, &ist);
    ck_table_set_virtual_cell_color_callback(it, on_test_cell_color, &ist);
    ck_table_set_virtual_data(it, many_entries, 40);
    flush(app);
    ck_table_set_virtual_data(it, many_entries, 40);
    flush(app);

    /* Per-cell foreground color applied to row 1 col 0, default on row 0 col 0 */
    Widget r0w = find_row_of(itw, "r0c0");
    Widget r1w = find_row_of(itw, "r1c0");
    assert(r0w && r1w);
    WidgetList r0kids = NULL, r1kids = NULL;
    XtVaGetValues(r0w, XmNchildren, &r0kids, NULL);
    XtVaGetValues(r1w, XmNchildren, &r1kids, NULL);
    Pixel fg0 = 0, fg1 = 0;
    XtVaGetValues(r0kids[0], XmNforeground, &fg0, NULL);
    XtVaGetValues(r1kids[0], XmNforeground, &fg1, NULL);
    assert(fg1 == ist.accent_pixel);
    if (fg0 != ist.accent_pixel) {
        assert(fg0 != fg1);
    }

    /* Double-click activation: single click does not activate; 2nd click within 400ms does */
    dispatch_button_press(r1w, Button1, 1000);
    assert(ist.activate_count == 0);
    assert(ck_table_get_virtual_selected_entry(it) == 1);
    dispatch_button_press(r1w, Button1, 1200);
    assert(ist.activate_count == 1);
    assert(ist.last_activated == 1);
    /* Click > 400ms later does not fire activate again */
    dispatch_button_press(r1w, Button1, 2000);
    assert(ist.activate_count == 1);

    /* Button3 right-click selects row, invokes context callback, and clears pending double-click */
    dispatch_button_press(r1w, Button1, 2500);
    dispatch_button_press(r0w, Button3, 2600);
    assert(ck_table_get_virtual_selected_entry(it) == 0);
    assert(ist.context_count == 1);
    assert(ist.last_context_entry == 0);
    dispatch_button_press(r1w, Button1, 2700);
    assert(ist.activate_count == 1);

    /* Reloading virtual data clears pending double-click state */
    ck_table_set_virtual_data(it, many_entries, 40);
    flush(app);
    dispatch_button_press(r1w, Button1, 2800);
    assert(ist.activate_count == 1);

    /* Button5 wheel down scrolls by 3 rows and notifies viewport callback */
    int vp_before = ist.viewport_count;
    assert(ck_table_get_virtual_row_window(it) == 0);
    dispatch_button_press(r0w, Button5, 3000);
    assert(ck_table_get_virtual_row_window(it) == 3);
    assert(ist.viewport_count == vp_before + 1);

    /* Button4 wheel up scrolls back to 0 and notifies viewport callback */
    dispatch_button_press(r0w, Button4, 3100);
    assert(ck_table_get_virtual_row_window(it) == 0);
    assert(ist.viewport_count == vp_before + 2);

    ck_table_destroy(it);

    printf("ck_table_selection_test: all checks passed!\n");
    return 0;
}
