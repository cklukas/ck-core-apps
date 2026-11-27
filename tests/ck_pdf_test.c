#include "../src/ck-pdf/ck-pdf.h"

#include <assert.h>
#include <cairo/cairo.h>
#include <cairo/cairo-pdf.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void generate_sample_pdf(const char *path)
{
    cairo_surface_t *surf = cairo_pdf_surface_create(path, 595.0, 842.0);
    assert(cairo_surface_status(surf) == CAIRO_STATUS_SUCCESS);
    cairo_pdf_surface_set_metadata(surf, CAIRO_PDF_METADATA_TITLE, "Wayland Companion Guide");

    int root_id = cairo_pdf_surface_add_outline(
        surf, CAIRO_PDF_OUTLINE_ROOT, "Chapter 1: Overview",
        "page=1 pos=[0 800]", CAIRO_PDF_OUTLINE_FLAG_OPEN);
    cairo_pdf_surface_add_outline(
        surf, root_id, "Section 1.1: Motif Toolkit",
        "page=2 pos=[0 800]", 0);
    cairo_pdf_surface_add_outline(
        surf, CAIRO_PDF_OUTLINE_ROOT, "Chapter 2: Wayland Session",
        "page=3 pos=[0 800]", 0);

    cairo_t *cr = cairo_create(surf);
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);

    /* Page 1 */
    cairo_set_font_size(cr, 20.0);
    cairo_set_source_rgb(cr, 0.1, 0.2, 0.4);
    cairo_move_to(cr, 60.0, 90.0);
    cairo_show_text(cr, "Chapter 1: Overview of CK-Core");
    cairo_set_font_size(cr, 13.0);
    cairo_set_source_rgb(cr, 0.0, 0.0, 0.0);
    cairo_move_to(cr, 60.0, 140.0);
    cairo_show_text(cr, "UniqueTokenAlpha appears on the first page.");
    cairo_show_page(cr);

    /* Page 2 */
    cairo_set_font_size(cr, 18.0);
    cairo_move_to(cr, 60.0, 90.0);
    cairo_show_text(cr, "Section 1.1: Motif Toolkit Details");
    cairo_set_font_size(cr, 13.0);
    cairo_move_to(cr, 60.0, 140.0);
    cairo_show_text(cr, "Pure Motif ABI 9 widgets render cleanly.");
    cairo_show_page(cr);

    /* Page 3 */
    cairo_set_font_size(cr, 18.0);
    cairo_move_to(cr, 60.0, 90.0);
    cairo_show_text(cr, "Chapter 2: Wayland Session");
    cairo_set_font_size(cr, 13.0);
    cairo_move_to(cr, 60.0, 140.0);
    cairo_show_text(cr, "UniqueTokenAlpha also appears on page three.");
    cairo_show_page(cr);

    cairo_destroy(cr);
    cairo_surface_finish(surf);
    cairo_surface_destroy(surf);
}

int main(void)
{
    const char *tmp = getenv("TMPDIR");
    if (!tmp || !tmp[0]) tmp = "/var/tmp";
    char dir[512];
    snprintf(dir, sizeof(dir), "%s/ck-pdf-test-%d", tmp, (int)getpid());
    assert(mkdir(dir, 0755) == 0);

    char pdf_path[600];
    snprintf(pdf_path, sizeof(pdf_path), "%s/guide.pdf", dir);
    generate_sample_pdf(pdf_path);

    char err[256];
    CkPdfDoc *doc = NULL;
    assert(ck_pdf_doc_open(pdf_path, NULL, &doc, err, sizeof(err)) == 0 && doc != NULL);
    assert(ck_pdf_doc_get_page_count(doc) == 3);
    assert(strcmp(ck_pdf_doc_get_title(doc), "Wayland Companion Guide") == 0);

    double pw = 0.0, ph = 0.0;
    assert(ck_pdf_doc_get_page_size(doc, 0, &pw, &ph) == 0);
    assert(pw > 590.0 && pw < 600.0 && ph > 840.0 && ph < 845.0);

    /* Render page 0 at 1.0x */
    cairo_surface_t *surf = ck_pdf_doc_render_page(doc, 0, 1.0);
    assert(surf != NULL);
    assert(cairo_image_surface_get_width(surf) == 595);
    assert(cairo_image_surface_get_height(surf) == 842);
    cairo_surface_destroy(surf);

    /* Verify crisp native-DPI 512x512 tile rendering matches full-page rasterization
     * at 2.0x HiDPI scale (including clamped right/bottom edge tiles and OOB bounds). */
    {
        const double hi_scale = 2.0;
        cairo_surface_t *full_hi = ck_pdf_doc_render_page(doc, 0, hi_scale);
        assert(full_hi != NULL);
        int fw = cairo_image_surface_get_width(full_hi);
        int fh = cairo_image_surface_get_height(full_hi);
        assert(fw == 1190 && fh == 1684);
        const unsigned char *f_data = cairo_image_surface_get_data(full_hi);
        int f_stride = cairo_image_surface_get_stride(full_hi);

        for (int ty = 0; ty < fh; ty += 512) {
            for (int tx = 0; tx < fw; tx += 512) {
                cairo_surface_t *tile = ck_pdf_doc_render_page_tile(doc, 0, hi_scale, tx, ty, 512, 512);
                assert(tile != NULL);
                int exp_w = (tx + 512 <= fw) ? 512 : (fw - tx);
                int exp_h = (ty + 512 <= fh) ? 512 : (fh - ty);
                assert(cairo_image_surface_get_width(tile) == exp_w);
                assert(cairo_image_surface_get_height(tile) == exp_h);

                const unsigned char *t_data = cairo_image_surface_get_data(tile);
                int t_stride = cairo_image_surface_get_stride(tile);
                long max_diff = 0;
                for (int y = 0; y < exp_h; ++y) {
                    const unsigned char *fr_row = f_data + (ty + y) * f_stride + tx * 4;
                    const unsigned char *tr_row = t_data + y * t_stride;
                    for (int b = 0; b < exp_w * 4; ++b) {
                        long d = labs((long)fr_row[b] - (long)tr_row[b]);
                        if (d > max_diff) max_diff = d;
                    }
                }
                /* Tile rasterization must align identically with full-page Poppler render */
                assert(max_diff <= 2);
                cairo_surface_destroy(tile);
            }
        }
        assert(ck_pdf_doc_render_page_tile(doc, 0, hi_scale, fw, 0, 512, 512) == NULL);
        assert(ck_pdf_doc_render_page_tile(doc, 0, hi_scale, 0, fh, 512, 512) == NULL);
        assert(ck_pdf_doc_render_page_tile(doc, 0, hi_scale, -1, 0, 512, 512) == NULL);
        assert(ck_pdf_doc_render_page_tile(doc, 0, hi_scale, 0, 0, 0, 512) == NULL);
        assert(ck_pdf_doc_render_page_tile(doc, 99, hi_scale, 0, 0, 512, 512) == NULL);
        cairo_surface_destroy(full_hi);
    }

    /* Outline check */
    CkPdfOutlineItem *outline = NULL;
    int outline_cnt = 0;
    assert(ck_pdf_doc_get_outline(doc, &outline, &outline_cnt) == 0);
    assert(outline_cnt == 3);
    assert(outline[0].page_index == 0 && outline[0].depth == 0);
    assert(outline[1].page_index == 1 && outline[1].depth == 1);
    assert(outline[2].page_index == 2 && outline[2].depth == 0);
    ck_pdf_free_outline(outline);

    /* Search & top-left coordinate check */
    CkPdfSearchMatch *matches = NULL;
    int match_cnt = 0;
    assert(ck_pdf_doc_search(doc, "UniqueTokenAlpha", &matches, &match_cnt) == 0);
    assert(match_cnt == 2);
    assert(matches[0].page_index == 0);
    assert(matches[1].page_index == 2);
    /* Text was drawn at y=140 from top; ensure top-left coordinate conversion puts y1 near 120..150 */
    assert(matches[0].y1 > 110.0 && matches[0].y2 < 165.0);

    /* Rectangular text extraction over match[0] */
    double sel_rect[4] = {
        matches[0].x1 - 2.0, matches[0].y1 - 2.0,
        matches[0].x2 + 2.0, matches[0].y2 + 2.0
    };
    char *sel_txt = ck_pdf_doc_get_text(doc, 0, sel_rect);
    assert(sel_txt != NULL && strstr(sel_txt, "UniqueTokenAlpha") != NULL);
    free(sel_txt);
    ck_pdf_free_matches(matches);

    /* Whole page text */
    char *page2 = ck_pdf_doc_get_text(doc, 1, NULL);
    assert(page2 != NULL && strstr(page2, "Motif ABI 9") != NULL);
    free(page2);

    /* Mock CUPS print command */
    char lp_script[600], lp_log[600];
    snprintf(lp_script, sizeof(lp_script), "%s/mock_lp.sh", dir);
    snprintf(lp_log, sizeof(lp_log), "%s/lp_args.txt", dir);
    FILE *sfp = fopen(lp_script, "w");
    assert(sfp != NULL);
    fprintf(sfp, "#!/bin/sh\necho \"$@\" > \"%s\"\n", lp_log);
    fclose(sfp);
    assert(chmod(lp_script, 0755) == 0);

    setenv("CK_PDF_LP_BIN", lp_script, 1);
    assert(ck_pdf_print_file(pdf_path, "OfficeLaser", 2, err, sizeof(err)) == 0);
    unsetenv("CK_PDF_LP_BIN");

    FILE *lfp = fopen(lp_log, "r");
    assert(lfp != NULL);
    char args_line[1024] = {0};
    assert(fgets(args_line, sizeof(args_line), lfp) != NULL);
    fclose(lfp);
    assert(strstr(args_line, "-d OfficeLaser -n 2") != NULL);

    ck_pdf_doc_close(doc);

    /* Reject overlong relative and absolute paths cleanly without truncation */
    {
        char overlong_rel[PATH_MAX + 32];
        memset(overlong_rel, 'a', sizeof(overlong_rel) - 1);
        overlong_rel[sizeof(overlong_rel) - 1] = '\0';
        CkPdfDoc *bad_doc = NULL;
        err[0] = '\0';
        assert(ck_pdf_doc_open(overlong_rel, NULL, &bad_doc, err, sizeof(err)) == -1);
        assert(bad_doc == NULL);
        assert(strstr(err, "exceeds maximum length") != NULL);
    }

    unlink(lp_log);
    unlink(lp_script);
    unlink(pdf_path);
    rmdir(dir);

    printf("ck_pdf_test: all checks passed!\n");
    return 0;
}
