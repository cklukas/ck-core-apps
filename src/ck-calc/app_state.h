#ifndef CK_CALC_APP_STATE_H
#define CK_CALC_APP_STATE_H

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <X11/Intrinsic.h>
#include <Xm/Xm.h>

#include "../shared/session_utils.h"
#include "../shared/cde_palette.h"
#include "logic/trig_mode.h"
#include "logic/formula_eval.h"
#include "logic/calc_state.h"
#include "logic/history.h"
#include "logic/prog_eval.h"

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#define MAX_DISPLAY_LEN 520   /* a whole formula fits; the display scrolls */

typedef struct AppState {
    XtAppContext app_context;
    Widget       shell;
    Widget       main_window;
    Widget       main_form;
    Widget       menubar;
    Widget       content_form;
    Widget       key_focus_proxy;
    Widget       display_frame;   /* sunken field holding the three labels below */
    Widget       display_label;   /* the drawn display: indicators, info and value */
    Widget       display_menu;
    Widget       keypad;
    Dimension    key_height;      /* the natural height of a number key */
    SessionData *session_data;

    char         exec_path[PATH_MAX];
    char         display[MAX_DISPLAY_LEN];
    int          display_cursor;    /* where the caret stands in `display`, or -1 for none */
    int          display_scroll;    /* pixels of the text hidden to the left */
    char         status_text[8];    /* indicators: "M" while a value is stored */
    char         info_text[MAX_DISPLAY_LEN + 16]; /* what led to the value: "200 +", "2+3 =" */
    char         notice_text[16];   /* shown in place of the display for a moment */
    DD           shown_value;       /* the value behind the display, at full precision ... */
    bool         shown_value_valid; /* ... while the display shows a result, not typed digits */
    DDNotation   notation;          /* how results are written */
    int          digits;            /* and with how many digits */

    CalcState    calc_state;
    FormulaCtx   formula_ctx;
    bool         formula_showing_result;
    char         last_formula[MAX_DISPLAY_LEN]; /* the formula behind the result shown */
    DD           formula_last_result;

    bool         show_thousands;
    char         decimal_char;
    char         thousands_char;
    int          mode; /* 0=basic, 1=scientific, 2=programmer */
    TrigMode     trig_mode;

    bool         second_latched;   /* the 2nd key is down, for the next function key */
    Widget       btn_second;
    Pixel        second_shadow_top;
    Pixel        second_shadow_bottom;
    Boolean      second_shadow_cached;
    short        second_shadow_thickness;
    Boolean      second_thickness_cached;
    Pixel        second_bg_normal;
    Pixel        second_bg_active;
    Boolean      second_color_cached;
    XmFontList   sci_font_list;
    XFontStruct *sci_font_struct;

    /* Widgets for keyboard activation */
    Widget       btn_digits[10];
    Widget       btn_decimal;
    Widget       btn_eq;
    Widget       btn_plus;
    Widget       btn_minus;
    Widget       btn_mul;
    Widget       btn_div;
    Widget       btn_percent;
    Widget       btn_sign;
    Widget       btn_back;
    Widget       btn_ac;
    Widget       view_mode_basic_btn;
    Widget       view_mode_sci_btn;
    Widget       view_mode_prog_btn;
    Widget       btn_sci_10x;
    Widget       btn_sci_log10;
    Widget       btn_sci_sin;
    Widget       btn_sci_cos;
    Widget       btn_sci_tan;
    Widget       btn_sci_sinh;
    Widget       btn_sci_cosh;
    Widget       btn_sci_tanh;
    Widget       btn_trig_unit;   /* cycles the angle unit and is labeled with it */
    size_t       last_rand_len;
    char         last_rand_token[32];

    XtIntervalId notice_id;       /* a word such as COPIED is on the display for a moment */

    Dimension    chrome_dy;
    Boolean      chrome_inited;

    CdePalette   palette;
    Boolean      palette_ok;

    DD           memory_value;

    /* Programmer mode */
    ProgSettings prog;
    char         prog_formula[256];
    size_t       prog_cursor;         /* where typing goes in it */
    bool         prog_showing_result;
    uint64_t     prog_last_result;
    char         prog_last_formula[MAX_DISPLAY_LEN];
    Widget       prog_panel;          /* the readout between display and keys */
    Widget       prog_value_labels[3]; /* the value in the other bases: HEX, DEC, OCT */
    Widget       prog_bits;           /* the bit field */
    Widget       btn_hex_digits[6];   /* A-F */
    Widget       btn_prog_base[4];    /* HEX, DEC, OCT, BIN */
    Widget       btn_prog_word;
    Widget       btn_prog_sign;

    /* Values stored under a name */
    ConstantTable constants;
    Widget       constants_menu;

    /* History tape */
    History      history;
    bool         show_history;
    Widget       history_panel;
    Widget       history_list;
    bool         memory_set;
} AppState;

#endif /* CK_CALC_APP_STATE_H */
