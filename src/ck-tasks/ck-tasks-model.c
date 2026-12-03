#include "ck-tasks-model.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <dbus/dbus.h>
#include <dirent.h>
#include <errno.h>
#include <ifaddrs.h>
#include <limits.h>
#include <net/if.h>
#include <netinet/in.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <utmp.h>

static long g_clock_ticks = 0;
static int g_cpu_count = 1;
static unsigned long long g_prev_cpu_total = 0;
static unsigned long long g_prev_cpu_idle = 0;
static unsigned long long g_prev_core_total[TASKS_MAX_CPUS] = {0};
static unsigned long long g_prev_core_idle[TASKS_MAX_CPUS] = {0};
static TasksPerfHistory g_perf_history;

typedef struct {
    char name[64];
    unsigned long long rx_bytes;
    unsigned long long tx_bytes;
    double last_mono;
    double last_rx_bps;
    double last_tx_bps;
    int seen;
} NetSample;

static NetSample *g_net_samples = NULL;
static int g_net_samples_count = 0;
static int g_net_samples_cap = 0;
static TasksNetHistory g_net_history;

typedef struct {
    pid_t pid;
    unsigned long long total_ticks;
    double last_uptime;
    int seen;
} ProcSample;

static ProcSample *g_proc_samples = NULL;
static int g_proc_samples_count = 0;
static int g_proc_samples_capacity = 0;

static int is_pid_dir(const char *name)
{
    if (!name || !name[0]) return 0;
    for (const char *p = name; *p; ++p) {
        if (!isdigit((unsigned char)*p)) return 0;
    }
    return 1;
}

static int read_proc_stat(pid_t pid, char *name, size_t name_len,
                          unsigned long long *utime, unsigned long long *stime,
                          int *threads, int *nice_out)
{
    char path[64];
    snprintf(path, sizeof(path), "/proc/%d/stat", pid);
    FILE *fp = fopen(path, "r");
    if (!fp) return -1;

    char line[1024];
    if (!fgets(line, sizeof(line), fp)) {
        fclose(fp);
        return -1;
    }
    fclose(fp);

    /* Find last ')' in case comm itself contains spaces or parentheses */
    char *open_paren = strchr(line, '(');
    char *close_paren = strrchr(line, ')');
    if (!open_paren || !close_paren || close_paren <= open_paren) {
        return -1;
    }

    size_t comm_len = (size_t)(close_paren - open_paren - 1);
    if (name && name_len > 0) {
        if (comm_len >= name_len) comm_len = name_len - 1;
        memcpy(name, open_paren + 1, comm_len);
        name[comm_len] = '\0';
    }

    char state = 0;
    unsigned long long ut = 0, st = 0;
    long nice_val = 0;
    long num_threads = 0;

    int scanned = sscanf(close_paren + 1,
                         " %c "
                         "%*d %*d %*d %*d %*d "
                         "%*u %*u %*u %*u %*u "
                         "%llu %llu "
                         "%*d %*d %*d %ld %ld",
                         &state, &ut, &st, &nice_val, &num_threads);
    if (scanned < 5) return -1;

    if (utime) *utime = ut;
    if (stime) *stime = st;
    if (threads) *threads = (int)num_threads;
    if (nice_out) *nice_out = (int)nice_val;
    return 0;
}

static int read_proc_status_uid(pid_t pid, uid_t *out_uid)
{
    char path[64];
    snprintf(path, sizeof(path), "/proc/%d/status", pid);
    FILE *fp = fopen(path, "r");
    if (!fp) return -1;
    char line[256];
    uid_t uid = 0;
    int found = 0;
    while (fgets(line, sizeof(line), fp)) {
        if (strncmp(line, "Uid:", 4) == 0) {
            unsigned int real_uid = 0;
            if (sscanf(line, "Uid:\t%u", &real_uid) == 1) {
                uid = (uid_t)real_uid;
                found = 1;
                break;
            }
        }
    }
    fclose(fp);
    if (!found) return -1;
    if (out_uid) *out_uid = uid;
    return 0;
}

static void read_proc_cmdline(pid_t pid, char *buffer, size_t len)
{
    if (!buffer || len == 0) return;
    buffer[0] = '\0';
    char path[64];
    snprintf(path, sizeof(path), "/proc/%d/cmdline", pid);
    FILE *fp = fopen(path, "r");
    if (!fp) return;
    size_t read = fread(buffer, 1, len - 1, fp);
    fclose(fp);
    if (read == 0) {
        buffer[0] = '\0';
        return;
    }
    for (size_t i = 0; i < read; ++i) {
        if (buffer[i] == '\0') {
            buffer[i] = ' ';
        }
    }
    buffer[read] = '\0';
}

static int read_proc_rss_mb(pid_t pid, double *out_mb)
{
    char path[64];
    snprintf(path, sizeof(path), "/proc/%d/statm", pid);
    FILE *fp = fopen(path, "r");
    if (!fp) return -1;
    unsigned long size = 0;
    unsigned long rss = 0;
    int scanned = fscanf(fp, "%lu %lu", &size, &rss);
    fclose(fp);
    if (scanned < 2) return -1;
    long page_size = sysconf(_SC_PAGESIZE);
    if (page_size <= 0) page_size = 4096;
    if (out_mb) {
        *out_mb = (double)rss * (double)page_size / (1024.0 * 1024.0);
    }
    return 0;
}

static double read_uptime_seconds(void)
{
    FILE *fp = fopen("/proc/uptime", "r");
    if (!fp) return 0.0;
    double uptime = 0.0;
    if (fscanf(fp, "%lf", &uptime) != 1) uptime = 0.0;
    fclose(fp);
    return uptime;
}

static int read_cpu_totals(unsigned long long *out_total,
                           unsigned long long *out_idle,
                           unsigned long long core_totals[TASKS_MAX_CPUS],
                           unsigned long long core_idles[TASKS_MAX_CPUS],
                           int *out_cores)
{
    FILE *fp = fopen("/proc/stat", "r");
    if (!fp) return -1;
    char line[512];
    int got_agg = 0;
    int max_core = 0;
    if (core_totals) memset(core_totals, 0, sizeof(unsigned long long) * TASKS_MAX_CPUS);
    if (core_idles) memset(core_idles, 0, sizeof(unsigned long long) * TASKS_MAX_CPUS);

    while (fgets(line, sizeof(line), fp)) {
        if (strncmp(line, "cpu ", 4) == 0) {
            unsigned long long user = 0, nice = 0, system = 0, idle = 0;
            unsigned long long iowait = 0, irq = 0, softirq = 0, steal = 0;
            int scanned = sscanf(line + 4, "%llu %llu %llu %llu %llu %llu %llu %llu",
                                 &user, &nice, &system, &idle, &iowait, &irq, &softirq, &steal);
            if (scanned >= 4) {
                unsigned long long idle_all = idle + iowait;
                unsigned long long non_idle = user + nice + system + irq + softirq + steal;
                if (out_total) *out_total = idle_all + non_idle;
                if (out_idle) *out_idle = idle_all;
                got_agg = 1;
            }
        } else if (strncmp(line, "cpu", 3) == 0 && isdigit((unsigned char)line[3])) {
            int idx = -1;
            unsigned long long user = 0, nice = 0, system = 0, idle = 0;
            unsigned long long iowait = 0, irq = 0, softirq = 0, steal = 0;
            int scanned = sscanf(line, "cpu%d %llu %llu %llu %llu %llu %llu %llu %llu",
                                 &idx, &user, &nice, &system, &idle, &iowait, &irq, &softirq, &steal);
            if (scanned >= 5 && idx >= 0 && idx < TASKS_MAX_CPUS) {
                unsigned long long idle_all = idle + iowait;
                unsigned long long non_idle = user + nice + system + irq + softirq + steal;
                if (core_totals) core_totals[idx] = idle_all + non_idle;
                if (core_idles) core_idles[idx] = idle_all;
                if (idx + 1 > max_core) max_core = idx + 1;
            }
        } else if (got_agg) {
            break;
        }
    }
    fclose(fp);
    if (!got_agg) return -1;
    if (out_cores) *out_cores = max_core > 0 ? max_core : g_cpu_count;
    return 0;
}

static ProcSample *get_proc_sample(pid_t pid, int create)
{
    for (int i = 0; i < g_proc_samples_count; ++i) {
        if (g_proc_samples[i].pid == pid) {
            return &g_proc_samples[i];
        }
    }
    if (!create) return NULL;
    if (g_proc_samples_count >= g_proc_samples_capacity) {
        int new_capacity = g_proc_samples_capacity ? g_proc_samples_capacity * 2 : 256;
        ProcSample *resized = (ProcSample *)realloc(g_proc_samples, sizeof(ProcSample) * new_capacity);
        if (!resized) return NULL;
        g_proc_samples = resized;
        g_proc_samples_capacity = new_capacity;
    }
    ProcSample *sample = &g_proc_samples[g_proc_samples_count++];
    sample->pid = pid;
    sample->total_ticks = 0;
    sample->last_uptime = 0.0;
    sample->seen = 0;
    return sample;
}

void tasks_model_initialize(void)
{
    g_clock_ticks = sysconf(_SC_CLK_TCK);
    if (g_clock_ticks <= 0) g_clock_ticks = 100;
    g_cpu_count = (int)sysconf(_SC_NPROCESSORS_ONLN);
    if (g_cpu_count <= 0) g_cpu_count = 1;
    if (g_cpu_count > TASKS_MAX_CPUS) g_cpu_count = TASKS_MAX_CPUS;
    memset(&g_perf_history, 0, sizeof(g_perf_history));
    memset(&g_net_history, 0, sizeof(g_net_history));
    int cores = g_cpu_count;
    read_cpu_totals(&g_prev_cpu_total, &g_prev_cpu_idle,
                    g_prev_core_total, g_prev_core_idle, &cores);
    if (cores > 0 && cores <= TASKS_MAX_CPUS) g_cpu_count = cores;
    g_perf_history.cpu_count = g_cpu_count;
}

void tasks_model_shutdown(void)
{
    free(g_proc_samples);
    g_proc_samples = NULL;
    g_proc_samples_count = 0;
    g_proc_samples_capacity = 0;
    free(g_net_samples);
    g_net_samples = NULL;
    g_net_samples_count = 0;
    g_net_samples_cap = 0;
}

int tasks_model_list_processes(TasksProcessEntry **out_entries, int *out_count)
{
    if (!out_entries || !out_count) return -1;
    DIR *dir = opendir("/proc");
    if (!dir) return -1;

    TasksProcessEntry *entries = NULL;
    int capacity = 0;
    int count = 0;
    double uptime = read_uptime_seconds();
    for (int i = 0; i < g_proc_samples_count; ++i) {
        g_proc_samples[i].seen = 0;
    }
    struct dirent *ent = NULL;
    while ((ent = readdir(dir)) != NULL) {
        if (!is_pid_dir(ent->d_name)) continue;
        pid_t pid = (pid_t)atoi(ent->d_name);
        TasksProcessEntry entry;
        memset(&entry, 0, sizeof(entry));
        entry.pid = pid;
        unsigned long long ut = 0, st = 0;
        if (read_proc_stat(pid, entry.name, sizeof(entry.name), &ut, &st, &entry.threads, &entry.nice_val) != 0) {
            continue;
        }
        uid_t uid = (uid_t)-1;
        int have_uid = (read_proc_status_uid(pid, &uid) == 0);
        if (have_uid) {
            struct passwd *pw = getpwuid(uid);
            if (pw && pw->pw_name) {
                strncpy(entry.user, pw->pw_name, sizeof(entry.user) - 1);
                entry.user[sizeof(entry.user) - 1] = '\0';
            }
        }
        if (entry.user[0] == '\0' && have_uid) {
            snprintf(entry.user, sizeof(entry.user), "%d", (int)uid);
        }
        if (entry.user[0] == '\0') {
            snprintf(entry.user, sizeof(entry.user), "unknown");
        }
        read_proc_cmdline(pid, entry.command, sizeof(entry.command));
        if (entry.command[0] == '\0') {
            snprintf(entry.command, sizeof(entry.command), "%s", entry.name);
        }
        read_proc_rss_mb(pid, &entry.memory_mb);
        unsigned long long total_ticks = ut + st;
        double cpu_percent = 0.0;
        if (uptime > 0.0 && g_clock_ticks > 0) {
            ProcSample *sample = get_proc_sample(pid, 1);
            if (sample && sample->last_uptime > 0.0 && uptime > sample->last_uptime &&
                total_ticks >= sample->total_ticks) {
                double delta_ticks = (double)(total_ticks - sample->total_ticks);
                double delta_seconds = delta_ticks / (double)g_clock_ticks;
                double interval = uptime - sample->last_uptime;
                if (interval > 0.0) {
                    cpu_percent = (delta_seconds / interval) * 100.0;
                }
            } else {
                double total_time = (double)total_ticks / (double)g_clock_ticks;
                cpu_percent = (total_time / uptime) * 100.0;
            }
            if (sample) {
                sample->total_ticks = total_ticks;
                sample->last_uptime = uptime;
                sample->seen = 1;
            }
        }
        entry.cpu_percent = cpu_percent;
        if (count >= capacity) {
            int new_capacity = capacity ? capacity * 2 : 256;
            TasksProcessEntry *resized = (TasksProcessEntry *)realloc(entries, sizeof(TasksProcessEntry) * new_capacity);
            if (!resized) {
                free(entries);
                closedir(dir);
                return -1;
            }
            entries = resized;
            capacity = new_capacity;
        }
        entries[count++] = entry;
    }
    closedir(dir);
    if (g_proc_samples_count > 0) {
        int write_index = 0;
        for (int i = 0; i < g_proc_samples_count; ++i) {
            if (!g_proc_samples[i].seen) continue;
            if (write_index != i) {
                g_proc_samples[write_index] = g_proc_samples[i];
            }
            write_index++;
        }
        g_proc_samples_count = write_index;
    }

    *out_entries = entries;
    *out_count = count;
    return 0;
}

void tasks_model_free_processes(TasksProcessEntry *entries, int count)
{
    (void)count;
    free(entries);
}

int tasks_model_get_system_stats(TasksSystemStats *out_stats)
{
    if (!out_stats) return -1;
    memset(out_stats, 0, sizeof(*out_stats));
    unsigned long long total = 0;
    unsigned long long idle = 0;
    unsigned long long core_totals[TASKS_MAX_CPUS];
    unsigned long long core_idles[TASKS_MAX_CPUS];
    int cores = g_cpu_count;
    if (read_cpu_totals(&total, &idle, core_totals, core_idles, &cores) != 0) return -1;
    if (cores > 0 && cores <= TASKS_MAX_CPUS) {
        g_cpu_count = cores;
    }

    unsigned long long total_diff = total >= g_prev_cpu_total ? (total - g_prev_cpu_total) : 0;
    unsigned long long idle_diff = idle >= g_prev_cpu_idle ? (idle - g_prev_cpu_idle) : 0;
    g_prev_cpu_total = total;
    g_prev_cpu_idle = idle;
    int cpu_percent = 0;
    if (total_diff > 0 && total_diff >= idle_diff) {
        cpu_percent = (int)((double)(total_diff - idle_diff) / (double)total_diff * 100.0 + 0.5);
    }
    if (cpu_percent < 0) cpu_percent = 0;
    if (cpu_percent > 100) cpu_percent = 100;

    out_stats->cpu_count = g_cpu_count;
    for (int c = 0; c < g_cpu_count && c < TASKS_MAX_CPUS; ++c) {
        unsigned long long ctot = core_totals[c] >= g_prev_core_total[c]
                                      ? (core_totals[c] - g_prev_core_total[c]) : 0;
        unsigned long long cidl = core_idles[c] >= g_prev_core_idle[c]
                                      ? (core_idles[c] - g_prev_core_idle[c]) : 0;
        g_prev_core_total[c] = core_totals[c];
        g_prev_core_idle[c] = core_idles[c];
        int cp = cpu_percent;
        if (ctot > 0 && ctot >= cidl) {
            cp = (int)((double)(ctot - cidl) / (double)ctot * 100.0 + 0.5);
        }
        if (cp < 0) cp = 0;
        if (cp > 100) cp = 100;
        out_stats->core_percents[c] = cp;
    }

    FILE *fp = fopen("/proc/meminfo", "r");
    unsigned long mem_total = 0;
    unsigned long mem_available = 0;
    if (fp) {
        char line[256];
        while (fgets(line, sizeof(line), fp)) {
            if (sscanf(line, "MemTotal: %lu kB", &mem_total) == 1) continue;
            if (sscanf(line, "MemAvailable: %lu kB", &mem_available) == 1) continue;
        }
        fclose(fp);
    }
    unsigned long mem_used = 0;
    int mem_percent = 0;
    if (mem_total > 0) {
        mem_used = mem_total > mem_available ? (mem_total - mem_available) : 0;
        mem_percent = (int)((double)mem_used / (double)mem_total * 100.0 + 0.5);
    }
    if (mem_percent < 0) mem_percent = 0;
    if (mem_percent > 100) mem_percent = 100;

    double load1 = 0.0, load5 = 0.0, load15 = 0.0;
    fp = fopen("/proc/loadavg", "r");
    if (fp) {
        if (fscanf(fp, "%lf %lf %lf", &load1, &load5, &load15) < 3) {
            load1 = load5 = load15 = 0.0;
        }
        fclose(fp);
    }
    double scale = 100.0 / (double)(g_cpu_count > 0 ? g_cpu_count : 1);
    int load1p = (int)(load1 * scale);
    int load5p = (int)(load5 * scale);
    int load15p = (int)(load15 * scale);

    out_stats->cpu_percent = cpu_percent;
    out_stats->memory_percent = mem_percent;
    out_stats->load1_percent = load1p;
    out_stats->load5_percent = load5p;
    out_stats->load15_percent = load15p;
    out_stats->mem_total_kb = mem_total;
    out_stats->mem_used_kb = mem_used;

    /* Push sample into g_perf_history */
    g_perf_history.cpu_count = g_cpu_count;
    if (g_perf_history.sample_count < TASKS_HISTORY_LEN) {
        int idx = g_perf_history.sample_count++;
        g_perf_history.cpu_samples[idx] = cpu_percent;
        g_perf_history.mem_samples[idx] = mem_percent;
        for (int c = 0; c < g_cpu_count && c < TASKS_MAX_CPUS; ++c) {
            g_perf_history.core_samples[c][idx] = out_stats->core_percents[c];
        }
    } else {
        memmove(&g_perf_history.cpu_samples[0], &g_perf_history.cpu_samples[1],
                sizeof(int) * (TASKS_HISTORY_LEN - 1));
        memmove(&g_perf_history.mem_samples[0], &g_perf_history.mem_samples[1],
                sizeof(int) * (TASKS_HISTORY_LEN - 1));
        g_perf_history.cpu_samples[TASKS_HISTORY_LEN - 1] = cpu_percent;
        g_perf_history.mem_samples[TASKS_HISTORY_LEN - 1] = mem_percent;
        for (int c = 0; c < g_cpu_count && c < TASKS_MAX_CPUS; ++c) {
            memmove(&g_perf_history.core_samples[c][0], &g_perf_history.core_samples[c][1],
                    sizeof(int) * (TASKS_HISTORY_LEN - 1));
            g_perf_history.core_samples[c][TASKS_HISTORY_LEN - 1] = out_stats->core_percents[c];
        }
    }

    return 0;
}

int tasks_model_get_perf_history(TasksPerfHistory *out_history)
{
    if (!out_history) return -1;
    *out_history = g_perf_history;
    return 0;
}

#define TASKS_USER_UNKNOWN_TEXT "(unknown)"
#define TASKS_USER_LOCAL_TEXT "(local)"
#define TASKS_USER_IDLE_NA_TEXT "n/a"

static void tasks_model_format_login_time(char *buffer, size_t len, time_t seconds)
{
    if (!buffer || len == 0) return;
    if (seconds <= 0) {
        snprintf(buffer, len, "%s", TASKS_USER_UNKNOWN_TEXT);
        buffer[len - 1] = '\0';
        return;
    }
    struct tm tm_storage;
    struct tm *tm_info = localtime_r(&seconds, &tm_storage);
    if (!tm_info) {
        snprintf(buffer, len, "%s", TASKS_USER_UNKNOWN_TEXT);
        buffer[len - 1] = '\0';
        return;
    }
    strftime(buffer, len, "%Y-%m-%d %H:%M:%S", tm_info);
}

static long long tasks_model_get_idle_seconds(const char *line)
{
    if (!line || line[0] == '\0') return -1;
    char path[128] = {0};
    if (line[0] == '/') {
        snprintf(path, sizeof(path), "%s", line);
    } else {
        snprintf(path, sizeof(path), "/dev/%s", line);
    }
    struct stat st = {0};
    if (stat(path, &st) != 0) return -1;
    time_t now = time(NULL);
    if (now < st.st_atime) return 0;
    return (long long)(now - st.st_atime);
}

static void tasks_model_format_idle_time(char *buffer, size_t len, long long seconds)
{
    if (!buffer || len == 0) return;
    if (seconds < 0) {
        snprintf(buffer, len, "%s", TASKS_USER_IDLE_NA_TEXT);
        buffer[len - 1] = '\0';
        return;
    }
    long long hours = seconds / 3600;
    long long minutes = (seconds % 3600) / 60;
    long long secs = seconds % 60;
    if (hours > 0) {
        snprintf(buffer, len, "%lluh %02llum", hours, minutes);
    } else if (minutes > 0) {
        snprintf(buffer, len, "%llum %02llus", minutes, secs);
    } else {
        snprintf(buffer, len, "%llus", secs);
    }
    buffer[len - 1] = '\0';
}

static void tasks_model_copy_string(char *dst, const char *src, size_t len, const char *fallback)
{
    if (!dst || len == 0) return;
    if (src && src[0]) {
        strncpy(dst, src, len - 1);
        dst[len - 1] = '\0';
        return;
    }
    if (fallback) {
        strncpy(dst, fallback, len - 1);
        dst[len - 1] = '\0';
    } else {
        dst[0] = '\0';
    }
}

int tasks_model_list_users(TasksUserEntry **out_entries, int *out_count)
{
    if (!out_entries || !out_count) return -1;
    TasksUserEntry *entries = NULL;
    int capacity = 0;
    int count = 0;
    int result = 0;

    setutent();
    struct utmp *ut = NULL;
    while ((ut = getutent()) != NULL) {
        if (ut->ut_type != USER_PROCESS) continue;
        if (count >= capacity) {
            int new_capacity = capacity ? capacity * 2 : 32;
            TasksUserEntry *resized = (TasksUserEntry *)realloc(entries, sizeof(TasksUserEntry) * new_capacity);
            if (!resized) {
                result = -1;
                break;
            }
            entries = resized;
            capacity = new_capacity;
        }
        TasksUserEntry *entry = &entries[count];
        memset(entry, 0, sizeof(*entry));
        tasks_model_copy_string(entry->user, ut->ut_user, sizeof(entry->user), TASKS_USER_UNKNOWN_TEXT);
        tasks_model_copy_string(entry->tty, ut->ut_line, sizeof(entry->tty), TASKS_USER_UNKNOWN_TEXT);
        tasks_model_copy_string(entry->host, ut->ut_host, sizeof(entry->host), TASKS_USER_LOCAL_TEXT);
        time_t login_seconds = ut->ut_time;
        tasks_model_format_login_time(entry->login_time, sizeof(entry->login_time), login_seconds);
        long long idle_seconds = tasks_model_get_idle_seconds(ut->ut_line);
        entry->idle_seconds = idle_seconds;
        tasks_model_format_idle_time(entry->idle_time, sizeof(entry->idle_time), idle_seconds);
        entry->pid = ut->ut_pid;
        count++;
    }
    endutent();

    if (result != 0) {
        free(entries);
        entries = NULL;
        count = 0;
    }

    *out_entries = entries;
    *out_count = count;
    return result;
}

void tasks_model_free_users(TasksUserEntry *entries, int count)
{
    (void)count;
    free(entries);
}

static int tasks_model_path_exists(const char *path)
{
    if (!path || path[0] == '\0') return 0;
    struct stat st;
    return stat(path, &st) == 0;
}

static int tasks_model_is_dir(const char *path)
{
    if (!path || path[0] == '\0') return 0;
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    return S_ISDIR(st.st_mode);
}

static void tasks_model_set_init_info(TasksInitInfo *info, const char *name, const char *detail)
{
    if (!info) return;
    char name_buf[sizeof(info->init_name)];
    char detail_buf[sizeof(info->init_detail)];
    name_buf[0] = '\0';
    detail_buf[0] = '\0';

    if (name) {
        strncpy(name_buf, name, sizeof(name_buf) - 1);
        name_buf[sizeof(name_buf) - 1] = '\0';
    }
    if (detail) {
        strncpy(detail_buf, detail, sizeof(detail_buf) - 1);
        detail_buf[sizeof(detail_buf) - 1] = '\0';
    }

    strncpy(info->init_name, name_buf, sizeof(info->init_name) - 1);
    info->init_name[sizeof(info->init_name) - 1] = '\0';
    strncpy(info->init_detail, detail_buf, sizeof(info->init_detail) - 1);
    info->init_detail[sizeof(info->init_detail) - 1] = '\0';
}

static void tasks_model_rstrip(char *value)
{
    if (!value) return;
    size_t len = strlen(value);
    while (len > 0 && isspace((unsigned char)value[len - 1])) {
        value[len - 1] = '\0';
        len--;
    }
}

static char *tasks_model_lstrip(char *value)
{
    if (!value) return value;
    while (*value && isspace((unsigned char)*value)) {
        value++;
    }
    return value;
}

static TasksServiceInfoField *tasks_model_add_service_info(TasksServiceEntry *entry,
                                                           const char *key,
                                                           const char *value)
{
    if (!entry || !key || !key[0]) return NULL;
    if (entry->info_count >= TASKS_SERVICE_INFO_MAX_FIELDS) return NULL;
    TasksServiceInfoField *field = &entry->info_fields[entry->info_count++];
    memset(field, 0, sizeof(*field));
    snprintf(field->key, sizeof(field->key), "%s", key);
    if (value && value[0]) {
        snprintf(field->value, sizeof(field->value), "%s", value);
    }
    return field;
}

static void tasks_model_append_service_info(TasksServiceInfoField *field, const char *value)
{
    if (!field || !value || !value[0]) return;
    size_t current_len = strlen(field->value);
    size_t remaining = sizeof(field->value) - current_len - 1;
    if (remaining == 0) return;
    if (current_len > 0 && remaining > 1) {
        strncat(field->value, " ", remaining);
        current_len = strlen(field->value);
        remaining = sizeof(field->value) - current_len - 1;
    }
    strncat(field->value, value, remaining);
}

static void tasks_model_parse_init_info(const char *path, TasksServiceEntry *entry)
{
    if (!path || !path[0] || !entry) return;
    FILE *fp = fopen(path, "r");
    if (!fp) return;
    char line[512];
    int in_block = 0;
    TasksServiceInfoField *current = NULL;
    while (fgets(line, sizeof(line), fp)) {
        if (!in_block) {
            if (strstr(line, "### BEGIN INIT INFO")) {
                in_block = 1;
            }
            continue;
        }
        if (strstr(line, "### END INIT INFO")) break;
        char *hash = strchr(line, '#');
        if (!hash) continue;
        char *content = hash + 1;
        content = tasks_model_lstrip(content);
        tasks_model_rstrip(content);
        if (!content[0]) continue;
        char *colon = strchr(content, ':');
        if (colon) {
            *colon = '\0';
            char *key = content;
            tasks_model_rstrip(key);
            char *value = tasks_model_lstrip(colon + 1);
            tasks_model_rstrip(value);
            current = tasks_model_add_service_info(entry, key, value);
        } else if (current) {
            tasks_model_append_service_info(current, content);
        }
    }
    fclose(fp);
}

static void tasks_model_set_service_path(char *dest, size_t dest_len, const char *path)
{
    if (!dest || dest_len == 0) return;
    if (path && path[0]) {
        snprintf(dest, dest_len, "%s", path);
        dest[dest_len - 1] = '\0';
    } else {
        dest[0] = '\0';
    }
}

static void tasks_model_resolve_symlink_path(const char *dir, const char *link_target,
                                             char *out_path, size_t out_len)
{
    if (!out_path || out_len == 0) return;
    out_path[0] = '\0';
    if (!link_target || !link_target[0]) return;
    char combined[PATH_MAX];
    if (link_target[0] == '/') {
        snprintf(combined, sizeof(combined), "%s", link_target);
    } else if (dir && dir[0]) {
        snprintf(combined, sizeof(combined), "%s/%s", dir, link_target);
    } else {
        snprintf(combined, sizeof(combined), "%s", link_target);
    }
    combined[sizeof(combined) - 1] = '\0';
    char resolved[PATH_MAX];
    if (realpath(combined, resolved)) {
        tasks_model_set_service_path(out_path, out_len, resolved);
    } else {
        tasks_model_set_service_path(out_path, out_len, combined);
    }
}

static void tasks_model_safe_copy(char *dest, size_t dest_len, const char *src)
{
    if (!dest || dest_len == 0) return;
    if (src && src[0]) {
        size_t max_copy = dest_len - 1;
        size_t copy_len = strnlen(src, max_copy);
        if (copy_len > 0) {
            memcpy(dest, src, copy_len);
        }
        dest[copy_len] = '\0';
    } else {
        dest[0] = '\0';
    }
}

static int tasks_model_read_file_line(const char *path, char *buffer, size_t len)
{
    if (!path || !buffer || len == 0) return -1;
    FILE *fp = fopen(path, "r");
    if (!fp) return -1;
    if (!fgets(buffer, len, fp)) {
        fclose(fp);
        return -1;
    }
    fclose(fp);
    buffer[len - 1] = '\0';
    size_t l = strlen(buffer);
    while (l > 0 && (buffer[l - 1] == '\n' || buffer[l - 1] == '\r')) {
        buffer[l - 1] = '\0';
        l--;
    }
    return 0;
}

static int tasks_model_get_runlevel(char *out_level, size_t out_len)
{
    if (!out_level || out_len == 0) return -1;
    out_level[0] = '\0';
#ifndef RUN_LVL
    return -1;
#else
    setutent();
    struct utmp *ut = NULL;
    while ((ut = getutent()) != NULL) {
        if (ut->ut_type != RUN_LVL) continue;
        unsigned int raw = (unsigned int)ut->ut_pid;
        unsigned int lvl = raw & 0xffU;
        if (lvl <= 6U) {
            snprintf(out_level, out_len, "%u", lvl);
        } else if (lvl >= (unsigned int)'0' && lvl <= (unsigned int)'6') {
            snprintf(out_level, out_len, "%c", (int)lvl);
        } else {
            snprintf(out_level, out_len, "%u", lvl);
        }
        break;
    }
    endutent();
    return out_level[0] ? 0 : -1;
#endif
}

static int tasks_model_is_systemd(void)
{
    if (tasks_model_path_exists("/run/systemd/system")) return 1;
    char comm[64] = {0};
    if (tasks_model_read_file_line("/proc/1/comm", comm, sizeof(comm)) == 0) {
        if (strcmp(comm, "systemd") == 0) return 1;
    }
    return 0;
}

static void tasks_model_detect_systemd_target(TasksInitInfo *info)
{
    if (!info) return;
    const char *paths[] = {
        "/run/systemd/system/default.target",
        "/etc/systemd/system/default.target",
        "/usr/lib/systemd/system/default.target",
        "/lib/systemd/system/default.target",
    };
    char linkbuf[PATH_MAX] = {0};
    const char *base = NULL;
    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); ++i) {
        ssize_t len = readlink(paths[i], linkbuf, sizeof(linkbuf) - 1);
        if (len <= 0) continue;
        linkbuf[len] = '\0';
        base = strrchr(linkbuf, '/');
        base = base ? base + 1 : linkbuf;
        break;
    }
    if (base && base[0]) {
        char detail[128];
        snprintf(detail, sizeof(detail), "target: %s", base);
        tasks_model_set_init_info(info, info->init_name, detail);
    }
}

typedef struct {
    char name[128];
    int running;
    int enabled;
    char wants_link[PATH_MAX];
} SystemdServiceInfo;

/* Unit search path of the system manager, highest precedence first
 * (systemd.unit(5)).  The first directory that holds the unit name wins. */
static const char *const tasks_model_systemd_unit_dirs[] = {
    "/etc/systemd/system.control",
    "/run/systemd/system.control",
    "/run/systemd/transient",
    "/run/systemd/generator.early",
    "/etc/systemd/system",
    "/run/systemd/system",
    "/run/systemd/generator",
    "/usr/local/lib/systemd/system",
    "/usr/lib/systemd/system",
    "/lib/systemd/system",
    "/run/systemd/generator.late",
};

/* CK_TASKS_SYSTEMD_ROOT prefixes every unit directory; the test suite uses it
 * to supply a fixture tree. */
static const char *tasks_model_systemd_root(void)
{
    const char *root = getenv("CK_TASKS_SYSTEMD_ROOT");
    return (root && root[0]) ? root : "";
}

static int tasks_model_service_index(SystemdServiceInfo *items, int count, const char *name)
{
    for (int i = 0; i < count; ++i) {
        if (strcmp(items[i].name, name) == 0) return i;
    }
    return -1;
}

static void tasks_model_add_systemd_service(SystemdServiceInfo **items, int *count, int *cap,
                                            const char *name, int running, int enabled)
{
    if (!items || !count || !cap || !name || !name[0]) return;
    int idx = tasks_model_service_index(*items, *count, name);
    if (idx >= 0) {
        if (running) (*items)[idx].running = 1;
        if (enabled) (*items)[idx].enabled = 1;
        return;
    }
    if (*count >= *cap) {
        int new_cap = *cap ? (*cap * 2) : 64;
        SystemdServiceInfo *resized = (SystemdServiceInfo *)realloc(*items, sizeof(SystemdServiceInfo) * new_cap);
        if (!resized) return;
        *items = resized;
        *cap = new_cap;
    }
    SystemdServiceInfo *item = &(*items)[(*count)++];
    memset(item, 0, sizeof(*item));
    snprintf(item->name, sizeof(item->name), "%s", name);
    item->running = running ? 1 : 0;
    item->enabled = enabled ? 1 : 0;
}

static int tasks_model_is_service_file(const char *name)
{
    if (!name) return 0;
    size_t len = strlen(name);
    return len > 8 && strcmp(name + (len - 8), ".service") == 0;
}

static void tasks_model_collect_systemd_dir(const char *dir, int running,
                                            SystemdServiceInfo **items, int *count, int *cap)
{
    if (!dir || !items || !count || !cap) return;
    DIR *dp = opendir(dir);
    if (!dp) return;
    struct dirent *ent = NULL;
    while ((ent = readdir(dp)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        if (!tasks_model_is_service_file(ent->d_name)) continue;
        char name[128];
        snprintf(name, sizeof(name), "%s", ent->d_name);
        char *suffix = strstr(name, ".service");
        if (suffix) *suffix = '\0';
        tasks_model_add_systemd_service(items, count, cap, name, running, 0);
    }
    closedir(dp);
}

static void tasks_model_collect_systemd_enabled(SystemdServiceInfo **items, int *count, int *cap)
{
    char base[PATH_MAX];
    snprintf(base, sizeof(base), "%s/etc/systemd/system", tasks_model_systemd_root());
    DIR *dp = opendir(base);
    if (!dp) return;
    struct dirent *ent = NULL;
    while ((ent = readdir(dp)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        size_t len = strlen(ent->d_name);
        int wants = len > 6 && strcmp(ent->d_name + (len - 6), ".wants") == 0;
        int requires = len > 9 && strcmp(ent->d_name + (len - 9), ".requires") == 0;
        if (!wants && !requires) continue;
        char wants_dir[PATH_MAX];
        if (snprintf(wants_dir, sizeof(wants_dir), "%s/%s", base, ent->d_name) >= (int)sizeof(wants_dir)) continue;
        DIR *wdp = opendir(wants_dir);
        if (!wdp) continue;
        struct dirent *went = NULL;
        while ((went = readdir(wdp)) != NULL) {
            if (went->d_name[0] == '.') continue;
            if (!tasks_model_is_service_file(went->d_name)) continue;
            char name[128];
            snprintf(name, sizeof(name), "%s", went->d_name);
            char *suffix = strstr(name, ".service");
            if (suffix) *suffix = '\0';
            tasks_model_add_systemd_service(items, count, cap, name, 0, 1);
            int idx = tasks_model_service_index(*items, *count, name);
            char link_path[PATH_MAX];
            if (idx >= 0 && !(*items)[idx].wants_link[0] &&
                snprintf(link_path, sizeof(link_path), "%s/%s", wants_dir, went->d_name) < (int)sizeof(link_path)) {
                tasks_model_set_service_path((*items)[idx].wants_link, sizeof((*items)[idx].wants_link), link_path);
            }
        }
        closedir(wdp);
    }
    closedir(dp);
}

/* Find the unit file systemd loads for NAME (without ".service").  An alias or
 * mask symlink in a unit directory is reported as the symlink, with the file it
 * points to; template instances fall back to their "name@.service" template. */
static int tasks_model_locate_systemd_unit(const char *name, char *file_path, size_t file_len,
                                           char *link_path, size_t link_len)
{
    if (!name || !name[0] || !file_path || !link_path) return 0;
    file_path[0] = '\0';
    link_path[0] = '\0';
    const char *root = tasks_model_systemd_root();
    char units[2][160];
    int unit_count = 0;
    snprintf(units[unit_count++], sizeof(units[0]), "%s.service", name);
    const char *at = strchr(name, '@');
    if (at && at[1]) {
        snprintf(units[unit_count++], sizeof(units[0]), "%.*s@.service", (int)(at - name), name);
    }
    for (int u = 0; u < unit_count; ++u) {
        for (size_t d = 0; d < sizeof(tasks_model_systemd_unit_dirs) / sizeof(tasks_model_systemd_unit_dirs[0]); ++d) {
            char dir[PATH_MAX];
            char candidate[PATH_MAX];
            if (snprintf(dir, sizeof(dir), "%s%s", root, tasks_model_systemd_unit_dirs[d]) >= (int)sizeof(dir) ||
                snprintf(candidate, sizeof(candidate), "%s/%s", dir, units[u]) >= (int)sizeof(candidate)) {
                continue;
            }
            struct stat st;
            if (lstat(candidate, &st) != 0) continue;
            if (S_ISLNK(st.st_mode)) {
                char target[PATH_MAX];
                ssize_t len = readlink(candidate, target, sizeof(target) - 1);
                if (len <= 0) continue;
                target[len] = '\0';
                tasks_model_set_service_path(link_path, link_len, candidate);
                tasks_model_resolve_symlink_path(dir, target, file_path, file_len);
                return 1;
            }
            if (S_ISREG(st.st_mode)) {
                tasks_model_set_service_path(file_path, file_len, candidate);
                return 1;
            }
        }
    }
    return 0;
}

static int tasks_model_compare_service_entries(const void *a, const void *b)
{
    const TasksServiceEntry *sa = (const TasksServiceEntry *)a;
    const TasksServiceEntry *sb = (const TasksServiceEntry *)b;
    if (sa->order[0] && !sb->order[0]) return -1;
    if (!sa->order[0] && sb->order[0]) return 1;
    if (sa->order[0] && sb->order[0]) {
        int oa = atoi(sa->order);
        int ob = atoi(sb->order);
        if (oa != ob) return oa - ob;
    }
    return strcoll(sa->name, sb->name);
}

static DBusConnection *tasks_model_open_systemd_bus(DBusError *err)
{
    const char *override = getenv("CK_TASKS_SYSTEM_BUS");
    DBusBusType bus_type = (override && strcmp(override, "session") == 0)
                               ? DBUS_BUS_SESSION
                               : DBUS_BUS_SYSTEM;
    return dbus_bus_get_private(bus_type, err);
}

static void tasks_model_close_dbus(DBusConnection *conn)
{
    if (!conn) return;
    dbus_connection_close(conn);
    dbus_connection_unref(conn);
}

#define TASKS_MODEL_MAX_ORDERED_SERVICES 4096

typedef struct {
    DBusPendingCall *call;
    int index;
    unsigned long long timestamp;
} TasksModelPendingOrder;

static int tasks_model_compare_pending_order(const void *a, const void *b)
{
    const TasksModelPendingOrder *pa = (const TasksModelPendingOrder *)a;
    const TasksModelPendingOrder *pb = (const TasksModelPendingOrder *)b;
    if (pa->timestamp != pb->timestamp) return pa->timestamp < pb->timestamp ? -1 : 1;
    return pa->index - pb->index;
}

static int tasks_model_query_systemd_dbus(TasksServiceEntry **io_entries, int *io_count, int *io_cap)
{
    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = tasks_model_open_systemd_bus(&err);
    if (dbus_error_is_set(&err) || !conn) {
        dbus_error_free(&err);
        return -1;
    }
    TasksModelPendingOrder *pending = (TasksModelPendingOrder *)calloc(
        TASKS_MODEL_MAX_ORDERED_SERVICES, sizeof(TasksModelPendingOrder));
    int pending_count = 0;
    if (!pending) {
        tasks_model_close_dbus(conn);
        return -1;
    }

    DBusMessage *msg = dbus_message_new_method_call("org.freedesktop.systemd1",
                                                    "/org/freedesktop/systemd1",
                                                    "org.freedesktop.systemd1.Manager",
                                                    "ListUnits");
    if (!msg) {
        free(pending);
        tasks_model_close_dbus(conn);
        return -1;
    }

    DBusMessage *reply = dbus_connection_send_with_reply_and_block(conn, msg, 1500, &err);
    dbus_message_unref(msg);
    if (dbus_error_is_set(&err) || !reply) {
        dbus_error_free(&err);
        free(pending);
        tasks_model_close_dbus(conn);
        return -1;
    }

    DBusMessageIter root_iter;
    if (dbus_message_iter_init(reply, &root_iter) &&
        dbus_message_iter_get_arg_type(&root_iter) == DBUS_TYPE_ARRAY) {
        DBusMessageIter arr_iter;
        dbus_message_iter_recurse(&root_iter, &arr_iter);
        while (dbus_message_iter_get_arg_type(&arr_iter) == DBUS_TYPE_STRUCT) {
            DBusMessageIter st_iter;
            dbus_message_iter_recurse(&arr_iter, &st_iter);
            const char *unit_name = NULL;
            const char *desc = NULL;
            const char *load_state = NULL;
            const char *active_state = NULL;
            const char *sub_state = NULL;
            const char *unit_path = NULL;
            if (dbus_message_iter_get_arg_type(&st_iter) == DBUS_TYPE_STRING) {
                dbus_message_iter_get_basic(&st_iter, &unit_name);
                dbus_message_iter_next(&st_iter);
            }
            if (dbus_message_iter_get_arg_type(&st_iter) == DBUS_TYPE_STRING) {
                dbus_message_iter_get_basic(&st_iter, &desc);
                dbus_message_iter_next(&st_iter);
            }
            if (dbus_message_iter_get_arg_type(&st_iter) == DBUS_TYPE_STRING) {
                dbus_message_iter_get_basic(&st_iter, &load_state);
                dbus_message_iter_next(&st_iter);
            }
            if (dbus_message_iter_get_arg_type(&st_iter) == DBUS_TYPE_STRING) {
                dbus_message_iter_get_basic(&st_iter, &active_state);
                dbus_message_iter_next(&st_iter);
            }
            if (dbus_message_iter_get_arg_type(&st_iter) == DBUS_TYPE_STRING) {
                dbus_message_iter_get_basic(&st_iter, &sub_state);
                dbus_message_iter_next(&st_iter);
            }
            if (dbus_message_iter_get_arg_type(&st_iter) == DBUS_TYPE_STRING) {
                dbus_message_iter_next(&st_iter); /* following unit */
            }
            if (dbus_message_iter_get_arg_type(&st_iter) == DBUS_TYPE_OBJECT_PATH) {
                dbus_message_iter_get_basic(&st_iter, &unit_path);
            }

            if (unit_name && tasks_model_is_service_file(unit_name)) {
                char short_name[128];
                snprintf(short_name, sizeof(short_name), "%s", unit_name);
                char *sfx = strstr(short_name, ".service");
                if (sfx) *sfx = '\0';

                int found = -1;
                for (int i = 0; i < *io_count; ++i) {
                    if (strcmp((*io_entries)[i].name, short_name) == 0) {
                        found = i;
                        break;
                    }
                }
                if (found < 0) {
                    if (*io_count >= *io_cap) {
                        int new_cap = *io_cap ? (*io_cap * 2) : 64;
                        TasksServiceEntry *resized = (TasksServiceEntry *)realloc(
                            *io_entries, sizeof(TasksServiceEntry) * (size_t)new_cap);
                        if (!resized) break;
                        *io_entries = resized;
                        *io_cap = new_cap;
                    }
                    found = (*io_count)++;
                    memset(&(*io_entries)[found], 0, sizeof(TasksServiceEntry));
                    tasks_model_safe_copy((*io_entries)[found].name,
                                          sizeof((*io_entries)[found].name), short_name);
                }

                TasksServiceEntry *entry = &(*io_entries)[found];
                if (active_state && strcmp(active_state, "active") == 0) {
                    if (sub_state && strcmp(sub_state, "running") == 0) {
                        snprintf(entry->state, sizeof(entry->state), "running");
                    } else {
                        snprintf(entry->state, sizeof(entry->state), "active");
                    }
                } else if (active_state && strcmp(active_state, "failed") == 0) {
                    snprintf(entry->state, sizeof(entry->state), "failed");
                } else if (active_state && active_state[0]) {
                    snprintf(entry->state, sizeof(entry->state), "%s",
                             strcmp(active_state, "inactive") == 0 ? "stopped" : active_state);
                }
                entry->info_count = 0;
                if (desc && desc[0]) tasks_model_add_service_info(entry, "Description", desc);
                if (load_state && load_state[0]) tasks_model_add_service_info(entry, "LoadState", load_state);
                if (active_state && active_state[0]) tasks_model_add_service_info(entry, "ActiveState", active_state);
                if (sub_state && sub_state[0]) tasks_model_add_service_info(entry, "SubState", sub_state);
                entry->order[0] = '\0';
                if (unit_path && unit_path[0] && active_state && strcmp(active_state, "active") == 0 &&
                    pending_count < TASKS_MODEL_MAX_ORDERED_SERVICES) {
                    DBusMessage *get = dbus_message_new_method_call("org.freedesktop.systemd1", unit_path,
                                                                    "org.freedesktop.DBus.Properties", "Get");
                    const char *iface = "org.freedesktop.systemd1.Unit";
                    const char *prop = "ActiveEnterTimestampMonotonic";
                    DBusPendingCall *call = NULL;
                    if (get &&
                        dbus_message_append_args(get, DBUS_TYPE_STRING, &iface, DBUS_TYPE_STRING, &prop,
                                                 DBUS_TYPE_INVALID) &&
                        dbus_connection_send_with_reply(conn, get, &call, 1500) && call) {
                        pending[pending_count].call = call;
                        pending[pending_count].index = found;
                        pending[pending_count].timestamp = 0;
                        pending_count++;
                    }
                    if (get) dbus_message_unref(get);
                }
            }

            dbus_message_iter_next(&arr_iter);
        }
    }
    dbus_message_unref(reply);

    /* Collect the activation timestamps requested above in one round trip and
     * number the active services in the order they were started. */
    dbus_connection_flush(conn);
    for (int i = 0; i < pending_count; ++i) {
        dbus_pending_call_block(pending[i].call);
        DBusMessage *value = dbus_pending_call_steal_reply(pending[i].call);
        dbus_pending_call_unref(pending[i].call);
        if (!value) continue;
        DBusMessageIter it, var;
        if (dbus_message_get_type(value) == DBUS_MESSAGE_TYPE_METHOD_RETURN &&
            dbus_message_iter_init(value, &it) && dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_VARIANT) {
            dbus_message_iter_recurse(&it, &var);
            if (dbus_message_iter_get_arg_type(&var) == DBUS_TYPE_UINT64) {
                dbus_uint64_t ts = 0;
                dbus_message_iter_get_basic(&var, &ts);
                pending[i].timestamp = (unsigned long long)ts;
            }
        }
        dbus_message_unref(value);
    }
    int ordered = 0;
    for (int i = 0; i < pending_count; ++i) {
        if (pending[i].timestamp) pending[ordered++] = pending[i];
    }
    if (ordered > 1) {
        qsort(pending, (size_t)ordered, sizeof(pending[0]), tasks_model_compare_pending_order);
    }
    for (int i = 0; i < ordered; ++i) {
        char rank[16];
        snprintf(rank, sizeof(rank), "%d", i + 1);
        tasks_model_safe_copy((*io_entries)[pending[i].index].order, sizeof((*io_entries)[0].order), rank);
    }
    free(pending);

    tasks_model_close_dbus(conn);
    return 0;
}

static int tasks_model_list_systemd_services(TasksServiceEntry **out_entries, int *out_count, TasksInitInfo *info)
{
    if (!out_entries || !out_count) return -1;
    const char *bus_override = getenv("CK_TASKS_SYSTEM_BUS");
    int session_mock = (bus_override && strcmp(bus_override, "session") == 0);

    TasksServiceEntry *entries = NULL;
    int count = 0;
    int cap = 0;
    const char *root = tasks_model_systemd_root();
    SystemdServiceInfo *items = NULL;
    int icount = 0;
    int icap = 0;

    if (!session_mock || root[0]) {
        static const char *const scan_dirs[] = {
            "/run/systemd/system",
            "/etc/systemd/system",
            "/usr/lib/systemd/system",
            "/lib/systemd/system",
        };
        for (size_t d = 0; d < sizeof(scan_dirs) / sizeof(scan_dirs[0]); ++d) {
            char dir[PATH_MAX];
            snprintf(dir, sizeof(dir), "%s%s", root, scan_dirs[d]);
            tasks_model_collect_systemd_dir(dir, d == 0, &items, &icount, &icap);
        }
        tasks_model_collect_systemd_enabled(&items, &icount, &icap);

        if (icount > 0) {
            cap = icount;
            entries = (TasksServiceEntry *)calloc((size_t)cap, sizeof(TasksServiceEntry));
            if (entries) {
                for (int i = 0; i < icount; ++i) {
                    TasksServiceEntry *entry = &entries[count++];
                    tasks_model_safe_copy(entry->name, sizeof(entry->name), items[i].name);
                    entry->order[0] = '\0';
                    if (items[i].running) {
                        snprintf(entry->state, sizeof(entry->state), "running");
                    } else if (items[i].enabled) {
                        snprintf(entry->state, sizeof(entry->state), "enabled");
                    } else {
                        snprintf(entry->state, sizeof(entry->state), "disabled");
                    }
                }
            }
        }
    }

    tasks_model_query_systemd_dbus(&entries, &count, &cap);
    for (int i = 0; i < count && entries; ++i) {
        TasksServiceEntry *entry = &entries[i];
        tasks_model_locate_systemd_unit(entry->name, entry->filename_path, sizeof(entry->filename_path),
                                        entry->symlink_path, sizeof(entry->symlink_path));
        if (!entry->symlink_path[0]) {
            int idx = tasks_model_service_index(items, icount, entry->name);
            if (idx >= 0 && items[idx].wants_link[0]) {
                tasks_model_set_service_path(entry->symlink_path, sizeof(entry->symlink_path),
                                             items[idx].wants_link);
            }
        }
    }
    free(items);
    if (count > 1 && entries) {
        qsort(entries, (size_t)count, sizeof(TasksServiceEntry), tasks_model_compare_service_entries);
    }

    tasks_model_set_init_info(info, "systemd", session_mock ? "mock session bus" : NULL);
    if (!session_mock) {
        tasks_model_detect_systemd_target(info);
    }

    *out_entries = entries;
    *out_count = count;
    return 0;
}

static int tasks_model_list_sysv_services(TasksServiceEntry **out_entries, int *out_count, TasksInitInfo *info,
                                         int include_disabled)
{
    if (!out_entries || !out_count) return -1;
    char runlevel[8] = {0};
    char detail[64] = {0};
    const char *init_name = "sysv";
    if (tasks_model_get_runlevel(runlevel, sizeof(runlevel)) == 0) {
        snprintf(detail, sizeof(detail), "runlevel %s", runlevel);
    }
    tasks_model_set_init_info(info, init_name, detail[0] ? detail : NULL);

    char rc_dir[PATH_MAX] = {0};
    if (runlevel[0]) {
        snprintf(rc_dir, sizeof(rc_dir), "/etc/rc%s.d", runlevel);
        if (!tasks_model_is_dir(rc_dir)) {
            snprintf(rc_dir, sizeof(rc_dir), "/etc/rc.d/rc%s.d", runlevel);
        }
    }
    int have_rc = runlevel[0] && tasks_model_is_dir(rc_dir);
    const char *fallback_dir = tasks_model_is_dir("/etc/init.d") ? "/etc/init.d" : NULL;

    TasksServiceEntry *entries = NULL;
    int count = 0;
    int cap = 0;
    char **enabled_names = NULL;
    int enabled_count = 0;
    int enabled_cap = 0;
    DIR *dp = NULL;
    if (have_rc) {
        dp = opendir(rc_dir);
        if (dp) {
            struct dirent *ent = NULL;
            while ((ent = readdir(dp)) != NULL) {
                if (ent->d_name[0] == '.') continue;
                if (ent->d_name[0] != 'S') continue;
                if (!isdigit((unsigned char)ent->d_name[1])) continue;
                char rc_path[PATH_MAX];
                snprintf(rc_path, sizeof(rc_path), "%s/%s", rc_dir, ent->d_name);
                rc_path[sizeof(rc_path) - 1] = '\0';

                char linkbuf[PATH_MAX] = {0};
                ssize_t linklen = readlink(rc_path, linkbuf, sizeof(linkbuf) - 1);
                const char *name = NULL;
                if (linklen > 0) {
                    linkbuf[linklen] = '\0';
                    const char *base = strrchr(linkbuf, '/');
                    name = base ? base + 1 : linkbuf;
                }
                if (!name || !name[0]) {
                    const char *fallback_name = ent->d_name + 1;
                    while (*fallback_name && isdigit((unsigned char)*fallback_name)) ++fallback_name;
                    if (*fallback_name) name = fallback_name;
                }
                if (!name || !name[0]) continue;

                int order = atoi(ent->d_name + 1);
                if (count >= cap) {
                    int new_cap = cap ? cap * 2 : 64;
                    TasksServiceEntry *resized = (TasksServiceEntry *)realloc(entries, sizeof(TasksServiceEntry) * new_cap);
                    if (!resized) break;
                    entries = resized;
                    cap = new_cap;
                }
                TasksServiceEntry *entry = &entries[count++];
                memset(entry, 0, sizeof(*entry));
                snprintf(entry->order, sizeof(entry->order), "%d", order);
                tasks_model_safe_copy(entry->name, sizeof(entry->name), name);
                snprintf(entry->state, sizeof(entry->state), "enabled");
                tasks_model_set_service_path(entry->symlink_path, sizeof(entry->symlink_path), rc_path);
                if (linklen > 0) {
                    tasks_model_resolve_symlink_path(rc_dir, linkbuf,
                                                     entry->filename_path, sizeof(entry->filename_path));
                } else if (fallback_dir) {
                    char script_path[PATH_MAX];
                    snprintf(script_path, sizeof(script_path), "%s/%s", fallback_dir, entry->name);
                    script_path[sizeof(script_path) - 1] = '\0';
                    tasks_model_set_service_path(entry->filename_path, sizeof(entry->filename_path), script_path);
                }
                if (entry->filename_path[0]) {
                    tasks_model_parse_init_info(entry->filename_path, entry);
                }

                if (enabled_count >= enabled_cap) {
                    int new_cap = enabled_cap ? enabled_cap * 2 : 64;
                    char **resized = (char **)realloc(enabled_names, sizeof(char *) * new_cap);
                    if (!resized) break;
                    enabled_names = resized;
                    enabled_cap = new_cap;
                }
                enabled_names[enabled_count++] = strdup(entry->name);
            }
            closedir(dp);
        }
    }

    if (include_disabled && fallback_dir) {
        dp = opendir(fallback_dir);
        if (dp) {
            struct dirent *ent = NULL;
            while ((ent = readdir(dp)) != NULL) {
                if (ent->d_name[0] == '.') continue;
                char script_path[PATH_MAX];
                snprintf(script_path, sizeof(script_path), "%s/%s", fallback_dir, ent->d_name);
                script_path[sizeof(script_path) - 1] = '\0';

                struct stat st = {0};
                if (stat(script_path, &st) != 0) continue;
                if (!S_ISREG(st.st_mode)) continue;
                if (access(script_path, X_OK) != 0) continue;
                int already_enabled = 0;
                for (int i = 0; i < enabled_count; ++i) {
                    if (enabled_names[i] && strcmp(enabled_names[i], ent->d_name) == 0) {
                        already_enabled = 1;
                        break;
                    }
                }
                if (already_enabled) continue;
                if (count >= cap) {
                    int new_cap = cap ? cap * 2 : 64;
                    TasksServiceEntry *resized = (TasksServiceEntry *)realloc(entries, sizeof(TasksServiceEntry) * new_cap);
                    if (!resized) break;
                    entries = resized;
                    cap = new_cap;
                }
                TasksServiceEntry *entry = &entries[count++];
                memset(entry, 0, sizeof(*entry));
                entry->order[0] = '\0';
                tasks_model_safe_copy(entry->name, sizeof(entry->name), ent->d_name);
                snprintf(entry->state, sizeof(entry->state), "disabled");
                tasks_model_set_service_path(entry->filename_path, sizeof(entry->filename_path), script_path);
                entry->symlink_path[0] = '\0';
                tasks_model_parse_init_info(entry->filename_path, entry);
            }
            closedir(dp);
        }
    }

    if (count > 1) {
        qsort(entries, count, sizeof(TasksServiceEntry), tasks_model_compare_service_entries);
    }

    for (int i = 0; i < enabled_count; ++i) {
        free(enabled_names[i]);
    }
    free(enabled_names);

    *out_entries = entries;
    *out_count = count;
    return 0;
}

static int tasks_model_list_bsd_services(TasksServiceEntry **out_entries, int *out_count, TasksInitInfo *info)
{
    if (!out_entries || !out_count) return -1;
    tasks_model_set_init_info(info, "bsd rc", NULL);

    const char *dir = "/etc/rc.d";
    if (!tasks_model_is_dir(dir)) {
        *out_entries = NULL;
        *out_count = 0;
        return 0;
    }
    DIR *dp = opendir(dir);
    if (!dp) {
        *out_entries = NULL;
        *out_count = 0;
        return 0;
    }
    TasksServiceEntry *entries = NULL;
    int count = 0;
    int cap = 0;
    struct dirent *ent = NULL;
    while ((ent = readdir(dp)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        if (count >= cap) {
            int new_cap = cap ? cap * 2 : 64;
            TasksServiceEntry *resized = (TasksServiceEntry *)realloc(entries, sizeof(TasksServiceEntry) * new_cap);
            if (!resized) break;
            entries = resized;
            cap = new_cap;
        }
        TasksServiceEntry *entry = &entries[count++];
        memset(entry, 0, sizeof(*entry));
        entry->order[0] = '\0';
        entry->state[0] = '\0';
        tasks_model_safe_copy(entry->name, sizeof(entry->name), ent->d_name);
        char script_path[PATH_MAX];
        snprintf(script_path, sizeof(script_path), "%s/%s", dir, ent->d_name);
        script_path[sizeof(script_path) - 1] = '\0';
        tasks_model_set_service_path(entry->filename_path, sizeof(entry->filename_path), script_path);
        tasks_model_parse_init_info(entry->filename_path, entry);
    }
    closedir(dp);

    if (count > 1) {
        qsort(entries, count, sizeof(TasksServiceEntry), tasks_model_compare_service_entries);
    }
    *out_entries = entries;
    *out_count = count;
    return 0;
}

int tasks_model_list_services(TasksServiceEntry **out_entries, int *out_count, TasksInitInfo *out_info,
                              int include_disabled_sysv)
{
    if (!out_entries || !out_count) return -1;
    if (out_info) {
        out_info->init_name[0] = '\0';
        out_info->init_detail[0] = '\0';
    }
    const char *bus_override = getenv("CK_TASKS_SYSTEM_BUS");
    if ((bus_override && strcmp(bus_override, "session") == 0) || tasks_model_is_systemd()) {
        return tasks_model_list_systemd_services(out_entries, out_count, out_info);
    }
    if (tasks_model_is_dir("/etc/rc.d") && tasks_model_path_exists("/etc/rc.conf")) {
        return tasks_model_list_bsd_services(out_entries, out_count, out_info);
    }
    return tasks_model_list_sysv_services(out_entries, out_count, out_info, include_disabled_sysv);
}

void tasks_model_free_services(TasksServiceEntry *entries, int count)
{
    (void)count;
    free(entries);
}

int tasks_model_signal_process(pid_t pid, int sig, char *err_buf, size_t err_len)
{
    if (err_buf && err_len > 0) err_buf[0] = '\0';
    if (pid <= 1) {
        if (err_buf && err_len > 0) {
            snprintf(err_buf, err_len, "Refusing to signal PID %d.", (int)pid);
        }
        return -1;
    }
    if (kill(pid, sig) == 0) {
        return 0;
    }
    if (err_buf && err_len > 0) {
        snprintf(err_buf, err_len, "Cannot signal PID %d: %s", (int)pid, strerror(errno));
    }
    return -1;
}

int tasks_model_renice_process(pid_t pid, int nice_val, char *err_buf, size_t err_len)
{
    if (err_buf && err_len > 0) err_buf[0] = '\0';
    if (pid <= 1) {
        if (err_buf && err_len > 0) {
            snprintf(err_buf, err_len, "Refusing to renice PID %d.", (int)pid);
        }
        return -1;
    }
    if (nice_val < -20) nice_val = -20;
    if (nice_val > 19) nice_val = 19;

    errno = 0;
    if (setpriority(PRIO_PROCESS, (id_t)pid, nice_val) == 0) {
        return 0;
    }
    int saved_err = errno;
    const char *allow_pkexec = getenv("CK_TASKS_ALLOW_PKEXEC");
    if ((saved_err == EACCES || saved_err == EPERM) &&
        (!allow_pkexec || strcmp(allow_pkexec, "0") != 0)) {
        char nice_str[16];
        char pid_str[32];
        snprintf(nice_str, sizeof(nice_str), "%d", nice_val);
        snprintf(pid_str, sizeof(pid_str), "%d", (int)pid);
        pid_t child = fork();
        if (child == 0) {
            execlp("pkexec", "pkexec", "renice", "-n", nice_str, "-p", pid_str, (char *)NULL);
            _exit(127);
        }
        if (child > 0) {
            int status = 0;
            if (waitpid(child, &status, 0) > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0) {
                return 0;
            }
        }
    }
    if (err_buf && err_len > 0) {
        snprintf(err_buf, err_len, "Cannot set nice %d on PID %d: %s",
                 nice_val, (int)pid, strerror(saved_err));
    }
    return -1;
}

static double tasks_model_monotonic_sec(void)
{
    struct timespec ts = {0, 0};
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0) {
        return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
    }
    return 0.0;
}

static NetSample *tasks_model_get_net_sample(const char *name, int create)
{
    for (int i = 0; i < g_net_samples_count; ++i) {
        if (strcmp(g_net_samples[i].name, name) == 0) {
            return &g_net_samples[i];
        }
    }
    if (!create) return NULL;
    if (g_net_samples_count >= g_net_samples_cap) {
        int new_cap = g_net_samples_cap ? (g_net_samples_cap * 2) : 16;
        NetSample *resized = (NetSample *)realloc(g_net_samples, sizeof(NetSample) * (size_t)new_cap);
        if (!resized) return NULL;
        g_net_samples = resized;
        g_net_samples_cap = new_cap;
    }
    NetSample *sample = &g_net_samples[g_net_samples_count++];
    memset(sample, 0, sizeof(*sample));
    tasks_model_safe_copy(sample->name, sizeof(sample->name), name);
    return sample;
}

int tasks_model_list_net_interfaces(TasksNetInterfaceEntry **out_entries, int *out_count)
{
    if (!out_entries || !out_count) return -1;
    const char *net_dev_path = getenv("CK_TASKS_PROC_NET_DEV");
    if (!net_dev_path || !net_dev_path[0]) {
        net_dev_path = "/proc/net/dev";
    }
    FILE *fp = fopen(net_dev_path, "r");
    if (!fp) return -1;

    struct ifaddrs *ifaddr_head = NULL;
    (void)getifaddrs(&ifaddr_head);

    for (int i = 0; i < g_net_samples_count; ++i) {
        g_net_samples[i].seen = 0;
    }

    double now_mono = tasks_model_monotonic_sec();
    double forced_dt = 0.0;
    const char *dt_env = getenv("CK_TASKS_NET_DT_SEC");
    if (dt_env && dt_env[0]) {
        forced_dt = atof(dt_env);
    }

    TasksNetInterfaceEntry *entries = NULL;
    int count = 0;
    int cap = 0;
    double total_rx_bps = 0.0;
    double total_tx_bps = 0.0;

    char line[512];
    int line_no = 0;
    while (fgets(line, sizeof(line), fp)) {
        line_no++;
        if (line_no <= 2) continue;
        char *colon = strchr(line, ':');
        if (!colon) continue;
        *colon = '\0';
        char *ifname = tasks_model_lstrip(line);
        tasks_model_rstrip(ifname);
        if (!ifname || !ifname[0]) continue;

        unsigned long long rx_bytes = 0, rx_packets = 0, rx_errs = 0, rx_drop = 0;
        unsigned long long rx_fifo = 0, rx_frame = 0, rx_compressed = 0, rx_multicast = 0;
        unsigned long long tx_bytes = 0, tx_packets = 0;

        int scanned = sscanf(colon + 1,
                             " %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu",
                             &rx_bytes, &rx_packets, &rx_errs, &rx_drop,
                             &rx_fifo, &rx_frame, &rx_compressed, &rx_multicast,
                             &tx_bytes, &tx_packets);
        if (scanned < 10) continue;

        if (count >= cap) {
            int new_cap = cap ? (cap * 2) : 16;
            TasksNetInterfaceEntry *resized = (TasksNetInterfaceEntry *)realloc(
                entries, sizeof(TasksNetInterfaceEntry) * (size_t)new_cap);
            if (!resized) break;
            entries = resized;
            cap = new_cap;
        }

        TasksNetInterfaceEntry *entry = &entries[count++];
        memset(entry, 0, sizeof(*entry));
        tasks_model_safe_copy(entry->name, sizeof(entry->name), ifname);
        entry->rx_bytes_total = rx_bytes;
        entry->tx_bytes_total = tx_bytes;
        entry->rx_packets = rx_packets;
        entry->tx_packets = tx_packets;
        entry->is_loopback = (strcmp(ifname, "lo") == 0) ? 1 : 0;

        char sys_path[PATH_MAX];
        snprintf(sys_path, sizeof(sys_path), "/sys/class/net/%s/operstate", ifname);
        if (tasks_model_read_file_line(sys_path, entry->operstate, sizeof(entry->operstate)) != 0 ||
            !entry->operstate[0]) {
            snprintf(entry->operstate, sizeof(entry->operstate), "%s",
                     entry->is_loopback ? "loopback" : "unknown");
        }

        char speed_buf[32] = {0};
        snprintf(sys_path, sizeof(sys_path), "/sys/class/net/%s/speed", ifname);
        if (tasks_model_read_file_line(sys_path, speed_buf, sizeof(speed_buf)) == 0) {
            int spd = atoi(speed_buf);
            if (spd > 0) entry->speed_mbps = spd;
        }

        for (struct ifaddrs *ifa = ifaddr_head; ifa != NULL; ifa = ifa->ifa_next) {
            if (!ifa->ifa_name || strcmp(ifa->ifa_name, ifname) != 0) continue;
            if (ifa->ifa_flags & IFF_LOOPBACK) entry->is_loopback = 1;
            if (ifa->ifa_addr && ifa->ifa_addr->sa_family == AF_INET && !entry->ipv4[0]) {
                struct sockaddr_in *sin = (struct sockaddr_in *)ifa->ifa_addr;
                inet_ntop(AF_INET, &sin->sin_addr, entry->ipv4, sizeof(entry->ipv4));
            }
        }
        if (!entry->ipv4[0]) {
            snprintf(entry->ipv4, sizeof(entry->ipv4), "-");
        }

        NetSample *sample = tasks_model_get_net_sample(ifname, 1);
        if (sample) {
            double dt = forced_dt > 0.0 ? forced_dt : (now_mono - sample->last_mono);
            if (sample->last_mono > 0.0 && dt > 0.02) {
                if (rx_bytes >= sample->rx_bytes) {
                    sample->last_rx_bps = (double)(rx_bytes - sample->rx_bytes) / dt;
                } else {
                    sample->last_rx_bps = 0.0;
                }
                if (tx_bytes >= sample->tx_bytes) {
                    sample->last_tx_bps = (double)(tx_bytes - sample->tx_bytes) / dt;
                } else {
                    sample->last_tx_bps = 0.0;
                }
                sample->rx_bytes = rx_bytes;
                sample->tx_bytes = tx_bytes;
                sample->last_mono = now_mono;
            } else if (sample->last_mono <= 0.0) {
                sample->rx_bytes = rx_bytes;
                sample->tx_bytes = tx_bytes;
                sample->last_mono = now_mono > 0.0 ? now_mono : 1.0;
                sample->last_rx_bps = 0.0;
                sample->last_tx_bps = 0.0;
            }
            sample->seen = 1;
            entry->rx_bytes_per_sec = sample->last_rx_bps;
            entry->tx_bytes_per_sec = sample->last_tx_bps;
        }

        if (!entry->is_loopback) {
            total_rx_bps += entry->rx_bytes_per_sec;
            total_tx_bps += entry->tx_bytes_per_sec;
        }
    }
    fclose(fp);
    if (ifaddr_head) {
        freeifaddrs(ifaddr_head);
    }

    /* Record rolling throughput history */
    if (g_net_history.sample_count < TASKS_HISTORY_LEN) {
        int idx = g_net_history.sample_count++;
        g_net_history.rx_bps_samples[idx] = total_rx_bps;
        g_net_history.tx_bps_samples[idx] = total_tx_bps;
    } else {
        memmove(&g_net_history.rx_bps_samples[0], &g_net_history.rx_bps_samples[1],
                sizeof(double) * (TASKS_HISTORY_LEN - 1));
        memmove(&g_net_history.tx_bps_samples[0], &g_net_history.tx_bps_samples[1],
                sizeof(double) * (TASKS_HISTORY_LEN - 1));
        g_net_history.rx_bps_samples[TASKS_HISTORY_LEN - 1] = total_rx_bps;
        g_net_history.tx_bps_samples[TASKS_HISTORY_LEN - 1] = total_tx_bps;
    }
    double peak = 65536.0; /* minimum 64 KiB/s full-scale axis */
    for (int i = 0; i < g_net_history.sample_count; ++i) {
        if (g_net_history.rx_bps_samples[i] > peak) peak = g_net_history.rx_bps_samples[i];
        if (g_net_history.tx_bps_samples[i] > peak) peak = g_net_history.tx_bps_samples[i];
    }
    g_net_history.peak_bps = peak;

    *out_entries = entries;
    *out_count = count;
    return 0;
}

void tasks_model_free_net_interfaces(TasksNetInterfaceEntry *entries, int count)
{
    (void)count;
    free(entries);
}

int tasks_model_get_net_history(TasksNetHistory *out_history)
{
    if (!out_history) return -1;
    *out_history = g_net_history;
    return 0;
}

void tasks_model_format_rate(double bytes_per_sec, char *buf, size_t len)
{
    if (!buf || len == 0) return;
    if (bytes_per_sec < 0.0) bytes_per_sec = 0.0;
    if (bytes_per_sec < 1024.0) {
        snprintf(buf, len, "%.0f B/s", bytes_per_sec);
    } else if (bytes_per_sec < 1024.0 * 1024.0) {
        snprintf(buf, len, "%.1f KiB/s", bytes_per_sec / 1024.0);
    } else if (bytes_per_sec < 1024.0 * 1024.0 * 1024.0) {
        snprintf(buf, len, "%.2f MiB/s", bytes_per_sec / (1024.0 * 1024.0));
    } else {
        snprintf(buf, len, "%.2f GiB/s", bytes_per_sec / (1024.0 * 1024.0 * 1024.0));
    }
}

void tasks_model_format_bytes(unsigned long long bytes, char *buf, size_t len)
{
    if (!buf || len == 0) return;
    if (bytes < 1024ULL) {
        snprintf(buf, len, "%llu B", bytes);
    } else if (bytes < 1024ULL * 1024ULL) {
        snprintf(buf, len, "%.1f KiB", (double)bytes / 1024.0);
    } else if (bytes < 1024ULL * 1024ULL * 1024ULL) {
        snprintf(buf, len, "%.1f MiB", (double)bytes / (1024.0 * 1024.0));
    } else {
        snprintf(buf, len, "%.2f GiB", (double)bytes / (1024.0 * 1024.0 * 1024.0));
    }
}

int tasks_model_control_service(const char *service_name, const char *action,
                                char *err_buf, size_t err_len)
{
    if (err_buf && err_len > 0) err_buf[0] = '\0';
    if (!service_name || !service_name[0] || !action || !action[0]) {
        if (err_buf && err_len > 0) {
            snprintf(err_buf, err_len, "Invalid service name or action.");
        }
        return -1;
    }

    const char *method = NULL;
    if (strcasecmp(action, "start") == 0) {
        method = "StartUnit";
    } else if (strcasecmp(action, "stop") == 0) {
        method = "StopUnit";
    } else if (strcasecmp(action, "restart") == 0) {
        method = "RestartUnit";
    } else {
        if (err_buf && err_len > 0) {
            snprintf(err_buf, err_len, "Unsupported service action '%s'.", action);
        }
        return -1;
    }

    char unit[160];
    if (tasks_model_is_service_file(service_name)) {
        snprintf(unit, sizeof(unit), "%s", service_name);
    } else {
        snprintf(unit, sizeof(unit), "%s.service", service_name);
    }

    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = tasks_model_open_systemd_bus(&err);
    if (dbus_error_is_set(&err) || !conn) {
        if (err_buf && err_len > 0) {
            snprintf(err_buf, err_len, "D-Bus connection failed: %s",
                     err.message ? err.message : "unavailable");
        }
        dbus_error_free(&err);
        return -1;
    }

    DBusMessage *msg = dbus_message_new_method_call("org.freedesktop.systemd1",
                                                    "/org/freedesktop/systemd1",
                                                    "org.freedesktop.systemd1.Manager",
                                                    method);
    if (!msg) {
        tasks_model_close_dbus(conn);
        if (err_buf && err_len > 0) {
            snprintf(err_buf, err_len, "Out of memory creating D-Bus request.");
        }
        return -1;
    }

    dbus_message_set_allow_interactive_authorization(msg, TRUE);
    const char *unit_ptr = unit;
    const char *mode_ptr = "replace";
    dbus_message_append_args(msg,
                             DBUS_TYPE_STRING, &unit_ptr,
                             DBUS_TYPE_STRING, &mode_ptr,
                             DBUS_TYPE_INVALID);

    /* Allow up to 60s timeout in case Polkit interactive authentication prompt opens */
    DBusMessage *reply = dbus_connection_send_with_reply_and_block(conn, msg, 60000, &err);
    dbus_message_unref(msg);
    if (dbus_error_is_set(&err) || !reply) {
        if (err_buf && err_len > 0) {
            snprintf(err_buf, err_len, "%s %s failed: %s",
                     method, unit, err.message ? err.message : "no reply");
        }
        dbus_error_free(&err);
        tasks_model_close_dbus(conn);
        return -1;
    }

    dbus_message_unref(reply);
    tasks_model_close_dbus(conn);
    return 0;
}
