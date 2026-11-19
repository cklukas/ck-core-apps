#include "clipboard.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <Xm/CutPaste.h>

#include "logic/display_api.h"
#include "logic/formula_eval.h"
#include "ui/history_panel.h"
#include "ui/prog_mode.h"

void ck_calc_clipboard_copy_text(AppState *app, const char *text)
{
    if (!app || !app->shell || !text) return;
    Display *dpy = XtDisplay(app->shell);
    if (!dpy || !XtIsRealized(app->shell)) return;
    Window win = XtWindow(app->shell);
    long item_id = 0;
    XmString label = XmStringCreateLocalized("ck-calc");
    int status = XmClipboardStartCopy(dpy, win, label, CurrentTime, NULL, NULL, &item_id);
    if (label) XmStringFree(label);
    if (status != ClipboardSuccess) return;
    XmClipboardCopy(dpy, win, item_id, "STRING", (XtPointer)text, (unsigned long)strlen(text), 0, NULL);
    XmClipboardEndCopy(dpy, win, item_id);
}

void ck_calc_clipboard_copy(AppState *app)
{
    if (!app || !app->shell) return;
    char buf[128];

    /* Copy the value, not the text: of a formula that is its result. A
     * formula that does not evaluate has no value to copy. The text is
     * plain: '.' as the decimal point and no grouping. */
    if (app->mode == 2) {
        uint64_t value = 0;
        if (!prog_mode_current_value(app, &value)) return;
        prog_format(value, &app->prog, app->prog.base, buf, sizeof(buf));
    } else {
        DD val;
        if (app->mode == 1 && app->formula_showing_result) {
            val = app->formula_last_result;
        } else if (app->mode == 1 && !formula_is_empty(&app->formula_ctx)) {
            if (!formula_evaluate(&app->formula_ctx, &val, app->trig_mode, &app->formula_last_result, &app->constants)) return;
        } else {
            val = ck_calc_current_input(app);
        }
        dd_format(val, app->notation, app->digits, buf, sizeof(buf));
    }
    ck_calc_clipboard_copy_text(app, buf);
    ck_calc_show_notice(app, "COPIED");
}

/* The text on the clipboard, or false if there is none. */
static bool retrieve_text(AppState *app, char *data, size_t data_size)
{
    Display *dpy = XtDisplay(app->shell);
    if (!dpy || !XtIsRealized(app->shell)) return false;
    Window win = XtWindow(app->shell);
    Time ts = XtLastTimestampProcessed(dpy);


    unsigned long out_len = 0;
    long private_id = 0;
    int status = XmClipboardStartRetrieve(dpy, win, ts);
    if (status == ClipboardSuccess || status == ClipboardTruncate) {
        status = XmClipboardRetrieve(dpy, win, "STRING", data, data_size-1, (unsigned long *)&out_len, &private_id);
        if (status != ClipboardSuccess && status != ClipboardTruncate) {
            status = XmClipboardRetrieve(dpy, win, "COMPOUND_TEXT", data, data_size-1, (unsigned long *)&out_len, &private_id);
        }
        if (status != ClipboardSuccess && status != ClipboardTruncate) {
            status = XmClipboardRetrieve(dpy, win, "UTF8_STRING", data, data_size-1, (unsigned long *)&out_len, &private_id);
        }
        XmClipboardEndRetrieve(dpy, win);
    }

    if (status != ClipboardSuccess && status != ClipboardTruncate) {
        /* Fallback to cut buffer 0 */
        int bytes = 0;
        char *buf = XFetchBuffer(dpy, &bytes, 0);
        if (!buf || bytes <= 0) {
            if (buf) XFree(buf);
            return false;
        }
        size_t copy_len = (bytes < (int)data_size-1) ? (size_t)bytes : data_size-1;
        memcpy(data, buf, copy_len);
        data[copy_len] = '\0';
        XFree(buf);
    } else {
        data[(out_len < data_size-1) ? out_len : (data_size-1)] = '\0';
    }

    return true;
}

static void paste_programmer(AppState *app, const char *data)
{
    /* the digits of the current base, with an optional sign; blanks between
     * groups are skipped and anything else ends the number */
    char formula[80];
    size_t pos = 0;
    const char *p = data;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    if (*p == '-') formula[pos++] = *p++;
    for (; *p && pos + 1 < sizeof(formula); ++p) {
        char c = *p;
        if (c >= 'a' && c <= 'f') c = (char)(c - 'a' + 'A');
        if (c == ' ') continue;
        int d = (c >= '0' && c <= '9') ? c - '0' : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
        if (d < 0 || d >= app->prog.base) break;
        formula[pos++] = c;
    }
    formula[pos] = '\0';
    uint64_t value = 0;
    if (!prog_evaluate(formula, &app->prog, NULL, &value)) return;
    prog_mode_set_value(app, value);
    ck_calc_show_notice(app, "PASTED");
}

void ck_calc_clipboard_paste(AppState *app)
{
    if (!app || !app->shell) return;
    char data[512];
    if (!retrieve_text(app, data, sizeof(data))) return;

    if (app->mode == 2) {
        paste_programmer(app, data);
        return;
    }

    /* A number as people write it: either separator may be the decimal
     * point once the grouping character of this locale is set aside. */
    char cleaned[128];
    size_t pos = 0;
    bool decimal_seen = false;
    for (size_t i = 0; data[i] && pos + 1 < sizeof(cleaned); ++i) {
        char c = data[i];
        if (c == '\n' || c == '\r' || c == '\t' || c == ' ') continue;
        if (c == app->thousands_char) continue;
        if (c == ',' || c == '.') {
            if (decimal_seen) continue;
            cleaned[pos++] = '.';
            decimal_seen = true;
        } else if (c == '+' || c == '-' || (c >= '0' && c <= '9')) {
            cleaned[pos++] = c;
        } else if (c == 'e' || c == 'E') {
            cleaned[pos++] = 'E';
        }
    }
    cleaned[pos] = '\0';

    const char *digits = cleaned;
    bool negative = false;
    if (*digits == '+' || *digits == '-') {
        negative = (*digits == '-');
        digits++;
    }
    DD val;
    if (dd_parse(digits, &val) == 0 || !dd_is_finite(val)) return;
    if (negative) val = dd_neg(val);

    ck_calc_use_value(app, val);
    ck_calc_show_notice(app, "PASTED");
}
