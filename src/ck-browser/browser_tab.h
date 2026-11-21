#ifndef CK_BROWSER_BROWSER_TAB_H
#define CK_BROWSER_BROWSER_TAB_H

#include <Xm/Xm.h>
#include <X11/Xlib.h>

#include <include/cef_browser.h>
#include <include/cef_client.h>
#include <include/wrapper/cef_helpers.h>

#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "browser_app.h"
#include "browser_ui_bridge.h"
#include "wayland_surface.h"

class DevToolsClient;

struct BrowserTab {
    Widget page = NULL;
    Widget browser_area = NULL;
    std::string base_title;
    std::string title_full;
    std::string pending_url;
    std::string current_url;
    CefRefPtr<CefBrowser> browser;
    CefRefPtr<CefClient> client;
    bool create_scheduled = false;
    bool can_go_back = false;
    bool can_go_forward = false;
    std::string status_message;
    double zoom_level = 0.0;
    std::string security_status;
    std::string favicon_url;
    Pixmap favicon_toolbar_pixmap = None;
    int favicon_toolbar_size = 0;
    Pixmap favicon_window_pixmap = None;
    Pixmap favicon_window_mask = None;
    int favicon_window_size = 0;
    bool tab_default_colors_initialized = false;
    Pixel tab_default_background = 0;
    Pixel tab_default_foreground = 0;
    bool has_theme_color = false;
    unsigned char theme_r = 0;
    unsigned char theme_g = 0;
    unsigned char theme_b = 0;
    int theme_color_retry_count = 0;
    bool theme_color_retry_scheduled = false;
    int theme_color_ready_retry_count = 0;
    Widget devtools_shell = NULL;
    Widget devtools_area = NULL;
    CefRefPtr<CefBrowser> devtools_browser;
    CefRefPtr<DevToolsClient> devtools_client;
    int devtools_inspect_x = 0;
    int devtools_inspect_y = 0;
    bool devtools_show_scheduled = false;
    bool loading = false;
    bool muted = false;
    bool pinned = false;
    bool reader_mode = false;
    int blocked_requests_count = 0;
    std::vector<std::string> blocked_popups;
    std::string current_host;
    std::unique_ptr<WaylandBrowserSurface> wayland_surface;
    bool wayland_input_attached = false;
    ~BrowserTab();
};

void detach_tab_clients(BrowserTab *tab);

class DevToolsClient : public CefClient, public CefLifeSpanHandler {
 public:
  explicit DevToolsClient(BrowserTab *tab) : tab_(tab) {}

  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }

  void OnAfterCreated(CefRefPtr<CefBrowser> browser) override {
    CEF_REQUIRE_UI_THREAD();
    fprintf(stderr, "[ck-browser] DevToolsClient::OnAfterCreated tab=%p browser=%p\n",
            (void *)tab_, (void *)browser.get());
    if (tab_) {
      tab_->devtools_browser = browser;
      resize_devtools_to_area(tab_, "devtools created");
    }
  }

  void OnBeforeClose(CefRefPtr<CefBrowser> browser) override {
    CEF_REQUIRE_UI_THREAD();
    fprintf(stderr, "[ck-browser] DevToolsClient::OnBeforeClose tab=%p browser=%p\n",
            (void *)tab_, (void *)browser.get());
    (void)browser;
    if (!tab_) return;
    tab_->devtools_browser = nullptr;
    tab_->devtools_client = nullptr;
    if (tab_->devtools_shell) {
      XtDestroyWidget(tab_->devtools_shell);
      tab_->devtools_shell = NULL;
      tab_->devtools_area = NULL;
    }
    BrowserApp::instance().notify_browser_closed("devtools");
  }

  void detach_tab() {
    tab_ = NULL;
  }

 private:
  BrowserTab *tab_ = NULL;
  IMPLEMENT_REFCOUNTING(DevToolsClient);
};

#endif // CK_BROWSER_BROWSER_TAB_H
