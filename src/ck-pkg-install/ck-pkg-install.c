/*
 * ck-pkg-install.c - Native CK Core Motif ABI 9 On-Demand Application Installer
 *
 * Launched automatically when a user double-clicks an uninstalled-but-available
 * Application Manager icon (rendered grayscale with a downward blue arrow badge),
 * driving APT, DNF, YUM, Pacman, Zypper, APK, or FreeBSD pkg via Polkit
 * (`pkexec` + `ck-polkit-agent`), refreshing `dtappintegrate --xdg`, and
 * optionally launching the newly installed application.
 */

#define _GNU_SOURCE
#include "ck-pkg-backend.h"
#include "../shared/about_dialog.h"

#include <X11/Intrinsic.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/xpm.h>

#include <Xm/CascadeBG.h>
#include <Xm/Form.h>
#include <Xm/Frame.h>
#include <Xm/Label.h>
#include <Xm/MainW.h>
#include <Xm/Protocols.h>
#include <Xm/PushB.h>
#include <Xm/PushBG.h>
#include <Xm/RowColumn.h>
#include <Xm/SeparatoG.h>
#include <Xm/Text.h>

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

/* 32x32 CDE 3D package icon with downward royal-blue download arrow badge */
static const char *const k_pkg_install_xpm[] = {
    "32 32 10 1",
    "  c None",
    ". c #212121",
    "+ c #5a5a5a",
    "@ c #9e968e",
    "# c #c8bfb6",
    "$ c #ede6de",
    "% c #0d2b6b",
    "& c #1e6de0",
    "* c #4da0ff",
    "= c #ffffff",
    "                                ",
    "        ................        ",
    "       .$$$$$$$$$$$$$$$$.       ",
    "      .$##############$$#.      ",
    "     .$################$$#.     ",
    "    .$$$$$$$$$$$$$$$$$$$$$$.    ",
    "    .$#########..#########+.    ",
    "    .$#########..#########+.    ",
    "    .$#########..#########+.    ",
    "    .$#########..#########+.    ",
    "    .$####################+.    ",
    "    .$####################+.    ",
    "    .$####################+.    ",
    "    .$############%%%%%%%%%.    ",
    "    .$###########%=========%    ",
    "    .$##########%=***&&&***=%   ",
    "    .$##########%=**&&&&&**=%   ",
    "    .$##########%=***&&&***=%   ",
    "    .$##########%=***&&&***=%   ",
    "    .$##########%=*&&&&&&&*=%   ",
    "    .$##########%=&&&&&&&&&=%   ",
    "    .$##########%=**&&&&&**=%   ",
    "    .+++++++++++%=***&&&***=%   ",
    "     ............%=***&***=%    ",
    "                 %=*******=%    ",
    "                  %=======%     ",
    "                   %%%%%%%      ",
    "                                ",
    "                                ",
    "                                ",
    "                                ",
    "                                "
};

typedef struct {
    XtAppContext app_ctx;
    Display     *dpy;
    Widget       toplevel;
    Widget       log_text;
    Widget       status_lbl;
    Widget       btn_install_launch;
    Widget       btn_install_only;
    Widget       btn_cancel;

    char         pkg_spec[256];
    char         app_label[256];
    char         exec_cmd[512];
    CkPkgInfo    info;

    pid_t        child_pid;
    int          child_fd;
    XtInputId    input_id;
    XtIntervalId poll_timer;
    bool         launch_after;
    bool         succeeded;
    bool         auto_install;
} InstallerApp;

static InstallerApp g_inst = {0};

static void append_log(const char *txt) {
    if (!g_inst.log_text || !txt || !txt[0]) return;
    XmTextPosition end = XmTextGetLastPosition(g_inst.log_text);
    XmTextInsert(g_inst.log_text, end, (char *)txt);
    XmTextShowPosition(g_inst.log_text, XmTextGetLastPosition(g_inst.log_text));
}

static void set_status(const char *msg) {
    if (!g_inst.status_lbl || !msg) return;
    XmString xs = XmStringCreateLocalized((char *)msg);
    XtVaSetValues(g_inst.status_lbl, XmNlabelString, xs, NULL);
    XmStringFree(xs);
}

static void refresh_desktop_appmanager(void) {
    const char *candidates[] = {
        "/usr/dt/bin/dtappintegrate-xdg",
        "/usr/dt/bin/dtappintegrate",
        NULL
    };
    for (int i = 0; candidates[i]; ++i) {
        if (access(candidates[i], X_OK) == 0) {
            pid_t pid = fork();
            if (pid == 0) {
                execl(candidates[i], candidates[i], "--xdg", (char *)NULL);
                _exit(127);
            } else if (pid > 0) {
                int st = 0;
                (void)waitpid(pid, &st, 0);
            }
            break;
        }
    }
    if (access("/usr/dt/bin/dtappgather", X_OK) == 0) {
        pid_t pid = fork();
        if (pid == 0) {
            execl("/usr/dt/bin/dtappgather", "dtappgather", "-r", (char *)NULL);
            _exit(127);
        } else if (pid > 0) {
            int st = 0;
            (void)waitpid(pid, &st, 0);
        }
    }
    if (access("/usr/dt/bin/dtaction", X_OK) == 0) {
        pid_t pid = fork();
        if (pid == 0) {
            setsid();
            execl("/usr/dt/bin/dtaction", "dtaction", "ReloadActions", (char *)NULL);
            _exit(127);
        }
    }
}

static void spawn_detached_exec(const char *cmd) {
    if (!cmd || !cmd[0]) return;
    pid_t pid = fork();
    if (pid < 0) return;
    if (pid == 0) {
        setsid();
        pid_t gpid = fork();
        if (gpid != 0) _exit(0);
        const char *home = getenv("HOME");
        if (home && home[0] && chdir(home) != 0) {
            /* ignore */
        }
        execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
        _exit(127);
    }
    (void)waitpid(pid, NULL, 0);
}

static void finish_child_process(int status) {
    if (g_inst.input_id) {
        XtRemoveInput(g_inst.input_id);
        g_inst.input_id = 0;
    }
    if (g_inst.poll_timer) {
        XtRemoveTimeOut(g_inst.poll_timer);
        g_inst.poll_timer = 0;
    }
    if (g_inst.child_fd >= 0) {
        char drain[1024];
        ssize_t n;
        while ((n = read(g_inst.child_fd, drain, sizeof(drain) - 1)) > 0) {
            drain[n] = '\0';
            append_log(drain);
        }
        close(g_inst.child_fd);
        g_inst.child_fd = -1;
    }
    g_inst.child_pid = 0;

    int exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    if (exit_code == 0) {
        g_inst.succeeded = true;
        append_log("\n=== Installation succeeded. Updating CDE Application Manager... ===\n");
        set_status("Updating Application Manager icons...");
        XSync(g_inst.dpy, False);
        refresh_desktop_appmanager();

        XmString close_xs = XmStringCreateLocalized("Close");
        XtVaSetValues(g_inst.btn_cancel, XmNlabelString, close_xs, NULL);
        XmStringFree(close_xs);

        if (g_inst.launch_after && g_inst.exec_cmd[0]) {
            set_status("Installed successfully. Launching application...");
            spawn_detached_exec(g_inst.exec_cmd);
            XtAppSetExitFlag(g_inst.app_ctx);
            return;
        }

        if (g_inst.exec_cmd[0]) {
            XmString launch_xs = XmStringCreateLocalized("Launch Application");
            XtVaSetValues(g_inst.btn_install_launch, XmNlabelString, launch_xs, NULL);
            XmStringFree(launch_xs);
            XtSetSensitive(g_inst.btn_install_launch, True);
        }
        set_status("Package installed successfully.");
    } else if (exit_code == 126 || exit_code == 127) {
        append_log("\n=== Authentication canceled or privilege helper unavailable. ===\n");
        set_status("Authentication canceled or failed.");
        XtSetSensitive(g_inst.btn_install_launch, True);
        XtSetSensitive(g_inst.btn_install_only, True);
        XmString cancel_xs = XmStringCreateLocalized("Close");
        XtVaSetValues(g_inst.btn_cancel, XmNlabelString, cancel_xs, NULL);
        XmStringFree(cancel_xs);
    } else {
        char msg[160];
        snprintf(msg, sizeof(msg), "\n=== Installation failed (exit status %d). ===\n", exit_code);
        append_log(msg);
        set_status("Installation failed — inspect log output above.");
        XtSetSensitive(g_inst.btn_install_launch, True);
        XtSetSensitive(g_inst.btn_install_only, True);
        XmString cancel_xs = XmStringCreateLocalized("Close");
        XtVaSetValues(g_inst.btn_cancel, XmNlabelString, cancel_xs, NULL);
        XmStringFree(cancel_xs);
    }
}

static void poll_child_timer_cb(XtPointer client_data, XtIntervalId *id) {
    (void)client_data;
    (void)id;
    g_inst.poll_timer = 0;
    if (g_inst.child_pid <= 0) return;

    int status = 0;
    pid_t wp = waitpid(g_inst.child_pid, &status, WNOHANG);
    if (wp == g_inst.child_pid) {
        finish_child_process(status);
        return;
    }
    g_inst.poll_timer = XtAppAddTimeOut(g_inst.app_ctx, 150, poll_child_timer_cb, NULL);
}

static void on_child_pipe_ready(XtPointer client_data, int *source, XtInputId *id) {
    (void)client_data;
    (void)id;
    char buf[1024];
    ssize_t n = read(*source, buf, sizeof(buf) - 1);
    if (n > 0) {
        buf[n] = '\0';
        append_log(buf);
        return;
    }
    if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
        if (g_inst.input_id) {
            XtRemoveInput(g_inst.input_id);
            g_inst.input_id = 0;
        }
        if (g_inst.child_pid > 0) {
            int status = 0;
            pid_t wp = waitpid(g_inst.child_pid, &status, 0);
            if (wp == g_inst.child_pid) {
                finish_child_process(status);
            }
        }
    }
}

static void begin_installation(bool launch_after) {
    if (g_inst.succeeded) {
        if (g_inst.exec_cmd[0]) {
            spawn_detached_exec(g_inst.exec_cmd);
        }
        XtAppSetExitFlag(g_inst.app_ctx);
        return;
    }
    if (g_inst.child_pid > 0 || !g_inst.info.available) {
        return;
    }

    char arg_storage[CK_PKG_MAX_ARGS][256];
    char *argv_exec[CK_PKG_MAX_ARGS + 1];
    int argc_exec = ck_pkg_build_install_argv(
        g_inst.info.backend, g_inst.info.matched_pkg, (geteuid() == 0),
        arg_storage, argv_exec
    );
    if (argc_exec <= 0) {
        set_status("No supported package manager command available.");
        return;
    }

    int pfd[2];
    if (pipe(pfd) != 0) {
        set_status("Failed to create output pipe.");
        return;
    }

    g_inst.launch_after = launch_after;
    XmTextSetString(g_inst.log_text, "");
    char banner[512];
    snprintf(
        banner, sizeof(banner),
        "=== Installing '%s' via %s ===\n",
        g_inst.info.matched_pkg, ck_pkg_backend_display_name(g_inst.info.backend)
    );
    append_log(banner);
    set_status("Authenticating and installing package...");

    XtSetSensitive(g_inst.btn_install_launch, False);
    XtSetSensitive(g_inst.btn_install_only, False);
    XmString stop_xs = XmStringCreateLocalized("Cancel");
    XtVaSetValues(g_inst.btn_cancel, XmNlabelString, stop_xs, NULL);
    XmStringFree(stop_xs);

    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        set_status("Failed to fork installer process.");
        XtSetSensitive(g_inst.btn_install_launch, True);
        XtSetSensitive(g_inst.btn_install_only, True);
        return;
    }
    if (pid == 0) {
        setsid();
        close(pfd[0]);
        dup2(pfd[1], STDOUT_FILENO);
        dup2(pfd[1], STDERR_FILENO);
        close(pfd[1]);
        execvp(argv_exec[0], argv_exec);
        perror("execvp");
        _exit(127);
    }

    close(pfd[1]);
    int flags = fcntl(pfd[0], F_GETFL, 0);
    if (flags >= 0) fcntl(pfd[0], F_SETFL, flags | O_NONBLOCK);

    g_inst.child_pid = pid;
    g_inst.child_fd = pfd[0];
    g_inst.input_id = XtAppAddInput(
        g_inst.app_ctx, pfd[0], (XtPointer)XtInputReadMask, on_child_pipe_ready, NULL
    );
    g_inst.poll_timer = XtAppAddTimeOut(g_inst.app_ctx, 150, poll_child_timer_cb, NULL);
}

static void on_install_launch_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w;
    (void)client_data;
    (void)call_data;
    begin_installation(true);
}

static void on_install_only_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w;
    (void)client_data;
    (void)call_data;
    begin_installation(false);
}

static void on_cancel_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w;
    (void)client_data;
    (void)call_data;
    if (g_inst.child_pid > 0) {
        kill(-g_inst.child_pid, SIGTERM);
        kill(g_inst.child_pid, SIGTERM);
    }
    XtAppSetExitFlag(g_inst.app_ctx);
}

static void on_about_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w;
    (void)client_data;
    (void)call_data;
    static Widget about_shell = NULL;
    if (about_shell) {
        XtPopup(about_shell, XtGrabNone);
        XRaiseWindow(XtDisplay(about_shell), XtWindow(about_shell));
        return;
    }
    Widget nb = about_dialog_build(g_inst.toplevel, "aboutPkgInstall", "About Package Installer", &about_shell);
    if (nb) {
        about_add_standard_pages(
            nb, 1, "Installer", "Package Installer (ck-pkg-install)",
            "On-demand CK Core CDE package installer supporting APT, DNF, YUM,\n"
            "Pacman, Zypper, APK, and FreeBSD pkg via Polkit authentication.",
            True
        );
        XtPopup(about_shell, XtGrabNone);
    }
}

static void auto_install_timer_cb(XtPointer client_data, XtIntervalId *id) {
    (void)client_data;
    (void)id;
    begin_installation(g_inst.exec_cmd[0] != '\0');
}

int main(int argc, char **argv) {
    g_inst.child_fd = -1;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--check") == 0 && i + 1 < argc) {
            CkPkgBackend be = ck_pkg_detect_backend();
            CkPkgInfo info;
            if (ck_pkg_resolve_candidates(be, argv[i + 1], &info) && info.available) {
                printf("AVAILABLE\t%s\t%s\t%s\n",
                       ck_pkg_backend_slug(be), info.matched_pkg,
                       info.version[0] ? info.version : "-");
                return 0;
            }
            printf("UNAVAILABLE\n");
            return 1;
        }
        if (strcmp(argv[i], "--pkg") == 0 && i + 1 < argc) {
            snprintf(g_inst.pkg_spec, sizeof(g_inst.pkg_spec), "%s", argv[++i]);
        } else if (strcmp(argv[i], "--label") == 0 && i + 1 < argc) {
            snprintf(g_inst.app_label, sizeof(g_inst.app_label), "%s", argv[++i]);
        } else if (strcmp(argv[i], "--exec") == 0 && i + 1 < argc) {
            snprintf(g_inst.exec_cmd, sizeof(g_inst.exec_cmd), "%s", argv[++i]);
        } else if (strcmp(argv[i], "--auto-install") == 0) {
            g_inst.auto_install = true;
        }
    }

    if (!g_inst.pkg_spec[0]) {
        fprintf(stderr, "Usage: %s --pkg <pkg[,alt...]> [--label <Name>] [--exec <cmd>] | --check <pkg>\n", argv[0]);
        return 2;
    }

    /* Fast path: if the binary was installed externally since last index scan, refresh & launch! */
    if (g_inst.exec_cmd[0] && ck_pkg_which_prog(g_inst.exec_cmd, NULL, 0)) {
        refresh_desktop_appmanager();
        spawn_detached_exec(g_inst.exec_cmd);
        return 0;
    }

    CkPkgBackend be = ck_pkg_detect_backend();
    (void)ck_pkg_resolve_candidates(be, g_inst.pkg_spec, &g_inst.info);
    if (!g_inst.app_label[0]) {
        snprintf(
            g_inst.app_label, sizeof(g_inst.app_label), "%s",
            g_inst.info.matched_pkg[0] ? g_inst.info.matched_pkg : g_inst.pkg_spec
        );
    }

    XtSetLanguageProc(NULL, NULL, NULL);
    char win_title[320];
    snprintf(win_title, sizeof(win_title), "Install Application - %s", g_inst.app_label);

    g_inst.toplevel = XtVaAppInitialize(
        &g_inst.app_ctx, "CkPkgInstall", NULL, 0, &argc, argv, NULL,
        XmNtitle, win_title,
        XmNiconName, g_inst.app_label,
        XmNminWidth, 520,
        XmNminHeight, 380,
        XmNwidth, 580,
        XmNheight, 420,
        NULL
    );
    g_inst.dpy = XtDisplay(g_inst.toplevel);

    Atom wm_del = XInternAtom(g_inst.dpy, "WM_DELETE_WINDOW", False);
    XmAddWMProtocolCallback(g_inst.toplevel, wm_del, on_cancel_cb, NULL);

    Widget main_win = XmCreateMainWindow(g_inst.toplevel, "mainWin", NULL, 0);
    XtManageChild(main_win);

    Widget menu_bar = XmCreateMenuBar(main_win, "menuBar", NULL, 0);
    XtManageChild(menu_bar);

    Widget file_pd = XmCreatePulldownMenu(menu_bar, "fileMenu", NULL, 0);
    Widget file_cb = XtVaCreateManagedWidget(
        "File", xmCascadeButtonGadgetClass, menu_bar,
        XmNsubMenuId, file_pd, XmNmnemonic, 'F', NULL
    );
    (void)file_cb;
    Widget exit_btn = XtVaCreateManagedWidget("Close", xmPushButtonGadgetClass, file_pd, XmNmnemonic, 'C', NULL);
    XtAddCallback(exit_btn, XmNactivateCallback, on_cancel_cb, NULL);

    Widget help_pd = XmCreatePulldownMenu(menu_bar, "helpMenu", NULL, 0);
    Widget help_cb = XtVaCreateManagedWidget(
        "Help", xmCascadeButtonGadgetClass, menu_bar,
        XmNsubMenuId, help_pd, XmNmnemonic, 'H', NULL
    );
    XtVaSetValues(menu_bar, XmNmenuHelpWidget, help_cb, NULL);
    Widget about_btn = XtVaCreateManagedWidget("About...", xmPushButtonGadgetClass, help_pd, XmNmnemonic, 'A', NULL);
    XtAddCallback(about_btn, XmNactivateCallback, on_about_cb, NULL);

    Widget form = XtVaCreateManagedWidget(
        "workForm", xmFormWidgetClass, main_win,
        XmNmarginWidth, 12,
        XmNmarginHeight, 10,
        NULL
    );
    XtVaSetValues(main_win, XmNmenuBar, menu_bar, XmNworkWindow, form, NULL);

    /* Header row: icon + prompt */
    Pixmap icon_pix = XmUNSPECIFIED_PIXMAP;
    Pixmap icon_mask = None;
    XpmAttributes xattr;
    memset(&xattr, 0, sizeof(xattr));
    xattr.valuemask = XpmCloseness;
    xattr.closeness = 40000;
    if (XpmCreatePixmapFromData(
            g_inst.dpy, DefaultRootWindow(g_inst.dpy),
            (char **)k_pkg_install_xpm, &icon_pix, &icon_mask, &xattr
        ) == XpmSuccess && icon_pix != None) {
        XtVaSetValues(g_inst.toplevel, XmNiconPixmap, icon_pix, XmNiconMask, icon_mask, NULL);
    }

    Widget icon_lbl = XtVaCreateManagedWidget(
        "hdrIcon", xmLabelWidgetClass, form,
        XmNtopAttachment, XmATTACH_FORM,
        XmNleftAttachment, XmATTACH_FORM,
        XmNlabelType, (icon_pix != XmUNSPECIFIED_PIXMAP) ? XmPIXMAP : XmSTRING,
        XmNlabelPixmap, icon_pix,
        NULL
    );

    char hdr_buf[512];
    if (g_inst.info.available) {
        snprintf(
            hdr_buf, sizeof(hdr_buf),
            "%s is not currently installed on this system.\n"
            "Click \"Install & Launch\" to download and install it from your system repository.",
            g_inst.app_label
        );
    } else {
        snprintf(
            hdr_buf, sizeof(hdr_buf),
            "%s (%s) could not be found in the system package repository.",
            g_inst.app_label, g_inst.pkg_spec
        );
    }
    XmString hdr_xs = XmStringCreateLtoR(hdr_buf, XmFONTLIST_DEFAULT_TAG);
    Widget hdr_lbl = XtVaCreateManagedWidget(
        "hdrLabel", xmLabelWidgetClass, form,
        XmNtopAttachment, XmATTACH_FORM,
        XmNleftAttachment, XmATTACH_WIDGET,
        XmNleftWidget, icon_lbl,
        XmNleftOffset, 12,
        XmNrightAttachment, XmATTACH_FORM,
        XmNalignment, XmALIGNMENT_BEGINNING,
        XmNlabelString, hdr_xs,
        NULL
    );
    XmStringFree(hdr_xs);

    /* Package metadata frame */
    Widget meta_frame = XtVaCreateManagedWidget(
        "metaFrame", xmFrameWidgetClass, form,
        XmNshadowType, XmSHADOW_ETCHED_IN,
        XmNtopAttachment, XmATTACH_WIDGET,
        XmNtopWidget, hdr_lbl,
        XmNtopOffset, 10,
        XmNleftAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM,
        NULL
    );

    char meta_buf[768];
    snprintf(
        meta_buf, sizeof(meta_buf),
        "Package:   %s\n"
        "Version:   %s\n"
        "Backend:   %s\n"
        "Summary:   %s",
        g_inst.info.matched_pkg[0] ? g_inst.info.matched_pkg : g_inst.pkg_spec,
        g_inst.info.version[0] ? g_inst.info.version : "(unavailable)",
        ck_pkg_backend_display_name(be),
        g_inst.info.summary[0] ? g_inst.info.summary : g_inst.app_label
    );
    XmString meta_xs = XmStringCreateLtoR(meta_buf, XmFONTLIST_DEFAULT_TAG);
    XtVaCreateManagedWidget(
        "metaLabel", xmLabelWidgetClass, meta_frame,
        XmNalignment, XmALIGNMENT_BEGINNING,
        XmNmarginWidth, 10,
        XmNmarginHeight, 6,
        XmNlabelString, meta_xs,
        NULL
    );
    XmStringFree(meta_xs);

    /* Bottom status bar + button row */
    Widget status_frame = XtVaCreateManagedWidget(
        "statusFrame", xmFrameWidgetClass, form,
        XmNshadowType, XmSHADOW_IN,
        XmNbottomAttachment, XmATTACH_FORM,
        XmNleftAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM,
        NULL
    );
    XmString ready_xs = XmStringCreateLocalized(
        g_inst.info.available
            ? "Ready — authentication handled via Polkit (ck-polkit-agent)."
            : "Package unavailable in configured repositories."
    );
    g_inst.status_lbl = XtVaCreateManagedWidget(
        "statusLabel", xmLabelWidgetClass, status_frame,
        XmNalignment, XmALIGNMENT_BEGINNING,
        XmNmarginWidth, 6,
        XmNmarginHeight, 4,
        XmNlabelString, ready_xs,
        NULL
    );
    XmStringFree(ready_xs);

    Widget btn_row = XtVaCreateManagedWidget(
        "btnRow", xmFormWidgetClass, form,
        XmNbottomAttachment, XmATTACH_WIDGET,
        XmNbottomWidget, status_frame,
        XmNbottomOffset, 8,
        XmNleftAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM,
        NULL
    );

    XmString il_xs = XmStringCreateLocalized(g_inst.exec_cmd[0] ? "Install & Launch" : "Install Package");
    g_inst.btn_install_launch = XtVaCreateManagedWidget(
        "installLaunchBtn", xmPushButtonWidgetClass, btn_row,
        XmNtopAttachment, XmATTACH_FORM,
        XmNbottomAttachment, XmATTACH_FORM,
        XmNleftAttachment, XmATTACH_FORM,
        XmNmarginWidth, 14,
        XmNmarginHeight, 5,
        XmNlabelString, il_xs,
        XmNsensitive, g_inst.info.available ? True : False,
        NULL
    );
    XmStringFree(il_xs);
    XtAddCallback(g_inst.btn_install_launch, XmNactivateCallback, on_install_launch_cb, NULL);

    XmString io_xs = XmStringCreateLocalized("Install Only");
    g_inst.btn_install_only = XtVaCreateManagedWidget(
        "installOnlyBtn", xmPushButtonWidgetClass, btn_row,
        XmNtopAttachment, XmATTACH_FORM,
        XmNbottomAttachment, XmATTACH_FORM,
        XmNleftAttachment, XmATTACH_WIDGET,
        XmNleftWidget, g_inst.btn_install_launch,
        XmNleftOffset, 10,
        XmNmarginWidth, 12,
        XmNmarginHeight, 5,
        XmNlabelString, io_xs,
        XmNsensitive, (g_inst.info.available && g_inst.exec_cmd[0]) ? True : False,
        NULL
    );
    XmStringFree(io_xs);
    XtAddCallback(g_inst.btn_install_only, XmNactivateCallback, on_install_only_cb, NULL);

    XmString cancel_xs = XmStringCreateLocalized("Cancel");
    g_inst.btn_cancel = XtVaCreateManagedWidget(
        "cancelBtn", xmPushButtonWidgetClass, btn_row,
        XmNtopAttachment, XmATTACH_FORM,
        XmNbottomAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM,
        XmNmarginWidth, 16,
        XmNmarginHeight, 5,
        XmNlabelString, cancel_xs,
        NULL
    );
    XmStringFree(cancel_xs);
    XtAddCallback(g_inst.btn_cancel, XmNactivateCallback, on_cancel_cb, NULL);

    Widget sep = XtVaCreateManagedWidget(
        "btnSep", xmSeparatorGadgetClass, form,
        XmNbottomAttachment, XmATTACH_WIDGET,
        XmNbottomWidget, btn_row,
        XmNbottomOffset, 8,
        XmNleftAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM,
        NULL
    );

    /* Scrolled output log between meta_frame and sep */
    Arg tal[12];
    int tac = 0;
    XtSetArg(tal[tac], XmNeditable, False); tac++;
    XtSetArg(tal[tac], XmNeditMode, XmMULTI_LINE_EDIT); tac++;
    XtSetArg(tal[tac], XmNcursorPositionVisible, False); tac++;
    XtSetArg(tal[tac], XmNwordWrap, True); tac++;
    XtSetArg(tal[tac], XmNscrollHorizontal, False); tac++;
    XtSetArg(tal[tac], XmNrows, 8); tac++;
    g_inst.log_text = XmCreateScrolledText(form, "installLog", tal, tac);
    XtVaSetValues(
        XtParent(g_inst.log_text),
        XmNtopAttachment, XmATTACH_WIDGET,
        XmNtopWidget, meta_frame,
        XmNtopOffset, 10,
        XmNbottomAttachment, XmATTACH_WIDGET,
        XmNbottomWidget, sep,
        XmNbottomOffset, 8,
        XmNleftAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM,
        NULL
    );
    XtManageChild(g_inst.log_text);
    XmTextSetString(g_inst.log_text, "Output from the system package manager will appear here.\n");

    XtVaSetValues(form, XmNdefaultButton, g_inst.btn_install_launch, XmNcancelButton, g_inst.btn_cancel, NULL);

    XtRealizeWidget(g_inst.toplevel);
    if (g_inst.auto_install && g_inst.info.available) {
        XtAppAddTimeOut(g_inst.app_ctx, 120, auto_install_timer_cb, NULL);
    }
    XtAppMainLoop(g_inst.app_ctx);
    return g_inst.succeeded ? 0 : 1;
}
