#include "midi_config.h"
#include "../config_utils.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

const char *ck_midi_output_mode_to_string(CkMidiOutputMode mode)
{
    switch (mode) {
        case CK_MIDI_OUT_FLUIDSYNTH: return "fluidsynth";
        case CK_MIDI_OUT_ALSA_SEQ:   return "alsa_seq";
        case CK_MIDI_OUT_AUTO:
        default:                     return "auto";
    }
}

CkMidiOutputMode ck_midi_output_mode_from_string(const char *str)
{
    if (!str) return CK_MIDI_OUT_AUTO;
    if (strcmp(str, "fluidsynth") == 0) return CK_MIDI_OUT_FLUIDSYNTH;
    if (strcmp(str, "alsa_seq") == 0)   return CK_MIDI_OUT_ALSA_SEQ;
    return CK_MIDI_OUT_AUTO;
}

void ck_midi_config_init_defaults(CkMidiConfig *cfg)
{
    if (!cfg) return;
    memset(cfg, 0, sizeof(*cfg));
    cfg->output_mode = CK_MIDI_OUT_AUTO;
    cfg->gain_percent = 60;
    cfg->reverb = true;
    cfg->chorus = true;
    cfg->virtual_port = false;
}

static void trim_inplace(char *s)
{
    if (!s) return;
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r' || isspace((unsigned char)s[len - 1]))) {
        s[--len] = '\0';
    }
    char *p = s;
    while (*p && isspace((unsigned char)*p)) p++;
    if (p != s) memmove(s, p, strlen(p) + 1);
}

bool ck_midi_config_load_from_path(CkMidiConfig *cfg, const char *path)
{
    if (!cfg) return false;
    ck_midi_config_init_defaults(cfg);
    if (!path || !path[0]) return false;

    FILE *fp = fopen(path, "r");
    if (!fp) return false;

    char line[1400];
    while (fgets(line, sizeof(line), fp)) {
        trim_inplace(line);
        if (line[0] == '\0' || line[0] == '#') continue;

        char *eq = strchr(line, '=');
        char *key = line;
        char *val = NULL;
        if (eq) {
            *eq = '\0';
            val = eq + 1;
        } else {
            char *sp = line;
            while (*sp && !isspace((unsigned char)*sp)) sp++;
            if (*sp) {
                *sp = '\0';
                val = sp + 1;
            }
        }
        if (!val) continue;
        trim_inplace(key);
        trim_inplace(val);

        if (strcmp(key, "output_mode") == 0) {
            cfg->output_mode = ck_midi_output_mode_from_string(val);
        } else if (strcmp(key, "alsa_port") == 0) {
            snprintf(cfg->alsa_port, sizeof(cfg->alsa_port), "%s", val);
        } else if (strcmp(key, "alsa_port_name") == 0) {
            snprintf(cfg->alsa_port_name, sizeof(cfg->alsa_port_name), "%s", val);
        } else if (strcmp(key, "soundfont") == 0) {
            snprintf(cfg->soundfont, sizeof(cfg->soundfont), "%s", val);
        } else if (strcmp(key, "gain") == 0) {
            int g = atoi(val);
            if (g < 10) g = 10;
            if (g > 200) g = 200;
            cfg->gain_percent = g;
        } else if (strcmp(key, "reverb") == 0) {
            cfg->reverb = (atoi(val) != 0 || strcmp(val, "true") == 0);
        } else if (strcmp(key, "chorus") == 0) {
            cfg->chorus = (atoi(val) != 0 || strcmp(val, "true") == 0);
        } else if (strcmp(key, "virtual_port") == 0) {
            cfg->virtual_port = (atoi(val) != 0 || strcmp(val, "true") == 0);
        }
    }

    fclose(fp);
    return true;
}

static bool ensure_parent_dir(const char *filepath)
{
    char dir[1024];
    snprintf(dir, sizeof(dir), "%s", filepath);
    char *slash = strrchr(dir, '/');
    if (!slash || slash == dir) return true;
    *slash = '\0';

    char partial[1024];
    size_t len = strlen(dir);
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

bool ck_midi_config_save_to_path(const CkMidiConfig *cfg, const char *path)
{
    if (!cfg || !path || !path[0]) return false;
    if (!ensure_parent_dir(path)) return false;

    char tmp_path[1100];
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path);

    FILE *fp = fopen(tmp_path, "w");
    if (!fp) return false;

    int gain = cfg->gain_percent;
    if (gain < 10) gain = 10;
    if (gain > 200) gain = 200;

    fprintf(fp, "# CK Core Sound & MIDI Configuration\n");
    fprintf(fp, "output_mode=%s\n", ck_midi_output_mode_to_string(cfg->output_mode));
    fprintf(fp, "alsa_port=%s\n", cfg->alsa_port);
    fprintf(fp, "alsa_port_name=%s\n", cfg->alsa_port_name);
    fprintf(fp, "soundfont=%s\n", cfg->soundfont);
    fprintf(fp, "gain=%d\n", gain);
    fprintf(fp, "reverb=%d\n", cfg->reverb ? 1 : 0);
    fprintf(fp, "chorus=%d\n", cfg->chorus ? 1 : 0);
    fprintf(fp, "virtual_port=%d\n", cfg->virtual_port ? 1 : 0);

    if (fflush(fp) != 0 || fclose(fp) != 0) {
        remove(tmp_path);
        return false;
    }
    if (rename(tmp_path, path) != 0) {
        remove(tmp_path);
        return false;
    }
    return true;
}

void ck_midi_config_load(CkMidiConfig *cfg)
{
    char path[1024];
    config_build_path(path, sizeof(path), CK_MIDI_CONF_FILENAME);
    ck_midi_config_load_from_path(cfg, path);
}

bool ck_midi_config_save(const CkMidiConfig *cfg)
{
    char path[1024];
    config_build_path(path, sizeof(path), CK_MIDI_CONF_FILENAME);
    return ck_midi_config_save_to_path(cfg, path);
}
