#include "ck-tasks-ctrl.h"

#include "../shared/about_dialog.h"
#include <X11/Intrinsic.h>
#include <X11/Xatom.h>
#include <Xm/Xm.h>
#include <Xm/DialogS.h>
#include <Xm/Form.h>
#include <Xm/LabelG.h>
#include <Xm/MessageB.h>
#include <Xm/List.h>
#include <Xm/PushBG.h>
#include <Xm/Scale.h>
#include <Xm/ScrollBar.h>
#include <Xm/TextF.h>
#include <Xm/ToggleBG.h>

#include <signal.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/types.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <pwd.h>
#include <ctype.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>

struct TasksController {
    TasksUi *ui;
    SessionData *session;
    Widget about_shell;
    TasksProcessEntry *process_entries;
    int process_count;
    TasksApplicationEntry *applications;
    int applications_count;
    int selected_application;
    TasksUserEntry *user_sessions;
    int user_session_count;
    TasksServiceEntry *service_entries;
    int service_count;
    TasksInitInfo service_init_info;
    int process_total_count;
    XtIntervalId refresh_timer;
    int refresh_interval_ms;
    Boolean filter_by_user;
    Boolean show_disabled_services;
    char search_text[128];
    char apps_search_text[128];
    int virtual_row_start;
    pid_t selected_pid;
    char selected_proc_name[64];
    int selected_proc_nice;
    TasksSystemStats last_stats;
    TasksNetInterfaceEntry *net_entries;
    int net_count;
    TasksNetHistory last_net_history;
    Widget kill_confirm_dialog;
    Widget renice_dialog;
    Widget renice_scale;
    Atom state_atom;
    Atom ipc_atom;
    Atom utf8_atom;
};

typedef struct {
    Window *items;
    unsigned long count;
    unsigned long capacity;
} WindowCollection;

static void window_collection_init(WindowCollection *collection);
static int window_collection_add_unique(WindowCollection *collection, Window window);
static void window_collection_add_from_atom(Display *dpy, Window root, const char *atom_name, WindowCollection *collection);
static int query_client_list(Display *dpy, Window root, Window **out_list, unsigned long *out_count);
static int window_property_contains_atom(Display *dpy, Window window, Atom property, Atom value);
static int get_window_wm_state(Display *dpy, Window window, long *state_out);
static int window_is_task_list_window(Display *dpy, Window window);
static int window_get_net_wm_types(Display *dpy, Window window, Atom **out_types, unsigned long *out_count);
static int atom_list_contains_any(const Atom *atoms, unsigned long atom_count, const Atom *needles, size_t needle_count);
static int window_has_net_wm_state(Display *dpy, Window window, const char *state_name);

static void tasks_ctrl_schedule_refresh(TasksController *ctrl);
static void tasks_ctrl_refresh_applications(TasksController *ctrl);
static void tasks_ctrl_refresh_users(TasksController *ctrl);
static void tasks_ctrl_refresh_services(TasksController *ctrl);
static void tasks_ctrl_refresh_networking(TasksController *ctrl);
static void tasks_ctrl_sync_process_selection(TasksController *ctrl);
static void on_apps_close(Widget widget, XtPointer client, XtPointer call);
static int tasks_ctrl_filter_processes(TasksController *ctrl, TasksProcessEntry *entries, int count);
static void tasks_ctrl_apply_filter_state(TasksController *ctrl, Boolean state);
static void tasks_ctrl_set_search_text(TasksController *ctrl, const char *text);
static int tasks_ctrl_entry_matches_search(TasksController *ctrl, const TasksProcessEntry *entry);
static void on_process_search_changed(Widget widget, XtPointer client, XtPointer call);
static int contains_ignore_case(const char *text, const char *pattern);
static void tasks_ctrl_set_virtual_window(TasksController *ctrl, int start);
static void tasks_ctrl_update_virtual_scrollbar(TasksController *ctrl);
static void on_process_scroll(Widget widget, XtPointer client, XtPointer call);
static int get_window_command(Display *dpy, Window window, char *out, size_t out_len);
static pid_t tasks_ctrl_find_pid_by_command(TasksController *ctrl, const char *command);
static void get_window_wm_class(Display *dpy, Window window, char *out, size_t out_len);
static int tasks_ctrl_application_matches_search(TasksController *ctrl, const TasksApplicationEntry *entry);
static void on_apps_search_changed(Widget widget, XtPointer client, XtPointer call);

static void destroy_dialog(Widget widget, XtPointer client, XtPointer call)
{
    (void)call;
    if (widget) XtDestroyWidget(widget);
    (void)client;
}

static void on_file_exit(Widget widget, XtPointer client, XtPointer call)
{
    (void)widget;
    (void)call;
    TasksController *ctrl = client;
    if (!ctrl) return;
    XtAppContext app = tasks_ui_get_app_context(ctrl->ui);
    XtAppSetExitFlag(app);
}

static void on_file_connect(Widget widget, XtPointer client, XtPointer call)
{
    (void)widget;
    (void)call;
    TasksController *ctrl = client;
    if (!ctrl) return;
    tasks_ui_update_status(ctrl->ui, "Connect to Remote placeholder.");
}

static void on_file_new_window(Widget widget, XtPointer client, XtPointer call)
{
    (void)widget;
    (void)call;
    TasksController *ctrl = client;
    if (!ctrl) return;
    char path[PATH_MAX] = {0};
    ssize_t len = readlink("/proc/self/exe", path, sizeof(path) - 1);
    if (len <= 0) {
        tasks_ui_update_status(ctrl->ui, "Cannot determine executable path.");
        return;
    }
    path[len] = '\0';
    pid_t pid = fork();
    if (pid == 0) {
        execl(path, path, (char *)NULL);
        _exit(1);
    }
    if (pid < 0) {
        tasks_ui_update_status(ctrl->ui, "Failed to launch another Task Manager.");
    } else {
        tasks_ui_update_status(ctrl->ui, "Launched new Task Manager window.");
    }
}

static void on_view_refresh(Widget widget, XtPointer client, XtPointer call)
{
    (void)widget;
    (void)call;
    TasksController *ctrl = client;
    if (!ctrl) return;
    TasksProcessEntry *entries = NULL;
    int count = 0;
    if (tasks_model_list_processes(&entries, &count) == 0) {
        ctrl->process_total_count = count;
        count = tasks_ctrl_filter_processes(ctrl, entries, count);
        tasks_model_free_processes(ctrl->process_entries, ctrl->process_count);
        ctrl->process_entries = entries;
        ctrl->process_count = count;
        tasks_ui_set_processes(ctrl->ui, entries, count);
        tasks_ctrl_sync_process_selection(ctrl);
        tasks_ctrl_set_virtual_window(ctrl, ctrl->virtual_row_start);
        tasks_ui_update_process_count(ctrl->ui, ctrl->process_total_count);
        TasksSystemStats stats;
        if (tasks_model_get_system_stats(&stats) == 0) {
            ctrl->last_stats = stats;
            tasks_ui_update_system_stats(ctrl->ui, &stats);
        }
        tasks_ctrl_refresh_networking(ctrl);
        tasks_ctrl_refresh_applications(ctrl);
        tasks_ctrl_refresh_services(ctrl);
        tasks_ctrl_refresh_users(ctrl);
        tasks_ctrl_publish_state(ctrl);
    } else {
        tasks_ui_update_status(ctrl->ui, "Unable to refresh process list.");
    }
}

static void on_view_show_tab(Widget widget, XtPointer client, XtPointer call)
{
    (void)call;
    TasksController *ctrl = client;
    if (!ctrl || !widget) return;
    int tab_idx = 0;
    XtVaGetValues(widget, XmNuserData, &tab_idx, NULL);
    tasks_ui_set_current_tab(ctrl->ui, (TasksTab)tab_idx);
    tasks_ui_update_status(ctrl->ui, "Switched tab.");
}

static void on_options_always_on_top(Widget widget, XtPointer client, XtPointer call)
{
    (void)call;
    TasksController *ctrl = client;
    if (!ctrl) return;
    Boolean state = XmToggleButtonGadgetGetState(widget);
    tasks_ui_update_status(ctrl->ui, state ? "Always on Top enabled." : "Always on Top disabled.");
}

static void on_options_update(Widget widget, XtPointer client, XtPointer call)
{
    (void)widget;
    (void)call;
    TasksController *ctrl = client;
    if (!ctrl) return;
    int interval_ms = 0;
    XtPointer data = NULL;
    XtVaGetValues(widget, XmNuserData, &data, NULL);
    interval_ms = (int)(intptr_t)data;
    if (interval_ms <= 0) interval_ms = 2000;
    ctrl->refresh_interval_ms = interval_ms;
    tasks_ui_update_status(ctrl->ui, "Update interval changed.");
    tasks_ctrl_schedule_refresh(ctrl);
}

static void on_options_filter_by_user(Widget widget, XtPointer client, XtPointer call)
{
    (void)call;
    TasksController *ctrl = client;
    if (!ctrl) return;
    Boolean state = XmToggleButtonGadgetGetState(widget);
    tasks_ctrl_apply_filter_state(ctrl, state);
    on_view_refresh(NULL, ctrl, NULL);
    tasks_ui_update_status(ctrl->ui, state ? "Filtering to current user." : "Showing all users.");
}

static void on_process_filter_toggle(Widget widget, XtPointer client, XtPointer call)
{
    (void)call;
    TasksController *ctrl = client;
    if (!ctrl) return;
    Boolean state = XmToggleButtonGadgetGetState(widget);
    tasks_ctrl_apply_filter_state(ctrl, state);
    on_view_refresh(NULL, ctrl, NULL);
    tasks_ui_update_status(ctrl->ui, state ? "Filtering to current user." : "Showing all users.");
}

static void on_process_search_changed(Widget widget, XtPointer client, XtPointer call)
{
    (void)call;
    TasksController *ctrl = client;
    if (!ctrl || !widget) return;
    char *value = XmTextFieldGetString(widget);
    tasks_ctrl_set_search_text(ctrl, value);
    XtFree(value);
    on_view_refresh(NULL, ctrl, NULL);
    tasks_ui_update_status(ctrl->ui, "Process search filter applied.");
}

static void on_apps_search_changed(Widget widget, XtPointer client, XtPointer call)
{
    (void)call;
    TasksController *ctrl = client;
    if (!ctrl || !widget) return;
    char *value = XmTextFieldGetString(widget);
    if (!value) return;
    size_t len = strlen(value);
    if (len >= sizeof(ctrl->apps_search_text)) {
        len = sizeof(ctrl->apps_search_text) - 1;
    }
    memcpy(ctrl->apps_search_text, value, len);
    ctrl->apps_search_text[len] = '\0';
    XtFree(value);
    tasks_ctrl_refresh_applications(ctrl);
    tasks_ui_update_status(ctrl->ui, "Application filter applied.");
}

static void on_help_view(Widget widget, XtPointer client, XtPointer call)
{
    (void)widget;
    (void)call;
    TasksController *ctrl = client;
    if (!ctrl) return;
    Widget dialog = XmCreateInformationDialog(tasks_ui_get_toplevel(ctrl->ui),
                                              "tasksHelpDialog", NULL, 0);
    XmString msg = XmStringCreateLocalized(
        "Help documentation will be added once features are implemented.");
    XtVaSetValues(dialog, XmNmessageString, msg, NULL);
    XmStringFree(msg);
    XtAddCallback(dialog, XmNokCallback, destroy_dialog, dialog);
    XtUnmanageChild(XmMessageBoxGetChild(dialog, XmDIALOG_HELP_BUTTON));
    XtManageChild(dialog);
}

static void on_about_destroy(Widget w, XtPointer client, XtPointer call)
{
    (void)w;
    (void)call;
    TasksController *ctrl = client;
    if (!ctrl) return;
    ctrl->about_shell = NULL;
}

static void on_about(Widget widget, XtPointer client, XtPointer call)
{
    (void)widget;
    (void)call;
    TasksController *ctrl = client;
    if (!ctrl || !ctrl->ui) return;
    if (ctrl->about_shell && XtIsWidget(ctrl->about_shell)) {
        XtPopup(ctrl->about_shell, XtGrabNone);
        return;
    }
    Widget shell = NULL;
    Widget notebook = about_dialog_build(tasks_ui_get_toplevel(ctrl->ui),
                                         "about_tasks", "About Task Manager", &shell);
    if (!notebook || !shell) return;
    about_add_standard_pages(notebook, 1,
                             "Task Manager",
                             "Task Manager",
                             "Task Manager for CK-Core",
                             True);
    XtAddCallback(shell, XmNdestroyCallback, on_about_destroy, ctrl);
    ctrl->about_shell = shell;
    XtPopup(shell, XtGrabNone);
}

static int get_window_pid(Display *dpy, Window window, pid_t *out_pid)
{
    if (!dpy || !out_pid) return -1;
    const char *pid_atoms[] = {
        "_NET_WM_PID",
        "_DT_WM_PID",
        "DtWM_PID",
        NULL
    };
    for (const char **atom_name = pid_atoms; atom_name && *atom_name; ++atom_name) {
        Atom pid_atom = XInternAtom(dpy, *atom_name, True);
        if (pid_atom == None) continue;
        Atom type = None;
        int format = 0;
        unsigned long nitems = 0;
        unsigned long bytes_after = 0;
        unsigned char *data = NULL;
        int status = XGetWindowProperty(dpy, window, pid_atom, 0, 1, False, XA_CARDINAL,
                                        &type, &format, &nitems, &bytes_after, &data);
        if (status == Success && data && nitems > 0) {
            pid_t pid = (pid_t)(*(unsigned long *)data);
            XFree(data);
            *out_pid = pid;
            return 0;
        }
        if (data) XFree(data);
    }
    return -1;
}

static void get_window_title(Display *dpy, Window window, char *buffer, size_t len)
{
    if (!buffer || len == 0) return;
    buffer[0] = '\0';
    Atom utf8 = XInternAtom(dpy, "UTF8_STRING", True);
    const char *net_names[] = {
        "_NET_WM_VISIBLE_NAME",
        "_NET_WM_NAME"
    };
    for (size_t i = 0; i < sizeof(net_names) / sizeof(net_names[0]); ++i) {
        Atom net_name = XInternAtom(dpy, net_names[i], True);
        if (net_name == None) continue;
        Atom type = None;
        int format = 0;
        unsigned long nitems = 0;
        unsigned long bytes_after = 0;
        unsigned char *data = NULL;
        int status = XGetWindowProperty(dpy, window, net_name, 0, 128, False, AnyPropertyType,
                                        &type, &format, &nitems, &bytes_after, &data);
        if (status == Success && data && nitems > 0) {
            if (type == utf8 || type == XA_STRING) {
                snprintf(buffer, len, "%s", (char *)data);
                XFree(data);
                if (buffer[0]) return;
            }
        }
        if (data) XFree(data);
    }

    Atom wm_name = XInternAtom(dpy, "WM_NAME", True);
    if (wm_name != None) {
        Atom type = None;
        int format = 0;
        unsigned long nitems = 0;
        unsigned long bytes_after = 0;
        unsigned char *data = NULL;
        int status = XGetWindowProperty(dpy, window, wm_name, 0, 128, False, AnyPropertyType,
                                        &type, &format, &nitems, &bytes_after, &data);
        if (status == Success && data && nitems > 0) {
            if (type == utf8 || type == XA_STRING) {
                snprintf(buffer, len, "%s", (char *)data);
                XFree(data);
                if (buffer[0]) return;
            }
        }
        if (data) XFree(data);
    }

    char *name = NULL;
    if (XFetchName(dpy, window, &name) > 0 && name) {
        snprintf(buffer, len, "%s", name);
        XFree(name);
    }
}

static void get_window_wm_class(Display *dpy, Window window, char *out, size_t out_len)
{
    if (!out || out_len == 0) return;
    out[0] = '\0';
    XClassHint hint;
    if (XGetClassHint(dpy, window, &hint) == 0) return;
    const char *res_name = hint.res_name ? hint.res_name : "";
    const char *res_class = hint.res_class ? hint.res_class : "";
    if (res_name[0] && res_class[0]) {
        snprintf(out, out_len, "%s/%s", res_name, res_class);
    } else if (res_class[0]) {
        snprintf(out, out_len, "%s", res_class);
    } else if (res_name[0]) {
        snprintf(out, out_len, "%s", res_name);
    }
    if (hint.res_name) XFree(hint.res_name);
    if (hint.res_class) XFree(hint.res_class);
}

static int get_window_command(Display *dpy, Window window, char *out, size_t out_len)
{
    if (!dpy || !out || out_len == 0) return -1;
    char **argv = NULL;
    int argc = 0;
    Status status = XGetCommand(dpy, window, &argv, &argc);
    if (status == 0 || !argv || argc <= 0) {
        if (argv) XFreeStringList(argv);
        return -1;
    }
    size_t pos = 0;
    for (int i = 0; i < argc && argv && argv[i]; ++i) {
        size_t chunk = strlen(argv[i]);
        if (pos + chunk >= out_len) {
            chunk = out_len - pos - 1;
        }
        if (chunk > 0) {
            memcpy(out + pos, argv[i], chunk);
            pos += chunk;
        }
        if (i < argc - 1 && pos < out_len - 1) {
            out[pos++] = ' ';
        }
        if (pos >= out_len - 1) break;
    }
    if (pos >= out_len) pos = out_len - 1;
    out[pos] = '\0';
    if (argv) XFreeStringList(argv);
    return pos > 0 ? 0 : -1;
}

static int tasks_ctrl_application_matches_search(TasksController *ctrl, const TasksApplicationEntry *entry)
{
    if (!ctrl || !entry) return 1;
    if (!ctrl->apps_search_text[0]) return 1;
    char pid_buffer[16];
    pid_buffer[0] = '\0';
    if (entry->pid_known) {
        snprintf(pid_buffer, sizeof(pid_buffer), "%d", (int)entry->pid);
    }
    return contains_ignore_case(entry->title, ctrl->apps_search_text) ||
           contains_ignore_case(entry->command, ctrl->apps_search_text) ||
           contains_ignore_case(entry->wm_class, ctrl->apps_search_text) ||
           contains_ignore_case(pid_buffer, ctrl->apps_search_text);
}

static pid_t tasks_ctrl_find_pid_by_command(TasksController *ctrl, const char *command)
{
    if (!ctrl || !command || !command[0] || ctrl->process_count <= 0 || !ctrl->process_entries) return -1;
    const char *p = command;
    while (*p && isspace((unsigned char)*p)) ++p;
    if (!*p) return -1;
    char token[PATH_MAX];
    memset(token, 0, sizeof(token));
    size_t len = 0;
    if (*p == '"' || *p == '\'') {
        char quote = *p++;
        while (*p && *p != quote && len + 1 < sizeof(token)) {
            token[len++] = *p++;
        }
        if (*p == quote) ++p;
    } else {
        while (*p && !isspace((unsigned char)*p) && len + 1 < sizeof(token)) {
            token[len++] = *p++;
        }
    }
    token[len] = '\0';
    if (!token[0]) return -1;
    const char *slash = strrchr(token, '/');
    const char *base = slash ? slash + 1 : token;
    for (int i = 0; i < ctrl->process_count; ++i) {
        const TasksProcessEntry *entry = &ctrl->process_entries[i];
        if (!entry) continue;
        if (entry->command[0]) {
            if (strcasecmp(entry->command, token) == 0 ||
                (base && strcasecmp(entry->command, base) == 0) ||
                strcasestr(entry->command, token) ||
                (base && strcasestr(entry->command, base))) {
                return entry->pid;
            }
        }
        if (entry->name[0]) {
            if (strcasecmp(entry->name, base) == 0 ||
                (base && strcasestr(base, entry->name))) {
                return entry->pid;
            }
            if (command && strcasestr(command, entry->name)) {
                return entry->pid;
            }
        }
    }
    return -1;
}

static void window_collection_init(WindowCollection *collection)
{
    if (!collection) return;
    collection->items = NULL;
    collection->count = 0;
    collection->capacity = 0;
}

static int window_collection_add_unique(WindowCollection *collection, Window window)
{
    if (!collection) return -1;
    for (unsigned long i = 0; i < collection->count; ++i) {
        if (collection->items[i] == window) return 0;
    }
    if (collection->count >= collection->capacity) {
        unsigned long new_capacity = collection->capacity > 0 ? collection->capacity * 2 : 32;
        Window *resized = (Window *)realloc(collection->items, new_capacity * sizeof(Window));
        if (!resized) return -1;
        collection->items = resized;
        collection->capacity = new_capacity;
    }
    collection->items[collection->count++] = window;
    return 0;
}

static void window_collection_add_from_atom(Display *dpy, Window root, const char *atom_name, WindowCollection *collection)
{
    if (!dpy || !collection || !atom_name) return;
    Atom atom = XInternAtom(dpy, atom_name, True);
    if (atom == None) return;
    Atom actual_type = None;
    int format = 0;
    unsigned long nitems = 0;
    unsigned long bytes_after = 0;
    unsigned char *data = NULL;
    int status = XGetWindowProperty(dpy, root, atom, 0, LONG_MAX, False, XA_WINDOW,
                                    &actual_type, &format, &nitems, &bytes_after, &data);
    if (status == Success && data && nitems > 0) {
        Window *windows = (Window *)data;
        for (unsigned long i = 0; i < nitems; ++i) {
            window_collection_add_unique(collection, windows[i]);
        }
    }
    if (data) XFree(data);
}

static int window_property_contains_atom(Display *dpy, Window window, Atom property, Atom value)
{
    if (!dpy || property == None || value == None) return 0;
    Atom actual_type = None;
    int format = 0;
    unsigned long nitems = 0;
    unsigned long bytes_after = 0;
    unsigned char *data = NULL;
    int status = XGetWindowProperty(dpy, window, property, 0, 32, False, XA_ATOM,
                                    &actual_type, &format, &nitems, &bytes_after, &data);
    if (status != Success || !data || actual_type != XA_ATOM || format != 32) {
        if (data) XFree(data);
        return 0;
    }
    Atom *atoms = (Atom *)data;
    int found = 0;
    for (unsigned long i = 0; i < nitems; ++i) {
        if (atoms[i] == value) {
            found = 1;
            break;
        }
    }
    XFree(data);
    return found;
}

static int get_window_wm_state(Display *dpy, Window window, long *state_out)
{
    if (!dpy || !state_out) return -1;
    Atom wm_state = XInternAtom(dpy, "WM_STATE", True);
    if (wm_state == None) return -1;
    Atom actual_type = None;
    int format = 0;
    unsigned long nitems = 0;
    unsigned long bytes_after = 0;
    unsigned char *data = NULL;
    int status = XGetWindowProperty(dpy, window, wm_state, 0, 2, False, AnyPropertyType,
                                    &actual_type, &format, &nitems, &bytes_after, &data);
    if (status != Success || !data || format != 32 || nitems < 1) {
        if (data) XFree(data);
        return -1;
    }
    long *state = (long *)data;
    *state_out = state[0];
    XFree(data);
    return 0;
}

static int window_has_net_wm_state(Display *dpy, Window window, const char *state_name)
{
    if (!dpy || !state_name) return 0;
    Atom net_state = XInternAtom(dpy, "_NET_WM_STATE", True);
    if (net_state == None) return 0;
    Atom state = XInternAtom(dpy, state_name, True);
    if (state == None) return 0;
    return window_property_contains_atom(dpy, window, net_state, state);
}

static int window_get_net_wm_types(Display *dpy, Window window, Atom **out_types, unsigned long *out_count)
{
    if (out_types) *out_types = NULL;
    if (out_count) *out_count = 0;
    if (!dpy || window == None || !out_types || !out_count) return 0;
    Atom net_type = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", True);
    if (net_type == None) return 0;
    Atom actual_type = None;
    int format = 0;
    unsigned long nitems = 0;
    unsigned long bytes_after = 0;
    unsigned char *data = NULL;
    int status = XGetWindowProperty(dpy, window, net_type, 0, 32, False, XA_ATOM,
                                    &actual_type, &format, &nitems, &bytes_after, &data);
    if (status != Success || !data || actual_type != XA_ATOM || format != 32 || nitems == 0) {
        if (data) XFree(data);
        return 0;
    }
    *out_types = (Atom *)data;
    *out_count = nitems;
    return 1;
}

static int atom_list_contains_any(const Atom *atoms, unsigned long atom_count, const Atom *needles, size_t needle_count)
{
    if (!atoms || atom_count == 0 || !needles || needle_count == 0) return 0;
    for (unsigned long i = 0; i < atom_count; ++i) {
        for (size_t j = 0; j < needle_count; ++j) {
            if (needles[j] != None && atoms[i] == needles[j]) {
                return 1;
            }
        }
    }
    return 0;
}

static int window_is_task_list_window(Display *dpy, Window window)
{
    if (!dpy || window == None) return 0;
    XWindowAttributes attrs;
    if (XGetWindowAttributes(dpy, window, &attrs) == 0) return 0;
    if (attrs.class != InputOutput || attrs.override_redirect) return 0;

    if (window_has_net_wm_state(dpy, window, "_NET_WM_STATE_SKIP_TASKBAR") ||
        window_has_net_wm_state(dpy, window, "_NET_WM_STATE_SKIP_PAGER")) {
        return 0;
    }

    if (attrs.map_state != IsViewable &&
        !window_has_net_wm_state(dpy, window, "_NET_WM_STATE_HIDDEN")) {
        return 0;
    }

    long state = 0;
    if (get_window_wm_state(dpy, window, &state) == 0 && state == WithdrawnState) {
        return 0;
    }

    Atom type_normal = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_NORMAL", True);
    Atom type_dialog = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DIALOG", True);
    Atom type_utility = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_UTILITY", True);
    Atom type_toolbar = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_TOOLBAR", True);
    Atom type_menu = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_MENU", True);
    Atom type_splash = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_SPLASH", True);
    Atom type_dock = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DOCK", True);
    Atom type_desktop = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DESKTOP", True);
    Atom type_notification = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_NOTIFICATION", True);
    Atom type_dropdown = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DROPDOWN_MENU", True);
    Atom type_popup = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_POPUP_MENU", True);
    Atom type_tooltip = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_TOOLTIP", True);
    Atom type_combo = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_COMBO", True);
    Atom type_dnd = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DND", True);

    Atom *types = NULL;
    unsigned long type_count = 0;
    if (window_get_net_wm_types(dpy, window, &types, &type_count)) {
        Atom skip_types[] = {
            type_utility,
            type_toolbar,
            type_menu,
            type_splash,
            type_dock,
            type_desktop,
            type_notification,
            type_dropdown,
            type_popup,
            type_tooltip,
            type_combo,
            type_dnd
        };
        if (atom_list_contains_any(types, type_count, skip_types, sizeof(skip_types) / sizeof(skip_types[0]))) {
            XFree(types);
            return 0;
        }
        if (atom_list_contains_any(types, type_count, &type_normal, 1) ||
            atom_list_contains_any(types, type_count, &type_dialog, 1)) {
            XFree(types);
            return 1;
        }
        XFree(types);
    }

    return 1;
}

static int query_client_list(Display *dpy, Window root, Window **out_list, unsigned long *out_count)
{
    if (!dpy || !out_list || !out_count) return -1;
    WindowCollection collection;
    window_collection_init(&collection);

    window_collection_add_from_atom(dpy, root, "_NET_CLIENT_LIST_STACKING", &collection);
    window_collection_add_from_atom(dpy, root, "_NET_CLIENT_LIST", &collection);
    window_collection_add_from_atom(dpy, root, "_DT_WM_CLIENT_LIST", &collection);
    window_collection_add_from_atom(dpy, root, "_DT_WM_WINDOW_LIST", &collection);

    if (collection.count == 0) {
        Window root_ret = 0;
        Window parent_ret = 0;
        Window *children = NULL;
        unsigned int count = 0;
        if (XQueryTree(dpy, root, &root_ret, &parent_ret, &children, &count) && children) {
            for (unsigned int i = 0; i < count; ++i) {
                XWindowAttributes attrs;
                if (XGetWindowAttributes(dpy, children[i], &attrs) == 0) {
                    continue;
                }
                if (attrs.class != InputOutput || attrs.override_redirect) {
                    continue;
                }
                window_collection_add_unique(&collection, children[i]);
            }
        }
        if (children) XFree(children);
    }

    *out_list = collection.items;
    *out_count = collection.count;
    return 0;
}

static int g_x11_ignore_bad_window = 0;
static int (*g_x11_prev_error_handler)(Display *, XErrorEvent *) = NULL;

static int tasks_x11_ignore_bad_window_handler(Display *dpy, XErrorEvent *ev)
{
    if (ev && (ev->error_code == BadWindow || ev->error_code == BadDrawable ||
               ev->error_code == BadMatch)) {
        g_x11_ignore_bad_window = 1;
        return 0;
    }
    if (g_x11_prev_error_handler) {
        return g_x11_prev_error_handler(dpy, ev);
    }
    return 0;
}

static void tasks_ctrl_refresh_applications(TasksController *ctrl)
{
    if (!ctrl || !ctrl->ui || !ctrl->ui->apps_table) return;
    Display *dpy = XtDisplay(tasks_ui_get_toplevel(ctrl->ui));
    Window root = DefaultRootWindow(dpy);
    Window *windows = NULL;
    unsigned long count = 0;

    g_x11_ignore_bad_window = 0;
    g_x11_prev_error_handler = XSetErrorHandler(tasks_x11_ignore_bad_window_handler);

    if (query_client_list(dpy, root, &windows, &count) != 0) {
        XSync(dpy, False);
        XSetErrorHandler(g_x11_prev_error_handler);
        g_x11_prev_error_handler = NULL;
        return;
    }

    free(ctrl->applications);
    ctrl->applications = NULL;
    ctrl->applications_count = 0;
    ctrl->selected_application = -1;

    TasksApplicationEntry *entries = NULL;
    int entry_count = 0;
    int entry_capacity = 0;

    for (unsigned long i = 0; i < count; ++i) {
        if (!window_is_task_list_window(dpy, windows[i])) {
            continue;
        }
        char title[128] = {0};
        char command[256] = {0};
        char wm_class[128] = {0};
        get_window_title(dpy, windows[i], title, sizeof(title));
        get_window_command(dpy, windows[i], command, sizeof(command));
        get_window_wm_class(dpy, windows[i], wm_class, sizeof(wm_class));
        pid_t pid = 0;
        int pid_known = (get_window_pid(dpy, windows[i], &pid) == 0) ? 1 : 0;
        if (!pid_known && command[0]) {
            pid_t matched = tasks_ctrl_find_pid_by_command(ctrl, command);
            if (matched > 0) {
                pid = matched;
                pid_known = 1;
            }
        }

        if (entry_count >= entry_capacity) {
            int new_capacity = entry_capacity ? entry_capacity * 2 : 32;
            TasksApplicationEntry *resized = (TasksApplicationEntry *)realloc(entries, sizeof(TasksApplicationEntry) * new_capacity);
            if (!resized) break;
            entries = resized;
            entry_capacity = new_capacity;
        }

        TasksApplicationEntry *entry = &entries[entry_count];
        memset(entry, 0, sizeof(*entry));
        entry->window = windows[i];
        entry->pid = pid_known ? pid : -1;
        entry->pid_known = pid_known;
        entry->window_count = 1;
        if (title[0]) {
            snprintf(entry->title, sizeof(entry->title), "%s", title);
        } else if (wm_class[0]) {
            snprintf(entry->title, sizeof(entry->title), "%s", wm_class);
        } else if (command[0]) {
            snprintf(entry->title, sizeof(entry->title), "%s", command);
        } else {
            snprintf(entry->title, sizeof(entry->title), "(untitled)");
        }
        snprintf(entry->command, sizeof(entry->command), "%s", command);
        snprintf(entry->wm_class, sizeof(entry->wm_class), "%s", wm_class);
        entry_count++;
    }

    free(windows);
    XSync(dpy, False);
    XSetErrorHandler(g_x11_prev_error_handler);
    g_x11_prev_error_handler = NULL;

    int write_index = 0;
    for (int i = 0; i < entry_count; ++i) {
        if (!tasks_ctrl_application_matches_search(ctrl, &entries[i])) continue;
        if (write_index != i) {
            entries[write_index] = entries[i];
        }
        write_index++;
    }
    entry_count = write_index;

    ctrl->applications = entries;
    ctrl->applications_count = entry_count;
    tasks_ui_set_applications_table(ctrl->ui, ctrl->applications, ctrl->applications_count);
}

static void tasks_ctrl_json_escape(const char *src, char *dst, size_t dst_len)
{
    if (!dst || dst_len == 0) return;
    size_t j = 0;
    if (src) {
        for (size_t i = 0; src[i] && j + 2 < dst_len; ++i) {
            unsigned char c = (unsigned char)src[i];
            if (c == '"' || c == '\\') {
                if (j + 3 >= dst_len) break;
                dst[j++] = '\\';
                dst[j++] = (char)c;
            } else if (c >= 32) {
                dst[j++] = (char)c;
            } else {
                dst[j++] = ' ';
            }
        }
    }
    dst[j] = '\0';
}

void tasks_ctrl_publish_state(TasksController *ctrl)
{
    if (!ctrl || !ctrl->ui) return;
    Widget top = tasks_ui_get_toplevel(ctrl->ui);
    if (!top || !XtIsRealized(top)) return;
    Display *dpy = XtDisplay(top);
    Window win = XtWindow(top);
    if (!dpy || !win) return;

    if (ctrl->state_atom == None) {
        ctrl->state_atom = XInternAtom(dpy, "_CK_TASKS_STATE", False);
        ctrl->ipc_atom = XInternAtom(dpy, "_CK_TASKS_IPC", False);
        ctrl->utf8_atom = XInternAtom(dpy, "UTF8_STRING", False);
    }

    const char *sel_svc = ctrl->ui->services_selected_name;
    const char *sel_svc_state = "";
    if (sel_svc[0] && ctrl->service_entries) {
        for (int i = 0; i < ctrl->service_count; ++i) {
            if (strcmp(ctrl->service_entries[i].name, sel_svc) == 0) {
                sel_svc_state = ctrl->service_entries[i].state;
                break;
            }
        }
    }

    double rx_bps = 0.0, tx_bps = 0.0;
    if (ctrl->last_net_history.sample_count > 0) {
        int last = ctrl->last_net_history.sample_count - 1;
        rx_bps = ctrl->last_net_history.rx_bps_samples[last];
        tx_bps = ctrl->last_net_history.tx_bps_samples[last];
    }

    char esc_svc[160], esc_svc_st[64], esc_status[256];
    tasks_ctrl_json_escape(sel_svc, esc_svc, sizeof(esc_svc));
    tasks_ctrl_json_escape(sel_svc_state, esc_svc_st, sizeof(esc_svc_st));
    tasks_ctrl_json_escape(ctrl->ui->status_message_text, esc_status, sizeof(esc_status));

    char json[1024];
    snprintf(json, sizeof(json),
             "{\"tab\":%d,\"process_count\":%d,\"selected_pid\":%d,\"selected_nice\":%d,"
             "\"cpu_percent\":%d,\"mem_percent\":%d,\"cpu_count\":%d,\"perf_per_core\":%s,"
             "\"net_ifaces\":%d,\"net_rx_bps\":%.1f,\"net_tx_bps\":%.1f,"
             "\"service_count\":%d,\"selected_service\":\"%s\",\"selected_service_state\":\"%s\","
             "\"kill_dialog_open\":%s,\"status\":\"%s\"}",
             tasks_ui_get_current_tab(ctrl->ui),
             ctrl->process_count,
             (int)ctrl->selected_pid,
             ctrl->selected_proc_nice,
             ctrl->last_stats.cpu_percent,
             ctrl->last_stats.memory_percent,
             ctrl->last_stats.cpu_count,
             ctrl->ui->perf_per_core_mode ? "true" : "false",
             ctrl->net_count,
             rx_bps,
             tx_bps,
             ctrl->service_count,
             esc_svc,
             esc_svc_st,
             (ctrl->kill_confirm_dialog && XtIsManaged(ctrl->kill_confirm_dialog)) ? "true" : "false",
             esc_status);

    XChangeProperty(dpy, win, ctrl->state_atom, ctrl->utf8_atom, 8, PropModeReplace,
                    (const unsigned char *)json, (int)strlen(json));
    XFlush(dpy);
}

static void tasks_ctrl_refresh_networking(TasksController *ctrl)
{
    if (!ctrl || !ctrl->ui) return;
    TasksNetInterfaceEntry *entries = NULL;
    int count = 0;
    if (tasks_model_list_net_interfaces(&entries, &count) != 0) {
        return;
    }
    tasks_model_free_net_interfaces(ctrl->net_entries, ctrl->net_count);
    ctrl->net_entries = entries;
    ctrl->net_count = count;
    (void)tasks_model_get_net_history(&ctrl->last_net_history);
    tasks_ui_set_networking_data(ctrl->ui, ctrl->net_entries, ctrl->net_count, &ctrl->last_net_history);
}

static void tasks_ctrl_set_proc_buttons_sensitive(TasksController *ctrl, Boolean sensitive)
{
    if (!ctrl || !ctrl->ui) return;
    if (ctrl->ui->process_end_button) XtSetSensitive(ctrl->ui->process_end_button, sensitive);
    if (ctrl->ui->process_kill_button) XtSetSensitive(ctrl->ui->process_kill_button, sensitive);
    if (ctrl->ui->process_renice_button) XtSetSensitive(ctrl->ui->process_renice_button, sensitive);
}

static void tasks_ctrl_sync_process_selection(TasksController *ctrl)
{
    if (!ctrl || !ctrl->ui || !ctrl->ui->process_table) return;
    int matched = -1;
    if (ctrl->selected_pid > 0 && ctrl->process_entries) {
        for (int i = 0; i < ctrl->process_count; ++i) {
            if (ctrl->process_entries[i].pid == ctrl->selected_pid) {
                matched = i;
                snprintf(ctrl->selected_proc_name, sizeof(ctrl->selected_proc_name),
                         "%s", ctrl->process_entries[i].name);
                ctrl->selected_proc_nice = ctrl->process_entries[i].nice_val;
                break;
            }
        }
    }
    if (matched >= 0) {
        ck_table_set_virtual_selected_entry(ctrl->ui->process_table, matched);
        tasks_ctrl_set_proc_buttons_sensitive(ctrl, True);
    } else {
        ctrl->selected_pid = -1;
        ctrl->selected_proc_name[0] = '\0';
        ctrl->selected_proc_nice = 0;
        ck_table_set_virtual_selected_entry(ctrl->ui->process_table, -1);
        tasks_ctrl_set_proc_buttons_sensitive(ctrl, False);
    }
}

void tasks_ctrl_set_selected_process_index(TasksController *ctrl, int index)
{
    if (!ctrl || !ctrl->process_entries || index < 0 || index >= ctrl->process_count) {
        if (ctrl) {
            ctrl->selected_pid = -1;
            tasks_ctrl_sync_process_selection(ctrl);
            tasks_ctrl_publish_state(ctrl);
        }
        return;
    }
    ctrl->selected_pid = ctrl->process_entries[index].pid;
    snprintf(ctrl->selected_proc_name, sizeof(ctrl->selected_proc_name),
             "%s", ctrl->process_entries[index].name);
    ctrl->selected_proc_nice = ctrl->process_entries[index].nice_val;
    tasks_ctrl_set_proc_buttons_sensitive(ctrl, True);
    char msg[160];
    snprintf(msg, sizeof(msg), "Selected %s (PID %d, nice %d).",
             ctrl->selected_proc_name, (int)ctrl->selected_pid, ctrl->selected_proc_nice);
    tasks_ui_update_status(ctrl->ui, msg);
}

static void on_quick_refresh_timeout(XtPointer client_data, XtIntervalId *id)
{
    (void)id;
    TasksController *ctrl = (TasksController *)client_data;
    if (!ctrl) return;
    on_view_refresh(NULL, ctrl, NULL);
}

static void tasks_ctrl_do_signal_selected(TasksController *ctrl, int sig)
{
    if (!ctrl || !ctrl->ui) return;
    if (ctrl->selected_pid <= 1) {
        tasks_ui_update_status(ctrl->ui, "Select a user/system process row first.");
        return;
    }
    pid_t pid = ctrl->selected_pid;
    char name_copy[64];
    snprintf(name_copy, sizeof(name_copy), "%s",
             ctrl->selected_proc_name[0] ? ctrl->selected_proc_name : "process");
    char err_buf[192] = {0};
    if (tasks_model_signal_process(pid, sig, err_buf, sizeof(err_buf)) == 0) {
        char ok_msg[192];
        snprintf(ok_msg, sizeof(ok_msg), "Sent %s to %s (PID %d).",
                 sig == SIGKILL ? "SIGKILL" : "SIGTERM", name_copy, (int)pid);
        tasks_ui_update_status(ctrl->ui, ok_msg);
        on_view_refresh(NULL, ctrl, NULL);
        XtAppContext app = tasks_ui_get_app_context(ctrl->ui);
        if (app) {
            XtAppAddTimeOut(app, 200, on_quick_refresh_timeout, ctrl);
        }
    } else {
        tasks_ui_update_status(ctrl->ui, err_buf[0] ? err_buf : "Signal failed.");
    }
}

static void on_process_end_clicked(Widget widget, XtPointer client, XtPointer call)
{
    (void)widget;
    (void)call;
    tasks_ctrl_do_signal_selected((TasksController *)client, SIGTERM);
}

static void on_kill_confirm_ok(Widget widget, XtPointer client, XtPointer call)
{
    (void)call;
    TasksController *ctrl = (TasksController *)client;
    if (widget) XtUnmanageChild(widget);
    if (!ctrl) return;
    tasks_ctrl_do_signal_selected(ctrl, SIGKILL);
}

static void on_kill_confirm_cancel(Widget widget, XtPointer client, XtPointer call)
{
    (void)call;
    TasksController *ctrl = (TasksController *)client;
    if (widget) XtUnmanageChild(widget);
    if (ctrl) tasks_ctrl_publish_state(ctrl);
}

static void on_process_kill_clicked(Widget widget, XtPointer client, XtPointer call)
{
    (void)widget;
    (void)call;
    TasksController *ctrl = (TasksController *)client;
    if (!ctrl || !ctrl->ui) return;
    if (ctrl->selected_pid <= 1) {
        tasks_ui_update_status(ctrl->ui, "Select a process row to force kill.");
        return;
    }

    if (!ctrl->kill_confirm_dialog) {
        ctrl->kill_confirm_dialog = XmCreateQuestionDialog(
            tasks_ui_get_toplevel(ctrl->ui), "forceKillDialog", NULL, 0);
        XmString title = XmStringCreateLocalized("Confirm Force Kill (SIGKILL)");
        XmString ok_lbl = XmStringCreateLocalized("Force Kill");
        XtVaSetValues(ctrl->kill_confirm_dialog,
                      XmNdialogTitle, title,
                      XmNokLabelString, ok_lbl,
                      XmNdialogStyle, XmDIALOG_PRIMARY_APPLICATION_MODAL,
                      /* Destructive: Return and the initial focus cancel. */
                      XmNdefaultButtonType, XmDIALOG_CANCEL_BUTTON,
                      NULL);
        XmStringFree(title);
        XmStringFree(ok_lbl);
        Widget help_btn = XmMessageBoxGetChild(ctrl->kill_confirm_dialog, XmDIALOG_HELP_BUTTON);
        if (help_btn) XtUnmanageChild(help_btn);
        XtAddCallback(ctrl->kill_confirm_dialog, XmNokCallback, on_kill_confirm_ok, ctrl);
        XtAddCallback(ctrl->kill_confirm_dialog, XmNcancelCallback, on_kill_confirm_cancel, ctrl);
    }

    char prompt[256];
    snprintf(prompt, sizeof(prompt),
             "Force kill process '%s' (PID %d) with SIGKILL?\n\n"
             "Any unsaved data in that process will be lost immediately.",
             ctrl->selected_proc_name[0] ? ctrl->selected_proc_name : "process",
             (int)ctrl->selected_pid);
    XmString msg = XmStringCreateLocalized(prompt);
    XtVaSetValues(ctrl->kill_confirm_dialog, XmNmessageString, msg, NULL);
    XmStringFree(msg);
    XtManageChild(ctrl->kill_confirm_dialog);
    tasks_ctrl_publish_state(ctrl);
}

static void on_renice_apply(Widget widget, XtPointer client, XtPointer call)
{
    (void)widget;
    (void)call;
    TasksController *ctrl = (TasksController *)client;
    if (!ctrl || !ctrl->ui || !ctrl->renice_scale) return;
    int val = 0;
    XmScaleGetValue(ctrl->renice_scale, &val);
    if (ctrl->renice_dialog) XtUnmanageChild(ctrl->renice_dialog);
    if (ctrl->selected_pid <= 1) return;

    char err_buf[192] = {0};
    if (tasks_model_renice_process(ctrl->selected_pid, val, err_buf, sizeof(err_buf)) == 0) {
        char ok_msg[192];
        snprintf(ok_msg, sizeof(ok_msg), "Set priority (nice %d) on %s (PID %d).",
                 val, ctrl->selected_proc_name[0] ? ctrl->selected_proc_name : "process",
                 (int)ctrl->selected_pid);
        on_view_refresh(NULL, ctrl, NULL);
        tasks_ui_update_status(ctrl->ui, ok_msg);
    } else {
        tasks_ui_update_status(ctrl->ui, err_buf[0] ? err_buf : "Renice failed.");
    }
}

static void on_renice_cancel(Widget widget, XtPointer client, XtPointer call)
{
    (void)widget;
    (void)call;
    TasksController *ctrl = (TasksController *)client;
    if (ctrl && ctrl->renice_dialog) XtUnmanageChild(ctrl->renice_dialog);
}

static void on_process_renice_clicked(Widget widget, XtPointer client, XtPointer call)
{
    (void)widget;
    (void)call;
    TasksController *ctrl = (TasksController *)client;
    if (!ctrl || !ctrl->ui) return;
    if (ctrl->selected_pid <= 1) {
        tasks_ui_update_status(ctrl->ui, "Select a process row to adjust priority.");
        return;
    }

    if (!ctrl->renice_dialog) {
        Widget dlg = XmCreateFormDialog(tasks_ui_get_toplevel(ctrl->ui), "reniceDialog", NULL, 0);
        XmString title = XmStringCreateLocalized("Set Process Priority (Nice)");
        XtVaSetValues(dlg,
                      XmNdialogTitle, title,
                      XmNautoUnmanage, False,
                      XmNmarginWidth, 12,
                      XmNmarginHeight, 12,
                      XmNwidth, 360,
                      NULL);
        XmStringFree(title);

        XmString scale_lbl = XmStringCreateLocalized("Nice value (-20 High Priority .. +19 Idle):");
        ctrl->renice_scale = XtVaCreateManagedWidget(
            "reniceScale",
            xmScaleWidgetClass, dlg,
            XmNtitleString, scale_lbl,
            XmNorientation, XmHORIZONTAL,
            XmNminimum, -20,
            XmNmaximum, 19,
            XmNshowValue, True,
            XmNtopAttachment, XmATTACH_FORM,
            XmNleftAttachment, XmATTACH_FORM,
            XmNrightAttachment, XmATTACH_FORM,
            NULL);
        XmStringFree(scale_lbl);

        XmString cancel_s = XmStringCreateLocalized("Cancel");
        Widget cancel_btn = XtVaCreateManagedWidget(
            "reniceCancelBtn",
            xmPushButtonGadgetClass, dlg,
            XmNlabelString, cancel_s,
            XmNtopAttachment, XmATTACH_WIDGET,
            XmNtopWidget, ctrl->renice_scale,
            XmNtopOffset, 12,
            XmNrightAttachment, XmATTACH_FORM,
            XmNbottomAttachment, XmATTACH_FORM,
            XmNmarginWidth, 10,
            NULL);
        XmStringFree(cancel_s);
        XtAddCallback(cancel_btn, XmNactivateCallback, on_renice_cancel, ctrl);

        XmString apply_s = XmStringCreateLocalized("Apply");
        Widget apply_btn = XtVaCreateManagedWidget(
            "reniceApplyBtn",
            xmPushButtonGadgetClass, dlg,
            XmNlabelString, apply_s,
            XmNtopAttachment, XmATTACH_WIDGET,
            XmNtopWidget, ctrl->renice_scale,
            XmNtopOffset, 12,
            XmNrightAttachment, XmATTACH_WIDGET,
            XmNrightWidget, cancel_btn,
            XmNrightOffset, 8,
            XmNbottomAttachment, XmATTACH_FORM,
            XmNmarginWidth, 12,
            NULL);
        XmStringFree(apply_s);
        XtAddCallback(apply_btn, XmNactivateCallback, on_renice_apply, ctrl);

        ctrl->renice_dialog = dlg;
    }

    int cur_nice = ctrl->selected_proc_nice;
    if (cur_nice < -20) cur_nice = -20;
    if (cur_nice > 19) cur_nice = 19;
    XmScaleSetValue(ctrl->renice_scale, cur_nice);
    XtManageChild(ctrl->renice_dialog);
}

void tasks_ctrl_request_service_action(TasksController *ctrl, const char *service_name, const char *action)
{
    if (!ctrl || !ctrl->ui || !service_name || !service_name[0] || !action || !action[0]) return;
    char svc_copy[128];
    snprintf(svc_copy, sizeof(svc_copy), "%s", service_name);
    char err_buf[256] = {0};
    if (tasks_model_control_service(svc_copy, action, err_buf, sizeof(err_buf)) == 0) {
        char msg[256];
        snprintf(msg, sizeof(msg), "Service '%s': %s completed.", svc_copy, action);
        tasks_ctrl_refresh_services(ctrl);
        tasks_ui_update_status(ctrl->ui, msg);
    } else {
        tasks_ui_update_status(ctrl->ui, err_buf[0] ? err_buf : "Service action failed.");
    }
}

static void on_toplevel_property_notify(Widget widget, XtPointer client, XEvent *event, Boolean *cont)
{
    (void)cont;
    if (!event || event->type != PropertyNotify || event->xproperty.state != PropertyNewValue) return;
    TasksController *ctrl = (TasksController *)client;
    if (!ctrl || !ctrl->ui || !widget) return;
    Display *dpy = XtDisplay(widget);
    if (ctrl->ipc_atom == None) {
        ctrl->ipc_atom = XInternAtom(dpy, "_CK_TASKS_IPC", False);
    }
    if (event->xproperty.atom != ctrl->ipc_atom) return;

    Atom actual_type = None;
    int actual_format = 0;
    unsigned long nitems = 0, bytes_after = 0;
    unsigned char *prop = NULL;
    if (XGetWindowProperty(dpy, XtWindow(widget), ctrl->ipc_atom, 0, 256, True,
                           AnyPropertyType, &actual_type, &actual_format,
                           &nitems, &bytes_after, &prop) != Success || !prop) {
        return;
    }

    char cmd[256];
    size_t copy_len = nitems < sizeof(cmd) - 1 ? (size_t)nitems : sizeof(cmd) - 1;
    memcpy(cmd, prop, copy_len);
    cmd[copy_len] = '\0';
    XFree(prop);

    if (strncmp(cmd, "SET_TAB ", 8) == 0) {
        int t = atoi(cmd + 8);
        if (t >= 1 && t <= 6) {
            tasks_ui_set_current_tab(ctrl->ui, (TasksTab)t);
        }
    } else if (strncmp(cmd, "SELECT_PID ", 11) == 0) {
        pid_t pid = (pid_t)atoi(cmd + 11);
        on_view_refresh(NULL, ctrl, NULL);
        int found = -1;
        for (int i = 0; i < ctrl->process_count; ++i) {
            if (ctrl->process_entries[i].pid == pid) {
                found = i;
                break;
            }
        }
        if (found < 0 && ctrl->filter_by_user) {
            tasks_ctrl_apply_filter_state(ctrl, False);
            on_view_refresh(NULL, ctrl, NULL);
            for (int i = 0; i < ctrl->process_count; ++i) {
                if (ctrl->process_entries[i].pid == pid) {
                    found = i;
                    break;
                }
            }
        }
        if (found >= 0) {
            tasks_ctrl_set_selected_process_index(ctrl, found);
            tasks_ctrl_sync_process_selection(ctrl);
            tasks_ctrl_publish_state(ctrl);
        }
    } else if (strcmp(cmd, "END_SELECTED") == 0) {
        tasks_ctrl_do_signal_selected(ctrl, SIGTERM);
    } else if (strcmp(cmd, "OPEN_KILL_DIALOG") == 0) {
        on_process_kill_clicked(NULL, ctrl, NULL);
    } else if (strcmp(cmd, "CONFIRM_KILL_DIALOG") == 0) {
        on_kill_confirm_ok(ctrl->kill_confirm_dialog, ctrl, NULL);
    } else if (strcmp(cmd, "FORCE_KILL_SELECTED") == 0) {
        tasks_ctrl_do_signal_selected(ctrl, SIGKILL);
    } else if (strncmp(cmd, "RENICE_SELECTED ", 16) == 0) {
        int nv = atoi(cmd + 16);
        if (ctrl->selected_pid > 1) {
            char err_buf[192] = {0};
            if (tasks_model_renice_process(ctrl->selected_pid, nv, err_buf, sizeof(err_buf)) == 0) {
                on_view_refresh(NULL, ctrl, NULL);
                tasks_ui_update_status(ctrl->ui, "Priority updated.");
            } else {
                tasks_ui_update_status(ctrl->ui, err_buf);
            }
        }
    } else if (strncmp(cmd, "SET_PERF_MODE ", 14) == 0) {
        Boolean per_core = (strcasecmp(cmd + 14, "percore") == 0 || strcmp(cmd + 14, "1") == 0);
        tasks_ui_set_perf_mode(ctrl->ui, per_core);
    } else if (strncmp(cmd, "SHOW_DISABLED_SERVICES ", 23) == 0) {
        Boolean show = atoi(cmd + 23) != 0 ? True : False;
        if (ctrl->ui->services_show_disabled_toggle) {
            XmToggleButtonGadgetSetState(ctrl->ui->services_show_disabled_toggle, show, True);
        } else {
            tasks_ctrl_set_show_disabled_services(ctrl, show);
        }
        tasks_ctrl_publish_state(ctrl);
    } else if (strncmp(cmd, "SELECT_SERVICE ", 15) == 0) {
        tasks_ctrl_refresh_services(ctrl);
        tasks_ui_select_service_by_name(ctrl->ui, cmd + 15);
        tasks_ctrl_publish_state(ctrl);
    } else if (strncmp(cmd, "SERVICE_ACTION ", 15) == 0) {
        if (ctrl->ui->services_selected_name[0]) {
            tasks_ctrl_request_service_action(ctrl, ctrl->ui->services_selected_name, cmd + 15);
        }
    } else if (strcmp(cmd, "REFRESH") == 0) {
        on_view_refresh(NULL, ctrl, NULL);
    }
}

static void tasks_ctrl_refresh_users(TasksController *ctrl)
{
    if (!ctrl || !ctrl->ui) return;
    if (ctrl->ui->users_updates_paused) return;
    TasksUserEntry *entries = NULL;
    int count = 0;
    if (tasks_model_list_users(&entries, &count) != 0) {
        return;
    }
    tasks_model_free_users(ctrl->user_sessions, ctrl->user_session_count);
    ctrl->user_sessions = entries;
    ctrl->user_session_count = count;
    tasks_ui_set_users_table(ctrl->ui, ctrl->user_sessions, ctrl->user_session_count);
}

static void tasks_ctrl_refresh_services(TasksController *ctrl)
{
    if (!ctrl || !ctrl->ui) return;
    if (ctrl->ui->services_updates_paused) return;
    TasksServiceEntry *entries = NULL;
    int count = 0;
    TasksInitInfo init_info;
    if (tasks_model_list_services(&entries, &count, &init_info, ctrl->show_disabled_services ? 1 : 0) != 0) {
        return;
    }
    tasks_model_free_services(ctrl->service_entries, ctrl->service_count);
    ctrl->service_entries = entries;
    ctrl->service_count = count;
    ctrl->service_init_info = init_info;

    if (!ctrl->show_disabled_services && ctrl->service_init_info.init_name[0] &&
        strcmp(ctrl->service_init_info.init_name, "systemd") == 0) {
        int keep = 0;
        for (int i = 0; i < ctrl->service_count; ++i) {
            if (strcmp(ctrl->service_entries[i].state, "disabled") == 0) {
                continue;
            }
            if (keep != i) {
                ctrl->service_entries[keep] = ctrl->service_entries[i];
            }
            keep++;
        }
        ctrl->service_count = keep;
    }
    tasks_ui_set_services_table(ctrl->ui, ctrl->service_entries, ctrl->service_count, &ctrl->service_init_info);
}

static void on_apps_close(Widget widget, XtPointer client, XtPointer call)
{
    (void)widget;
    (void)call;
    TasksController *ctrl = client;
    if (!ctrl || !ctrl->ui) return;
    int index = ctrl->selected_application;
    if (index < 0 || index >= ctrl->applications_count || !ctrl->applications) {
        tasks_ui_update_status(ctrl->ui, "Select an application row to close.");
        return;
    }
    Window window = ctrl->applications[index].window;
    Display *dpy = XtDisplay(tasks_ui_get_toplevel(ctrl->ui));
    Atom wm_delete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    Atom wm_protocols = XInternAtom(dpy, "WM_PROTOCOLS", False);
    if (wm_delete != None) {
        XEvent event;
        memset(&event, 0, sizeof(event));
        event.xclient.type = ClientMessage;
        event.xclient.window = window;
        event.xclient.message_type = wm_protocols;
        event.xclient.format = 32;
        event.xclient.data.l[0] = (long)wm_delete;
        event.xclient.data.l[1] = CurrentTime;
        XSendEvent(dpy, window, False, NoEventMask, &event);
        XFlush(dpy);
        tasks_ui_update_status(ctrl->ui, "Sent close request to window.");
    }
}

static void on_refresh_timer(XtPointer client_data, XtIntervalId *id)
{
    (void)id;
    TasksController *ctrl = client_data;
    if (!ctrl) return;
    ctrl->refresh_timer = 0;
    on_view_refresh(NULL, ctrl, NULL);
    tasks_ctrl_schedule_refresh(ctrl);
}

static void tasks_ctrl_schedule_refresh(TasksController *ctrl)
{
    if (!ctrl) return;
    XtAppContext app = tasks_ui_get_app_context(ctrl->ui);
    if (!app) return;
    if (ctrl->refresh_timer) {
        XtRemoveTimeOut(ctrl->refresh_timer);
        ctrl->refresh_timer = 0;
    }
    int interval = ctrl->refresh_interval_ms;
    if (interval <= 0) interval = 2000;
    ctrl->refresh_timer = XtAppAddTimeOut(app, (unsigned long)interval, on_refresh_timer, ctrl);
}

static void tasks_ctrl_update_virtual_scrollbar(TasksController *ctrl)
{
    if (!ctrl || !ctrl->ui || !ctrl->ui->process_scrollbar) return;
    Widget scrollbar = ctrl->ui->process_scrollbar;
    int total = ctrl->process_count;
    int page = tasks_ui_get_process_row_page_size();
    if (page <= 0) page = 1;
    int slider_size = total > 0 ? (total < page ? total : page) : 1;
    int max_start = total > page ? total - page : 0;
    if (max_start < 0) max_start = 0;
    int maximum = max_start + slider_size;
    int max_value = maximum - slider_size;
    if (max_value < 0) max_value = 0;
    int value = ctrl->virtual_row_start;
    if (value < 0) value = 0;
    if (value > max_value) value = max_value;
    XtVaSetValues(scrollbar,
                  XmNminimum, 0,
                  XmNmaximum, maximum,
                  NULL);
    XmScrollBarSetValues(scrollbar, value, slider_size, 1, page, False);
}

static void tasks_ctrl_set_virtual_window(TasksController *ctrl, int start)
{
    if (!ctrl) return;
    int page = tasks_ui_get_process_row_page_size();
    if (page <= 0) page = 1;
    int total = ctrl->process_count;
    int max_start = total > page ? total - page : 0;
    if (max_start < 0) max_start = 0;
    if (start < 0) start = 0;
    if (start > max_start) start = max_start;
    ctrl->virtual_row_start = start;
    tasks_ui_set_process_row_window(start);
    tasks_ctrl_update_virtual_scrollbar(ctrl);
}

void tasks_ctrl_handle_viewport_change(TasksController *ctrl)
{
    if (!ctrl) return;
    tasks_ctrl_set_virtual_window(ctrl, ctrl->virtual_row_start);
}

void tasks_ctrl_set_selected_application(TasksController *ctrl, int index)
{
    if (!ctrl) return;
    if (index < 0 || index >= ctrl->applications_count) {
        ctrl->selected_application = -1;
        return;
    }
    ctrl->selected_application = index;
}

static void on_process_scroll(Widget widget, XtPointer client, XtPointer call)
{
    (void)widget;
    TasksController *ctrl = client;
    if (!ctrl || !call) return;
    XmScrollBarCallbackStruct *cb = (XmScrollBarCallbackStruct *)call;
    tasks_ctrl_set_virtual_window(ctrl, cb->value);
}

static int tasks_ctrl_filter_processes(TasksController *ctrl, TasksProcessEntry *entries, int count)
{
    if (!ctrl || !entries || count <= 0) return 0;
    uid_t uid = getuid();
    struct passwd *pw = getpwuid(uid);
    char uid_buffer[16];
    snprintf(uid_buffer, sizeof(uid_buffer), "%d", (int)uid);

    const char *user_name = (pw && pw->pw_name) ? pw->pw_name : "";
    int write_index = 0;
    for (int i = 0; i < count; ++i) {
        const char *entry_user = entries[i].user;
        if (ctrl->filter_by_user) {
            if (!entry_user || entry_user[0] == '\0') continue;
            if (!((user_name[0] && strcmp(entry_user, user_name) == 0) ||
                  strcmp(entry_user, uid_buffer) == 0)) {
                continue;
            }
        }
        if (!tasks_ctrl_entry_matches_search(ctrl, &entries[i])) {
            continue;
        }
        if (write_index != i) {
            entries[write_index] = entries[i];
        }
        write_index++;
    }
    return write_index;
}

static int contains_ignore_case(const char *text, const char *pattern)
{
    if (!text || !pattern || !pattern[0]) return 0;
    size_t pattern_len = strlen(pattern);
    for (const char *base = text; *base; ++base) {
        size_t i = 0;
        for (; i < pattern_len; ++i) {
            char tc = base[i];
            char pc = pattern[i];
            if (tc == '\0') break;
            if (tolower((unsigned char)tc) != tolower((unsigned char)pc)) break;
        }
        if (i == pattern_len) return 1;
    }
    return 0;
}

static int tasks_ctrl_entry_matches_search(TasksController *ctrl, const TasksProcessEntry *entry)
{
    if (!ctrl || !entry) return 1;
    if (!ctrl->search_text[0]) return 1;
    char pid_string[16];
    snprintf(pid_string, sizeof(pid_string), "%d", (int)entry->pid);
    return contains_ignore_case(entry->name, ctrl->search_text) ||
           contains_ignore_case(entry->user, ctrl->search_text) ||
           contains_ignore_case(pid_string, ctrl->search_text);
}

static void tasks_ctrl_set_search_text(TasksController *ctrl, const char *text)
{
    if (!ctrl) return;
    if (!text) text = "";
    size_t len = strlen(text);
    if (len >= sizeof(ctrl->search_text)) {
        len = sizeof(ctrl->search_text) - 1;
    }
    memcpy(ctrl->search_text, text, len);
    ctrl->search_text[len] = '\0';
}

static void tasks_ctrl_apply_filter_state(TasksController *ctrl, Boolean state)
{
    if (!ctrl) return;
    ctrl->filter_by_user = state;
    if (ctrl->ui->process_filter_toggle) {
        XmToggleButtonGadgetSetState(ctrl->ui->process_filter_toggle, state, False);
    }
    if (ctrl->ui->menu_options_filter_by_user) {
        XmToggleButtonGadgetSetState(ctrl->ui->menu_options_filter_by_user, state, False);
    }
}

TasksController *tasks_ctrl_create(TasksUi *ui, SessionData *session_data)
{
    if (!ui) return NULL;
    TasksController *ctrl = (TasksController *)calloc(1, sizeof(TasksController));
    if (!ctrl) return NULL;
    ctrl->ui = ui;
    ui->controller = ctrl;
    ctrl->session = session_data;
    ctrl->refresh_interval_ms = 2000;
    ctrl->virtual_row_start = 0;
    ctrl->selected_application = -1;
    ctrl->selected_pid = -1;
    ctrl->process_total_count = 0;
    ctrl->user_sessions = NULL;
    ctrl->user_session_count = 0;
    ctrl->service_entries = NULL;
    ctrl->service_count = 0;
    memset(&ctrl->service_init_info, 0, sizeof(ctrl->service_init_info));
    ctrl->show_disabled_services = False;

    XtAddCallback(ui->menu_file_exit, XmNactivateCallback, on_file_exit, ctrl);
    XtAddCallback(ui->menu_file_connect, XmNactivateCallback, on_file_connect, ctrl);
    XtAddCallback(ui->menu_file_new_window, XmNactivateCallback, on_file_new_window, ctrl);
    XtAddCallback(ui->menu_view_refresh, XmNactivateCallback, on_view_refresh, ctrl);
    XtAddCallback(ui->menu_view_processes, XmNactivateCallback, on_view_show_tab, ctrl);
    XtAddCallback(ui->menu_view_performance, XmNactivateCallback, on_view_show_tab, ctrl);
    XtAddCallback(ui->menu_view_networking, XmNactivateCallback, on_view_show_tab, ctrl);

    XtAddCallback(ui->menu_options_always_on_top, XmNvalueChangedCallback, on_options_always_on_top, ctrl);
    XtAddCallback(ui->menu_options_update_1s, XmNactivateCallback, on_options_update, ctrl);
    XtAddCallback(ui->menu_options_update_2s, XmNactivateCallback, on_options_update, ctrl);
    XtAddCallback(ui->menu_options_update_5s, XmNactivateCallback, on_options_update, ctrl);
    XtAddCallback(ui->menu_options_filter_by_user, XmNvalueChangedCallback, on_options_filter_by_user, ctrl);
    if (ui->process_filter_toggle) {
        XtAddCallback(ui->process_filter_toggle, XmNvalueChangedCallback, on_process_filter_toggle, ctrl);
    }
    if (ui->process_search_field) {
        XtAddCallback(ui->process_search_field, XmNvalueChangedCallback, on_process_search_changed, ctrl);
    }
    if (ui->process_scrollbar) {
        XtAddCallback(ui->process_scrollbar, XmNvalueChangedCallback, on_process_scroll, ctrl);
        XtAddCallback(ui->process_scrollbar, XmNdragCallback, on_process_scroll, ctrl);
    }
    if (ui->process_end_button) {
        XtAddCallback(ui->process_end_button, XmNactivateCallback, on_process_end_clicked, ctrl);
    }
    if (ui->process_kill_button) {
        XtAddCallback(ui->process_kill_button, XmNactivateCallback, on_process_kill_clicked, ctrl);
    }
    if (ui->process_renice_button) {
        XtAddCallback(ui->process_renice_button, XmNactivateCallback, on_process_renice_clicked, ctrl);
    }
    XtAddEventHandler(tasks_ui_get_toplevel(ui), PropertyChangeMask, False,
                      on_toplevel_property_notify, ctrl);

    XtAddCallback(ui->menu_help_help, XmNactivateCallback, on_help_view, ctrl);
    XtAddCallback(ui->menu_help_about, XmNactivateCallback, on_about, ctrl);
    if (ui->apps_search_field) {
        XtAddCallback(ui->apps_search_field, XmNvalueChangedCallback, on_apps_search_changed, ctrl);
    }
    if (ui->apps_close_button) {
        XtAddCallback(ui->apps_close_button, XmNactivateCallback, on_apps_close, ctrl);
    }

    XtVaSetValues(ui->menu_view_processes, XmNuserData, (XtPointer)(intptr_t)TASKS_TAB_PROCESSES, NULL);
    XtVaSetValues(ui->menu_view_performance, XmNuserData, (XtPointer)(intptr_t)TASKS_TAB_PERFORMANCE, NULL);
    XtVaSetValues(ui->menu_view_networking, XmNuserData, (XtPointer)(intptr_t)TASKS_TAB_NETWORKING, NULL);
    XtVaSetValues(ui->menu_options_update_1s, XmNuserData, (XtPointer)(intptr_t)1000, NULL);
    XtVaSetValues(ui->menu_options_update_2s, XmNuserData, (XtPointer)(intptr_t)2000, NULL);
    XtVaSetValues(ui->menu_options_update_5s, XmNuserData, (XtPointer)(intptr_t)5000, NULL);

    tasks_ctrl_apply_filter_state(ctrl, True);
    on_view_refresh(NULL, ctrl, NULL);
    tasks_ctrl_schedule_refresh(ctrl);

    return ctrl;
}

void tasks_ctrl_set_show_disabled_services(TasksController *ctrl, Boolean show_disabled)
{
    if (!ctrl) return;
    if (ctrl->show_disabled_services == show_disabled) return;
    ctrl->show_disabled_services = show_disabled;
    tasks_ctrl_refresh_services(ctrl);
}

void tasks_ctrl_destroy(TasksController *ctrl)
{
    if (!ctrl) return;
    if (ctrl->refresh_timer) {
        XtRemoveTimeOut(ctrl->refresh_timer);
        ctrl->refresh_timer = 0;
    }
    if (ctrl->about_shell && XtIsWidget(ctrl->about_shell)) {
        XtDestroyWidget(ctrl->about_shell);
    }
    tasks_model_free_processes(ctrl->process_entries, ctrl->process_count);
    tasks_model_free_users(ctrl->user_sessions, ctrl->user_session_count);
    tasks_model_free_services(ctrl->service_entries, ctrl->service_count);
    tasks_model_free_net_interfaces(ctrl->net_entries, ctrl->net_count);
    free(ctrl->applications);
    if (ctrl->ui) {
        ctrl->ui->controller = NULL;
    }
    free(ctrl);
}
