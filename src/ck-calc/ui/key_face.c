/*
 * key_face.c - Mathematical key faces for the ck-calc keypad.
 *
 * The CDE interface font is a Latin-1 bitmap font. It has the signs for
 * multiplication, division and plus-minus, but no radical, no pi, no true
 * minus, and no way to raise or lower a letter. A key face is therefore
 * composed here and given to the button as a picture:
 *
 *   - letters and digits in the key's own font,
 *   - raised and lowered parts in the next smaller size of that font,
 *   - pi, the minus sign and the arrow from the Adobe Symbol font, the
 *     bitmap font X has always carried for mathematics,
 *   - the radical drawn as lines, with its bar reaching over the operand.
 *
 * All are bitmap fonts of matching size, so a face has the same hard pixels
 * as the text keys beside it and is exactly as high as a line of text. If
 * any font is missing, the key keeps its plain text label.
 */

#include "key_face.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <Xm/Appearance.h>
#include <Xm/PushB.h>
#include "../../shared/dpi_utils.h"

/* Face markup: plain text, {^raised}, {_lowered} and the named signs below.
 * Raised and lowered parts may contain named signs. */
static const struct {
    const char *label;   /* the key's plain text label */
    const char *face;
} FACES[] = {
    { "*",     "{times}" },
    { "/",     "{div}" },
    { "-",     "{minus}" },
    { "+/-",   "{pm}" },
    { "x^2",   "x{^2}" },
    { "x^3",   "x{^3}" },
    { "x^y",   "x{^y}" },
    { "e^x",   "e{^x}" },
    { "10^x",  "10{^x}" },
    { "2^x",   "2{^x}" },
    { "sqrt",  "{sqrt}x" },
    { "cbrt",  "{^3}{sqrt}x" },
    { "x^1/y", "{^y}{sqrt}x" },
    { "log10", "log{_10}" },
    { "log2",  "log{_2}" },
    { "asin",  "sin{^{minus}1}" },
    { "acos",  "cos{^{minus}1}" },
    { "atan",  "tan{^{minus}1}" },
    { "asinh", "sinh{^{minus}1}" },
    { "acosh", "cosh{^{minus}1}" },
    { "atanh", "tanh{^{minus}1}" },
    { "pi",    "{pi}" },
    { "Bksp",  "{larr}" },
};

typedef enum { FONT_BASE = 0, FONT_SMALL, FONT_SYMBOL, FONT_SYMBOL_SMALL, FONT_COUNT,
               DRAWN_RADICAL = FONT_COUNT   /* not a font: the radical is drawn */
} FaceFont;

/* Named signs: which font they come from at full size, and their code there. */
static const struct {
    const char   *name;
    FaceFont      font;
    unsigned char code;
} SIGNS[] = {
    { "times", FONT_BASE,   0xD7 },   /* Latin-1 multiplication sign */
    { "div",   FONT_BASE,   0xF7 },   /* Latin-1 division sign */
    { "pm",    FONT_BASE,   0xB1 },   /* Latin-1 plus-minus sign */
    { "minus", FONT_SYMBOL, 0x2D },   /* Symbol: minus */
    { "pi",    FONT_SYMBOL, 0x70 },   /* Symbol: pi */
    { "larr",  FONT_SYMBOL, 0xAC },   /* Symbol: arrow left */
    { "sqrt",  DRAWN_RADICAL, 0 },
};

typedef struct {
    FaceFont font;
    int      rise;        /* +1 raised, -1 lowered, 0 on the baseline */
    char     text[16];
    int      len;
} Run;

#define MAX_RUNS 12

/* The fonts for the faces of keys in one key font. The number pad and the
 * function keys may use two sizes, so a few sets are kept side by side. */
typedef struct {
    Display     *dpy;
    char         base_name[256];   /* the key font this set was built for */
    XFontStruct *font[FONT_COUNT];
    Boolean      usable;
} FaceFonts;

#define MAX_FONT_SETS 4
static FaceFonts g_font_sets[MAX_FONT_SETS];
static int g_font_set_count;

typedef struct FaceEntry {
    Widget            button;
    Pixmap            normal;
    Pixmap            armed;
    struct FaceEntry *next;
} FaceEntry;

static FaceEntry *g_entries;

/* ------------------------------------------------------------------ fonts */

static void free_fonts(FaceFonts *set)
{
    for (int i = 0; i < FONT_COUNT; ++i) {
        if (set->font[i] && set->dpy) {
            XFreeFont(set->dpy, set->font[i]);
        }
        set->font[i] = NULL;
    }
    set->usable = False;
}

/* The XLFD name of the first font in a widget's font list. */
static Boolean widget_font_name(Widget w, char *out, size_t out_size)
{
    XmFontList list = NULL;
    XtVaGetValues(w, XmNfontList, &list, NULL);
    if (!list) return False;
    XmFontContext ctx = NULL;
    if (!XmFontListInitFontContext(&ctx, list)) return False;
    XmStringCharSet charset = NULL;
    XFontStruct *font = NULL;
    Boolean found = False;
    if (XmFontListGetNextFont(ctx, &charset, &font) && font) {
        unsigned long value = 0;
        if (XGetFontProperty(font, XA_FONT, &value)) {
            char *name = XGetAtomName(XtDisplay(w), (Atom)value);
            if (name) {
                snprintf(out, out_size, "%s", name);
                XFree(name);
                found = (out[0] == '-');
            }
        }
    }
    if (charset) XtFree(charset);
    XmFontListFreeFontContext(ctx);
    return found;
}

/* Split "-fndry-family-weight-slant-setwidth-addstyle-pixel-..." in place;
 * field[0] is the foundry. Returns the number of fields. */
static int split_xlfd(char *name, char *field[], int max_fields)
{
    int count = 0;
    char *p = name;
    while (*p == '-' && count < max_fields) {
        *p++ = '\0';
        field[count++] = p;
        while (*p && *p != '-') p++;
    }
    return count;
}

/* Load the largest size from `min_pixel` to `max_pixel` in which the fonts
 * matching `pattern` really exist. `pattern` is an XLFD with wildcards in
 * the size fields. Asking the server for a size by name is no use here: it
 * rescales a bitmap font to any size asked for, and a rescaled bitmap font
 * is not what a key should be set in. */
static XFontStruct *load_real_size(Display *dpy, const char *pattern, int max_pixel, int min_pixel)
{
    int count = 0;
    char **names = XListFonts(dpy, pattern, 400, &count);
    if (!names) return NULL;
    int best = -1;
    int best_pixel = 0;
    for (int i = 0; i < count; ++i) {
        /* the pixel size is the seventh field */
        const char *p = names[i];
        int dashes = 0;
        while (*p && dashes < 7) {
            if (*p++ == '-') dashes++;
        }
        int pixel = atoi(p);
        if (pixel >= min_pixel && pixel <= max_pixel && pixel > best_pixel) {
            best = i;
            best_pixel = pixel;
        }
    }
    XFontStruct *font = (best >= 0) ? XLoadQueryFont(dpy, names[best]) : NULL;
    XFreeFontNames(names);
    return font;
}

XFontStruct *key_face_load_family_size(Display *dpy, const char *xlfd, int max_pixel, int min_pixel)
{
    if (!dpy || !xlfd) return NULL;
    char name[256];
    snprintf(name, sizeof(name), "%s", xlfd);
    char *field[16];
    if (split_xlfd(name, field, 16) < 14) return NULL;
    char pattern[320];
    snprintf(pattern, sizeof(pattern), "-%s-%s-%s-%s-%s-%s-*-*-*-*-*-*-%s-%s",
             field[0], field[1], field[2], field[3], field[4], field[5], field[12], field[13]);
    return load_real_size(dpy, pattern, max_pixel, min_pixel);
}

static XFontStruct *load_latin1(Display *dpy, char *field[], int max_pixel, int min_pixel)
{
    char pattern[320];
    snprintf(pattern, sizeof(pattern), "-%s-%s-%s-%s-%s-%s-*-*-*-*-*-*-iso8859-1",
             field[0], field[1], field[2], field[3], field[4], field[5]);
    return load_real_size(dpy, pattern, max_pixel, min_pixel);
}

static XFontStruct *load_symbol(Display *dpy, int max_pixel, int min_pixel)
{
    return load_real_size(dpy, "-adobe-symbol-medium-r-normal--*-*-*-*-*-*-adobe-fontspecific",
                          max_pixel, min_pixel);
}

/* The font set for a button's key font, built on first use. NULL if a font
 * for it is missing; that outcome is remembered too, so it is looked for once. */
static const FaceFonts *fonts_for(Widget button)
{
    char name[256];
    if (!widget_font_name(button, name, sizeof(name))) return NULL;
    for (int i = 0; i < g_font_set_count; ++i) {
        if (strcmp(name, g_font_sets[i].base_name) == 0) {
            return g_font_sets[i].usable ? &g_font_sets[i] : NULL;
        }
    }
    if (g_font_set_count >= MAX_FONT_SETS) return NULL;

    FaceFonts *set = &g_font_sets[g_font_set_count++];
    memset(set, 0, sizeof(*set));
    set->dpy = XtDisplay(button);
    snprintf(set->base_name, sizeof(set->base_name), "%s", name);

    char *field[16];
    if (split_xlfd(name, field, 16) < 7) return NULL;
    int pixel = atoi(field[6]);
    if (pixel < 10) return NULL;

    /* Raised and lowered parts take the nearest real size around two thirds. */
    int small = (pixel * 3 + 2) / 4;
    set->font[FONT_BASE] = load_latin1(set->dpy, field, pixel, pixel);
    set->font[FONT_SMALL] = load_latin1(set->dpy, field, small, pixel / 2);
    set->font[FONT_SYMBOL] = load_symbol(set->dpy, pixel, pixel - 3);
    set->font[FONT_SYMBOL_SMALL] = load_symbol(set->dpy, small, pixel / 2);
    for (int i = 0; i < FONT_COUNT; ++i) {
        if (!set->font[i]) {
            free_fonts(set);
            return NULL;
        }
    }
    set->usable = True;
    return set;
}

Boolean key_face_fonts_for(Widget w, KeyFaceFontSet *out)
{
    const FaceFonts *fonts = w ? fonts_for(w) : NULL;
    if (!fonts || !out) return False;
    out->base = fonts->font[FONT_BASE];
    out->small = fonts->font[FONT_SMALL];
    out->symbol = fonts->font[FONT_SYMBOL];
    out->symbol_small = fonts->font[FONT_SYMBOL_SMALL];
    return True;
}

/* ----------------------------------------------------------------- markup */

static const char *face_for_label(const char *label)
{
    for (size_t i = 0; i < sizeof(FACES) / sizeof(FACES[0]); ++i) {
        if (strcmp(label, FACES[i].label) == 0) return FACES[i].face;
    }
    return NULL;
}

static Run *add_run(Run runs[], int *count, FaceFont font, int rise)
{
    if (*count > 0 && runs[*count - 1].font == font && runs[*count - 1].rise == rise) {
        return &runs[*count - 1];
    }
    if (*count >= MAX_RUNS) return NULL;
    Run *run = &runs[(*count)++];
    run->font = font;
    run->rise = rise;
    run->len = 0;
    return run;
}

static Boolean add_char(Run runs[], int *count, FaceFont font, int rise, char c)
{
    if (font == DRAWN_RADICAL) {
        if (rise != 0 || *count >= MAX_RUNS) return False;
        Run *radical = &runs[(*count)++];
        radical->font = DRAWN_RADICAL;
        radical->rise = 0;
        radical->len = 0;
        return True;
    }
    if (rise != 0) {
        font = (font == FONT_SYMBOL) ? FONT_SYMBOL_SMALL : FONT_SMALL;
    }
    Run *run = add_run(runs, count, font, rise);
    if (!run || run->len + 1 >= (int)sizeof(run->text)) return False;
    run->text[run->len++] = c;
    return True;
}

/* Turn face markup into runs. False for malformed markup. */
static Boolean parse_face(const char *face, Run runs[], int *count)
{
    int rise = 0;
    *count = 0;
    for (const char *p = face; *p; ) {
        if (*p == '{' && (p[1] == '^' || p[1] == '_') && rise == 0) {
            rise = (p[1] == '^') ? 1 : -1;
            p += 2;
        } else if (*p == '{') {
            const char *end = strchr(p, '}');
            if (!end) return False;
            size_t len = (size_t)(end - p - 1);
            Boolean known = False;
            for (size_t i = 0; i < sizeof(SIGNS) / sizeof(SIGNS[0]); ++i) {
                if (strlen(SIGNS[i].name) == len && strncmp(p + 1, SIGNS[i].name, len) == 0) {
                    if (!add_char(runs, count, SIGNS[i].font, rise, (char)SIGNS[i].code)) return False;
                    known = True;
                    break;
                }
            }
            if (!known) return False;
            p = end + 1;
        } else if (*p == '}') {
            if (rise == 0) return False;
            rise = 0;
            p++;
        } else {
            if (!add_char(runs, count, FONT_BASE, rise, *p)) return False;
            p++;
        }
    }
    return rise == 0 && *count > 0;
}

/* ---------------------------------------------------------------- drawing */

/* Width of the drawn radical sign for a font of the given ascent. */
static int radical_width(const XFontStruct *base)
{
    int w = base->ascent / 2;
    return w < 6 ? 6 : w;
}

static int run_width(const FaceFonts *fonts, const Run *run)
{
    if (run->font == DRAWN_RADICAL) return radical_width(fonts->font[FONT_BASE]);
    int w = XTextWidth(fonts->font[run->font], run->text, run->len);
    return run->rise != 0 ? w + 1 : w;     /* a pixel of air beside raised and lowered parts */
}

static Pixmap draw_face(Widget button, const FaceFonts *fonts, const Run runs[], int count, Pixel fg, Pixel bg)
{
    Display *dpy = XtDisplay(button);
    XFontStruct *base = fonts->font[FONT_BASE];
    int width = 0;
    for (int i = 0; i < count; ++i) {
        width += run_width(fonts, &runs[i]);
    }
    /* Exactly one text line high, so a face key is as high as a text key. */
    int height = base->ascent + base->descent;
    int depth = 0;
    XtVaGetValues(button, XmNdepth, &depth, NULL);
    Pixmap pix = XCreatePixmap(dpy, RootWindowOfScreen(XtScreen(button)),
                               (unsigned)(width > 0 ? width : 1), (unsigned)height, (unsigned)depth);
    GC gc = XCreateGC(dpy, pix, 0, NULL);
    XSetForeground(dpy, gc, bg);
    XFillRectangle(dpy, pix, gc, 0, 0, (unsigned)width, (unsigned)height);
    XSetForeground(dpy, gc, fg);

    int x = 0;
    for (int i = 0; i < count; ++i) {
        int w = run_width(fonts, &runs[i]);
        if (runs[i].font == DRAWN_RADICAL) {
            /* A short hook, a heavy stroke down to the baseline, a thin one
             * up to the top of the line, and a bar over all that follows. */
            int bottom = base->ascent - 1;
            int top = 1;
            int mid = bottom - (bottom - top) * 2 / 5;
            int foot = x + w * 2 / 5;
            XDrawLine(dpy, pix, gc, x, mid + 1, x + 1, mid);
            XDrawLine(dpy, pix, gc, x + 1, mid, foot, bottom);
            XDrawLine(dpy, pix, gc, x + 2, mid, foot + 1, bottom);
            XDrawLine(dpy, pix, gc, foot + 1, bottom, x + w - 1, top);
            XDrawLine(dpy, pix, gc, x + w - 1, top, width - 1, top);
        } else {
            XFontStruct *font = fonts->font[runs[i].font];
            int y = base->ascent;
            int tx = x;
            if (runs[i].rise > 0) {
                y = font->ascent;                              /* top of the line */
                tx = x + 1;
            } else if (runs[i].rise < 0) {
                y = height;                                    /* standing on the bottom of the line */
                tx = x + 1;
            }
            XSetFont(dpy, gc, font->fid);
            XDrawString(dpy, pix, gc, tx, y, runs[i].text, runs[i].len);
        }
        x += w;
    }
    XFreeGC(dpy, gc);
    return pix;
}

/* ---------------------------------------------------------------- entries */

static void release_pixmaps(FaceEntry *entry)
{
    Display *dpy = XtDisplay(entry->button);
    if (entry->normal != None) XFreePixmap(dpy, entry->normal);
    if (entry->armed != None) XFreePixmap(dpy, entry->armed);
    entry->normal = None;
    entry->armed = None;
}

static void button_destroyed(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)client_data;
    (void)call_data;
    for (FaceEntry **link = &g_entries; *link; link = &(*link)->next) {
        if ((*link)->button == w) {
            FaceEntry *entry = *link;
            *link = entry->next;
            release_pixmaps(entry);
            free(entry);
            return;
        }
    }
}

static FaceEntry *entry_for(Widget button, Boolean create)
{
    for (FaceEntry *entry = g_entries; entry; entry = entry->next) {
        if (entry->button == button) return entry;
    }
    if (!create) return NULL;
    FaceEntry *entry = calloc(1, sizeof(*entry));
    if (!entry) return NULL;
    entry->button = button;
    entry->next = g_entries;
    g_entries = entry;
    XtAddCallback(button, XmNdestroyCallback, button_destroyed, NULL);
    return entry;
}

static const char *utf8_for_label(const char *label)
{
    static const struct {
        const char *plain;
        const char *utf8;
    } k_utf8[] = {
        { "*",     "\xC3\x97" },               /* × */
        { "/",     "\xC3\xB7" },               /* ÷ */
        { "-",     "\xE2\x88\x92" },           /* − */
        { "+/-",   "\xC2\xB1" },               /* ± */
        { "x^2",   "x\xC2\xB2" },              /* x² */
        { "x^3",   "x\xC2\xB3" },              /* x³ */
        { "x^y",   "x\xCA\xB8" },              /* xʸ */
        { "e^x",   "e\xCB\xA3" },              /* eˣ */
        { "10^x",  "10\xCB\xA3" },             /* 10ˣ */
        { "2^x",   "2\xCB\xA3" },              /* 2ˣ */
        { "sqrt",  "\xE2\x88\x9Ax" },          /* √x */
        { "cbrt",  "\xE2\x88\x9Bx" },          /* ∛x */
        { "x^1/y", "\xCA\xB8\xE2\x88\x9Ax" },  /* ʸ√x */
        { "log10", "log\xE2\x82\x81\xE2\x82\x80" }, /* log₁₀ */
        { "log2",  "log\xE2\x82\x82" },        /* log₂ */
        { "asin",  "sin\xE2\x81\xBB\xC2\xB9" },/* sin⁻¹ */
        { "acos",  "cos\xE2\x81\xBB\xC2\xB9" },/* cos⁻¹ */
        { "atan",  "tan\xE2\x81\xBB\xC2\xB9" },/* tan⁻¹ */
        { "asinh", "sinh\xE2\x81\xBB\xC2\xB9" },
        { "acosh", "cosh\xE2\x81\xBB\xC2\xB9" },
        { "atanh", "tanh\xE2\x81\xBB\xC2\xB9" },
        { "pi",    "\xCF\x80" },               /* π */
        { "Bksp",  "\xE2\x86\x90" },           /* ← */
    };
    for (size_t i = 0; i < sizeof(k_utf8) / sizeof(k_utf8[0]); ++i) {
        if (strcmp(label, k_utf8[i].plain) == 0)
            return k_utf8[i].utf8;
    }
    return label;
}

void key_face_set(Widget button, const char *label)
{
    if (!button || !label) return;

    FaceEntry *entry = entry_for(button, False);
    if (entry) release_pixmaps(entry);

    XmAppearanceProfile prof = XmAPPEARANCE_CLASSIC;
    (void)XmGetAppearanceProfile(XtDisplay(button), &prof);
    double scale = ck_dpi_get_widget_scale(button);
    const FaceFonts *fonts = (scale <= 1.05 && prof == XmAPPEARANCE_CLASSIC) ? fonts_for(button) : NULL;
    if (prof == XmAPPEARANCE_MODERN_LIGHT || prof == XmAPPEARANCE_MODERN_DARK ||
        scale > 1.05 || !fonts) {
        const char *u = utf8_for_label(label);
        XmString text = XmStringCreateLocalized((char *)u);
        XtVaSetValues(button,
                      XmNlabelPixmap, XmUNSPECIFIED_PIXMAP,
                      XmNarmPixmap,   XmUNSPECIFIED_PIXMAP,
                      XmNlabelString, text,
                      XmNlabelType,   XmSTRING,
                      NULL);
        XmStringFree(text);
        return;
    }

    /* The text label is always set: it is the fallback, and what the key is called. */
    XmString text = XmStringCreateLocalized((char *)label);
    XtVaSetValues(button,
                  XmNlabelPixmap, XmUNSPECIFIED_PIXMAP,
                  XmNarmPixmap,   XmUNSPECIFIED_PIXMAP,
                  XmNlabelString, text,
                  XmNlabelType,   XmSTRING,
                  NULL);
    XmStringFree(text);

    const char *face = face_for_label(label);
    Run runs[MAX_RUNS];
    int count = 0;
    if (!face || !parse_face(face, runs, &count)) return;

    entry = entry_for(button, True);
    if (!entry) return;
    Pixel fg = 0, bg = 0, arm = 0;
    XtVaGetValues(button, XmNforeground, &fg, XmNbackground, &bg, XmNarmColor, &arm, NULL);
    entry->normal = draw_face(button, fonts, runs, count, fg, bg);
    entry->armed = draw_face(button, fonts, runs, count, fg, arm);
    XtVaSetValues(button,
                  XmNlabelType,   XmPIXMAP,
                  XmNlabelPixmap, entry->normal,
                  XmNarmPixmap,   entry->armed,
                  NULL);
}

void key_face_cleanup(void)
{
    for (int i = 0; i < g_font_set_count; ++i) {
        free_fonts(&g_font_sets[i]);
    }
    g_font_set_count = 0;
}
