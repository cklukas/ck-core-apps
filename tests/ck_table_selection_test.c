/* Regression test: the selected row of a virtual ck_table must stay readable.
 *
 * The row background is set from a select color.  It used to be read from the
 * row's XmForm, which has no XmNselectColor resource, so the selected row was
 * painted with pixel 0 (black) and hid the black cell text.  Needs an X
 * display; prints SKIP and succeeds without one. */
#include "../src/shared/ck-table/ck_table.h"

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

int main(int argc, char **argv)
{
    if (!getenv("DISPLAY") || !*getenv("DISPLAY")) {
        printf("ck_table_selection_test: SKIP (no DISPLAY)\n");
        return 0;
    }
    XtAppContext app;
    XtSetLanguageProc(NULL, NULL, NULL);
    Widget top = XtVaOpenApplication(&app, "CkTableTest", NULL, 0, &argc, argv,
                                     NULL, sessionShellWidgetClass,
                                     XmNwidth, 400, XmNheight, 300, NULL);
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
    printf("ck_table_selection_test: all checks passed!\n");
    return 0;
}
