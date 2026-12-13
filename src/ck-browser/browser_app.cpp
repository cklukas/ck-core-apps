#include "browser_app.h"
#include "browser_dialogs.h"
#include "browser_tab.h"
#include "content_blocker.h"
#include "error_pages.h"
#include "history_ui.h"
#include "ipc_server.h"
#include "browser_ui_bridge.h"
#include "sandbox_utils.h"
#include "tab_manager.h"
#include "wayland_input.h"
#include "wayland_surface.h"
#include "x11_env.h"

extern "C" {
#include "../shared/config_utils.h"
}

#include <cstdio>
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/stat.h>
#if defined(__linux__)
#include <drm/drm.h>
#include <drm/virtgpu_drm.h>
#include <sys/ioctl.h>
#endif
#include <limits.h>
#include <unistd.h>

#include <cstring>
#include <cstdlib>
#include <cmath>
#include <filesystem>
#include <functional>
#include <utility>
#include <vector>
#include <include/cef_app.h>
#include <include/cef_render_handler.h>
#include <include/cef_render_process_handler.h>
#include <include/cef_browser.h>
#include <include/cef_client.h>
#include <include/cef_context_menu_handler.h>
#include <include/cef_display_handler.h>
#include <include/cef_drag_handler.h>
#include <include/cef_find_handler.h>
#include <include/cef_focus_handler.h>
#include <include/cef_frame.h>
#include <include/cef_keyboard_handler.h>
#include <include/cef_life_span_handler.h>
#include <include/cef_load_handler.h>
#include <include/cef_menu_model.h>
#include <include/internal/cef_types_wrappers.h>
#include <include/cef_process_message.h>
#include <include/cef_v8.h>
#include <include/cef_values.h>
#include <include/cef_request.h>
#include <include/cef_request_handler.h>
#include <include/cef_resource_request_handler.h>
#include <include/cef_command_line.h>
#include <include/internal/cef_string.h>
#include <include/wrapper/cef_helpers.h>
extern "C" {
#include "../shared/session_utils.h"
}

int run_browser_ui_loop(int argc, char *argv[], const BrowserPreflightState &preflight);

static const char *window_disposition_name(cef_window_open_disposition_t disposition)
{
    switch (disposition) {
        case CEF_WOD_UNKNOWN: return "UNKNOWN";
        case CEF_WOD_CURRENT_TAB: return "CURRENT_TAB";
        case CEF_WOD_SINGLETON_TAB: return "SINGLETON_TAB";
        case CEF_WOD_NEW_FOREGROUND_TAB: return "NEW_FOREGROUND_TAB";
        case CEF_WOD_NEW_BACKGROUND_TAB: return "NEW_BACKGROUND_TAB";
        case CEF_WOD_NEW_POPUP: return "NEW_POPUP";
        case CEF_WOD_NEW_WINDOW: return "NEW_WINDOW";
        case CEF_WOD_SAVE_TO_DISK: return "SAVE_TO_DISK";
        case CEF_WOD_OFF_THE_RECORD: return "OFF_THE_RECORD";
        case CEF_WOD_IGNORE_ACTION: return "IGNORE_ACTION";
        case CEF_WOD_SWITCH_TO_TAB: return "SWITCH_TO_TAB";
        case CEF_WOD_NEW_PICTURE_IN_PICTURE: return "NEW_PICTURE_IN_PICTURE";
        default: return "OTHER";
    }
}

namespace {
constexpr int kThemeColorRetryLimit = 3;
constexpr int kThemeColorReadyRetryLimit = 6;
}  // namespace


#if defined(__linux__)
/*
 * Tell libXm's pre-main() Wayland constructor (<Xm/Wayland.h>) to keep
 * standard X11/XWayland when a real X11 DISPLAY is present, even if the
 * session sets CK_MOTIF_BACKEND=wayland. When DISPLAY is unset
 * (dtwm-wayland --no-xwayland), libXm still activates its native Wayland
 * backend and ck-browser automatically enters wl_subsurface + CEF OSR mode.
 */
extern "C" const int ck_motif_prefer_x11 = 1;
#endif

int main(int argc, char *argv[])
{
    return BrowserApp::instance().run(argc, argv);
}

BrowserApp &BrowserApp::instance()
{
    static BrowserApp app;
    return app;
}

int BrowserApp::run(int argc, char *argv[])
{
    return run_main(argc, argv);
}

int BrowserApp::run_main(int argc, char *argv[])
{
    motif_wayland_active_ = ck_browser_env_is_motif_wayland(getenv("CK_MOTIF_WAYLAND_ACTIVE"));
    running_under_wayland_ = ck_browser_prepare_x11_environment();
    if (motif_wayland_active_) {
        fprintf(stderr,
                "[ck-browser] native Motif Wayland backend active (CK_MOTIF_WAYLAND_ACTIVE=1) -> using CEF OSR + wl_subsurface\n");
    }
    CefRefPtr<CefApp> cef_app = ensure_cef_app();
    BrowserPreflightState preflight;
    int preflight_exit = run_cef_preflight(argc, argv, cef_app, &preflight);
    if (preflight_exit >= 0) {
        return preflight_exit;
    }
    if (!preflight.private_mode && !preflight.force_new_window) {
        std::string sock = ck_browser_ipc_default_socket_path();
        std::string handoff_url = preflight.has_startup_url ? preflight.startup_url : "";
        if (ck_browser_ipc_try_send_url(sock, handoff_url)) {
            fprintf(stderr, "[ck-browser] forwarded launch to existing primary instance (%s)\n",
                    handoff_url.empty() ? "RAISE" : handoff_url.c_str());
            return 0;
        }
    }
    private_mode_ = preflight.private_mode;
    reload_privacy_settings();

    const BrowserPaths &paths = preflight.cef_paths;
    fprintf(stderr,
            "[ck-browser] resource_path=%s locales_path=%s subprocess=%s\n",
            paths.resources_path.empty() ? "(none)" : paths.resources_path.c_str(),
            paths.locales_path.empty() ? "(none)" : paths.locales_path.c_str(),
            paths.subprocess_path.empty() ? "(none)" : paths.subprocess_path.c_str());
    set_subprocess_path(paths.subprocess_path);

    if (!initialize_cef(preflight,
                        paths.resources_path.empty() ? nullptr : paths.resources_path.c_str(),
                        paths.locales_path.empty() ? nullptr : paths.locales_path.c_str(),
                        paths.subprocess_path.empty() ? nullptr : paths.subprocess_path.c_str())) {
        return 1;
    }

    int ui_result = run_browser_ui_loop(argc, argv, preflight);
    shutdown_cef();
    return ui_result;
}

void BrowserApp::log_popup_features(const CefPopupFeatures &features) const
{
    fprintf(stderr,
            "[ck-browser] popup features x=%d(xSet=%d) y=%d(ySet=%d) "
            "w=%d(wSet=%d) h=%d(hSet=%d) isPopup=%d\n",
            features.x,
            features.xSet,
            features.y,
            features.ySet,
            features.width,
            features.widthSet,
            features.height,
            features.heightSet,
            features.isPopup);
}

bool BrowserApp::route_url_through_ck_browser(CefRefPtr<CefBrowser> browser,
                                              const std::string &url,
                                              bool allow_existing_tab) const
{
    if (url.empty()) return false;
    std::string normalized = normalize_url(url.c_str());
    if (normalized.empty()) return false;
    fprintf(stderr,
            "[ck-browser] route_url_through_ck_browser url=%s normalized=%s allow_existing=%d\n",
            url.c_str(),
            normalized.c_str(),
            allow_existing_tab ? 1 : 0);
    if (browser) {
        CefRefPtr<CefBrowserHost> host = browser->GetHost();
        if (host) {
            host->SetFocus(true);
        }
    }
    if (allow_existing_tab) {
        BrowserTab *tab = get_selected_tab();
        if (tab && tab->browser) {
            load_url_for_tab(tab, normalized);
            select_tab_page(tab);
            set_current_tab(tab);
            return true;
        }
    }
    open_url_in_new_tab(normalized, true);
    return true;
}

bool BrowserApp::is_devtools_url(const std::string &url) const
{
    if (url.empty()) return false;
    return (url.rfind("chrome-devtools://", 0) == 0) || (url.rfind("devtools://", 0) == 0);
}

void BrowserApp::request_theme_color_for_tab(BrowserTab *tab)
{
    if (!tab || !tab->browser) return;
    CefRefPtr<CefFrame> frame = tab->browser->GetMainFrame();
    if (!frame) return;
    CefRefPtr<CefProcessMessage> msg = CefProcessMessage::Create("ck_request_theme_color");
    frame->SendProcessMessage(PID_RENDERER, msg);
}

void BrowserApp::set_subprocess_path(const std::string &path)
{
    subprocess_path_ = path;
}

void BrowserApp::spawn_new_browser_window(const std::string &url)
{
    if (url.empty()) return;
    if (subprocess_path_.empty()) {
        fprintf(stderr, "[ck-browser] spawn_new_browser_window: missing executable path\n");
        return;
    }
    fprintf(stderr,
            "[ck-browser] spawn_new_browser_window exe=%s url=%s\n",
            subprocess_path_.c_str(),
            url.c_str());
    pid_t pid = fork();
    if (pid < 0) {
        perror("[ck-browser] fork");
        return;
    }
    if (pid == 0) {
        std::string arg = std::string("--ck-open-url=") + url;
        std::string cache_arg = std::string("--ck-cache-suffix=") + std::to_string((long)getpid());
        execl(subprocess_path_.c_str(),
              subprocess_path_.c_str(),
              "--ck-new-window",
              arg.c_str(),
              cache_arg.c_str(),
              (char *)NULL);
        perror("[ck-browser] execl");
        _exit(127);
    }
    fprintf(stderr, "[ck-browser] spawn_new_browser_window pid=%ld\n", (long)pid);
}

void BrowserApp::spawn_new_private_window(const std::string &url)
{
    if (subprocess_path_.empty()) return;
    pid_t pid = fork();
    if (pid < 0) return;
    if (pid == 0) {
        std::string arg = std::string("--ck-open-url=") + (url.empty() ? "https://www.wikipedia.org" : url);
        std::string cache_arg = std::string("--ck-cache-suffix=priv-") + std::to_string((long)getpid());
        execl(subprocess_path_.c_str(),
              subprocess_path_.c_str(),
              "--ck-private",
              "--ck-new-window",
              arg.c_str(),
              cache_arg.c_str(),
              (char *)NULL);
        _exit(127);
    }
}

void BrowserApp::reload_privacy_settings()
{
    bool blocker_on = config_read_int_map("ck-browser.conf", "content_blocker_enabled", 0) != 0;
    ck_browser_content_blocker().setEnabled(blocker_on);
    ck_browser_content_blocker().loadUserRules();
    popup_blocker_enabled_ = config_read_int_map("ck-browser.conf", "popup_blocker_enabled", 1) != 0;
    char *ua = config_read_string("ck-browser.conf", "custom_user_agent", "");
    custom_user_agent_ = ua ? ua : "";
    if (ua) free(ua);
}

void BrowserApp::set_new_tab_request_handler(NewTabRequestCallback handler)
{
    new_tab_request_callback_ = std::move(handler);
}

void BrowserApp::set_tab_load_finished_handler(TabEventCallback handler)
{
    load_finished_callback_ = std::move(handler);
}

void BrowserApp::notify_new_tab_request(const std::string &url, bool select)
{
    notify_surface_new_tab_request(url, select);
    if (new_tab_request_callback_) {
        new_tab_request_callback_(url, select);
    }
}

void BrowserApp::notify_tab_load_finished(BrowserTab *tab)
{
    notify_surface_tab_load_finished(tab);
    if (load_finished_callback_) {
        load_finished_callback_(tab);
    }
}

void BrowserApp::handle_tab_load_start(BrowserTab *tab, const std::string &url)
{
    if (!tab || url.empty()) return;
    tab->pending_url = url;
    std::string host = extract_host_from_url(url);
    if (host != tab->current_host) {
        tab->current_host = host;
        TabManager::instance().clearTabFavicon(tab);
    }
    tab->loading = true;
    tab->theme_color_retry_count = 0;
    tab->theme_color_ready_retry_count = 0;
    if (tab == get_current_tab()) {
        update_url_field_for_tab(tab);
        TabManager::instance().updateReloadButton(tab);
    }
}

void BrowserApp::handle_tab_address_change(BrowserTab *tab, const std::string &url)
{
    if (!tab) return;
    tab->current_url = url;
    tab->reader_mode = false;
    tab->blocked_requests_count = 0;
    tab->blocked_popups.clear();
    if (!private_mode_) {
        ck_browser_record_history_visit(url, tab->title_full);
    }
    TabManager::instance().applySavedZoomForTab(tab);
    update_tab_security_status(tab);
    BrowserTab *current = get_current_tab();
    if (tab == current) {
        update_security_controls(tab);
        update_url_field_for_tab(tab);
        TabManager::instance().updateBookmarkStar(tab);
    }
}

void BrowserApp::handle_tab_status_message(BrowserTab *tab, const std::string &message)
{
    if (!tab) return;
    std::string msg = message;
    if (msg == "Ready") msg.clear();
    tab->status_message = msg;
    BrowserTab *current = get_current_tab();
    if (is_tab_selected(tab) && current != tab) {
        set_current_tab(tab);
        current = tab;
    }
    if (tab == current) {
        set_status_label_text(tab->status_message.c_str());
    }
}

void BrowserApp::handle_tab_title_change(BrowserTab *tab, const std::string &title)
{
    if (!tab) return;
    std::string new_title = title.empty() ? tab->base_title : title;
    if (new_title.empty()) {
        new_title = "New Tab";
    }
    update_tab_label(tab, new_title.c_str());
    update_all_tab_labels("title change");
    if (!private_mode_ && !tab->current_url.empty()) {
        ck_browser_record_history_visit(tab->current_url, new_title);
    }
}

void BrowserApp::handle_tab_favicon_change(BrowserTab *tab, const std::string &url)
{
    if (!tab || url.empty()) return;
    tab->favicon_url = url;
    TabManager::instance().requestFaviconDownload(tab, "OnFaviconURLChange");
    if (tab == get_current_tab()) {
        TabManager::instance().updateFaviconControls(tab);
    }
}

void BrowserApp::handle_tab_loading_state_change(BrowserTab *tab,
                                                 bool is_loading,
                                                 bool can_go_back,
                                                 bool can_go_forward)
{
    if (!tab) return;
    BrowserTab *current = get_current_tab();
    tab->can_go_back = can_go_back;
    tab->can_go_forward = can_go_forward;
    bool was_loading = tab->loading;
    tab->loading = is_loading;
    if (!is_loading) {
        update_tab_security_status(tab);
        if (tab == current) {
            update_security_controls(tab);
        }
        if (!tab->current_url.empty() && tab->current_url == tab->pending_url) {
            schedule_theme_color_request(tab, 50);
            fprintf(stderr,
                    "[ck-browser] scheduling theme color request (loading finished) url=%s ready_state=complete\n",
                    tab->pending_url.c_str());
        } else {
            fprintf(stderr,
                    "[ck-browser] skipping theme color request because current_url=%s pending_url=%s\n",
                    tab->current_url.empty() ? "(none)" : tab->current_url.c_str(),
                    tab->pending_url.empty() ? "(none)" : tab->pending_url.c_str());
        }
        if (was_loading) {
            notify_tab_load_finished(tab);
        }
    }
    if (tab == current) {
        TabManager::instance().updateNavigationButtons(tab);
        TabManager::instance().updateReloadButton(tab);
    }
}

void BrowserApp::handle_tab_loading_progress(BrowserTab *tab, double progress)
{
    if (!tab) return;
    update_loading_progress_ui(tab, progress);
}

void BrowserApp::handle_tab_fullscreen_change(BrowserTab *tab, bool fullscreen)
{
    (void)tab;
    set_window_fullscreen_state(fullscreen);
}

void BrowserApp::handle_tab_focus(BrowserTab *tab)
{
    if (!tab) return;
    if (is_tab_selected(tab)) {
        focus_browser_area(tab);
    }
}

class BrowserClient : public CefClient,
                      public CefLifeSpanHandler,
                      public CefDisplayHandler,
                      public CefDialogHandler,
                      public CefDownloadHandler,
                      public CefDragHandler,
                      public CefFindHandler,
                      public CefFocusHandler,
                      public CefJSDialogHandler,
                      public CefKeyboardHandler,
                      public CefLoadHandler,
                      public CefPermissionHandler,
                      public CefRenderHandler,
                      public CefRequestHandler,
                      public CefResourceRequestHandler,
                      public CefContextMenuHandler {
 public:
  explicit BrowserClient(BrowserTab *tab) : tab_(tab) {}

  CefRefPtr<CefRenderHandler> GetRenderHandler() override {
    return BrowserApp::instance().use_wayland_osr() ? this : nullptr;
  }

  void GetViewRect(CefRefPtr<CefBrowser> browser, CefRect &rect) override {
    (void)browser;
    int w = 800;
    int h = 600;
    if (tab_ && tab_->wayland_surface && tab_->wayland_surface->is_attached()) {
      w = tab_->wayland_surface->logical_width();
      h = tab_->wayland_surface->logical_height();
    } else if (tab_ && tab_->browser_area) {
      Dimension dw = 0, dh = 0;
      XtVaGetValues(tab_->browser_area, XmNwidth, &dw, XmNheight, &dh, NULL);
      if (dw > 1) w = static_cast<int>(dw);
      if (dh > 1) h = static_cast<int>(dh);
    }
    rect = CefRect(0, 0, w > 0 ? w : 1, h > 0 ? h : 1);
  }

  bool GetScreenInfo(CefRefPtr<CefBrowser> browser, CefScreenInfo &screen_info) override {
    CefRect view_rect;
    GetViewRect(browser, view_rect);
    double scale = 1.0;
    if (tab_ && tab_->wayland_surface && tab_->wayland_surface->is_attached()) {
      scale = tab_->wayland_surface->scale();
    }
    screen_info.device_scale_factor = static_cast<float>(scale > 0.0 ? scale : 1.0);
    screen_info.depth = 32;
    screen_info.depth_per_component = 8;
    screen_info.is_monochrome = false;
    screen_info.rect = view_rect;
    screen_info.available_rect = view_rect;
    return true;
  }

  void OnPopupShow(CefRefPtr<CefBrowser> browser, bool show) override {
    (void)browser;
    if (tab_ && tab_->wayland_surface) {
      tab_->wayland_surface->set_popup_visible(show);
    }
  }

  void OnPopupSize(CefRefPtr<CefBrowser> browser, const CefRect &rect) override {
    (void)browser;
    if (tab_ && tab_->wayland_surface) {
      tab_->wayland_surface->set_popup_rect(rect.x, rect.y, rect.width, rect.height);
    }
  }

  void OnPaint(CefRefPtr<CefBrowser> browser,
               PaintElementType type,
               const RectList &dirtyRects,
               const void *buffer,
               int width,
               int height) override {
    (void)browser;
    if (!tab_ || !tab_->wayland_surface || !buffer || width <= 0 || height <= 0) {
      return;
    }
    if (!tab_->wayland_surface->is_attached() && tab_->browser_area) {
      tab_->wayland_surface->attach(tab_->browser_area);
    }
    if (type == PET_POPUP) {
      tab_->wayland_surface->present_popup(buffer, width, height);
    } else {
      std::vector<ck_browser_wayland::PixelRect> rects;
      rects.reserve(dirtyRects.size());
      for (const auto &r : dirtyRects) {
        rects.push_back({r.x, r.y, r.width, r.height});
      }
      tab_->wayland_surface->present_view(buffer, width, height, rects);
    }
  }

  void OnAcceleratedPaint(CefRefPtr<CefBrowser> browser,
                          PaintElementType type,
                          const RectList &dirtyRects,
                          const CefAcceleratedPaintInfo &info) override {
    (void)browser;
    (void)dirtyRects;
#if defined(__linux__)
    if (!tab_ || !tab_->wayland_surface) return;
    if (!tab_->wayland_surface->is_attached() && tab_->browser_area) {
      tab_->wayland_surface->attach(tab_->browser_area);
    }
    if (!tab_->wayland_surface->has_dmabuf()) return;

    ck_browser_wayland::DmabufFrame frame;
    frame.drm_format = ck_browser_wayland::cef_color_type_to_drm_format(static_cast<int>(info.format));
    frame.modifier = info.modifier;
    frame.plane_count = info.plane_count;
    if (frame.plane_count > ck_browser_wayland::kMaxDmabufPlanes) {
      frame.plane_count = ck_browser_wayland::kMaxDmabufPlanes;
    }
    for (int i = 0; i < frame.plane_count; ++i) {
      frame.planes[i].fd = info.planes[i].fd;
      frame.planes[i].stride = info.planes[i].stride;
      frame.planes[i].offset = info.planes[i].offset;
      frame.planes[i].size = info.planes[i].size;
    }

    int fallback_w = ck_browser_wayland::physical_dimension(
        tab_->wayland_surface->logical_width(), tab_->wayland_surface->scale());
    int fallback_h = ck_browser_wayland::physical_dimension(
        tab_->wayland_surface->logical_height(), tab_->wayland_surface->scale());
    ck_browser_wayland::PixelRect vis{
        info.extra.visible_rect.x,
        info.extra.visible_rect.y,
        info.extra.visible_rect.width,
        info.extra.visible_rect.height
    };
    if (!ck_browser_wayland::resolve_dmabuf_dimensions(
            info.extra.coded_size.width,
            info.extra.coded_size.height,
            vis,
            fallback_w,
            fallback_h,
            &frame.width,
            &frame.height,
            &frame.src_rect)) {
      return;
    }

    bool presented = (type == PET_POPUP)
                         ? tab_->wayland_surface->present_dmabuf_popup(frame)
                         : tab_->wayland_surface->present_dmabuf_view(frame);
    if (!presented) {
      bool shm_ok = tab_->wayland_surface->present_dmabuf_shm_fallback(type == PET_POPUP, frame);
      static bool s_logged_reject = false;
      if (!s_logged_reject) {
        s_logged_reject = true;
        fprintf(stderr,
                "[ck-browser] OnAcceleratedPaint format=0x%08x mod=0x%llx rejected by zero-copy import; shm_fallback=%d\n",
                frame.drm_format,
                static_cast<unsigned long long>(frame.modifier),
                shm_ok ? 1 : 0);
      }
    }
#else
    (void)type;
    (void)info;
#endif
  }

  CefRefPtr<CefContextMenuHandler> GetContextMenuHandler() override {
    return this;
  }

  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override {
    return this;
  }

  CefRefPtr<CefDisplayHandler> GetDisplayHandler() override {
    return this;
  }

  CefRefPtr<CefDialogHandler> GetDialogHandler() override {
    return this;
  }

  CefRefPtr<CefDownloadHandler> GetDownloadHandler() override {
    return this;
  }

  CefRefPtr<CefDragHandler> GetDragHandler() override {
    return this;
  }

  CefRefPtr<CefFindHandler> GetFindHandler() override {
    return this;
  }

  CefRefPtr<CefFocusHandler> GetFocusHandler() override {
    return this;
  }

  CefRefPtr<CefJSDialogHandler> GetJSDialogHandler() override {
    return this;
  }

  CefRefPtr<CefKeyboardHandler> GetKeyboardHandler() override {
    return this;
  }

  CefRefPtr<CefPermissionHandler> GetPermissionHandler() override {
    return this;
  }

  CefRefPtr<CefLoadHandler> GetLoadHandler() override {
    return this;
  }

  CefRefPtr<CefRequestHandler> GetRequestHandler() override {
    return this;
  }

  void OnBeforeContextMenu(CefRefPtr<CefBrowser> browser,
                           CefRefPtr<CefFrame> frame,
                           CefRefPtr<CefContextMenuParams> params,
                           CefRefPtr<CefMenuModel> model) override {
	    CEF_REQUIRE_UI_THREAD();
	    (void)browser;
	    (void)frame;
	    if (!params || !model) return;
	    last_context_x_ = params->GetXCoord();
	    last_context_y_ = params->GetYCoord();
	    std::string link_url = params->GetLinkUrl().ToString();
	    last_context_link_url_ = link_url;
	    default_open_link_new_tab_cmd_ = -1;
	    default_open_link_new_window_cmd_ = -1;
	    inspect_element_cmds_.clear();
	    fprintf(stderr,
	            "[ck-browser] OnBeforeContextMenu tab=%s (%p) link_url=%s\n",
	            tab_ ? (tab_->base_title.empty() ? "Tab" : tab_->base_title.c_str()) : "(none)",
	            (void *)tab_,
	            link_url.c_str());

	    auto simplify_label = [](const std::string &s) -> std::string {
	      std::string out;
	      out.reserve(s.size());
	      for (unsigned char uc : s) {
	        char c = (char)uc;
	        if (c == '&') continue;  // Motif/Chromium accelerator markers (e.g. I&nspect)
	        if (c >= 'A' && c <= 'Z') out.push_back((char)(c - 'A' + 'a'));
	        else out.push_back(c);
	      }
	      return out;
	    };

	    std::function<void(CefRefPtr<CefMenuModel>, int)> scan_menu =
	        [&](CefRefPtr<CefMenuModel> m, int depth) {
	          if (!m) return;
	          size_t count = m->GetCount();
	          for (size_t i = 0; i < count; ++i) {
	            int cmd = m->GetCommandIdAt(i);
	            CefString label = m->GetLabelAt(i);
	            std::string text = label.ToString();
	            std::string lower = simplify_label(text);
	            fprintf(stderr,
	                    "[ck-browser] context menu item depth=%d idx=%zu cmd=%d label='%s' lower='%s'\n",
	                    depth,
	                    i,
	                    cmd,
	                    text.c_str(),
	                    lower.c_str());
	            if (cmd >= 0) {
	              if (lower.find("inspect") != std::string::npos ||
	                  lower.find("developer tools") != std::string::npos ||
	                  lower.find("devtools") != std::string::npos) {
	                inspect_element_cmds_.push_back(cmd);
	              }
	              if (lower.find("open link in new tab") != std::string::npos) {
	                default_open_link_new_tab_cmd_ = cmd;
	              } else if (lower.find("open link in new window") != std::string::npos) {
	                default_open_link_new_window_cmd_ = cmd;
	              }
	            }
	            if (m->GetTypeAt(i) == MENUITEMTYPE_SUBMENU) {
	              CefRefPtr<CefMenuModel> sub = m->GetSubMenuAt(i);
	              scan_menu(sub, depth + 1);
	            }
	          }
	        };

	    scan_menu(model, 0);
	    if (!inspect_element_cmds_.empty()) {
	      fprintf(stderr,
	              "[ck-browser] context menu inspect/devtools cmd ids (%zu):",
	              inspect_element_cmds_.size());
	      for (size_t i = 0; i < inspect_element_cmds_.size(); ++i) {
	        fprintf(stderr, " %d", inspect_element_cmds_[i]);
	      }
	      fprintf(stderr, "\n");
	    }

	    if (link_url.empty()) return;

	    fprintf(stderr,
	            "[ck-browser] context menu default cmd ids: new_tab=%d new_window=%d\n",
	            default_open_link_new_tab_cmd_,
	            default_open_link_new_window_cmd_);

	    // model->InsertItemAt(0, 26500, "Open Link in New Tab (CK)");
	    // model->InsertItemAt(1, 26501, "Open Link in New Window (CK)");
	    // model->InsertSeparatorAt(2);
	  }

	  bool OnContextMenuCommand(CefRefPtr<CefBrowser> browser,
	                            CefRefPtr<CefFrame> frame,
	                            CefRefPtr<CefContextMenuParams> params,
	                            int command_id,
	                            EventFlags event_flags) override {
	    CEF_REQUIRE_UI_THREAD();
	    (void)browser;
	    (void)frame;
	    (void)event_flags;
	    if (!params) return false;
	    std::string link_url = params->GetLinkUrl().ToString();
	    fprintf(stderr,
	            "[ck-browser] OnContextMenuCommand tab=%s (%p) cmd=%d url=%s\n",
	            tab_ ? (tab_->base_title.empty() ? "Tab" : tab_->base_title.c_str()) : "(none)",
	            (void *)tab_,
	            command_id,
	            link_url.c_str());
	    bool is_inspect = false;
	    for (int cmd : inspect_element_cmds_) {
	      if (cmd == command_id) {
	        is_inspect = true;
	        break;
	      }
	    }
	    if (is_inspect) {
	      fprintf(stderr,
	              "[ck-browser] intercept Inspect Element cmd=%d at (%d,%d)\n",
	              command_id,
	              last_context_x_,
	              last_context_y_);
      if (tab_) {
        BrowserApp::instance().show_devtools_for_tab(tab_, last_context_x_, last_context_y_);
      }
	      return true;
	    }
	    if (link_url.empty()) link_url = last_context_link_url_;
	    if (link_url.empty()) return (command_id == 26500 || command_id == 26501 ||
	                                  command_id == default_open_link_new_tab_cmd_ ||
	                                  command_id == default_open_link_new_window_cmd_);
	    link_url = normalize_url(link_url.c_str());
	    if (link_url.empty()) return (command_id == 26500 || command_id == 26501 ||
	                                  command_id == default_open_link_new_tab_cmd_ ||
	                                  command_id == default_open_link_new_window_cmd_);

    if (command_id == 26501 || command_id == default_open_link_new_window_cmd_) {
      BrowserApp::instance().spawn_new_browser_window(link_url);
      return true;
    }
	    if (command_id == 26500 || command_id == default_open_link_new_tab_cmd_) {
	      open_url_in_new_tab(link_url, true);
	      return true;
	    }
	    return false;
	  }

  void OnAfterCreated(CefRefPtr<CefBrowser> browser) override {
    CEF_REQUIRE_UI_THREAD();
    if (tab_) {
      tab_->browser = browser;
    }
  }

  void OnLoadStart(CefRefPtr<CefBrowser> browser,
                   CefRefPtr<CefFrame> frame,
                   TransitionType transition_type) override {
    CEF_REQUIRE_UI_THREAD();
    (void)browser;
    (void)transition_type;
    if (!tab_ || !frame || !frame->IsMain()) return;
    std::string url = frame->GetURL().ToString();
    BrowserApp::instance().handle_tab_load_start(tab_, url);
  }

  void OnLoadEnd(CefRefPtr<CefBrowser> browser,
                 CefRefPtr<CefFrame> frame,
                 int httpStatusCode) override {
    CEF_REQUIRE_UI_THREAD();
    (void)httpStatusCode;
    if (!tab_ || !browser || !frame || !frame->IsMain()) return;
    TabManager::instance().applySavedZoomForTab(tab_);
  }

  void OnLoadError(CefRefPtr<CefBrowser> browser,
                   CefRefPtr<CefFrame> frame,
                   ErrorCode errorCode,
                   const CefString &errorText,
                   const CefString &failedUrl) override {
    CEF_REQUIRE_UI_THREAD();
    (void)browser;
    if (!frame || !frame->IsMain()) return;
    if (errorCode == ERR_ABORTED) return;
    std::string url = failedUrl.ToString();
    if (url.rfind("data:", 0) == 0) return;
    std::string data_url = ck_browser_error_page_data_url((int)errorCode, errorText.ToString(), url);
    frame->LoadURL(data_url);
  }

  bool OnCertificateError(CefRefPtr<CefBrowser> browser,
                          cef_errorcode_t cert_error,
                          const CefString &request_url,
                          CefRefPtr<CefSSLInfo> ssl_info,
                          CefRefPtr<CefCallback> callback) override {
    CEF_REQUIRE_UI_THREAD();
    (void)browser;
    (void)ssl_info;
    return ck_browser_handle_certificate_error((int)cert_error, request_url.ToString(), callback);
  }

  CefRefPtr<CefResourceRequestHandler> GetResourceRequestHandler(
      CefRefPtr<CefBrowser> browser,
      CefRefPtr<CefFrame> frame,
      CefRefPtr<CefRequest> request,
      bool is_navigation,
      bool is_download,
      const CefString &request_initiator,
      bool &disable_default_handling) override {
    (void)browser;
    (void)frame;
    (void)request;
    (void)is_navigation;
    (void)is_download;
    (void)request_initiator;
    (void)disable_default_handling;
    if (ck_browser_content_blocker().isEnabled() || !BrowserApp::instance().custom_user_agent().empty()) {
      return this;
    }
    return nullptr;
  }

  CefResourceRequestHandler::ReturnValue OnBeforeResourceLoad(
      CefRefPtr<CefBrowser> browser,
      CefRefPtr<CefFrame> frame,
      CefRefPtr<CefRequest> request,
      CefRefPtr<CefCallback> callback) override {
    (void)browser;
    (void)callback;
    if (!request) return RV_CONTINUE;
    const std::string &ua = BrowserApp::instance().custom_user_agent();
    if (!ua.empty()) {
      CefRequest::HeaderMap headers;
      request->GetHeaderMap(headers);
      headers.erase("User-Agent");
      headers.insert(std::make_pair("User-Agent", ua));
      request->SetHeaderMap(headers);
    }
    if (ck_browser_content_blocker().isEnabled()) {
      bool is_nav = (request->GetResourceType() == RT_MAIN_FRAME);
      std::string page_url = (frame && frame->IsValid()) ? frame->GetURL().ToString() : "";
      if (ck_browser_content_blocker().shouldBlock(request->GetURL().ToString(), page_url, is_nav)) {
        if (tab_) {
          tab_->blocked_requests_count++;
        }
        return RV_CANCEL;
      }
    }
    return RV_CONTINUE;
  }

  bool OnOpenURLFromTab(CefRefPtr<CefBrowser> browser,
                        CefRefPtr<CefFrame> frame,
                        const CefString& target_url,
                        cef_window_open_disposition_t target_disposition,
                        bool user_gesture) override {
    CEF_REQUIRE_UI_THREAD();
    (void)browser;
    (void)frame;
    (void)user_gesture;
    std::string url = target_url.ToString();
    fprintf(stderr,
            "[ck-browser] OnOpenURLFromTab tab=%s (%p) disposition=%d(%s) user_gesture=%d url=%s\n",
            tab_ ? (tab_->base_title.empty() ? "Tab" : tab_->base_title.c_str()) : "(none)",
            (void *)tab_,
            (int)target_disposition,
            window_disposition_name(target_disposition),
            user_gesture ? 1 : 0,
            url.c_str());
    if (url.empty()) return false;
    if (BrowserApp::instance().is_devtools_url(url)) {
      fprintf(stderr, "[ck-browser] devtools url allowed (OnOpenURLFromTab)\n");
      return false;
    }
    url = normalize_url(url.c_str());
    if (url.empty()) return true;
    bool load_in_current = (target_disposition == CEF_WOD_CURRENT_TAB ||
                            target_disposition == CEF_WOD_SWITCH_TO_TAB ||
                            target_disposition == CEF_WOD_SINGLETON_TAB);
    return BrowserApp::instance().route_url_through_ck_browser(browser, url, load_in_current);
  }

  bool OnBeforeBrowse(CefRefPtr<CefBrowser> browser,
                      CefRefPtr<CefFrame> frame,
                      CefRefPtr<CefRequest> request,
                      bool user_gesture,
                      bool is_redirect) override {
    CEF_REQUIRE_UI_THREAD();
    (void)user_gesture;
    (void)is_redirect;
    if (!frame || frame->IsMain() || !request) return false;
    std::string url = request->GetURL();
#if defined(TRANSITION_AUTO_SUBFRAME) && defined(TRANSITION_MANUAL_SUBFRAME)
    int transition = request->GetTransitionType();
    const int kSubframeMask = TRANSITION_AUTO_SUBFRAME | TRANSITION_MANUAL_SUBFRAME;
    if (transition & kSubframeMask) return false;
#endif
    if (url.empty()) return false;
    std::string frame_name = frame->GetName();
    fprintf(stderr,
            "[ck-browser] OnBeforeBrowse intercepted subframe name=%s method=%s url=%s\n",
            frame_name.empty() ? "(frame)" : frame_name.c_str(),
            request->GetMethod().ToString().c_str(),
            url.c_str());
    return false;
  }

  bool OnBeforePopup(CefRefPtr<CefBrowser> browser,
                     CefRefPtr<CefFrame> frame,
                     int popup_id,
                     const CefString& target_url,
                     const CefString& target_frame_name,
                     cef_window_open_disposition_t target_disposition,
                     bool user_gesture,
                     const CefPopupFeatures& popupFeatures,
                     CefWindowInfo& windowInfo,
                     CefRefPtr<CefClient>& client,
                     CefBrowserSettings& settings,
                     CefRefPtr<CefDictionaryValue>& extra_info,
                     bool* no_javascript_access) override {
    CEF_REQUIRE_UI_THREAD();
    (void)browser;
    (void)frame;
    (void)popup_id;
    (void)target_frame_name;
    (void)user_gesture;
    (void)windowInfo;
    (void)client;
    (void)settings;
    (void)extra_info;
    (void)no_javascript_access;

    std::string url = target_url.ToString();
    if (!user_gesture && BrowserApp::instance().popup_blocker_enabled() &&
        !url.empty() && !BrowserApp::instance().is_devtools_url(url)) {
      if (tab_) {
        tab_->blocked_popups.push_back(url);
        char msg[128];
        snprintf(msg, sizeof(msg), "Blocked %zu popup(s) — use View -> Allow Blocked Popups", tab_->blocked_popups.size());
        set_status_label_text(msg);
      }
      return true;
    }
    std::string frame_name = target_frame_name.ToString();
    fprintf(stderr,
            "[ck-browser] OnBeforePopup tab=%s (%p) popup_id=%d disposition=%d(%s) user_gesture=%d frame_name=%s url=%s\n",
            tab_ ? (tab_->base_title.empty() ? "Tab" : tab_->base_title.c_str()) : "(none)",
            (void *)tab_,
            popup_id,
            (int)target_disposition,
            window_disposition_name(target_disposition),
            user_gesture ? 1 : 0,
            frame_name.c_str(),
            url.c_str());
    fprintf(stderr,
            "[ck-browser] OnBeforePopup features x=%d(xSet=%d) y=%d(ySet=%d) w=%d(wSet=%d) h=%d(hSet=%d) isPopup=%d\n",
            popupFeatures.x,
            popupFeatures.xSet,
            popupFeatures.y,
            popupFeatures.ySet,
            popupFeatures.width,
            popupFeatures.widthSet,
            popupFeatures.height,
            popupFeatures.heightSet,
            popupFeatures.isPopup);
    BrowserApp::instance().log_popup_features(popupFeatures);
    if (url.empty()) {
      return false;
    }
    if (BrowserApp::instance().is_devtools_url(url)) {
      fprintf(stderr, "[ck-browser] devtools url allowed (OnBeforePopup)\n");
      return false;
    }
    url = normalize_url(url.c_str());
    if (url.empty()) {
      return true;
    }

    bool is_small_popup = (popupFeatures.widthSet && popupFeatures.heightSet &&
                           popupFeatures.width > 0 && popupFeatures.height > 0 &&
                           popupFeatures.width <= 640 && popupFeatures.height <= 480);
    bool prefer_native_popup = popupFeatures.isPopup || is_small_popup;
    if (prefer_native_popup) {
      fprintf(stderr,
              "[ck-browser] OnBeforePopup letting native popup (native=%d width=%d height=%d)\n",
              prefer_native_popup ? 1 : 0,
              popupFeatures.width,
              popupFeatures.height);
      return false;
    }
    if (target_disposition == CEF_WOD_NEW_WINDOW ||
        target_disposition == CEF_WOD_OFF_THE_RECORD ||
        target_disposition == CEF_WOD_NEW_POPUP ||
        target_disposition == CEF_WOD_NEW_FOREGROUND_TAB ||
        target_disposition == CEF_WOD_NEW_BACKGROUND_TAB) {
      return BrowserApp::instance().route_url_through_ck_browser(browser, url, false);
    }
    return false;
  }

  bool OnProcessMessageReceived(CefRefPtr<CefBrowser> browser,
                                CefRefPtr<CefFrame> frame,
                                CefProcessId source_process,
                                CefRefPtr<CefProcessMessage> message) override {
    CEF_REQUIRE_UI_THREAD();
    (void)browser;
    (void)frame;
    (void)source_process;
    if (!tab_ || !message) return false;
    std::string name = message->GetName().ToString();
    if (name != "ck_theme_color") return false;
    CefRefPtr<CefListValue> args = message->GetArgumentList();
    if (!args || args->GetSize() < 6) return true;
    fprintf(stderr,
            "[ck-browser] theme color args size=%zu types=%d,%d,%d,%d,%d,%d\n",
            args->GetSize(),
            args->GetType(0),
            args->GetType(1),
            args->GetType(2),
            args->GetType(3),
            args->GetType(4),
            args->GetType(5));
    fprintf(stderr,
            "[ck-browser] theme color raw values r=%d g=%d b=%d source='%s' raw='%s' ready_raw='%s'\n",
            args->GetInt(0),
            args->GetInt(1),
            args->GetInt(2),
            args->GetString(3).ToString().c_str(),
            args->GetString(4).ToString().c_str(),
            args->GetString(5).ToString().c_str());
    int r = args->GetInt(0);
    int g = args->GetInt(1);
    int b = args->GetInt(2);
    std::string source;
    CefString source_val = args->GetString(3);
    if (!source_val.empty()) {
        source = source_val.ToString();
    }
    std::string raw_color;
    CefString raw_val = args->GetString(4);
    if (!raw_val.empty()) {
        raw_color = raw_val.ToString();
    }
    std::string ready_state;
    CefString ready_val = args->GetString(5);
    if (!ready_val.empty()) {
        ready_state = ready_val.ToString();
    }
    bool ready_complete = (ready_state == "complete" || ready_state == "interactive");
    std::string frame_url = frame ? frame->GetURL().ToString() : std::string();
    if (frame_url.empty()) frame_url = "(none)";
    fprintf(stderr,
            "[ck-browser] theme color tab=%s (%p) frame=%s url=%s rgb=%d,%d,%d source=%s raw='%s' readyState=%s\n",
            tab_->base_title.empty() ? "Tab" : tab_->base_title.c_str(),
            (void *)tab_,
            frame_url.c_str(),
            tab_->pending_url.empty() ? "(none)" : tab_->pending_url.c_str(),
            r, g, b,
            source.empty() ? "unknown" : source.c_str(),
            raw_color.empty() ? "(empty)" : raw_color.c_str(),
            ready_state.empty() ? "unknown" : ready_state.c_str());
    if (!ready_complete) {
      if (tab_->theme_color_ready_retry_count < kThemeColorReadyRetryLimit) {
        schedule_theme_color_request(tab_, 250);
        tab_->theme_color_ready_retry_count++;
        fprintf(stderr,
                "[ck-browser] theme color readyState not complete, retry %d for tab=%s\n",
                tab_->theme_color_ready_retry_count,
                tab_->base_title.empty() ? "Tab" : tab_->base_title.c_str());
      } else {
        fprintf(stderr,
                "[ck-browser] theme color readyState retry limit reached for tab=%s\n",
                tab_->base_title.empty() ? "Tab" : tab_->base_title.c_str());
      }
      return true;
    }
    if (r < 0) r = 0;
    if (g < 0) g = 0;
    if (b < 0) b = 0;
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    tab_->theme_r = (unsigned char)r;
    tab_->theme_g = (unsigned char)g;
    tab_->theme_b = (unsigned char)b;
    tab_->has_theme_color = true;
    if (tab_ == get_current_tab()) {
      apply_tab_theme_colors(tab_, true);
    }
    tab_->theme_color_ready_retry_count = 0;
    bool fallback = (source.empty() || source == "fallback" || raw_color.empty() || raw_color == "#ffffff");
    if (fallback && tab_) {
      if (tab_->theme_color_retry_count < kThemeColorRetryLimit) {
        schedule_theme_color_request(tab_, 250);
        tab_->theme_color_retry_count++;
        fprintf(stderr,
                "[ck-browser] theme color fallback detected, retry %d for tab=%s\n",
                tab_->theme_color_retry_count,
                tab_->base_title.empty() ? "Tab" : tab_->base_title.c_str());
      } else {
        fprintf(stderr,
                "[ck-browser] theme color fallback retry limit reached for tab=%s\n",
                tab_->base_title.empty() ? "Tab" : tab_->base_title.c_str());
      }
    } else if (!fallback && tab_) {
      tab_->theme_color_retry_count = 0;
      tab_->theme_color_ready_retry_count = 0;
    }
    return true;
  }

  bool DoClose(CefRefPtr<CefBrowser> browser) override {
    CEF_REQUIRE_UI_THREAD();
    (void)browser;
    return false;
  }

  void OnBeforeClose(CefRefPtr<CefBrowser> browser) override {
    CEF_REQUIRE_UI_THREAD();
    if (tab_ && tab_->browser == browser) {
      tab_->browser = nullptr;
    }
    BrowserApp::instance().notify_browser_closed("browser");
  }

  void detach_tab() {
    tab_ = nullptr;
  }

  void OnAddressChange(CefRefPtr<CefBrowser> browser,
                       CefRefPtr<CefFrame> frame,
                       const CefString &url) override {
    CEF_REQUIRE_UI_THREAD();
    (void)browser;
    if (!tab_ || !frame || !frame->IsMain()) return;
    BrowserApp::instance().handle_tab_address_change(tab_, url.ToString());
  }

  void OnStatusMessage(CefRefPtr<CefBrowser> browser, const CefString &value) override {
    CEF_REQUIRE_UI_THREAD();
    (void)browser;
    if (!tab_) return;
    std::string message = value.ToString();
    BrowserApp::instance().handle_tab_status_message(tab_, message);
  }

  void OnTitleChange(CefRefPtr<CefBrowser> browser,
                     const CefString &title) override {
    CEF_REQUIRE_UI_THREAD();
    (void)browser;
    if (!tab_) return;
    std::string new_title = title.ToString();
    BrowserApp::instance().handle_tab_title_change(tab_, new_title);
  }

  void OnFaviconURLChange(CefRefPtr<CefBrowser> browser,
                          const std::vector<CefString> &icon_urls) override {
    CEF_REQUIRE_UI_THREAD();
    (void)browser;
    if (!tab_) return;
    if (icon_urls.empty()) return;
    BrowserApp::instance().handle_tab_favicon_change(tab_, icon_urls[0].ToString());
  }

  void OnLoadingStateChange(CefRefPtr<CefBrowser> browser,
                            bool isLoading,
                            bool canGoBack,
                            bool canGoForward) override {
    CEF_REQUIRE_UI_THREAD();
    (void)browser;
    if (!tab_) return;
    BrowserApp::instance().handle_tab_loading_state_change(tab_, isLoading, canGoBack, canGoForward);
  }

  void OnLoadingProgressChange(CefRefPtr<CefBrowser> browser,
                               double progress) override {
    CEF_REQUIRE_UI_THREAD();
    (void)browser;
    if (!tab_) return;
    BrowserApp::instance().handle_tab_loading_progress(tab_, progress);
  }

  void OnFullscreenModeChange(CefRefPtr<CefBrowser> browser,
                              bool fullscreen) override {
    CEF_REQUIRE_UI_THREAD();
    (void)browser;
    if (!tab_) return;
    BrowserApp::instance().handle_tab_fullscreen_change(tab_, fullscreen);
  }

  void OnGotFocus(CefRefPtr<CefBrowser> browser) override {
    CEF_REQUIRE_UI_THREAD();
    (void)browser;
    if (!tab_) return;
    BrowserApp::instance().handle_tab_focus(tab_);
  }

  void OnFindResult(CefRefPtr<CefBrowser> browser,
                    int identifier,
                    int count,
                    const CefRect &selectionRect,
                    int activeMatchOrdinal,
                    bool finalUpdate) override {
    CEF_REQUIRE_UI_THREAD();
    (void)browser;
    (void)identifier;
    (void)selectionRect;
    if (!tab_) return;
    update_find_result_ui(tab_, count, activeMatchOrdinal, finalUpdate);
  }

  bool OnPreKeyEvent(CefRefPtr<CefBrowser> browser,
                     const CefKeyEvent &event,
                     CefEventHandle os_event,
                     bool *is_keyboard_shortcut) override {
    CEF_REQUIRE_UI_THREAD();
    (void)browser;
    (void)os_event;
    if (event.type == KEYEVENT_RAWKEYDOWN || event.type == KEYEVENT_KEYDOWN) {
      if (handle_browser_keyboard_shortcut(event.windows_key_code, event.modifiers)) {
        if (is_keyboard_shortcut) *is_keyboard_shortcut = false;
        return true;
      }
    }
    return false;
  }

  bool OnBeforeDownload(CefRefPtr<CefBrowser> browser,
                        CefRefPtr<CefDownloadItem> download_item,
                        const CefString &suggested_name,
                        CefRefPtr<CefBeforeDownloadCallback> callback) override {
    CEF_REQUIRE_UI_THREAD();
    (void)browser;
    return ck_browser_handle_before_download(download_item, suggested_name, callback);
  }

  void OnDownloadUpdated(CefRefPtr<CefBrowser> browser,
                         CefRefPtr<CefDownloadItem> download_item,
                         CefRefPtr<CefDownloadItemCallback> callback) override {
    CEF_REQUIRE_UI_THREAD();
    (void)browser;
    ck_browser_handle_download_updated(download_item, callback);
  }

  bool OnDragEnter(CefRefPtr<CefBrowser> browser,
                   CefRefPtr<CefDragData> dragData,
                   CefDragHandler::DragOperationsMask mask) override {
    CEF_REQUIRE_UI_THREAD();
    (void)browser;
    (void)mask;
    if (dragData && dragData->IsFile()) {
      std::vector<CefString> paths;
      if (dragData->GetFilePaths(paths) && !paths.empty()) {
        std::string p = paths[0].ToString();
        if (!p.empty() && p[0] == '/') {
          open_url_in_new_tab("file://" + p, true);
          return true;
        }
      }
    }
    return false;
  }

  bool OnJSDialog(CefRefPtr<CefBrowser> browser,
                  const CefString &origin_url,
                  JSDialogType dialog_type,
                  const CefString &message_text,
                  const CefString &default_prompt_text,
                  CefRefPtr<CefJSDialogCallback> callback,
                  bool &suppress_message) override {
    CEF_REQUIRE_UI_THREAD();
    (void)browser;
    suppress_message = false;
    return ck_browser_handle_js_dialog(origin_url.ToString(),
                                       dialog_type,
                                       message_text.ToString(),
                                       default_prompt_text.ToString(),
                                       callback);
  }

  bool OnBeforeUnloadDialog(CefRefPtr<CefBrowser> browser,
                            const CefString &message_text,
                            bool is_reload,
                            CefRefPtr<CefJSDialogCallback> callback) override {
    CEF_REQUIRE_UI_THREAD();
    (void)browser;
    return ck_browser_handle_before_unload_dialog(message_text.ToString(), is_reload, callback);
  }

  bool OnFileDialog(CefRefPtr<CefBrowser> browser,
                    FileDialogMode mode,
                    const CefString &title,
                    const CefString &default_file_path,
                    const std::vector<CefString> &accept_filters,
                    const std::vector<CefString> &accept_extensions,
                    const std::vector<CefString> &accept_descriptions,
                    CefRefPtr<CefFileDialogCallback> callback) override {
    CEF_REQUIRE_UI_THREAD();
    (void)browser;
    (void)accept_filters;
    (void)accept_extensions;
    (void)accept_descriptions;
    return ck_browser_handle_file_dialog(mode, title.ToString(), default_file_path.ToString(), callback);
  }

  bool GetAuthCredentials(CefRefPtr<CefBrowser> browser,
                          const CefString &origin_url,
                          bool isProxy,
                          const CefString &host,
                          int port,
                          const CefString &realm,
                          const CefString &scheme,
                          CefRefPtr<CefAuthCallback> callback) override {
    CEF_REQUIRE_UI_THREAD();
    (void)browser;
    (void)origin_url;
    (void)isProxy;
    (void)scheme;
    return ck_browser_handle_auth_credentials(host.ToString(), port, realm.ToString(), callback);
  }

  bool OnShowPermissionPrompt(CefRefPtr<CefBrowser> browser,
                              uint64_t prompt_id,
                              const CefString &requesting_origin,
                              uint32_t requested_permissions,
                              CefRefPtr<CefPermissionPromptCallback> callback) override {
    CEF_REQUIRE_UI_THREAD();
    (void)browser;
    (void)prompt_id;
    return ck_browser_handle_permission_prompt(requesting_origin.ToString(),
                                               requested_permissions,
                                               callback);
  }

  private:
	  BrowserTab *tab_ = NULL;
	  int default_open_link_new_tab_cmd_ = -1;
	  int default_open_link_new_window_cmd_ = -1;
	  std::vector<int> inspect_element_cmds_;
	  int last_context_x_ = 0;
	  int last_context_y_ = 0;
	  std::string last_context_link_url_;
	  IMPLEMENT_REFCOUNTING(BrowserClient);
};

class CkCefApp : public CefApp, public CefRenderProcessHandler {
 public:
  CefRefPtr<CefRenderProcessHandler> GetRenderProcessHandler() override { return this; }

  void OnBeforeCommandLineProcessing(const CefString &process_type,
                                     CefRefPtr<CefCommandLine> command_line) override {
    if (!command_line) return;
    if (process_type.empty()) {
      if (!command_line->HasSwitch("password-store")) {
        command_line->AppendSwitchWithValue("password-store", "basic");
      }
      if (!command_line->HasSwitch("use-mock-keychain")) {
        command_line->AppendSwitch("use-mock-keychain");
      }
      char *pmode = config_read_string("ck-browser.conf", "proxy_mode", "system");
      if (pmode) {
        if (strcmp(pmode, "direct") == 0) {
          command_line->AppendSwitch("no-proxy-server");
        } else if (strcmp(pmode, "manual") == 0) {
          char *pserver = config_read_string("ck-browser.conf", "proxy_server", "");
          if (pserver && pserver[0] != '\0') {
            command_line->AppendSwitchWithValue("proxy-server", pserver);
          }
          if (pserver) free(pserver);
        }
        free(pmode);
      }
    }
    bool under_wayland = BrowserApp::instance().running_under_wayland();
    bool use_osr = BrowserApp::instance().use_wayland_osr();
    if (use_osr) {
      if (!command_line->HasSwitch("ozone-platform")) {
        command_line->AppendSwitchWithValue("ozone-platform", "headless");
      }
    } else if (under_wayland) {
      if (!command_line->HasSwitch("ozone-platform")) {
        command_line->AppendSwitchWithValue("ozone-platform", "x11");
      }
      if (!command_line->HasSwitch("ozone-platform-hint")) {
        command_line->AppendSwitchWithValue("ozone-platform-hint", "x11");
      }
    }
    bool disable_gpu = BrowserApp::instance().should_disable_gpu();
    if (use_osr && !disable_gpu) {
      if (!command_line->HasSwitch("use-gl")) {
        command_line->AppendSwitchWithValue("use-gl", "angle");
      }
      if (!command_line->HasSwitch("use-angle")) {
        command_line->AppendSwitchWithValue("use-angle", "gles-egl");
      }
    }
    if (disable_gpu) {
      if (!command_line->HasSwitch("disable-gpu")) {
        command_line->AppendSwitch("disable-gpu");
      }
      if (!command_line->HasSwitch("disable-gpu-compositing")) {
        command_line->AppendSwitch("disable-gpu-compositing");
      }
    }
  }

  bool OnProcessMessageReceived(CefRefPtr<CefBrowser> browser,
                                CefRefPtr<CefFrame> frame,
                                CefProcessId source_process,
                                CefRefPtr<CefProcessMessage> message) override {
    (void)browser;
    (void)source_process;
    if (!frame || !message) return false;
    std::string name = message->GetName().ToString();
    fprintf(stderr,
            "[ck-renderer] got message=%s frame=%s url=%s\n",
            name.c_str(),
            frame->IsMain() ? "main" : "sub",
            frame->GetURL().ToString().c_str());
    fflush(stderr);
    if (name != "ck_request_theme_color") return false;

    CefRefPtr<CefV8Context> ctx = frame->GetV8Context();
    if (!ctx || !ctx->IsValid()) return true;
    if (!ctx->Enter()) return true;

    CefRefPtr<CefV8Value> retval;
    CefRefPtr<CefV8Exception> exception;

const char *code = R"JS(
(function(){
  function parseColorString(value){
    if(!value) return null;
    var text=String(value).trim();
    if(!text) return null;
    var hex=text.match(/^#([0-9a-f]{3}|[0-9a-f]{6})$/i);
    if(hex){
      var digits=hex[1];
      if(digits.length===3){
        digits=digits[0]+digits[0]+digits[1]+digits[1]+digits[2]+digits[2];
      }
      return [
        parseInt(digits.slice(0,2),16),
        parseInt(digits.slice(2,4),16),
        parseInt(digits.slice(4,6),16)
      ];
    }
    var rgb=text.match(/^rgba?\(([^)]+)\)/i);
    if(rgb){
      var parts=rgb[1].split(',').map(function(p){ return p.trim(); });
      if(parts.length>=3){
        var r=parseInt(parts[0],10), g=parseInt(parts[1],10), b=parseInt(parts[2],10);
        if(!isNaN(r)&&!isNaN(g)&&!isNaN(b)) return [r,g,b];
      }
    }
    return null;
  }

  function norm(c){
    var parsed=parseColorString(c);
    if(parsed) return parsed;
    var d=document.createElement('div');
    d.style.color=String(c||'');
    (document.body||document.documentElement).appendChild(d);
    var s=getComputedStyle(d).color||'';
    if(d.parentNode) d.parentNode.removeChild(d);
    var m=s.match(/rgba?\((\d+)\s*,\s*(\d+)\s*,\s*(\d+)/);
    if(m) return [parseInt(m[1],10),parseInt(m[2],10),parseInt(m[3],10)];
    return null;
  }

  function isTransparent(value){
    if(value==null) return true;
    var s=String(value).trim().toLowerCase();
    if(!s) return true;
    if(s==='transparent') return true;
    if(s.indexOf('rgba(')===0){
      var inner=s.slice(5,-1).split(',');
      if(inner.length===4){
        var a=parseFloat(inner[3]);
        return !isFinite(a) ? false : a<=0;
      }
    }
    if(s.indexOf('/')!==-1 && s.indexOf('rgb')===0){
      var slash=s.split('/');
      if(slash.length===2){
        var a2=parseFloat(slash[1]);
        if(isFinite(a2)) return a2<=0;
      }
    }
    return false;
  }

  var logs=[];
  logs.push('readyState:'+(document.readyState||'unknown'));

  var chosen = { value: null, source: 'fallback' };

  function consider(value, sourceLabel){
    if(chosen.value!=null) return;
    if(value==null) return;
    var v=String(value).trim();
    if(!v) return;
    if(isTransparent(v)) {
      logs.push(sourceLabel+' ignored (transparent)');
      return;
    }
    chosen.value=v;
    chosen.source=sourceLabel;
  }

  var meta=document.querySelector('meta[name="theme-color"]');
  if(meta && meta.content!=null) {
    logs.push('meta='+meta.content);
    consider(meta.content,'meta');
  }

  var htmlBg=getComputedStyle(document.documentElement).backgroundColor||'';
  logs.push('htmlBackground:'+htmlBg);
  consider(htmlBg,'html');

  if(document.body){
    var bodyBg=getComputedStyle(document.body).backgroundColor||'';
    logs.push('bodyBackground:'+bodyBg);
    consider(bodyBg,'body');
  }

  var used = (chosen.value!=null) ? chosen.value : '#ffffff';
  var source = chosen.source;

  var rgb = norm(used) || [255,255,255];
  logs.push('used='+used);

  if(window.console && console.log){
    console.log('[ck-theme-color] '+logs.join(' | '));
  }

  rgb.push(source);
  rgb.push(used);
  rgb.push(document.readyState||'unknown');
  return rgb;
})()
)JS";



    bool ok = ctx->Eval(code, "ck_theme_color.js", 1, retval, exception);
    const char *result_type = "null";
    if (retval) {
      if (retval->IsArray()) {
        result_type = "array";
      } else if (retval->IsString()) {
        result_type = "string";
      } else {
        result_type = "other";
      }
    }
    fprintf(stderr,
            "[ck-renderer] Eval ok=%d resultType=%s hasException=%d\n",
            ok ? 1 : 0,
            result_type,
            exception ? 1 : 0);
    if (exception) {
      fprintf(stderr,
              "[ck-renderer] JS exception: %s @ %s:%d\n",
              exception->GetMessage().ToString().c_str(),
              exception->GetScriptResourceName().ToString().c_str(),
              exception->GetLineNumber());
    }
    fflush(stderr);

    if (!ok || !retval || !retval->IsArray()) {
      ctx->Exit();
      return true;
    }

    int r = 255, g = 255, b = 255;
    CefRefPtr<CefV8Value> v0 = retval->GetValue(0);
    CefRefPtr<CefV8Value> v1 = retval->GetValue(1);
    CefRefPtr<CefV8Value> v2 = retval->GetValue(2);
    auto extract_number = [](CefRefPtr<CefV8Value> value, int fallback) {
      if (!value) {
        fprintf(stderr,
                "[ck-renderer] extract_number: value is null, returning fallback=%d\n",
                fallback);
        return fallback;
      }
      if (value->IsInt()) return value->GetIntValue();
      if (value->IsDouble()) return (int)std::round(value->GetDoubleValue());
      if (value->IsBool()) return value->GetBoolValue() ? 1 : 0;
      if (value->IsString()) {
        try {
          double parsed = std::stod(value->GetStringValue().ToString());
          return (int)std::round(parsed);
        } catch (...) {
          return fallback;
        }
      }
      return fallback;
    };
    r = extract_number(v0, r);
    g = extract_number(v1, g);
    b = extract_number(v2, b);
    std::string source_str;
    CefRefPtr<CefV8Value> v3 = retval->GetValue(3);
    if (v3 && v3->IsString()) {
        // log the actual string
        fprintf(stderr,
                "[ck-renderer] theme color raw source string='%s' (v3)\n",
                v3->GetStringValue().ToString().c_str());
      source_str = v3->GetStringValue().ToString();
    }
    std::string raw_str;
    CefRefPtr<CefV8Value> v4 = retval->GetValue(4);
    if (v4 && v4->IsString()) {
        fprintf(stderr,
                "[ck-renderer] theme color raw color string='%s' (v4)\n",
                v4->GetStringValue().ToString().c_str());
      raw_str = v4->GetStringValue().ToString();
    }
    std::string ready_state;
    CefRefPtr<CefV8Value> v5 = retval->GetValue(5);
    if (v5 && v5->IsString()) {
        fprintf(stderr,
                "[ck-renderer] theme color ready state string='%s' (v5)\n",
                v5->GetStringValue().ToString().c_str());
      ready_state = v5->GetStringValue().ToString();
    }
    fprintf(stderr,
            "[ck-browser] renderer theme color rgb=%d,%d,%d source=%s raw='%s' readyState=%s\n",
            r,
            g,
            b,
            source_str.empty() ? "fallback" : source_str.c_str(),
            raw_str.empty() ? "(empty)" : raw_str.c_str(),
            ready_state.empty() ? "unknown" : ready_state.c_str());
    if (r < 0) r = 0;
    if (g < 0) g = 0;
    if (b < 0) b = 0;
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;

    ctx->Exit();


    CefRefPtr<CefProcessMessage> reply = CefProcessMessage::Create("ck_theme_color");
    CefRefPtr<CefListValue> args = reply->GetArgumentList();
    args->SetInt(0, r);
    args->SetInt(1, g);
    args->SetInt(2, b);
    args->SetString(3, source_str.empty() ? "fallback" : source_str.c_str());
    args->SetString(4, raw_str.empty() ? "#ffffff" : raw_str.c_str());
    args->SetString(5, ready_state.empty() ? "unknown" : ready_state.c_str());
    frame->SendProcessMessage(PID_BROWSER, reply);
    return true;
  }

 private:
  IMPLEMENT_REFCOUNTING(CkCefApp);
};

CefRefPtr<CkCefApp> g_cef_app;

CefRefPtr<CefApp> ensure_cef_app()
{
    if (!g_cef_app) {
        g_cef_app = new CkCefApp();
    }
    return g_cef_app;
}

// BrowserClient is defined in this translation unit, so conversions are safe here.
CefRefPtr<CefClient> create_browser_client(BrowserTab *tab)
{
    return new BrowserClient(tab);
}

void detach_browser_client(const CefRefPtr<CefClient> &client)
{
    if (!client) return;
    BrowserClient *browser_client = static_cast<BrowserClient *>(client.get());
    if (browser_client) {
        browser_client->detach_tab();
    }
}

bool BrowserApp::build_path_from_dir(const char *dir, const char *suffix, char *buffer, size_t buffer_len) const
{
    if (!buffer || buffer_len == 0) return false;
    buffer[0] = '\0';
    if (!dir || dir[0] == '\0') return false;
    size_t dir_len = strnlen(dir, PATH_MAX);
    if (suffix && suffix[0]) {
        size_t suffix_len = strlen(suffix);
        if (dir_len + 1 + suffix_len + 1 > buffer_len) {
            return false;
        }
        memcpy(buffer, dir, dir_len);
        buffer[dir_len] = '/';
        memcpy(buffer + dir_len + 1, suffix, suffix_len);
        buffer[dir_len + 1 + suffix_len] = '\0';
    } else {
        if (dir_len + 1 > buffer_len) {
            return false;
        }
        memcpy(buffer, dir, dir_len);
        buffer[dir_len] = '\0';
    }
    return true;
}

void BrowserApp::build_cwd_path(char *buffer, size_t buffer_len, const char *suffix) const
{
    if (!buffer || buffer_len == 0) return;
    char cwd[PATH_MAX];
    if (!getcwd(cwd, sizeof(cwd))) {
        buffer[0] = '\0';
        return;
    }
    if (!build_path_from_dir(cwd, suffix, buffer, buffer_len)) {
        buffer[0] = '\0';
    }
}

bool BrowserApp::dir_has_files(const char *path) const
{
    if (!path || path[0] == '\0') return false;
    DIR *dir = opendir(path);
    if (!dir) return false;
    struct dirent *entry = NULL;
    bool has_files = false;
    while ((entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
            continue;
        }
        has_files = true;
        break;
    }
    closedir(dir);
    return has_files;
}

bool BrowserApp::file_exists(const char *path) const
{
    if (!path || path[0] == '\0') return false;
    return access(path, R_OK) == 0;
}

void BrowserApp::get_exe_path(char *buffer, size_t buffer_len) const
{
    if (!buffer || buffer_len == 0) return;
    ssize_t len = readlink("/proc/self/exe", buffer, buffer_len - 1);
    if (len < 0) {
        buffer[0] = '\0';
        return;
    }
    buffer[len] = '\0';
}

bool BrowserApp::find_existing_path(char *buffer, size_t buffer_len, const char *suffix) const
{
    if (!buffer || buffer_len == 0 || !suffix || suffix[0] == '\0') return false;
    buffer[0] = '\0';
    char candidate[PATH_MAX];
    char cwd[PATH_MAX];
    if (getcwd(cwd, sizeof(cwd))) {
        if (build_path_from_dir(cwd, suffix, candidate, sizeof(candidate)) &&
            dir_has_files(candidate)) {
            strncpy(buffer, candidate, buffer_len);
            buffer[buffer_len - 1] = '\0';
            return true;
        }
    }
    char exe_path[PATH_MAX];
    get_exe_path(exe_path, sizeof(exe_path));
    if (exe_path[0] != '\0') {
        std::filesystem::path parent = std::filesystem::path(exe_path).parent_path();
        std::filesystem::path previous;
        while (!parent.empty() && parent != previous) {
            std::string base = parent.string();
            if (build_path_from_dir(base.c_str(), suffix, candidate, sizeof(candidate)) &&
                dir_has_files(candidate)) {
                strncpy(buffer, candidate, buffer_len);
                buffer[buffer_len - 1] = '\0';
                return true;
            }
            previous = parent;
            parent = parent.parent_path();
        }
    }
    return false;
}

BrowserPaths BrowserApp::discover_cef_paths() const
{
    BrowserPaths paths;
    char resources_path[PATH_MAX] = {0};
    const char *env_cef = getenv("CK_CEF_PATH");
    if (env_cef && env_cef[0]) {
        char cand[PATH_MAX];
        if (build_path_from_dir(env_cef, "resources", cand, sizeof(cand)) && dir_has_files(cand)) {
            snprintf(resources_path, sizeof(resources_path), "%s", cand);
        }
    }
    if (!resources_path[0] &&
        !find_existing_path(resources_path, sizeof(resources_path), "third_party/cef/resources") &&
        !find_existing_path(resources_path, sizeof(resources_path), "lib/ck-browser/resources") &&
        !find_existing_path(resources_path, sizeof(resources_path), "local/lib/ck-browser/resources")) {
        if (dir_has_files("/usr/lib/ck-browser/resources")) {
            snprintf(resources_path, sizeof(resources_path), "%s", "/usr/lib/ck-browser/resources");
        } else if (dir_has_files("/usr/local/lib/ck-browser/resources")) {
            snprintf(resources_path, sizeof(resources_path), "%s", "/usr/local/lib/ck-browser/resources");
        } else if (dir_has_files("/var/tmp/ck-wayland-build/wp00/apps-src/third_party/cef/resources")) {
            snprintf(resources_path, sizeof(resources_path), "%s", "/var/tmp/ck-wayland-build/wp00/apps-src/third_party/cef/resources");
        } else {
            build_cwd_path(resources_path, sizeof(resources_path), "third_party/cef/resources");
        }
    }
    if (resources_path[0]) {
        paths.resources_path = resources_path;
    }

    char locales_path[PATH_MAX] = {0};
    if (resources_path[0]) {
        char sub_loc[PATH_MAX];
        if (build_path_from_dir(resources_path, "locales", sub_loc, sizeof(sub_loc)) && dir_has_files(sub_loc)) {
            snprintf(locales_path, sizeof(locales_path), "%s", sub_loc);
        }
    }
    if (!locales_path[0] && env_cef && env_cef[0]) {
        char cand[PATH_MAX];
        if (build_path_from_dir(env_cef, "locales", cand, sizeof(cand)) && dir_has_files(cand)) {
            snprintf(locales_path, sizeof(locales_path), "%s", cand);
        }
    }
    if (!locales_path[0] &&
        !find_existing_path(locales_path, sizeof(locales_path), "third_party/cef/locales") &&
        !find_existing_path(locales_path, sizeof(locales_path), "lib/ck-browser/locales") &&
        !find_existing_path(locales_path, sizeof(locales_path), "lib/ck-browser/resources/locales") &&
        !find_existing_path(locales_path, sizeof(locales_path), "local/lib/ck-browser/locales") &&
        !find_existing_path(locales_path, sizeof(locales_path), "local/lib/ck-browser/resources/locales") &&
        !find_existing_path(locales_path, sizeof(locales_path), "third_party/cef/resources/locales")) {
        if (dir_has_files("/usr/lib/ck-browser/resources/locales")) {
            snprintf(locales_path, sizeof(locales_path), "%s", "/usr/lib/ck-browser/resources/locales");
        } else if (dir_has_files("/usr/lib/ck-browser/locales")) {
            snprintf(locales_path, sizeof(locales_path), "%s", "/usr/lib/ck-browser/locales");
        } else if (dir_has_files("/usr/local/lib/ck-browser/resources/locales")) {
            snprintf(locales_path, sizeof(locales_path), "%s", "/usr/local/lib/ck-browser/resources/locales");
        } else if (dir_has_files("/usr/local/lib/ck-browser/locales")) {
            snprintf(locales_path, sizeof(locales_path), "%s", "/usr/local/lib/ck-browser/locales");
        } else if (dir_has_files("/var/tmp/ck-wayland-build/wp00/apps-src/third_party/cef/resources/locales")) {
            snprintf(locales_path, sizeof(locales_path), "%s", "/var/tmp/ck-wayland-build/wp00/apps-src/third_party/cef/resources/locales");
        } else {
            build_cwd_path(locales_path, sizeof(locales_path), "third_party/cef/locales");
        }
    }
    if (locales_path[0]) {
        paths.locales_path = locales_path;
    }

    char exe_path[PATH_MAX];
    get_exe_path(exe_path, sizeof(exe_path));
    if (exe_path[0]) {
        paths.subprocess_path = exe_path;
    }

    return paths;
}

void BrowserApp::report_cef_resource_status(const char *resources_path, const char *locales_path) const
{
    const char *resource_dir = resources_path ? resources_path : "(null)";
    const char *locales_dir = locales_path ? locales_path : "(null)";
    fprintf(stderr, "[ck-browser] CEF resources_dir_path=%s\n", resource_dir);
    fprintf(stderr, "[ck-browser] CEF locales_dir_path=%s\n", locales_dir);
    if (resources_path && resources_path[0]) {
        char icu_path[PATH_MAX];
        size_t res_len = strnlen(resources_path, sizeof(icu_path));
        const char *suffix = "/icudtl.dat";
        size_t suffix_len = strlen(suffix);
        if (res_len + suffix_len + 1 <= sizeof(icu_path)) {
            memcpy(icu_path, resources_path, res_len);
            memcpy(icu_path + res_len, suffix, suffix_len);
            icu_path[res_len + suffix_len] = '\0';
        } else {
            icu_path[0] = '\0';
        }
        if (!icu_path[0] || !file_exists(icu_path)) {
            fprintf(stderr, "[ck-browser] Missing ICU data file: %s\n", icu_path);
        } else {
            int fd = open(icu_path, O_RDONLY);
            if (fd < 0) {
                fprintf(stderr, "[ck-browser] Unable to open ICU data file: %s\n", icu_path);
            } else {
                close(fd);
            }
        }
    }
}

void BrowserApp::dump_cef_env_and_args(int argc, char *argv[]) const
{
    fprintf(stderr, "[ck-browser] argv:\n");
    for (int i = 0; i < argc; ++i) {
        fprintf(stderr, "  argv[%d]=%s\n", i, argv[i] ? argv[i] : "(null)");
    }
    const char *envs[] = {
        "ICU_DATA",
        "ICU_DATA_FILE",
        "CHROME_VERSION_EXTRA",
        "LD_LIBRARY_PATH",
        "CEF_RESOURCE_PATH",
        "CEF_LOCALES_PATH",
        "DISPLAY",
        "WAYLAND_DISPLAY",
        "XDG_SESSION_TYPE",
        "CK_BROWSER_XWAYLAND",
        NULL
    };
    fprintf(stderr, "[ck-browser] env:\n");
    for (const char **env = envs; *env; ++env) {
        const char *val = getenv(*env);
        fprintf(stderr, "  %s=%s\n", *env, val ? val : "(unset)");
    }
}

bool BrowserApp::parse_cache_suffix_arg(int argc, char *argv[], std::string *out_suffix) const
{
    if (!out_suffix) return false;
    out_suffix->clear();
    const char *prefix = "--ck-cache-suffix=";
    for (int i = 1; i < argc; ++i) {
        const char *arg = argv[i];
        if (!arg) continue;
        if (strncmp(arg, prefix, strlen(prefix)) == 0) {
            *out_suffix = std::string(arg + strlen(prefix));
            break;
        }
        if (strcmp(arg, "--ck-cache-suffix") == 0 && i + 1 < argc && argv[i + 1]) {
            *out_suffix = std::string(argv[i + 1]);
            break;
        }
    }
    if (out_suffix->empty()) return false;
    for (char &c : *out_suffix) {
        bool ok = ((c >= '0' && c <= '9') ||
                   (c >= 'A' && c <= 'Z') ||
                   (c >= 'a' && c <= 'z') ||
                   c == '-' ||
                   c == '_');
        if (!ok) c = '_';
    }
    return true;
}

void BrowserApp::build_cef_argv(int argc, char *argv[], std::vector<char *> *out_argv) const
{
    if (!out_argv) return;
    out_argv->clear();
    if (argc <= 0 || !argv) return;
    out_argv->reserve((size_t)argc);
    out_argv->push_back(argv[0]);

    static char s_ozone_x11[] = "--ozone-platform=x11";
    static char s_ozone_headless[] = "--ozone-platform=headless";
    static char s_pw_basic[] = "--password-store=basic";
    bool has_ozone = false;
    bool has_pw_store = false;
    bool is_subproc = false;
    for (int i = 1; i < argc; ++i) {
        const char *arg = argv[i];
        if (!arg) continue;
        if (strncmp(arg, "--type=", 7) == 0) {
            is_subproc = true;
        }
        if (strncmp(arg, "--ozone-platform", 16) == 0) {
            has_ozone = true;
        }
        if (strncmp(arg, "--password-store", 16) == 0) {
            has_pw_store = true;
        }

        if (!is_subproc && (strcmp(arg, "-session") == 0 || strcmp(arg, "-geometry") == 0 ||
                            strcmp(arg, "-display") == 0 || strcmp(arg, "-title") == 0)) {
            if (i + 1 < argc) i++;
            continue;
        }

        const char *open_url_prefix = "--ck-open-url=";
        if (strncmp(arg, open_url_prefix, strlen(open_url_prefix)) == 0) {
            continue;
        }
        if (strcmp(arg, "--ck-open-url") == 0) {
            if (i + 1 < argc) i++;
            continue;
        }

        if (strcmp(arg, "--ck-private") == 0 || strcmp(arg, "--ck-new-window") == 0) {
            continue;
        }
        const char *cache_prefix = "--ck-cache-suffix=";
        if (strncmp(arg, cache_prefix, strlen(cache_prefix)) == 0) {
            continue;
        }
        if (strcmp(arg, "--ck-cache-suffix") == 0) {
            if (i + 1 < argc) i++;
            continue;
        }

        out_argv->push_back(argv[i]);
    }
    if (!has_ozone) {
        if (motif_wayland_active_) {
            out_argv->push_back(s_ozone_headless);
        } else if (running_under_wayland_) {
            /* ck-browser embeds CEF inside an X11 Motif DrawingArea XID; force X11 Ozone under Wayland */
            out_argv->push_back(s_ozone_x11);
        }
    }
    if (!is_subproc && !has_pw_store) {
        out_argv->push_back(s_pw_basic);
    }
}

bool BrowserApp::has_opengl_support() const
{
    const char *libs[] = {"libGL.so.1", "libGL.so", NULL};
    for (const char **it = libs; *it; ++it) {
        void *handle = dlopen(*it, RTLD_LAZY | RTLD_LOCAL);
        if (!handle) continue;
        void *sym = dlsym(handle, "glXGetCurrentContext");
        dlclose(handle);
        if (sym) return true;
    }
    return false;
}

#if defined(__linux__)
static bool has_usable_3d_render_node()
{
    static int cached = -1;
    if (cached >= 0) return cached == 1;

    static const char *const k2dOnlyDrivers[] = {
        "vkms", "simpledrm", "bochs-drm", "qxl", "cirrus",
        "ast", "mgag200", "udl", "evdi", nullptr
    };
    bool found_3d = false;
    for (int idx = 128; idx < 136 && !found_3d; ++idx) {
        char dev[64];
        snprintf(dev, sizeof(dev), "/dev/dri/renderD%d", idx);
        int fd = open(dev, O_RDWR | O_CLOEXEC);
        if (fd < 0) continue;

        char drv_name[64] = {0};
        struct drm_version ver;
        memset(&ver, 0, sizeof(ver));
        ver.name_len = sizeof(drv_name) - 1;
        ver.name = drv_name;
        bool ok = (ioctl(fd, DRM_IOCTL_VERSION, &ver) == 0 && drv_name[0] != '\0');
        if (ok) {
            for (int k = 0; k2dOnlyDrivers[k]; ++k) {
                if (strcmp(drv_name, k2dOnlyDrivers[k]) == 0) {
                    ok = false;
                    break;
                }
            }
        }
        if (ok && strcmp(drv_name, "virtio_gpu") == 0) {
            struct drm_virtgpu_getparam gp;
            memset(&gp, 0, sizeof(gp));
            gp.param = VIRTGPU_PARAM_3D_FEATURES;
            uint64_t val = 0;
            gp.value = (uint64_t)(uintptr_t)&val;
            if (ioctl(fd, DRM_IOCTL_VIRTGPU_GETPARAM, &gp) != 0 || val == 0) {
                ok = false;
            }
        }
        close(fd);
        if (ok) {
            found_3d = true;
        }
    }
    cached = found_3d ? 1 : 0;
    return found_3d;
}
#endif

bool BrowserApp::should_disable_gpu() const
{
    if (!has_opengl_support()) return true;
    const char *enable_gpu = getenv("CK_BROWSER_ENABLE_GPU");
    if (ck_browser_env_should_disable_gpu(getenv("WLR_RENDERER"),
                                          getenv("DTWM_WAYLAND_RENDERER"),
                                          getenv("LIBGL_ALWAYS_SOFTWARE"),
                                          enable_gpu,
                                          getenv("CK_BROWSER_DISABLE_GPU"))) {
        return true;
    }
#if defined(__linux__)
    if (use_wayland_osr() && !(enable_gpu && strcmp(enable_gpu, "1") == 0)) {
        if (!has_usable_3d_render_node()) {
            return true;
        }
    }
#endif
    return false;
}

void BrowserApp::apply_gpu_switches(bool disable_gpu) const
{
    if (!disable_gpu) return;
    CefRefPtr<CefCommandLine> global = CefCommandLine::GetGlobalCommandLine();
    if (!global) return;
    global->AppendSwitch("disable-gpu");
    global->AppendSwitch("disable-software-rasterizer");
    global->AppendSwitch("disable-gpu-compositing");
}

std::string BrowserApp::build_cache_path(const std::string &suffix) const
{
    char cwd_build[PATH_MAX];
    build_cwd_path(cwd_build, sizeof(cwd_build), "build");
    std::string cache_path;
    struct stat st;
    if (cwd_build[0] != '\0' && stat(cwd_build, &st) == 0 && S_ISDIR(st.st_mode) && access(cwd_build, W_OK) == 0) {
        char cache_base[PATH_MAX];
        build_cwd_path(cache_base, sizeof(cache_base), "build/ck-browser-cache");
        cache_path = cache_base;
    } else {
        const char *xdg_cache = getenv("XDG_CACHE_HOME");
        const char *home = getenv("HOME");
        char base_dir[PATH_MAX] = {0};
        if (xdg_cache && xdg_cache[0]) {
            snprintf(base_dir, sizeof(base_dir), "%s", xdg_cache);
            mkdir(base_dir, 0755);
        } else if (home && home[0]) {
            snprintf(base_dir, sizeof(base_dir), "%s/.cache", home);
            mkdir(base_dir, 0755);
        }
        if (base_dir[0]) {
            char ck_dir[PATH_MAX];
            snprintf(ck_dir, sizeof(ck_dir), "%s/ck-core", base_dir);
            mkdir(ck_dir, 0755);
            cache_path = std::string(ck_dir) + "/ck-browser-cache";
        }
    }
    if (cache_path.empty()) {
        return std::string();
    }
    if (!suffix.empty()) {
        cache_path.push_back('-');
        cache_path.append(suffix);
    }
    mkdir(cache_path.c_str(), 0755);
    return cache_path;
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((no_stack_protector))
#endif
int BrowserApp::run_cef_preflight(int argc, char *argv[], CefRefPtr<CefApp> cef_app, BrowserPreflightState *state) const
{
    if (!state) return -1;
    state->homepage_url = load_homepage_file();
    state->cef_paths = discover_cef_paths();
    bool force_disable_gpu = should_disable_gpu();
    state->force_disable_gpu = force_disable_gpu;
    if (force_disable_gpu) {
        fprintf(stderr,
                "[ck-browser] software rendering selected (%s), forcing --disable-gpu\n",
                !has_opengl_support() ? "libGL missing" : "software compositor/override");
    } else {
        fprintf(stderr, "[ck-browser] OpenGL stack present, GPU acceleration enabled\n");
    }
    apply_gpu_switches(force_disable_gpu);
    state->session_data = prepare_session(argc, argv);

    build_cef_argv(argc, argv, &state->cef_argv);
    fprintf(stderr, "[ck-browser] cef args:");
    for (size_t i = 0; i < state->cef_argv.size(); ++i) {
        fprintf(stderr, " %s", state->cef_argv[i] ? state->cef_argv[i] : "(null)");
    }
    fprintf(stderr, "\n");
    CefMainArgs main_args((int)state->cef_argv.size(), state->cef_argv.data());
    if (force_disable_gpu) {
        apply_gpu_switches(force_disable_gpu);
    }
    fprintf(stderr, "[ck-browser] calling cef_execute_process\n");
    int exit_code = CefExecuteProcess(main_args, cef_app, nullptr);
    fprintf(stderr, "[ck-browser] cef_execute_process result=%d\n", exit_code);
    if (exit_code >= 0) {
        /*
         * Chromium's --change-stack-guard-on-fork rotates the glibc TLS stack
         * canary inside forked zygote children while our outer C++ frames are
         * already live. Terminate immediately via _exit() rather than
         * unwinding stack frames whose saved canary no longer matches.
         */
        fflush(NULL);
        _exit(exit_code);
    }

    state->has_startup_url = parse_startup_url_arg(argc, argv, &state->startup_url);
    state->no_sandbox_requested = ck_browser_has_no_sandbox_arg(argc, argv);
    parse_cache_suffix_arg(argc, argv, &state->cache_suffix);
    for (int i = 1; i < argc; ++i) {
        if (!argv[i]) continue;
        if (strcmp(argv[i], "--ck-private") == 0) {
            state->private_mode = true;
        } else if (strcmp(argv[i], "--ck-new-window") == 0) {
            state->force_new_window = true;
        } else if (!state->has_startup_url && argv[i][0] != '-') {
            std::string candidate = argv[i];
            if (candidate.find("://") != std::string::npos || candidate[0] == '/') {
                state->startup_url = normalize_url(candidate.c_str());
                state->has_startup_url = !state->startup_url.empty();
            }
        }
    }
    if (state->private_mode && state->cache_suffix.empty()) {
        state->cache_suffix = std::string("priv-") + std::to_string((long)getpid());
    }
    if (state->cache_suffix.empty() && state->has_startup_url) {
        state->cache_suffix = std::to_string((long)getpid());
    }
    return -1;
}

bool BrowserApp::initialize_cef(const BrowserPreflightState &preflight,
                                const char *resources_path,
                                const char *locales_path,
                                const char *subprocess_path)
{
    CefSettings settings;
    std::string exe_dir;
    if (subprocess_path && subprocess_path[0] != '\0') {
        std::string sp(subprocess_path);
        size_t slash = sp.rfind('/');
        if (slash != std::string::npos && slash > 0) {
            exe_dir = sp.substr(0, slash);
        }
    }
    const char *sandbox_argv[2] = {"ck-browser", "--no-sandbox"};
    SandboxDecision sandbox_decision = ck_browser_detect_sandbox_policy(
        preflight.no_sandbox_requested ? 2 : 1,
        sandbox_argv,
        exe_dir.empty() ? nullptr : exe_dir.c_str());
    settings.no_sandbox = sandbox_decision.use_sandbox ? 0 : 1;
    if (sandbox_decision.use_sandbox && !sandbox_decision.suid_sandbox_path.empty()) {
        setenv("CHROME_DEVEL_SANDBOX", sandbox_decision.suid_sandbox_path.c_str(), 0);
    }
    fprintf(stderr, "[ck-browser] sandbox policy: %s (no_sandbox=%d, %s)\n",
            sandbox_decision.mode.c_str(),
            settings.no_sandbox,
            sandbox_decision.reason.c_str());
    settings.external_message_pump = 1;
    settings.command_line_args_disabled = 1;
    settings.windowless_rendering_enabled = motif_wayland_active_ ? 1 : 0;
    if (preflight.private_mode) {
        settings.persist_session_cookies = 0;
    }
    settings.log_severity = LOGSEVERITY_VERBOSE;
    char log_path[PATH_MAX] = {0};
    char cwd_build[PATH_MAX] = {0};
    build_cwd_path(cwd_build, sizeof(cwd_build), "build");
    struct stat st_log;
    if (cwd_build[0] != '\0' && stat(cwd_build, &st_log) == 0 && S_ISDIR(st_log.st_mode) && access(cwd_build, W_OK) == 0) {
        build_cwd_path(log_path, sizeof(log_path), "build/ck-browser-cef.log");
    } else {
        const char *xdg_cache = getenv("XDG_CACHE_HOME");
        const char *home = getenv("HOME");
        if (xdg_cache && xdg_cache[0]) {
            snprintf(log_path, sizeof(log_path), "%s/ck-core/ck-browser-cef.log", xdg_cache);
        } else if (home && home[0]) {
            snprintf(log_path, sizeof(log_path), "%s/.cache/ck-core/ck-browser-cef.log", home);
        }
    }
    if (log_path[0] != '\0') {
        CefString(&settings.log_file) = log_path;
    }
    if (resources_path && resources_path[0] != '\0') {
        CefString(&settings.resources_dir_path) = resources_path;
    }
    const char *selected_locales = NULL;
    if (locales_path && locales_path[0] != '\0' && dir_has_files(locales_path)) {
        selected_locales = locales_path;
        CefString(&settings.locales_dir_path) = locales_path;
    }
    if (subprocess_path && subprocess_path[0] != '\0') {
        CefString(&settings.browser_subprocess_path) = subprocess_path;
    }

    std::string cache_path = build_cache_path(preflight.cache_suffix);
    if (!cache_path.empty()) {
        CefString(&settings.root_cache_path) = cache_path;
        fprintf(stderr, "[ck-browser] root_cache_path=%s\n", cache_path.c_str());
    }
    report_cef_resource_status(resources_path, selected_locales ? selected_locales : "");
    std::vector<char *> cef_argv_copy = preflight.cef_argv;
    CefMainArgs main_args((int)cef_argv_copy.size(), cef_argv_copy.data());
    dump_cef_env_and_args(main_args.argc, main_args.argv);
    fprintf(stderr, "[ck-browser] calling CefInitialize\n");
    bool cef_ok = CefInitialize(main_args, settings, g_cef_app, nullptr);
    fprintf(stderr, "[ck-browser] CefInitialize result=%d\n", cef_ok ? 1 : 0);
    return cef_ok;
}

void BrowserApp::shutdown_cef() const
{
    fprintf(stderr, "[ck-browser] calling CefShutdown\n");
    CefShutdown();
}

SessionData *BrowserApp::prepare_session(int &argc, char **argv) const
{
    char *session_id = session_parse_argument(&argc, argv);
    SessionData *data = session_data_create(session_id);
    free(session_id);
    return data;
}
