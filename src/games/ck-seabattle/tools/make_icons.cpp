// ck-seabattle: regenerates the application icons (ck-seabattle.l.pm 48x48 and
// ck-seabattle.m.pm 32x32) from vector drawing code. Run via `make regen-seabattle-icons`.
#include <cairo.h>
#include <cmath>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

static const double kPi = 3.14159265358979323846;

static void roundRect(cairo_t *cr, double x, double y, double w, double h, double r)
{
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -kPi / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, kPi / 2);
    cairo_arc(cr, x + r, y + h - r, r, kPi / 2, kPi);
    cairo_arc(cr, x + r, y + r, r, kPi, 3 * kPi / 2);
    cairo_close_path(cr);
}

// A warship on the sea in a 48x48 design space.
static void drawIcon(cairo_t *cr)
{
    // Sea and sky in a rounded tile.
    roundRect(cr, 2, 2, 44, 44, 7);
    cairo_set_source_rgb(cr, 0.56, 0.78, 0.94);
    cairo_fill(cr);
    cairo_save(cr);
    roundRect(cr, 2, 2, 44, 44, 7);
    cairo_clip(cr);
    cairo_rectangle(cr, 0, 29, 48, 20);
    cairo_set_source_rgb(cr, 0.06, 0.30, 0.56);
    cairo_fill(cr);
    // Superstructure, funnel and gun.
    cairo_set_source_rgb(cr, 0.72, 0.75, 0.80);
    cairo_rectangle(cr, 17, 17, 14, 7);
    cairo_fill(cr);
    cairo_rectangle(cr, 21, 11, 6, 6);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, 0.25, 0.28, 0.33);
    cairo_rectangle(cr, 27, 8, 4, 9);
    cairo_fill(cr);
    cairo_rectangle(cr, 23, 6, 1.5, 5);
    cairo_fill(cr);
    cairo_rectangle(cr, 33, 19, 9, 2);
    cairo_fill(cr);
    cairo_rectangle(cr, 31, 18, 4, 6);
    cairo_fill(cr);
    // Hull.
    cairo_move_to(cr, 4, 24);
    cairo_line_to(cr, 45, 24);
    cairo_line_to(cr, 39, 33);
    cairo_line_to(cr, 9, 33);
    cairo_close_path(cr);
    cairo_set_source_rgb(cr, 0.45, 0.49, 0.56);
    cairo_fill_preserve(cr);
    cairo_set_source_rgb(cr, 0.10, 0.12, 0.16);
    cairo_set_line_width(cr, 1.5);
    cairo_stroke(cr);
    cairo_rectangle(cr, 8, 30, 32, 3);
    cairo_set_source_rgb(cr, 0.62, 0.12, 0.10);
    cairo_fill(cr);
    // Waves in front, and a splash of a near miss.
    cairo_set_source_rgb(cr, 0.06, 0.30, 0.56);
    cairo_rectangle(cr, 0, 33, 48, 16);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, 0.75, 0.90, 1.0);
    cairo_set_line_width(cr, 1.5);
    for (int row = 0; row < 2; ++row) {
        cairo_move_to(cr, 0, 37 + row * 5);
        for (int i = 0; i < 6; ++i) cairo_rel_curve_to(cr, 2, -2.5, 6, -2.5, 8, 0);
        cairo_stroke(cr);
    }
    cairo_restore(cr);
    roundRect(cr, 2, 2, 44, 44, 7);
    cairo_set_source_rgb(cr, 0.10, 0.12, 0.16);
    cairo_set_line_width(cr, 1.5);
    cairo_stroke(cr);
}

static bool writeXpm(const char *path, const char *name, int size)
{
    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, size, size);
    cairo_t *cr = cairo_create(s);
    cairo_scale(cr, size / 48.0, size / 48.0);
    drawIcon(cr);
    cairo_destroy(cr);
    cairo_surface_flush(s);
    const unsigned char *data = cairo_image_surface_get_data(s);
    const int stride = cairo_image_surface_get_stride(s);

    const std::string syms = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789+-*/=<>@#$%&";
    std::map<unsigned, char> colours;
    std::vector<std::string> rows;
    for (int y = 0; y < size; ++y) {
        const unsigned *row = reinterpret_cast<const unsigned *>(data + y * stride);
        std::string line;
        for (int x = 0; x < size; ++x) {
            unsigned p = row[x], a = p >> 24;
            if (a < 128) { line += ' '; continue; }
            // Un-premultiply over white, then keep 3 bits per channel.
            auto ch = [&](int shift) {
                unsigned v = (p >> shift) & 0xFF;
                v = v + (255 - a);
                if (v > 255) v = 255;
                v = (v >> 5) << 5;
                return v | (v >> 3) | (v >> 6);
            };
            unsigned key = (ch(16) << 16) | (ch(8) << 8) | ch(0);
            auto it = colours.find(key);
            if (it == colours.end()) {
                if (colours.size() >= syms.size()) { std::fprintf(stderr, "too many colours\n"); return false; }
                it = colours.emplace(key, syms[colours.size()]).first;
            }
            line += it->second;
        }
        rows.push_back(line);
    }
    cairo_surface_destroy(s);

    FILE *f = std::fopen(path, "w");
    if (!f) return false;
    std::fprintf(f, "/* XPM */\nstatic char * %s[] = {\n\"%d %d %d 1\",\n\" \tc None\",\n", name, size, size,
                 int(colours.size()) + 1);
    for (const auto &kv : colours) std::fprintf(f, "\"%c\tc #%06X\",\n", kv.second, kv.first);
    for (size_t i = 0; i < rows.size(); ++i)
        std::fprintf(f, "\"%s\"%s\n", rows[i].c_str(), i + 1 < rows.size() ? "," : "};");
    std::fclose(f);
    return true;
}

int main(int argc, char **argv)
{
    std::string dir = argc > 1 ? argv[1] : ".";
    bool ok = writeXpm((dir + "/ck-seabattle.l.pm").c_str(), "ck_seabattle_l_pm", 48) &&
              writeXpm((dir + "/ck-seabattle.m.pm").c_str(), "ck_seabattle_m_pm", 32);
    return ok ? 0 : 1;
}
