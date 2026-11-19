#ifndef CK_TASKS_MODEL_H
#define CK_TASKS_MODEL_H

#include <sys/types.h>
#include <stddef.h>
#include <limits.h>

#define TASKS_MAX_CPUS 64
#define TASKS_HISTORY_LEN 120

typedef struct {
    char name[64];
    pid_t pid;
    double cpu_percent;
    double memory_mb;
    int threads;
    int nice_val;
    char user[32];
    char command[PATH_MAX];
} TasksProcessEntry;

typedef struct {
    int cpu_percent;
    int memory_percent;
    int load1_percent;
    int load5_percent;
    int load15_percent;
    unsigned long mem_total_kb;
    unsigned long mem_used_kb;
    int cpu_count;
    int core_percents[TASKS_MAX_CPUS];
} TasksSystemStats;

typedef struct {
    int sample_count;
    int cpu_count;
    int cpu_samples[TASKS_HISTORY_LEN];
    int mem_samples[TASKS_HISTORY_LEN];
    int core_samples[TASKS_MAX_CPUS][TASKS_HISTORY_LEN];
} TasksPerfHistory;

typedef struct {
    char name[64];
    char operstate[32];
    char ipv4[64];
    int is_loopback;
    int speed_mbps;
    unsigned long long rx_bytes_total;
    unsigned long long tx_bytes_total;
    unsigned long long rx_packets;
    unsigned long long tx_packets;
    double rx_bytes_per_sec;
    double tx_bytes_per_sec;
} TasksNetInterfaceEntry;

typedef struct {
    int sample_count;
    double rx_bps_samples[TASKS_HISTORY_LEN];
    double tx_bps_samples[TASKS_HISTORY_LEN];
    double peak_bps;
} TasksNetHistory;

typedef struct {
    char user[32];
    char tty[32];
    char host[64];
    char login_time[64];
    char idle_time[32];
    long long idle_seconds;
    pid_t pid;
} TasksUserEntry;

typedef struct {
    char init_name[64];
    char init_detail[64];
} TasksInitInfo;

#define TASKS_SERVICE_INFO_MAX_FIELDS 16

typedef struct {
    char key[64];
    char value[512];
} TasksServiceInfoField;

typedef struct {
    char order[8];
    char name[128];
    char state[32];
    char filename_path[PATH_MAX];
    char symlink_path[PATH_MAX];
    int info_count;
    TasksServiceInfoField info_fields[TASKS_SERVICE_INFO_MAX_FIELDS];
} TasksServiceEntry;

void tasks_model_initialize(void);
void tasks_model_shutdown(void);

int tasks_model_list_processes(TasksProcessEntry **out_entries, int *out_count);
void tasks_model_free_processes(TasksProcessEntry *entries, int count);
int tasks_model_get_system_stats(TasksSystemStats *out_stats);
int tasks_model_list_users(TasksUserEntry **out_entries, int *out_count);
void tasks_model_free_users(TasksUserEntry *entries, int count);
int tasks_model_list_services(TasksServiceEntry **out_entries, int *out_count, TasksInitInfo *out_info,
                              int include_disabled_sysv);
void tasks_model_free_services(TasksServiceEntry *entries, int count);

int tasks_model_signal_process(pid_t pid, int sig, char *err_buf, size_t err_len);
int tasks_model_renice_process(pid_t pid, int nice_val, char *err_buf, size_t err_len);

int tasks_model_get_perf_history(TasksPerfHistory *out_history);

int tasks_model_list_net_interfaces(TasksNetInterfaceEntry **out_entries, int *out_count);
void tasks_model_free_net_interfaces(TasksNetInterfaceEntry *entries, int count);
int tasks_model_get_net_history(TasksNetHistory *out_history);
void tasks_model_format_rate(double bytes_per_sec, char *buf, size_t len);
void tasks_model_format_bytes(unsigned long long bytes, char *buf, size_t len);

int tasks_model_control_service(const char *service_name, const char *action,
                                char *err_buf, size_t err_len);

#endif /* CK_TASKS_MODEL_H */
