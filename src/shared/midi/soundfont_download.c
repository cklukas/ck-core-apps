#include "soundfont_catalog.h"
#include "sha256.h"

#include <curl/curl.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

typedef struct {
    CkSoundFontProgressFn cb;
    void *user_data;
    bool aborted;
} DownloadProgressCtx;

static int xfer_progress_cb(void *clientp, curl_off_t dltotal, curl_off_t dlnow,
                            curl_off_t ultotal, curl_off_t ulnow)
{
    (void)ultotal;
    (void)ulnow;
    DownloadProgressCtx *ctx = (DownloadProgressCtx *)clientp;
    if (!ctx || !ctx->cb) return 0;
    if (!ctx->cb(ctx->user_data,
                 dlnow > 0 ? (uint64_t)dlnow : 0,
                 dltotal > 0 ? (uint64_t)dltotal : 0)) {
        ctx->aborted = true;
        return 1;
    }
    return 0;
}

static bool mkdir_p(const char *dir)
{
    char partial[1024];
    size_t len = strlen(dir);
    if (len == 0 || len >= sizeof(partial)) return false;
    for (size_t i = 1; i <= len; ++i) {
        if (dir[i] == '/' || dir[i] == '\0') {
            memcpy(partial, dir, i);
            partial[i] = '\0';
            if (partial[0] != '\0') {
                if (mkdir(partial, 0700) != 0 && errno != EEXIST) {
                    struct stat st;
                    if (stat(partial, &st) != 0 || !S_ISDIR(st.st_mode)) {
                        return false;
                    }
                }
            }
        }
    }
    return true;
}

static bool run_extract_cmd(char *const argv[], const char *stdout_file)
{
    pid_t pid = fork();
    if (pid < 0) return false;
    if (pid == 0) {
        if (stdout_file) {
            int fd = open(stdout_file, O_WRONLY | O_CREAT | O_TRUNC, 0600);
            if (fd < 0) _exit(127);
            dup2(fd, STDOUT_FILENO);
            close(fd);
        }
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            dup2(devnull, STDERR_FILENO);
            close(devnull);
        }
        execvp(argv[0], argv);
        _exit(127);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) return false;
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static bool curl_fetch_to_file(const char *url, const char *dest_path,
                               DownloadProgressCtx *pctx, char *err_buf, size_t err_len)
{
    FILE *fp = fopen(dest_path, "wb");
    if (!fp) {
        snprintf(err_buf, err_len, "Cannot open temporary file for writing");
        return false;
    }

    CURL *curl = curl_easy_init();
    if (!curl) {
        fclose(fp);
        snprintf(err_buf, err_len, "Failed to initialize libcurl");
        return false;
    }

    char curl_err[CURL_ERROR_SIZE] = {0};
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 20L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1024L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 30L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "CK-Core-Sound/1.0");
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, fp);
    curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, curl_err);
    if (pctx && pctx->cb) {
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, xfer_progress_cb);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, pctx);
    }

    CURLcode res = curl_easy_perform(curl);
    curl_easy_cleanup(curl);
    bool flush_ok = (fflush(fp) == 0);
    fclose(fp);

    if (res != CURLE_OK || !flush_ok) {
        unlink(dest_path);
        if (pctx && pctx->aborted) {
            snprintf(err_buf, err_len, "Download cancelled");
        } else {
            snprintf(err_buf, err_len, "Download failed: %s",
                     curl_err[0] ? curl_err : curl_easy_strerror(res));
        }
        return false;
    }
    return true;
}

bool ck_soundfont_download_remote(int remote_index,
                                  CkSoundFontProgressFn progress_cb,
                                  void *user_data,
                                  char *out_installed_path,
                                  size_t out_len,
                                  char *err_buf,
                                  size_t err_len)
{
    char local_err[256];
    if (!err_buf || err_len == 0) {
        err_buf = local_err;
        err_len = sizeof(local_err);
    }
    err_buf[0] = '\0';

    int spec_count = 0;
    const CkSoundFontRemoteSpec *specs = ck_soundfont_remote_specs(&spec_count);
    if (remote_index < 0 || remote_index >= spec_count) {
        snprintf(err_buf, err_len, "Invalid catalog index");
        return false;
    }
    const CkSoundFontRemoteSpec *spec = &specs[remote_index];

    char user_dir[1024];
    ck_soundfont_get_user_dir(user_dir, sizeof(user_dir));
    char tmp_dir[1080];
    snprintf(tmp_dir, sizeof(tmp_dir), "%s/.tmp-%d", user_dir, (int)getpid());
    if (!mkdir_p(tmp_dir)) {
        snprintf(err_buf, err_len, "Cannot create directory %s", user_dir);
        return false;
    }

    char dl_path[1200];
    snprintf(dl_path, sizeof(dl_path), "%s/download.part", tmp_dir);

    DownloadProgressCtx pctx = { .cb = progress_cb, .user_data = user_data, .aborted = false };
    bool ok = curl_fetch_to_file(spec->url, dl_path, &pctx, err_buf, err_len);
    if (!ok && !pctx.aborted && spec->fallback_url) {
        ok = curl_fetch_to_file(spec->fallback_url, dl_path, &pctx, err_buf, err_len);
    }
    if (!ok) {
        unlink(dl_path);
        rmdir(tmp_dir);
        return false;
    }

    char actual_sha[65];
    if (!ck_sha256_file_hex(dl_path, actual_sha) ||
        strcasecmp(actual_sha, spec->archive_sha256) != 0) {
        unlink(dl_path);
        rmdir(tmp_dir);
        snprintf(err_buf, err_len, "SHA-256 verification failed for %s", spec->filename);
        return false;
    }

    char extracted_sf[1200];
    snprintf(extracted_sf, sizeof(extracted_sf), "%s/extracted.sf", tmp_dir);

    if (spec->archive_type == CK_SF_ARCHIVE_RAW) {
        if (rename(dl_path, extracted_sf) != 0) {
            unlink(dl_path);
            rmdir(tmp_dir);
            snprintf(err_buf, err_len, "Failed to stage downloaded file");
            return false;
        }
    } else if (spec->archive_type == CK_SF_ARCHIVE_TAR_GZ) {
        char *argv[] = { "tar", "-xzOf", dl_path, (char *)spec->archive_member, NULL };
        bool ex_ok = run_extract_cmd(argv, extracted_sf);
        unlink(dl_path);
        if (!ex_ok) {
            unlink(extracted_sf);
            rmdir(tmp_dir);
            snprintf(err_buf, err_len, "Failed to extract %s from tar.gz archive", spec->filename);
            return false;
        }
    } else if (spec->archive_type == CK_SF_ARCHIVE_TAR_BZ2) {
        char *argv[] = { "tar", "-xjOf", dl_path, (char *)spec->archive_member, NULL };
        bool ex_ok = run_extract_cmd(argv, extracted_sf);
        unlink(dl_path);
        if (!ex_ok) {
            unlink(extracted_sf);
            rmdir(tmp_dir);
            snprintf(err_buf, err_len, "Failed to extract %s from tar.bz2 archive", spec->filename);
            return false;
        }
    } else if (spec->archive_type == CK_SF_ARCHIVE_DEB) {
        char deb_tar[1200];
        snprintf(deb_tar, sizeof(deb_tar), "%s/data.tar", tmp_dir);
        char *argv_dpkg[] = { "dpkg-deb", "--fsys-tarfile", dl_path, NULL };
        bool deb_ok = run_extract_cmd(argv_dpkg, deb_tar);
        unlink(dl_path);
        if (deb_ok) {
            char *argv_tar[] = { "tar", "-xOf", deb_tar, (char *)spec->archive_member, NULL };
            deb_ok = run_extract_cmd(argv_tar, extracted_sf);
            if (!deb_ok && spec->archive_member[0] == '.' && spec->archive_member[1] == '/') {
                char *argv_tar2[] = { "tar", "-xOf", deb_tar, (char *)(spec->archive_member + 2), NULL };
                deb_ok = run_extract_cmd(argv_tar2, extracted_sf);
            }
        }
        unlink(deb_tar);
        if (!deb_ok) {
            unlink(extracted_sf);
            rmdir(tmp_dir);
            snprintf(err_buf, err_len, "Failed to extract %s from Debian package", spec->filename);
            return false;
        }
    }

    if (!ck_soundfont_validate_file(extracted_sf)) {
        unlink(extracted_sf);
        rmdir(tmp_dir);
        snprintf(err_buf, err_len, "Extracted %s failed SoundFont RIFF/sfbk validation", spec->filename);
        return false;
    }

    char final_path[1200];
    snprintf(final_path, sizeof(final_path), "%s/%s", user_dir, spec->filename);
    if (rename(extracted_sf, final_path) != 0) {
        unlink(extracted_sf);
        rmdir(tmp_dir);
        snprintf(err_buf, err_len, "Failed to install %s into %s", spec->filename, user_dir);
        return false;
    }

    rmdir(tmp_dir);
    if (out_installed_path && out_len > 0) {
        snprintf(out_installed_path, out_len, "%s", final_path);
    }
    return true;
}
