#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

#include "../src/ck-browser/download_utils.h"

int main()
{
    /* Filename sanitization */
    assert(ck_browser_sanitize_filename("report.pdf") == "report.pdf");
    assert(ck_browser_sanitize_filename("../../etc/passwd") == "passwd");
    assert(ck_browser_sanitize_filename("C:\\Users\\test\\doc.txt") == "doc.txt");
    assert(ck_browser_sanitize_filename("   .hidden  ") == "hidden");
    assert(ck_browser_sanitize_filename("") == "download");
    assert(ck_browser_sanitize_filename("...") == "download");

    /* Byte formatting */
    assert(ck_browser_format_bytes(0) == "0 B");
    assert(ck_browser_format_bytes(512) == "512 B");
    assert(ck_browser_format_bytes(2048) == "2.0 KB");
    assert(ck_browser_format_bytes(5 * 1024 * 1024) == "5.0 MB");

    /* Status summary formatting */
    assert(ck_browser_format_download_summary(0, 0, 0) == "Downloads");
    assert(ck_browser_format_download_summary(0, 0, 3) == "Downloads (3)");
    assert(ck_browser_format_download_summary(2, 42, 3) == "Downloads: 2 (42%)");
    assert(ck_browser_format_download_summary(1, -1, 1) == "Downloads: 1 active");

    /* Visual progress bar & percentage calculation */
    assert(ck_browser_compute_download_percent(500, 1000, -1) == 50);
    assert(ck_browser_compute_download_percent(500, 1000, 75) == 75);
    assert(ck_browser_compute_download_percent(1200, 1000, -1) == 100);
    assert(ck_browser_compute_download_percent(500, 0, -1) == -1);

    assert(ck_browser_format_progress_bar(0, 10) == "[----------]   0%");
    assert(ck_browser_format_progress_bar(50, 10) == "[#####-----]  50%");
    assert(ck_browser_format_progress_bar(100, 10) == "[##########] 100%");
    assert(ck_browser_format_progress_bar(-1, 10) == "[    ...   ]  --%");

    assert(ck_browser_format_download_row("archive.tar.gz", 5 * 1024 * 1024, 10 * 1024 * 1024, 50, false, false, false) ==
           "archive.tar.gz  [#####-----]  50%  (5.0 MB / 10.0 MB)");
    assert(ck_browser_format_download_row("archive.tar.gz", 5 * 1024 * 1024, 10 * 1024 * 1024, 50, false, false, true) ==
           "archive.tar.gz  [#####-----]  50% Paused  (5.0 MB / 10.0 MB)");
    assert(ck_browser_format_download_row("archive.tar.gz", 10 * 1024 * 1024, 10 * 1024 * 1024, 100, true, false, false) ==
           "archive.tar.gz  [##########] 100% Completed  (10.0 MB)");
    assert(ck_browser_format_download_row("archive.tar.gz", 2 * 1024 * 1024, 10 * 1024 * 1024, 20, false, true, false) ==
           "archive.tar.gz  [Canceled]  (2.0 MB / 10.0 MB)");
    assert(ck_browser_format_download_row("stream.bin", 1024, 0, -1, false, false, false) ==
           "stream.bin  [    ...   ]  --%  (1.0 KB)");

    /* Collision avoidance in a unique temp directory */
    const char *tmp_base = getenv("TMPDIR");
    if (!tmp_base || !tmp_base[0]) tmp_base = ".";
    std::string dir = std::string(tmp_base) + "/ck-browser-dl-test-" + std::to_string((long)getpid());
    mkdir(dir.c_str(), 0755);

    std::string p0 = ck_browser_unique_download_path(dir, "sample.pdf");
    assert(p0 == dir + "/sample.pdf");
    { std::ofstream f(p0); f << "a"; }

    std::string p1 = ck_browser_unique_download_path(dir, "sample.pdf");
    assert(p1 == dir + "/sample (1).pdf");
    { std::ofstream f(p1); f << "b"; }

    std::string p2 = ck_browser_unique_download_path(dir, "sample.pdf");
    assert(p2 == dir + "/sample (2).pdf");

    unlink(p0.c_str());
    unlink(p1.c_str());
    rmdir(dir.c_str());

    printf("ck_browser_download_test: all checks passed\n");
    return 0;
}
