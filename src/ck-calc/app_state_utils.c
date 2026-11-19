#include "app_state_utils.h"

#include <locale.h>

#include "../shared/config_utils.h"

#ifndef VIEW_STATE_FILENAME
#define VIEW_STATE_FILENAME "ck-calc.view"
#endif

void ck_calc_init_locale_settings(AppState *app)
{
    if (!app) return;
    struct lconv *lc = localeconv();
    app->decimal_char = (lc && lc->decimal_point && lc->decimal_point[0])
                            ? lc->decimal_point[0]
                            : '.';
    app->thousands_char = (lc && lc->thousands_sep && lc->thousands_sep[0])
                              ? lc->thousands_sep[0]
                              : ',';
    if (app->thousands_char == app->decimal_char) {
        app->thousands_char = (app->decimal_char == ',') ? '.' : ',';
    }
    /* The locale only decides what the display shows. Every conversion
     * between text and numbers inside the program uses the C notation. */
    setlocale(LC_NUMERIC, "C");
}

void ck_calc_load_view_state(AppState *app)
{
    if (!app) return;
    int val = config_read_int_map(VIEW_STATE_FILENAME, "show_thousands", 1);
    app->show_thousands = (val != 0);
    app->mode = config_read_int_map(VIEW_STATE_FILENAME, "mode", app->mode);
    int trig = config_read_int_map(VIEW_STATE_FILENAME, "trig_mode", TRIG_MODE_RAD);
    if (trig < 0 || trig >= TRIG_MODE_COUNT) trig = TRIG_MODE_RAD;
    app->trig_mode = (TrigMode)trig;
}

void ck_calc_save_view_state(const AppState *app)
{
    if (!app) return;
    config_write_int_map(VIEW_STATE_FILENAME, "show_thousands", app->show_thousands ? 1 : 0);
    config_write_int_map(VIEW_STATE_FILENAME, "mode", app->mode);
    config_write_int_map(VIEW_STATE_FILENAME, "trig_mode", app->trig_mode);
}
