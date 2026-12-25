#include <Xm/Xm.h>
#include <Xm/DockLayout.h>
#include <Xm/FlexLayout.h>
#include <Xm/HeaderBar.h>
#include <Xm/Label.h>
#include <Xm/Notebook.h>
#include <Xm/PushB.h>
#include <Xm/Protocols.h>
#include <Xm/MwmUtil.h>
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <Dt/Dt.h>        /* CDE version info */
#include <Dt/Session.h>   /* CDE session management */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <unistd.h>

#include "../shared/session_utils.h"
#include "../shared/about_dialog.h"
/* ---------- Globals for session handling ---------- */

static SessionData *g_session_data = NULL;
static Widget g_notebook    = NULL;  /* set to the Notebook widget */
static char   g_exec_path[PATH_MAX] = "ck-about"; /* absolute path to executable */

/* ---------- Helpers ---------- */

/* Handle WM close (so window manager close button works) */
void wm_delete_callback(Widget w, XtPointer client_data, XtPointer call_data) {
    XtAppContext app = (XtAppContext)client_data;
    XtAppSetExitFlag(app);
}

static void key_close_handler(Widget w, XtPointer client_data, XEvent *event, Boolean *cont)
{
    (void)w;
    (void)cont;
    if (!event || event->type != KeyPress) return;
    KeySym ks = XLookupKeysym(&event->xkey, 0);
    if (ks == XK_Escape || ks == XK_Return || ks == XK_KP_Enter) {
        XtAppSetExitFlag((XtAppContext)client_data);
    }
}

static void focus_ok_on_map(Widget w, XtPointer client_data, XEvent *event, Boolean *cont)
{
    (void)cont;
    if (!event || event->type != MapNotify) return;
    Widget ok = (Widget)client_data;
    if (ok) {
        XmProcessTraversal(ok, XmTRAVERSE_CURRENT);
    }
    XtRemoveEventHandler(w, StructureNotifyMask, False, focus_ok_on_map, client_data);
}

static void install_accelerators_recursive(Widget w, Widget source)
{
    if (!w || !source) return;
    if (w != source && XtIsWidget(w)) {
        XtInstallAccelerators(w, source);
    }
    if (XtIsComposite(w)) {
        WidgetList children = NULL;
        Cardinal num_children = 0;
        XtVaGetValues(w,
                      XmNchildren, &children,
                      XmNnumChildren, &num_children,
                      NULL);
        for (Cardinal i = 0; i < num_children; ++i) {
            install_accelerators_recursive(children[i], source);
        }
    }
}

/* ---------- Session handling helpers ---------- */

/* Resolve executable path (for session restart command) */
static void init_exec_path(const char *argv0)
{
    ssize_t len = readlink("/proc/self/exe", g_exec_path,
                           sizeof(g_exec_path) - 1);
    if (len > 0) {
        g_exec_path[len] = '\0';
        return;
    }

    if (argv0 && argv0[0]) {
        if (argv0[0] == '/') {
            strncpy(g_exec_path, argv0, sizeof(g_exec_path) - 1);
            g_exec_path[sizeof(g_exec_path) - 1] = '\0';
            return;
        }

        if (strchr(argv0, '/')) {
            char cwd[PATH_MAX];
            if (getcwd(cwd, sizeof(cwd))) {
                size_t cwd_len = strlen(cwd);
                size_t argv_len = strlen(argv0);
                size_t needed = cwd_len + 1 + argv_len + 1; /* '/' + '\0' */

                if (needed <= sizeof(g_exec_path)) {
                    memcpy(g_exec_path, cwd, cwd_len);
                    g_exec_path[cwd_len] = '/';
                    memcpy(g_exec_path + cwd_len + 1, argv0, argv_len);
                    g_exec_path[cwd_len + 1 + argv_len] = '\0';
                    return;
                }
            }
        }

        strncpy(g_exec_path, argv0, sizeof(g_exec_path) - 1);
        g_exec_path[sizeof(g_exec_path) - 1] = '\0';
    }
}

/* Center shell on screen (used when no session geometry is restored) */
static void center_shell_on_screen(Widget toplevel)
{
    Dimension w = 0, h = 0;
    XtVaGetValues(toplevel,
                  XmNwidth,  &w,
                  XmNheight, &h,
                  NULL);

    if (w == 0 || h == 0)
        return;

    Display *dpy = XtDisplay(toplevel);
    int screen   = DefaultScreen(dpy);
    int sw       = DisplayWidth(dpy, screen);
    int sh       = DisplayHeight(dpy, screen);

    Position x = (Position)((sw - (int)w) / 2);
    Position y = (Position)((sh - (int)h) / 2);

    if (x < 0) x = 0;
    if (y < 0) y = 0;

    XtVaSetValues(toplevel,
                  XmNx, x,
                  XmNy, y,
                  NULL);
}

/* Callback for WM_SAVE_YOURSELF: save geometry + current tab and set restart cmd */
void session_save_callback(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)client_data;
    (void)call_data;
    if (!g_session_data) return;

    session_capture_geometry(w, g_session_data, "x", "y", "w", "h");
    if (g_notebook) {
        int page = 1;
        XtVaGetValues(g_notebook, XmNcurrentPageNumber, &page, NULL);
        session_data_set_int(g_session_data, "page", page);
    }

    session_save(w, g_session_data, g_exec_path);
}

/* ---------- main ---------- */

int main(int argc, char *argv[])
{
    XtAppContext app;
    Widget toplevel, mainDock, headerBar, notebook, footerBar, okButton;
    Boolean restored_geometry = False;

    /* Parse -session argument, if any */
    char *session_id = session_parse_argument(&argc, argv);
    g_session_data = session_data_create(session_id);
    free(session_id);

    /* Find executable path for restart command */
    init_exec_path(argv[0]);

    /* Initialize top-level shell */
    XtSetLanguageProc(NULL, NULL, NULL);
    toplevel = XtVaAppInitialize(&app, "CkAbout", NULL, 0,
                                 &argc, argv, NULL, NULL);

    /* Initialize CDE services (session manager, version info, etc.) */
    DtInitialize(XtDisplay(toplevel), toplevel, "CkAbout", "CkAbout");

    /* --------- XmDockLayout (XmHeaderBar / XmNotebook / XmFlexLayout) ---------- */
    mainDock = XmVaCreateManagedDockLayout(
        toplevel, "mainDock",
        XmNspacing, 6,
        XmNmarginWidth, 0,
        XmNmarginHeight, 0,
        NULL
    );

    {
        XmString s_title = XmStringCreateLocalized("About CK-Core");
        XmString s_sub = XmStringCreateLocalized("CK Core CDE - Motif ABI 9");
        headerBar = XmVaCreateManagedHeaderBar(
            mainDock, "aboutHeaderBar",
            XmNdockArea, XmDOCK_AREA_TOP,
            XmNheaderBarTitle, s_title,
            XmNheaderBarSubtitle, s_sub,
            XmNheaderBarTitleAlignment, XmHEADER_BAR_TITLE_BEGINNING,
            XmNheaderBarShowDivider, True,
            XmNmarginWidth, 12,
            XmNmarginHeight, 8,
            NULL
        );
        XmStringFree(s_title);
        XmStringFree(s_sub);
        (void)headerBar;
    }

    notebook = XmCreateNotebook(mainDock, "notebook", NULL, 0);
    XtVaSetValues(notebook,
                  XmNdockArea,     XmDOCK_AREA_CENTER,
                  XmNmarginWidth,  12,
                  XmNmarginHeight, 12,
                  NULL);
    XtManageChild(notebook);

    /* Store global pointer for session handling */
    g_notebook = notebook;

    /* ---- Bottom action bar via XmFlexLayout ---- */
    footerBar = XmVaCreateManagedFlexLayout(
        mainDock, "footerBar",
        XmNdockArea, XmDOCK_AREA_BOTTOM,
        XmNflexDirection, XmFLEX_DIRECTION_ROW,
        XmNflexJustifyContent, XmFLEX_JUSTIFY_END,
        XmNflexAlignItems, XmFLEX_ALIGN_CENTER,
        XmNmarginWidth, 12,
        XmNmarginHeight, 8,
        NULL
    );

    {
        XmString s_ok = XmStringCreateLocalized("OK");
        XtAccelerators ok_acc = XtParseAcceleratorTable(
            "#override :<Key>osfCancel: ArmAndActivate()\n"
            "<Key>Escape: ArmAndActivate()\n"
            "<Key>Return: ArmAndActivate()\n"
            "<Key>KP_Enter: ArmAndActivate()");
        XtTranslations ok_trans = XtParseTranslationTable(
            "#override :<Key>osfCancel: ArmAndActivate()\n"
            "<Key>Escape: ArmAndActivate()\n"
            "<Key>Return: ArmAndActivate()\n"
            "<Key>KP_Enter: ArmAndActivate()");
        okButton = XtVaCreateManagedWidget(
            "okButton", xmPushButtonWidgetClass, footerBar,
            XmNlabelString, s_ok,
            XmNmarginWidth, 24,
            XmNmarginHeight, 5,
            XmNshowAsDefault, 1,
            XmNaccelerators, ok_acc,
            NULL
        );
        XtOverrideTranslations(okButton, ok_trans);
        XmStringFree(s_ok);
    }

    /* OK closes like window close button */
    XtAddCallback(okButton, XmNactivateCallback,
                  wm_delete_callback, (XtPointer)app);
    XtAddEventHandler(toplevel, KeyPressMask, False,
                      key_close_handler, (XtPointer)app);
    XtAddEventHandler(toplevel, StructureNotifyMask, False,
                      focus_ok_on_map, (XtPointer)okButton);

    /* Manually add pages to insert Motif tab between CDE and OS */
    about_add_ck_core_page(notebook, 1, "page_app_about", "About");

    {
        AboutField cde_fields[6];
        int cde_count = about_get_cde_fields(cde_fields, 6);
        about_add_table_page(notebook, 2, "page_cde", "CDE",
                             cde_fields, cde_count);
    }

    {
        AboutField motif_fields[3];
        motif_fields[0].label = "Version";
        if (strncmp(XmVERSION_STRING, "@(#)", 4) == 0) {
            snprintf(motif_fields[0].value, sizeof(motif_fields[0].value), "%s", XmVERSION_STRING + 4);
        } else {
            snprintf(motif_fields[0].value, sizeof(motif_fields[0].value), "%s", XmVERSION_STRING);
        }
        motif_fields[1].label = "Description";
        snprintf(motif_fields[1].value, sizeof(motif_fields[1].value),
                 "Motif user interface component toolkit");
        motif_fields[2].label = "License";
        snprintf(motif_fields[2].value, sizeof(motif_fields[2].value),
                 "Published under LGPL v2.1");
        about_add_table_page(notebook, 3, "page_motif", "Motif",
                             motif_fields, 3);
    }

    {
        AboutField os_fields[4];
        int os_count = about_get_os_fields(os_fields, 4);
        about_add_table_page(notebook, 4, "page_os", "OS",
                             os_fields, os_count);
    }

    /* Install Escape accelerator from okButton across every widget in the dialog */
    install_accelerators_recursive(toplevel, okButton);

    /* Size + title (avoid hardcoded maxWidth that clips at 2x DPI) */
    XtVaSetValues(toplevel,
                  XmNtitle,      "About CK-Core",
                  XmNminWidth,   400,
                  XmNminHeight,  320,
                  NULL);

    /* WM protocol handling: DELETE + SAVE_YOURSELF */

    Atom wm_delete = XmInternAtom(XtDisplay(toplevel),
                                  "WM_DELETE_WINDOW", False);
    XmAddWMProtocolCallback(toplevel, wm_delete,
                            wm_delete_callback, (XtPointer)app);
    XmActivateWMProtocol(toplevel, wm_delete);

    Atom wm_save = XmInternAtom(XtDisplay(toplevel),
                                "WM_SAVE_YOURSELF", False);
    XmAddWMProtocolCallback(toplevel, wm_save,
                            session_save_callback, NULL);
    XmActivateWMProtocol(toplevel, wm_save);

    /* Restore previous session state (geometry + current page), if any */
    if (g_session_data && session_load(toplevel, g_session_data)) {
        int saved_h = session_data_get_int(g_session_data, "h", 0);
        if (saved_h > 0 && saved_h < 320) {
            session_data_set_int(g_session_data, "h", 320);
        }
        restored_geometry = session_apply_geometry(toplevel, g_session_data,
                                                   "x", "y", "w", "h");
        int page = session_data_get_int(g_session_data, "page", 1);
        if (page >= 1 && notebook) {
            XtVaSetValues(notebook,
                          XmNcurrentPageNumber, page,
                          NULL);
        }
    }

    /* Realize widgets */
    XtRealizeWidget(toplevel);
    about_set_window_icon_ck_core(toplevel);
    XmProcessTraversal(okButton, XmTRAVERSE_CURRENT);

    /* Center window on first launch (avoid top-left placement) */
    if (!restored_geometry) {
        center_shell_on_screen(toplevel);
    }

    /* Main loop */
    XtAppMainLoop(app);

    return 0;
}
