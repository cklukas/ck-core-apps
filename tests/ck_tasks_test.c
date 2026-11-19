#include "../src/ck-tasks/ck-tasks-model.h"

#include <assert.h>
#include <dbus/dbus.h>
#include <errno.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static void test_rate_and_byte_formatting(void)
{
    char buf[64];
    tasks_model_format_rate(512.0, buf, sizeof(buf));
    assert(strcmp(buf, "512 B/s") == 0);

    tasks_model_format_rate(2048.0, buf, sizeof(buf));
    assert(strcmp(buf, "2.0 KiB/s") == 0);

    tasks_model_format_rate(5.0 * 1024.0 * 1024.0, buf, sizeof(buf));
    assert(strcmp(buf, "5.00 MiB/s") == 0);

    tasks_model_format_bytes(768ULL, buf, sizeof(buf));
    assert(strcmp(buf, "768 B") == 0);

    tasks_model_format_bytes(4096ULL, buf, sizeof(buf));
    assert(strcmp(buf, "4.0 KiB") == 0);
}

static void test_process_renice_and_signal(void)
{
    char err[128];
    /* Guard against PID <= 1 */
    assert(tasks_model_signal_process(1, SIGTERM, err, sizeof(err)) == -1);
    assert(tasks_model_renice_process(1, 5, err, sizeof(err)) == -1);

    setenv("CK_TASKS_ALLOW_PKEXEC", "0", 1);

    pid_t child = fork();
    assert(child >= 0);
    if (child == 0) {
        for (;;) pause();
        _exit(0);
    }

    assert(tasks_model_renice_process(child, 7, err, sizeof(err)) == 0);

    TasksProcessEntry *procs = NULL;
    int count = 0;
    assert(tasks_model_list_processes(&procs, &count) == 0);
    int found_nice = -999;
    for (int i = 0; i < count; ++i) {
        if (procs[i].pid == child) {
            found_nice = procs[i].nice_val;
            break;
        }
    }
    tasks_model_free_processes(procs, count);
    assert(found_nice == 7);

    assert(tasks_model_signal_process(child, SIGTERM, err, sizeof(err)) == 0);
    int status = 0;
    assert(waitpid(child, &status, 0) == child);
    assert(WIFSIGNALED(status) && WTERMSIG(status) == SIGTERM);

    pid_t child2 = fork();
    assert(child2 >= 0);
    if (child2 == 0) {
        signal(SIGTERM, SIG_IGN);
        for (;;) pause();
        _exit(0);
    }
    usleep(30000);
    assert(tasks_model_signal_process(child2, SIGKILL, err, sizeof(err)) == 0);
    assert(waitpid(child2, &status, 0) == child2);
    assert(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);
}

static void test_perf_and_net_history(void)
{
    TasksSystemStats st;
    assert(tasks_model_get_system_stats(&st) == 0);
    assert(st.cpu_count >= 1);
    assert(st.cpu_percent >= 0 && st.cpu_percent <= 100);
    assert(st.memory_percent >= 0 && st.memory_percent <= 100);

    assert(tasks_model_get_system_stats(&st) == 0);
    TasksPerfHistory ph;
    assert(tasks_model_get_perf_history(&ph) == 0);
    assert(ph.sample_count >= 2);
    assert(ph.cpu_count == st.cpu_count);

    const char *tmpdir = getenv("TMPDIR");
    if (!tmpdir || !tmpdir[0]) tmpdir = "/var/tmp";
    char path[512];
    snprintf(path, sizeof(path), "%s/ck-tasks-net-test-%d.dev", tmpdir, (int)getpid());

    FILE *fp = fopen(path, "w");
    assert(fp != NULL);
    fprintf(fp,
            "Inter-|   Receive                                                |  Transmit\n"
            " face |bytes    packets errs drop fifo frame compressed multicast|bytes    packets errs drop fifo colls carrier compressed\n"
            "    lo:    1000      10    0    0    0     0          0         0     1000      10    0    0    0     0       0          0\n"
            "  eth0:   10000     100    0    0    0     0          0         0    20000     200    0    0    0     0       0          0\n");
    fclose(fp);

    setenv("CK_TASKS_PROC_NET_DEV", path, 1);
    setenv("CK_TASKS_NET_DT_SEC", "2.0", 1);

    TasksNetInterfaceEntry *ifs = NULL;
    int if_count = 0;
    assert(tasks_model_list_net_interfaces(&ifs, &if_count) == 0);
    assert(if_count == 2);
    tasks_model_free_net_interfaces(ifs, if_count);

    fp = fopen(path, "w");
    assert(fp != NULL);
    fprintf(fp,
            "Inter-|   Receive                                                |  Transmit\n"
            " face |bytes    packets errs drop fifo frame compressed multicast|bytes    packets errs drop fifo colls carrier compressed\n"
            "    lo:    2000      20    0    0    0     0          0         0     2000      20    0    0    0     0       0          0\n"
            "  eth0:   50000     300    0    0    0     0          0         0    30000     250    0    0    0     0       0          0\n");
    fclose(fp);

    assert(tasks_model_list_net_interfaces(&ifs, &if_count) == 0);
    assert(if_count == 2);
    int found_eth0 = 0;
    for (int i = 0; i < if_count; ++i) {
        if (strcmp(ifs[i].name, "eth0") == 0) {
            found_eth0 = 1;
            /* (50000 - 10000) / 2.0 == 20000 B/s; (30000 - 20000) / 2.0 == 5000 B/s */
            assert(fabs(ifs[i].rx_bytes_per_sec - 20000.0) < 1.0);
            assert(fabs(ifs[i].tx_bytes_per_sec - 5000.0) < 1.0);
        }
    }
    assert(found_eth0 == 1);
    tasks_model_free_net_interfaces(ifs, if_count);

    TasksNetHistory nh;
    assert(tasks_model_get_net_history(&nh) == 0);
    assert(nh.sample_count >= 2);
    assert(fabs(nh.rx_bps_samples[nh.sample_count - 1] - 20000.0) < 1.0);
    assert(fabs(nh.tx_bps_samples[nh.sample_count - 1] - 5000.0) < 1.0);

    unsetenv("CK_TASKS_PROC_NET_DEV");
    unsetenv("CK_TASKS_NET_DT_SEC");
    unlink(path);
}

static void run_mock_systemd_server(int ready_fd)
{
    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get_private(DBUS_BUS_SESSION, &err);
    if (!conn || dbus_error_is_set(&err)) _exit(2);

    int req = dbus_bus_request_name(conn, "org.freedesktop.systemd1",
                                    DBUS_NAME_FLAG_REPLACE_EXISTING, &err);
    if (req != DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER) _exit(3);

    char c = 'R';
    if (write(ready_fd, &c, 1) != 1) _exit(4);
    close(ready_fd);

    int demo_running = 1;
    int restarts = 0;

    while (dbus_connection_read_write(conn, 2000)) {
        for (;;) {
            DBusMessage *msg = dbus_connection_pop_message(conn);
            if (!msg) break;
            if (dbus_message_is_method_call(msg, "org.freedesktop.systemd1.Manager", "ListUnits")) {
                DBusMessage *reply = dbus_message_new_method_return(msg);
                DBusMessageIter root, arr, st;
                dbus_message_iter_init_append(reply, &root);
                dbus_message_iter_open_container(&root, DBUS_TYPE_ARRAY, "(ssssssouso)", &arr);
                dbus_message_iter_open_container(&arr, DBUS_TYPE_STRUCT, NULL, &st);
                const char *u_name = "ck-demo.service";
                const char *u_desc = "CK Demo Service";
                const char *u_load = "loaded";
                const char *u_active = demo_running ? "active" : "inactive";
                const char *u_sub = demo_running ? "running" : "dead";
                const char *u_follow = "";
                const char *u_path = "/org/freedesktop/systemd1/unit/ck_2ddemo_2eservice";
                dbus_uint32_t job_id = (dbus_uint32_t)restarts;
                const char *job_type = "";
                const char *job_path = "/";
                dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &u_name);
                dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &u_desc);
                dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &u_load);
                dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &u_active);
                dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &u_sub);
                dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &u_follow);
                dbus_message_iter_append_basic(&st, DBUS_TYPE_OBJECT_PATH, &u_path);
                dbus_message_iter_append_basic(&st, DBUS_TYPE_UINT32, &job_id);
                dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &job_type);
                dbus_message_iter_append_basic(&st, DBUS_TYPE_OBJECT_PATH, &job_path);
                dbus_message_iter_close_container(&arr, &st);
                dbus_message_iter_close_container(&root, &arr);
                dbus_connection_send(conn, reply, NULL);
                dbus_connection_flush(conn);
                dbus_message_unref(reply);
            } else if (dbus_message_is_method_call(msg, "org.freedesktop.systemd1.Manager", "StopUnit") ||
                       dbus_message_is_method_call(msg, "org.freedesktop.systemd1.Manager", "StartUnit") ||
                       dbus_message_is_method_call(msg, "org.freedesktop.systemd1.Manager", "RestartUnit")) {
                /* Verify interactive Polkit authorization flag is enabled */
                if (!dbus_message_get_allow_interactive_authorization(msg)) {
                    DBusMessage *errm = dbus_message_new_error(
                        msg, "org.freedesktop.DBus.Error.AccessDenied",
                        "Interactive authorization flag missing");
                    dbus_connection_send(conn, errm, NULL);
                    dbus_connection_flush(conn);
                    dbus_message_unref(errm);
                    dbus_message_unref(msg);
                    continue;
                }
                const char *unit = NULL, *mode = NULL;
                dbus_message_get_args(msg, NULL,
                                      DBUS_TYPE_STRING, &unit,
                                      DBUS_TYPE_STRING, &mode,
                                      DBUS_TYPE_INVALID);
                if (unit && strcmp(unit, "ck-demo.service") == 0) {
                    const char *member = dbus_message_get_member(msg);
                    if (strcmp(member, "StopUnit") == 0) demo_running = 0;
                    else if (strcmp(member, "StartUnit") == 0) demo_running = 1;
                    else if (strcmp(member, "RestartUnit") == 0) {
                        demo_running = 1;
                        restarts++;
                    }
                }
                DBusMessage *reply = dbus_message_new_method_return(msg);
                const char *job = "/org/freedesktop/systemd1/job/1";
                dbus_message_append_args(reply, DBUS_TYPE_OBJECT_PATH, &job, DBUS_TYPE_INVALID);
                dbus_connection_send(conn, reply, NULL);
                dbus_connection_flush(conn);
                dbus_message_unref(reply);
            } else if (dbus_message_is_method_call(msg, "org.freedesktop.systemd1.Manager", "QuitMock")) {
                dbus_message_unref(msg);
                dbus_connection_close(conn);
                dbus_connection_unref(conn);
                _exit(0);
            }
            dbus_message_unref(msg);
        }
    }
    _exit(0);
}

static void test_systemd_dbus_service_control(void)
{
    const char *bus_addr = getenv("DBUS_SESSION_BUS_ADDRESS");
    if (!bus_addr || !bus_addr[0]) {
        printf("Skipping D-Bus mock systemd test (no session bus)\n");
        return;
    }

    int pipefd[2];
    assert(pipe(pipefd) == 0);
    pid_t srv = fork();
    assert(srv >= 0);
    if (srv == 0) {
        close(pipefd[0]);
        run_mock_systemd_server(pipefd[1]);
    }
    close(pipefd[1]);
    char ready = 0;
    assert(read(pipefd[0], &ready, 1) == 1 && ready == 'R');
    close(pipefd[0]);

    setenv("CK_TASKS_SYSTEM_BUS", "session", 1);

    TasksServiceEntry *svcs = NULL;
    int count = 0;
    TasksInitInfo info;
    assert(tasks_model_list_services(&svcs, &count, &info, 1) == 0);
    assert(strcmp(info.init_name, "systemd") == 0);
    assert(count == 1);
    assert(strcmp(svcs[0].name, "ck-demo") == 0);
    assert(strcmp(svcs[0].state, "running") == 0);
    tasks_model_free_services(svcs, count);

    char err[256];
    assert(tasks_model_control_service("ck-demo", "stop", err, sizeof(err)) == 0);
    assert(tasks_model_list_services(&svcs, &count, &info, 1) == 0);
    assert(count == 1 && strcmp(svcs[0].state, "stopped") == 0);
    tasks_model_free_services(svcs, count);

    assert(tasks_model_control_service("ck-demo", "start", err, sizeof(err)) == 0);
    assert(tasks_model_list_services(&svcs, &count, &info, 1) == 0);
    assert(count == 1 && strcmp(svcs[0].state, "running") == 0);
    tasks_model_free_services(svcs, count);

    assert(tasks_model_control_service("ck-demo.service", "restart", err, sizeof(err)) == 0);
    assert(tasks_model_list_services(&svcs, &count, &info, 1) == 0);
    assert(count == 1 && strcmp(svcs[0].state, "running") == 0);
    tasks_model_free_services(svcs, count);

    kill(srv, SIGTERM);
    waitpid(srv, NULL, 0);
    unsetenv("CK_TASKS_SYSTEM_BUS");
}

int main(void)
{
    tasks_model_initialize();
    test_rate_and_byte_formatting();
    test_process_renice_and_signal();
    test_perf_and_net_history();
    test_systemd_dbus_service_control();
    tasks_model_shutdown();
    printf("ck_tasks_test: all checks passed!\n");
    return 0;
}
