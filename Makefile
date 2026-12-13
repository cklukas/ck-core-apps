CC ?= cc
CXX ?= c++
AR ?= ar
CFLAGS ?= -O2 -Wall -Isrc -Ilib
CXXFLAGS ?= -O2 -Wall -Isrc -Ilib -std=c++20

.DEFAULT_GOAL := all

# Where to place build artifacts
BUILD_DIR ?= build
BIN_DIR := $(BUILD_DIR)/bin

CEF_DIR ?= third_party/cef
CEF_WRAPPER_SRC_DIR := $(CEF_DIR)/libcef_dll
CEF_WRAPPER_SRCS := $(shell test ! -d "$(CEF_WRAPPER_SRC_DIR)" || find "$(CEF_WRAPPER_SRC_DIR)" -name '*.cc' | sort)
CEF_WRAPPER_OBJS := $(patsubst $(CEF_WRAPPER_SRC_DIR)/%.cc,$(BUILD_DIR)/cef-wrapper/%.o,$(CEF_WRAPPER_SRCS))
CEF_WRAPPER_LIB := $(BUILD_DIR)/libcef_dll_wrapper.a
CEF_WRAPPER_CFLAGS := -I$(CEF_WRAPPER_SRC_DIR) -I$(CEF_DIR) -Wno-attributes

# CK Core Motif and CDE include/lib paths (override on CLI if different).
# Motif is deliberately separate: CDE and every app must use ABI 9 from the
# current CK Core Motif build, never an arbitrary system libXm.
MOTIF_PREFIX ?= /usr/local/ck-core-motif
MOTIF_INC ?= $(MOTIF_PREFIX)/include
MOTIF_LIB ?= $(MOTIF_PREFIX)/lib
CDE_PREFIX ?= /usr/local/CDE
CDE_INC ?= $(CDE_PREFIX)/include
CDE_LIB ?= $(CDE_PREFIX)/lib
# Optional CDE source tree include (for newer headers like Dt/WmSettings.h).
CDE_SRC_INC ?= /home/klukas/git/cde/cde/include

CDE_CFLAGS := -I$(MOTIF_INC) -I$(CDE_INC) $(if $(wildcard $(CDE_SRC_INC)/Dt/WmSettings.h),-I$(CDE_SRC_INC),)
CDE_LDFLAGS := -L$(MOTIF_LIB) -Wl,-rpath,$(MOTIF_LIB) -L$(CDE_LIB)
CDE_LIBS := -lDtSvc -lDtXinerama -lDtWidget -ltt -lXm -lXt -lSM -lICE -lXinerama -lX11 -lXpm
CEF_CFLAGS := -I$(CEF_DIR)/include -I$(CEF_DIR)/include/include
CEF_LDFLAGS := -L$(CEF_DIR)/lib
CEF_LIBS := -lcef -ldl -lpthread
CEF_RPATH := -Wl,-rpath,$(abspath $(CEF_DIR)/lib) -Wl,-rpath,\$$ORIGIN/../lib/ck-browser -Wl,-rpath,/usr/lib/ck-browser -Wl,-rpath,/usr/local/lib/ck-browser
XFT_CFLAGS := $(shell pkg-config --cflags xft 2>/dev/null)
XFT_LIBS := $(shell pkg-config --libs xft 2>/dev/null)

# check for ck-coins dependency (libcurl headers)
CURL_CFLAGS := $(shell pkg-config --cflags libcurl 2>/dev/null)
CURL_LIBS := $(shell pkg-config --libs libcurl 2>/dev/null)
CURL_HEADER := $(firstword \
  $(wildcard /usr/include/curl/curl.h) \
  $(wildcard /usr/include/*-linux-gnu/curl/curl.h) \
  $(if $(CURL_CFLAGS),$(shell pkg-config --variable=includedir libcurl 2>/dev/null)/curl/curl.h,) \
)
ifeq ($(CURL_HEADER),)
  $(warning libcurl dev headers not found. Install: sudo apt-get install libcurl4-openssl-dev)
endif

VIDEO_CFLAGS := $(shell pkg-config --cflags libavformat libavcodec libswscale libswresample libavutil 2>/dev/null)
VIDEO_LIBS := $(shell pkg-config --libs libavformat libavcodec libswscale libswresample libavutil 2>/dev/null)
ifeq ($(VIDEO_LIBS),)
  $(warning FFmpeg dev headers not found; skipping default ck-video build. Install: sudo apt-get install libavcodec-dev libavformat-dev libswscale-dev libswresample-dev libavutil-dev)
endif

CEF_AVAILABLE := $(and $(CEF_WRAPPER_SRCS),$(wildcard $(CEF_DIR)/lib/libcef.*))
ifeq ($(CEF_AVAILABLE),)
  $(warning CEF SDK wrapper sources / libcef not found under $(CEF_DIR); skipping default ck-browser build)
else
$(CEF_WRAPPER_LIB): $(CEF_WRAPPER_OBJS)
	$(AR) rcs $@ $^
endif

$(BUILD_DIR)/cef-wrapper/%.o: $(CEF_WRAPPER_SRC_DIR)/%.cc
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(CEF_CFLAGS) $(CEF_WRAPPER_CFLAGS) -DWRAPPING_CEF_SHARED -c $< -o $@

PROGRAMS := $(BIN_DIR)/ck-about \
            $(BIN_DIR)/ck-load \
            $(BIN_DIR)/ck-tasks \
            $(BIN_DIR)/ck-todo-gui \
            $(BIN_DIR)/ck-mixer \
            $(BIN_DIR)/ck-sound \
            $(BIN_DIR)/ck-midi \
            $(BIN_DIR)/ck-audio \
            $(BIN_DIR)/ck-clock \
            $(BIN_DIR)/ck-calc \
            $(BIN_DIR)/ck-character-map \
            $(BIN_DIR)/ck-grab \
            $(BIN_DIR)/ck-status \
            $(BIN_DIR)/ck-admin \
            $(BIN_DIR)/ck-pkg-install \
            $(BIN_DIR)/ck-launch \
            $(BIN_DIR)/ck-polkit-agent \
            $(BIN_DIR)/ck-view \
            $(BIN_DIR)/ck-pdf \
            $(BIN_DIR)/ck-magnifier \
            $(BIN_DIR)/ck-eyes \
            $(BIN_DIR)/ck-coins \
            $(if $(CEF_AVAILABLE),$(BIN_DIR)/ck-browser,) \
            $(BIN_DIR)/ck-nibbles \
            $(BIN_DIR)/ck-mines \
            $(BIN_DIR)/ck-seabattle \
            $(BIN_DIR)/ck-plasma-1 \
            $(if $(VIDEO_LIBS),$(BIN_DIR)/ck-video,)

.PHONY: all clean stage-soundfont install-toolbar-icons uninstall-toolbar-icons install-midi-assets uninstall-midi-assets install-audio-assets uninstall-audio-assets install-video-assets uninstall-video-assets install-browser install-cde-panel uninstall-cde-panel check check-motif regen-grab-icon ck-about ck-load ck-tasks ck-todo-gui ck-mixer ck-sound ck-midi ck-audio ck-video ck-clock ck-calc ck-character-map ck-grab ck-status ck-admin ck-pkg-install ck-launch ck-polkit-agent ck-view ck-pdf ck-magnifier ck-browser ck-eyes ck-coins ck-nibbles ck-mines  ck-seabattle regen-seabattle-icons ck-plasma-1

all: $(PROGRAMS)

$(PROGRAMS): | check-motif

check-motif: $(BUILD_DIR)/motif-abi-check
	LD_LIBRARY_PATH="$(MOTIF_LIB):$${LD_LIBRARY_PATH:-}" $<

$(BUILD_DIR)/motif-abi-check: tests/motif_abi_check.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -I$(MOTIF_INC) $< -o $@ \
		-L$(MOTIF_LIB) -Wl,-rpath,$(MOTIF_LIB) -lXm -lXt -lX11

DBUS_CFLAGS := $(shell pkg-config --cflags dbus-1 2>/dev/null)
DBUS_LIBS := $(shell pkg-config --libs dbus-1 2>/dev/null)
# Optional: ck-admin hashes new user passwords locally with libxcrypt.
XCRYPT_CFLAGS := $(shell pkg-config --cflags libxcrypt 2>/dev/null)
XCRYPT_LIBS := $(shell pkg-config --libs libxcrypt 2>/dev/null)
ADMIN_CRYPT_FLAGS := $(if $(XCRYPT_LIBS),-DCK_HAVE_LIBXCRYPT $(XCRYPT_CFLAGS),)
CAIRO_CFLAGS := $(shell pkg-config --cflags cairo 2>/dev/null)
CAIRO_LIBS := $(shell pkg-config --libs cairo 2>/dev/null)
PULSE_CFLAGS := $(shell pkg-config --cflags libpulse 2>/dev/null)
PULSE_LIBS := $(shell pkg-config --libs libpulse 2>/dev/null)
PULSE_SIMPLE_CFLAGS := $(shell pkg-config --cflags libpulse-simple 2>/dev/null)
PULSE_SIMPLE_LIBS := $(shell pkg-config --libs libpulse-simple 2>/dev/null)
VIEW_CFLAGS := $(shell pkg-config --cflags gdk-pixbuf-2.0 librsvg-2.0 libwebp cairo 2>/dev/null)
VIEW_LIBS := $(shell pkg-config --libs gdk-pixbuf-2.0 librsvg-2.0 libwebp cairo 2>/dev/null)
PDF_CFLAGS := $(shell pkg-config --cflags poppler-glib cairo 2>/dev/null)
PDF_LIBS := $(shell pkg-config --libs poppler-glib cairo 2>/dev/null)
FLUIDSYNTH_CFLAGS := $(shell pkg-config --cflags fluidsynth 2>/dev/null)
FLUIDSYNTH_LIBS := $(shell pkg-config --libs fluidsynth 2>/dev/null)
ifeq ($(FLUIDSYNTH_LIBS),)
  FLUIDSYNTH_LIBS := -lfluidsynth
endif

CK_MIDI_SHARED_SRCS := src/shared/midi/sha256.c \
                       src/shared/midi/midi_config.c \
                       src/shared/midi/soundfont_catalog.c \
                       src/shared/midi/smf_parser.c \
                       src/shared/midi/midi_icon_layout.c \
                       src/shared/midi/midi_engine.c
CK_MIDI_SHARED_HDRS := src/shared/midi/sha256.h \
                       src/shared/midi/midi_config.h \
                       src/shared/midi/soundfont_catalog.h \
                       src/shared/midi/smf_parser.h \
                       src/shared/midi/midi_icon_layout.h \
                       src/shared/midi/midi_engine.h

# The display-independent part of ck-calc, shared by the program and its tests.
CK_CALC_LOGIC := src/ck-calc/logic/ddnum.c src/ck-calc/logic/formula_eval.c \
                 src/ck-calc/logic/calc_state.c src/ck-calc/logic/prog_eval.c \
                 src/ck-calc/logic/history.c src/ck-calc/logic/constants.c \
                 src/ck-calc/logic/display_markup.c

VIDEO_TEST_TARGET := $(if $(VIDEO_LIBS),$(BUILD_DIR)/ck-video-test,)

WL_TEST_SCANNER := $(shell command -v wayland-scanner 2>/dev/null)
WL_TEST_PROTO_DIR := $(shell pkg-config --variable=pkgdatadir wayland-protocols 2>/dev/null)
WL_TEST_SERVER_CFLAGS := $(shell pkg-config --cflags wayland-server 2>/dev/null)
WL_TEST_SERVER_LIBS := $(shell pkg-config --libs wayland-server 2>/dev/null)
WL_TEST_CLIENT_LIBS := $(shell pkg-config --libs wayland-client 2>/dev/null)
WL_TEST_XDG_XML := $(if $(WL_TEST_PROTO_DIR),$(wildcard $(WL_TEST_PROTO_DIR)/stable/xdg-shell/xdg-shell.xml),)
WL_TEST_DMABUF_XML := $(if $(WL_TEST_PROTO_DIR),$(wildcard $(WL_TEST_PROTO_DIR)/stable/linux-dmabuf/linux-dmabuf-v1.xml),)
WL_TEST_VP_XML := $(if $(WL_TEST_PROTO_DIR),$(wildcard $(WL_TEST_PROTO_DIR)/stable/viewporter/viewporter.xml),)
WL_TEST_FIFO_XML := $(if $(WL_TEST_PROTO_DIR),$(wildcard $(WL_TEST_PROTO_DIR)/staging/fifo/fifo-v1.xml),)
WL_TEST_CM_XML := $(if $(WL_TEST_PROTO_DIR),$(wildcard $(WL_TEST_PROTO_DIR)/staging/color-management/color-management-v1.xml),)
WL_DMABUF_TEST_GEN := $(BUILD_DIR)/ck-wl-dmabuf-test-gen
ifneq ($(and $(WL_TEST_SCANNER),$(WL_TEST_SERVER_LIBS),$(WL_TEST_CLIENT_LIBS),$(WL_TEST_XDG_XML),$(WL_TEST_DMABUF_XML),$(WL_TEST_VP_XML),$(WL_TEST_FIFO_XML)),)
WL_DMABUF_TEST_TARGET := $(BUILD_DIR)/ck-wayland-dmabuf-test
ifneq ($(and $(VIDEO_LIBS),$(PDF_LIBS)),)
WL_VIDEO_PDF_TEST_TARGET := $(BUILD_DIR)/ck-video-pdf-wayland-test
else
WL_VIDEO_PDF_TEST_TARGET :=
endif
else
WL_DMABUF_TEST_TARGET :=
WL_VIDEO_PDF_TEST_TARGET :=
endif

GRAB_AV_CFLAGS := $(shell pkg-config --cflags libavformat libavcodec libswscale libavutil 2>/dev/null)
GRAB_AV_LIBS := $(shell pkg-config --libs libavformat libavcodec libswscale libavutil 2>/dev/null)
GRAB_PW_CFLAGS := $(shell pkg-config --cflags libpipewire-0.3 2>/dev/null)
GRAB_PW_LIBS := $(shell pkg-config --libs libpipewire-0.3 2>/dev/null)
GRAB_REC_FLAGS := $(if $(GRAB_AV_LIBS),-DCK_HAVE_AVCODEC $(GRAB_AV_CFLAGS),) $(if $(GRAB_PW_LIBS),-DCK_HAVE_PIPEWIRE $(GRAB_PW_CFLAGS),)
GRAB_REC_LIBS := $(GRAB_AV_LIBS) $(GRAB_PW_LIBS) -lpthread

check: $(BUILD_DIR)/ck-load-icon-label-state-test $(BUILD_DIR)/ck-status-test $(BUILD_DIR)/ck-admin-test $(BUILD_DIR)/ck-pkg-install-test $(BUILD_DIR)/ck-launch-test $(BUILD_DIR)/ck-polkit-agent-test $(BUILD_DIR)/ck-mixer-pulse-test $(BUILD_DIR)/ck-tasks-test $(BUILD_DIR)/ck-todo-gui-test $(BUILD_DIR)/ck-net-test $(BUILD_DIR)/ck-seabattle-core-test $(BUILD_DIR)/ck-seabattle-render-test $(BUILD_DIR)/ck-seabattle-net-test $(BUILD_DIR)/ck-table-selection-test $(BUILD_DIR)/ck-view-test $(BUILD_DIR)/ck-grab-test $(BUILD_DIR)/ck-pdf-test $(BUILD_DIR)/ck-calc-test $(BUILD_DIR)/ck-calc-dd-test $(BUILD_DIR)/ck-midi-test $(BUILD_DIR)/ck-audio-test $(BUILD_DIR)/ck-browser-env-test $(BUILD_DIR)/ck-browser-download-test $(BUILD_DIR)/ck-browser-permission-test $(BUILD_DIR)/ck-browser-history-test $(BUILD_DIR)/ck-browser-zoom-test $(BUILD_DIR)/ck-browser-blocker-test $(BUILD_DIR)/ck-browser-ipc-test $(BUILD_DIR)/ck-browser-wayland-input-test $(BUILD_DIR)/ck-browser-bookmark-test $(BUILD_DIR)/ck-browser-url-test $(BUILD_DIR)/ck-browser-sandbox-test $(BUILD_DIR)/ck-browser-cookie-test $(VIDEO_TEST_TARGET) $(WL_DMABUF_TEST_TARGET) $(WL_VIDEO_PDF_TEST_TARGET)
	$(BUILD_DIR)/ck-load-icon-label-state-test
	if command -v dbus-run-session >/dev/null 2>&1; then \
		dbus-run-session -- $(BUILD_DIR)/ck-status-test; \
		dbus-run-session -- $(BUILD_DIR)/ck-admin-test; \
		dbus-run-session -- $(BUILD_DIR)/ck-mixer-pulse-test; \
		dbus-run-session -- $(BUILD_DIR)/ck-tasks-test; \
	else \
		DBUS_SESSION_BUS_ADDRESS="" $(BUILD_DIR)/ck-status-test; \
		DBUS_SESSION_BUS_ADDRESS="" $(BUILD_DIR)/ck-admin-test; \
		DBUS_SESSION_BUS_ADDRESS="" $(BUILD_DIR)/ck-mixer-pulse-test; \
		DBUS_SESSION_BUS_ADDRESS="" $(BUILD_DIR)/ck-tasks-test; \
	fi
	$(BUILD_DIR)/ck-table-selection-test
	$(BUILD_DIR)/ck-todo-gui-test
	$(BUILD_DIR)/ck-net-test
	$(BUILD_DIR)/ck-seabattle-core-test $(BUILD_DIR)
	$(BUILD_DIR)/ck-seabattle-render-test
	$(BUILD_DIR)/ck-seabattle-net-test
	$(BUILD_DIR)/ck-launch-test
	$(BUILD_DIR)/ck-calc-test
	$(BUILD_DIR)/ck-calc-dd-test
	$(BUILD_DIR)/ck-polkit-agent-test
	$(BUILD_DIR)/ck-view-test
	$(BUILD_DIR)/ck-grab-test
	$(BUILD_DIR)/ck-pdf-test
	$(BUILD_DIR)/ck-midi-test
	$(BUILD_DIR)/ck-audio-test
	@if test -n "$(VIDEO_TEST_TARGET)"; then $(BUILD_DIR)/ck-video-test; fi
	$(BUILD_DIR)/ck-pkg-install-test
	$(BUILD_DIR)/ck-browser-env-test
	$(BUILD_DIR)/ck-browser-download-test
	$(BUILD_DIR)/ck-browser-permission-test
	$(BUILD_DIR)/ck-browser-history-test
	$(BUILD_DIR)/ck-browser-zoom-test
	$(BUILD_DIR)/ck-browser-blocker-test
	$(BUILD_DIR)/ck-browser-ipc-test
	$(BUILD_DIR)/ck-browser-wayland-input-test
	$(BUILD_DIR)/ck-browser-bookmark-test
	$(BUILD_DIR)/ck-browser-url-test
	$(BUILD_DIR)/ck-browser-sandbox-test
	$(BUILD_DIR)/ck-browser-cookie-test
	@if test -n "$(WL_DMABUF_TEST_TARGET)"; then $(BUILD_DIR)/ck-wayland-dmabuf-test; fi
	@if test -n "$(WL_VIDEO_PDF_TEST_TARGET)"; then $(BUILD_DIR)/ck-video-pdf-wayland-test; fi
	python3 tests/check_cde_panel.py
	python3 tests/check_download_cef.py

$(BUILD_DIR)/ck-browser-wayland-input-test: tests/ck_browser_wayland_input_test.cpp src/ck-browser/wayland_input.cpp src/ck-browser/wayland_input.h
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) tests/ck_browser_wayland_input_test.cpp \
		src/ck-browser/wayland_input.cpp -o $@ -lm

$(BUILD_DIR)/ck-browser-env-test: tests/ck_browser_env_test.c src/ck-browser/x11_env.c src/ck-browser/x11_env.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) tests/ck_browser_env_test.c \
		src/ck-browser/x11_env.c -o $@

$(BUILD_DIR)/ck-browser-download-test: tests/ck_browser_download_test.cpp src/ck-browser/download_utils.cpp src/ck-browser/download_utils.h
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) tests/ck_browser_download_test.cpp \
		src/ck-browser/download_utils.cpp -o $@

$(BUILD_DIR)/ck-browser-sandbox-test: tests/ck_browser_sandbox_test.cpp src/ck-browser/sandbox_utils.cpp src/ck-browser/sandbox_utils.h
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) tests/ck_browser_sandbox_test.cpp \
		src/ck-browser/sandbox_utils.cpp -o $@

$(BUILD_DIR)/ck-browser-cookie-test: tests/ck_browser_cookie_test.cpp src/ck-browser/cookie_utils.cpp src/ck-browser/cookie_utils.h
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) tests/ck_browser_cookie_test.cpp \
		src/ck-browser/cookie_utils.cpp -o $@

$(BUILD_DIR)/ck-browser-permission-test: tests/ck_browser_permission_test.cpp src/ck-browser/permission_store.cpp src/ck-browser/permission_store.h
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) tests/ck_browser_permission_test.cpp \
		src/ck-browser/permission_store.cpp -o $@

$(BUILD_DIR)/ck-browser-history-test: tests/ck_browser_history_test.cpp src/ck-browser/history_manager.cpp src/ck-browser/history_manager.h
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) tests/ck_browser_history_test.cpp \
		src/ck-browser/history_manager.cpp -o $@

$(BUILD_DIR)/ck-browser-zoom-test: tests/ck_browser_zoom_test.cpp src/ck-browser/zoom_store.cpp src/ck-browser/zoom_store.h src/ck-browser/error_pages.cpp src/ck-browser/error_pages.h
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) tests/ck_browser_zoom_test.cpp \
		src/ck-browser/zoom_store.cpp src/ck-browser/error_pages.cpp -o $@

$(BUILD_DIR)/ck-browser-blocker-test: tests/ck_browser_blocker_test.cpp src/ck-browser/content_blocker.cpp src/ck-browser/content_blocker.h
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) tests/ck_browser_blocker_test.cpp \
		src/ck-browser/content_blocker.cpp -o $@

$(BUILD_DIR)/ck-browser-ipc-test: tests/ck_browser_ipc_test.cpp src/ck-browser/ipc_server.cpp src/ck-browser/ipc_server.h
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) tests/ck_browser_ipc_test.cpp \
		src/ck-browser/ipc_server.cpp -o $@

$(BUILD_DIR)/ck-browser-bookmark-test: tests/ck_browser_bookmark_test.cpp src/ck-browser/bookmark_manager.cpp src/ck-browser/bookmark_manager.h src/shared/config_utils.c src/shared/config_utils.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c src/shared/config_utils.c -o $(BUILD_DIR)/ck-browser-bookmark-test-config_utils.o
	$(CXX) $(CXXFLAGS) tests/ck_browser_bookmark_test.cpp \
		src/ck-browser/bookmark_manager.cpp $(BUILD_DIR)/ck-browser-bookmark-test-config_utils.o -o $@

$(BUILD_DIR)/ck-browser-url-test: tests/ck_browser_url_test.cpp src/ck-browser/url_utils.cpp src/ck-browser/url_utils.h src/ck-browser/history_manager.cpp src/ck-browser/history_manager.h
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) tests/ck_browser_url_test.cpp \
		src/ck-browser/url_utils.cpp src/ck-browser/history_manager.cpp -o $@

$(BUILD_DIR)/ck-pkg-install-test: tests/ck_pkg_install_test.c src/ck-pkg-install/ck-pkg-backend.c src/ck-pkg-install/ck-pkg-backend.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) tests/ck_pkg_install_test.c \
		src/ck-pkg-install/ck-pkg-backend.c -o $@

$(BUILD_DIR)/ck-load-icon-label-state-test: tests/ck_load_icon_label_state_test.c src/ck-load/icon_label_state.c src/ck-load/icon_label_state.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) tests/ck_load_icon_label_state_test.c \
		src/ck-load/icon_label_state.c -o $@

$(BUILD_DIR)/ck-status-test: tests/ck_status_test.c src/ck-status/ck-status-hw.c src/ck-status/ck-status-dbus.c src/ck-status/ck-status.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(DBUS_CFLAGS) $(PULSE_CFLAGS) tests/ck_status_test.c \
		src/ck-status/ck-status-hw.c src/ck-status/ck-status-dbus.c \
		-o $@ $(if $(DBUS_LIBS),$(DBUS_LIBS),-ldbus-1) $(if $(PULSE_LIBS),$(PULSE_LIBS),-lpulse)

$(BUILD_DIR)/ck-admin-test: tests/ck_admin_test.c src/ck-admin/ck-admin-backend.c src/ck-admin/ck-admin.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(DBUS_CFLAGS) $(ADMIN_CRYPT_FLAGS) tests/ck_admin_test.c \
		src/ck-admin/ck-admin-backend.c \
		-o $@ $(if $(DBUS_LIBS),$(DBUS_LIBS),-ldbus-1) $(XCRYPT_LIBS)

$(BUILD_DIR)/ck-mixer-pulse-test: tests/ck_mixer_pulse_test.c src/ck-mixer/ck-mixer-pulse.c src/ck-mixer/ck-mixer-pulse.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(PULSE_CFLAGS) tests/ck_mixer_pulse_test.c \
		src/ck-mixer/ck-mixer-pulse.c \
		-o $@ $(if $(PULSE_LIBS),$(PULSE_LIBS),-lpulse) -lpthread -lm

$(BUILD_DIR)/ck-calc-test: tests/ck_calc_test.c $(CK_CALC_LOGIC) $(wildcard src/ck-calc/logic/*.h)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) tests/ck_calc_test.c $(CK_CALC_LOGIC) -o $@ -lm

$(BUILD_DIR)/ck-calc-dd-test: tests/ck_calc_dd_test.c tests/ck_calc_dd_vectors.inc src/ck-calc/logic/ddnum.c src/ck-calc/logic/ddnum.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) tests/ck_calc_dd_test.c src/ck-calc/logic/ddnum.c -o $@ -lm

$(BUILD_DIR)/ck-launch-test: tests/ck_launch_test.c src/ck-launch/ck-launch-index.c src/ck-launch/ck-launch-index.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) tests/ck_launch_test.c \
		src/ck-launch/ck-launch-index.c -o $@ -lm

$(BUILD_DIR)/ck-polkit-agent-test: tests/ck_polkit_agent_test.c src/ck-polkit-agent/ck-polkit-agent-core.c src/ck-polkit-agent/ck-polkit-agent.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) tests/ck_polkit_agent_test.c \
		src/ck-polkit-agent/ck-polkit-agent-core.c -o $@

$(BUILD_DIR)/ck-tasks-test: tests/ck_tasks_test.c src/ck-tasks/ck-tasks-model.c src/ck-tasks/ck-tasks-model.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(DBUS_CFLAGS) tests/ck_tasks_test.c \
		src/ck-tasks/ck-tasks-model.c -o $@ $(if $(DBUS_LIBS),$(DBUS_LIBS),-ldbus-1) -lm

$(BUILD_DIR)/ck-table-selection-test: tests/ck_table_selection_test.c src/shared/ck-table/ck_table.c src/shared/ck-table/ck_table.h src/shared/table/table_widget.c src/shared/gridlayout/gridlayout.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(CDE_CFLAGS) tests/ck_table_selection_test.c src/shared/ck-table/ck_table.c \
		src/shared/table/table_widget.c src/shared/gridlayout/gridlayout.c -o $@ $(CDE_LDFLAGS) $(CDE_LIBS) -lm

VIEW_WAYLAND_CLIENT_CFLAGS := $(shell pkg-config --cflags wayland-client 2>/dev/null)
VIEW_WAYLAND_CLIENT_LIBS   := $(shell pkg-config --libs wayland-client 2>/dev/null)
VIEW_WAYLAND_SCANNER       := $(shell command -v wayland-scanner 2>/dev/null)
VIEW_WL_PROTOCOLS_DIR      := $(shell pkg-config --variable=pkgdatadir wayland-protocols 2>/dev/null)
VIEW_VIEWPORTER_XML        := $(if $(VIEW_WL_PROTOCOLS_DIR),$(wildcard $(VIEW_WL_PROTOCOLS_DIR)/stable/viewporter/viewporter.xml),)
VIEW_GBM_CFLAGS            := $(shell pkg-config --cflags gbm 2>/dev/null)
VIEW_GBM_LIBS              := $(shell pkg-config --libs gbm 2>/dev/null)
VIEW_GEN_DIR               := $(BUILD_DIR)/ck-view-gen

ifneq ($(VIEW_WAYLAND_CLIENT_LIBS),)
  VIEW_WL_FLAGS := -DCK_HAVE_WAYLAND_SUBSURFACE $(VIEW_WAYLAND_CLIENT_CFLAGS)
  VIEW_WL_LIBS  := $(VIEW_WAYLAND_CLIENT_LIBS)
  VIEW_WL_HDRS  :=
  VIEW_WL_SRCS  :=
  ifneq ($(VIEW_GBM_LIBS),)
    VIEW_WL_FLAGS += -DCK_HAVE_GBM $(VIEW_GBM_CFLAGS)
    VIEW_WL_LIBS  += $(VIEW_GBM_LIBS)
  endif
  ifneq ($(and $(VIEW_WAYLAND_SCANNER),$(VIEW_VIEWPORTER_XML)),)
    VIEW_WL_FLAGS += -DCK_HAVE_WAYLAND_VIEWPORTER -I$(VIEW_GEN_DIR)
    VIEW_WL_HDRS  += $(VIEW_GEN_DIR)/viewporter-client-protocol.h
    VIEW_WL_SRCS  += $(VIEW_GEN_DIR)/viewporter-protocol.c
  endif
else
  VIEW_WL_FLAGS :=
  VIEW_WL_LIBS  :=
  VIEW_WL_HDRS  :=
  VIEW_WL_SRCS  :=
endif

ifneq ($(VIEW_VIEWPORTER_XML),)
$(VIEW_GEN_DIR)/viewporter-client-protocol.h: $(VIEW_VIEWPORTER_XML)
	@mkdir -p $(VIEW_GEN_DIR)
	$(VIEW_WAYLAND_SCANNER) client-header $< $@

$(VIEW_GEN_DIR)/viewporter-protocol.c: $(VIEW_VIEWPORTER_XML)
	@mkdir -p $(VIEW_GEN_DIR)
	$(VIEW_WAYLAND_SCANNER) private-code $< $@
endif

$(BUILD_DIR)/ck-view-test: tests/ck_view_test.c src/ck-view/ck-view-io.c src/ck-view/ck-view-wayland.c src/ck-view/ck-view-wayland.h src/ck-view/ck-view.h $(VIEW_WL_HDRS) $(VIEW_WL_SRCS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(CDE_CFLAGS) $(VIEW_CFLAGS) $(VIEW_WL_FLAGS) tests/ck_view_test.c \
		src/ck-view/ck-view-io.c src/ck-view/ck-view-wayland.c $(VIEW_WL_SRCS) \
		-o $@ $(CDE_LDFLAGS) -lXm -lXt -lX11 $(VIEW_LIBS) $(VIEW_WL_LIBS) -lm

$(BUILD_DIR)/ck-pdf-test: tests/ck_pdf_test.c src/ck-pdf/ck-pdf-doc.c src/ck-pdf/ck-pdf.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(PDF_CFLAGS) tests/ck_pdf_test.c \
		src/ck-pdf/ck-pdf-doc.c -o $@ $(PDF_LIBS) -lm

$(BUILD_DIR)/ck-midi-test: tests/ck_midi_test.c $(CK_MIDI_SHARED_SRCS) $(CK_MIDI_SHARED_HDRS) src/shared/config_utils.c src/shared/config_utils.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(FLUIDSYNTH_CFLAGS) tests/ck_midi_test.c \
		$(CK_MIDI_SHARED_SRCS) src/shared/config_utils.c \
		-o $@ $(FLUIDSYNTH_LIBS) -lasound -lpthread -lm

AUDIO_FFMPEG_CFLAGS := $(if $(VIDEO_LIBS),-DHAVE_FFMPEG $(VIDEO_CFLAGS),)
AUDIO_FFMPEG_LIBS   := $(if $(VIDEO_LIBS),$(VIDEO_LIBS),)
CK_AUDIO_CORE_SRCS  := src/ck-audio/audio_dsp.c \
                       src/ck-audio/playlist.c \
                       src/ck-audio/audio_engine.c \
                       src/ck-audio/audio_icon_layout.c \
                       src/ck-audio/audio_mpris.c
CK_AUDIO_CORE_HDRS  := src/ck-audio/audio_dsp.h \
                       src/ck-audio/playlist.h \
                       src/ck-audio/audio_engine.h \
                       src/ck-audio/audio_icon_layout.h \
                       src/ck-audio/audio_mpris.h

$(BUILD_DIR)/ck-audio-test: tests/ck_audio_test.c $(CK_AUDIO_CORE_SRCS) $(CK_AUDIO_CORE_HDRS) $(CK_MIDI_SHARED_SRCS) $(CK_MIDI_SHARED_HDRS) src/shared/config_utils.c src/shared/config_utils.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(FLUIDSYNTH_CFLAGS) $(AUDIO_FFMPEG_CFLAGS) $(PULSE_SIMPLE_CFLAGS) $(DBUS_CFLAGS) tests/ck_audio_test.c \
		$(CK_AUDIO_CORE_SRCS) $(CK_MIDI_SHARED_SRCS) src/shared/config_utils.c \
		-o $@ $(FLUIDSYNTH_LIBS) $(AUDIO_FFMPEG_LIBS) $(if $(PULSE_SIMPLE_LIBS),$(PULSE_SIMPLE_LIBS),-lpulse-simple -lpulse) $(if $(DBUS_LIBS),$(DBUS_LIBS),-ldbus-1) -lasound -lpthread -lm

CK_VIDEO_CORE_SRCS := src/ck-video/video_engine.c \
                      src/ck-video/video_icon_layout.c \
                      src/ck-video/plasma_video_gen.c \
                      src/demos/plasma/plasma_renderer.c
CK_VIDEO_CORE_HDRS := src/ck-video/video_engine.h \
                      src/ck-video/video_icon_layout.h \
                      src/ck-video/plasma_video_gen.h \
                      src/demos/plasma/plasma_renderer.h

$(BUILD_DIR)/ck-video-test: tests/ck_video_test.c $(CK_VIDEO_CORE_SRCS) $(CK_VIDEO_CORE_HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(VIDEO_CFLAGS) $(PULSE_SIMPLE_CFLAGS) tests/ck_video_test.c \
		$(CK_VIDEO_CORE_SRCS) \
		-o $@ $(if $(VIDEO_LIBS),$(VIDEO_LIBS),-lavformat -lavcodec -lswscale -lswresample -lavutil) $(if $(PULSE_SIMPLE_LIBS),$(PULSE_SIMPLE_LIBS),-lpulse-simple -lpulse) -lasound -lpthread -lm

ck-about: $(BIN_DIR)/ck-about
ck-load: $(BIN_DIR)/ck-load
ck-tasks: $(BIN_DIR)/ck-tasks
ck-todo-gui: $(BIN_DIR)/ck-todo-gui
ck-mixer: $(BIN_DIR)/ck-mixer
ck-sound: $(BIN_DIR)/ck-sound
ck-midi: $(BIN_DIR)/ck-midi
ck-audio: $(BIN_DIR)/ck-audio
ck-video: $(BIN_DIR)/ck-video
ck-clock: $(BIN_DIR)/ck-clock
ck-calc: $(BIN_DIR)/ck-calc
ck-character-map: $(BIN_DIR)/ck-character-map
ck-grab: $(BIN_DIR)/ck-grab
ck-status: $(BIN_DIR)/ck-status
ck-admin: $(BIN_DIR)/ck-admin
ck-pkg-install: $(BIN_DIR)/ck-pkg-install
ck-launch: $(BIN_DIR)/ck-launch
ck-polkit-agent: $(BIN_DIR)/ck-polkit-agent
ck-view: $(BIN_DIR)/ck-view
ck-pdf: $(BIN_DIR)/ck-pdf
ck-magnifier: $(BIN_DIR)/ck-magnifier
ck-browser: $(BIN_DIR)/ck-browser
ck-eyes: $(BIN_DIR)/ck-eyes
ck-coins: $(BIN_DIR)/ck-coins
ck-nibbles: $(BIN_DIR)/ck-nibbles
ck-mines: $(BIN_DIR)/ck-mines
ck-seabattle: $(BIN_DIR)/ck-seabattle
ck-plasma-1: $(BIN_DIR)/ck-plasma-1

$(BIN_DIR):
	@mkdir -p $@

# ck-about
$(BIN_DIR)/ck-about: src/ck-about/ck-about.c src/shared/session_utils.c src/shared/session_utils.h src/shared/about_dialog.c src/shared/about_dialog.h | $(BIN_DIR)
	$(CC) $(CFLAGS) $(CDE_CFLAGS) src/ck-about/ck-about.c src/shared/session_utils.c src/shared/about_dialog.c -o $@ $(CDE_LDFLAGS) $(CDE_LIBS)

# ck-load
$(BIN_DIR)/ck-load: src/ck-load/ck-load.c src/ck-load/vertical_meter.c src/ck-load/vertical_meter.h src/ck-load/icon_label_state.c src/ck-load/icon_label_state.h src/shared/session_utils.c src/shared/session_utils.h | $(BIN_DIR)
	$(CC) $(CFLAGS) $(CDE_CFLAGS) src/ck-load/ck-load.c src/ck-load/vertical_meter.c src/ck-load/icon_label_state.c src/shared/session_utils.c -o $@ $(CDE_LDFLAGS) $(CDE_LIBS)

# ck-tasks
$(BIN_DIR)/ck-tasks: src/ck-tasks/ck-tasks.c src/ck-tasks/ck-tasks-ctrl.c src/ck-tasks/ck-tasks-model.c src/ck-tasks/ck-tasks-ui.c src/ck-tasks/ck-tasks-tab-processes.c src/ck-tasks/ck-tasks-tab-applications.c src/ck-tasks/ck-tasks-tab-performance.c src/ck-tasks/ck-tasks-tab-networking.c src/ck-tasks/ck-tasks-tab-services.c src/ck-tasks/ck-tasks-tab-users.c src/ck-tasks/ck-tasks-tab-simple.c src/ck-tasks/ck-tasks-ui-helpers.c src/ck-load/vertical_meter.c src/shared/session_utils.c src/shared/session_utils.h src/shared/about_dialog.c src/shared/about_dialog.h src/shared/ck-table/ck_table.c src/shared/table/table_widget.c src/shared/gridlayout/gridlayout.c | $(BIN_DIR)
	$(CC) $(CFLAGS) $(CDE_CFLAGS) $(DBUS_CFLAGS) $(CAIRO_CFLAGS) src/ck-tasks/ck-tasks.c src/ck-tasks/ck-tasks-ctrl.c src/ck-tasks/ck-tasks-model.c src/ck-tasks/ck-tasks-ui.c src/ck-tasks/ck-tasks-tab-processes.c src/ck-tasks/ck-tasks-tab-applications.c src/ck-tasks/ck-tasks-tab-performance.c src/ck-tasks/ck-tasks-tab-networking.c src/ck-tasks/ck-tasks-tab-services.c src/ck-tasks/ck-tasks-tab-users.c src/ck-tasks/ck-tasks-tab-simple.c src/ck-tasks/ck-tasks-ui-helpers.c src/ck-load/vertical_meter.c src/shared/session_utils.c src/shared/about_dialog.c src/shared/ck-table/ck_table.c src/shared/table/table_widget.c src/shared/gridlayout/gridlayout.c -o $@ $(CDE_LDFLAGS) $(CDE_LIBS) $(if $(DBUS_LIBS),$(DBUS_LIBS),-ldbus-1) $(if $(CAIRO_LIBS),$(CAIRO_LIBS),-lcairo) -lm

TOOLBAR_ICON_CFLAGS := -DCK_TOOLBAR_ICON_BUILD_SRC_DIR=\"$(abspath data/icons/toolbar)\"

# ck-view
$(BIN_DIR)/ck-view: src/ck-view/ck-view.c src/ck-view/ck-view-io.c src/ck-view/ck-view-wayland.c src/ck-view/ck-view-wayland.h src/ck-view/ck-view.h $(VIEW_WL_HDRS) $(VIEW_WL_SRCS) src/shared/session_utils.c src/shared/session_utils.h src/shared/about_dialog.c src/shared/about_dialog.h src/shared/toolbar_icons.c src/shared/toolbar_icons.h | $(BIN_DIR)
	$(CC) $(CFLAGS) $(CDE_CFLAGS) $(VIEW_CFLAGS) $(VIEW_WL_FLAGS) $(TOOLBAR_ICON_CFLAGS) src/ck-view/ck-view.c src/ck-view/ck-view-io.c src/ck-view/ck-view-wayland.c $(VIEW_WL_SRCS) src/shared/session_utils.c src/shared/about_dialog.c src/shared/toolbar_icons.c -o $@ $(CDE_LDFLAGS) $(CDE_LIBS) $(VIEW_LIBS) $(VIEW_WL_LIBS) -lm

# ck-pdf
$(BIN_DIR)/ck-pdf: src/ck-pdf/ck-pdf.c src/ck-pdf/ck-pdf-doc.c src/ck-pdf/ck-pdf-wayland.c src/ck-pdf/ck-pdf-wayland.h src/ck-pdf/ck-pdf.h $(VIEW_WL_HDRS) $(VIEW_WL_SRCS) src/shared/session_utils.c src/shared/session_utils.h src/shared/about_dialog.c src/shared/about_dialog.h src/shared/toolbar_icons.c src/shared/toolbar_icons.h | $(BIN_DIR)
	$(CC) $(CFLAGS) $(CDE_CFLAGS) $(PDF_CFLAGS) $(VIEW_WL_FLAGS) $(TOOLBAR_ICON_CFLAGS) src/ck-pdf/ck-pdf.c src/ck-pdf/ck-pdf-doc.c src/ck-pdf/ck-pdf-wayland.c $(VIEW_WL_SRCS) src/shared/session_utils.c src/shared/about_dialog.c src/shared/toolbar_icons.c -o $@ $(CDE_LDFLAGS) $(CDE_LIBS) $(PDF_LIBS) $(VIEW_WL_LIBS) -lm

# ck-mixer
$(BIN_DIR)/ck-mixer: src/ck-mixer/ck-mixer.c src/ck-mixer/ck-mixer-pulse.c src/ck-mixer/ck-mixer-pulse.h src/shared/session_utils.c src/shared/session_utils.h src/shared/config_utils.c src/shared/config_utils.h src/shared/about_dialog.c src/shared/about_dialog.h | $(BIN_DIR)
	$(CC) $(CFLAGS) $(CDE_CFLAGS) $(PULSE_CFLAGS) src/ck-mixer/ck-mixer.c src/ck-mixer/ck-mixer-pulse.c src/shared/session_utils.c src/shared/config_utils.c src/shared/about_dialog.c -o $@ $(CDE_LDFLAGS) $(CDE_LIBS) $(if $(PULSE_LIBS),$(PULSE_LIBS),-lpulse) -lasound -lpthread -lm

stage-soundfont:
	./download_soundfont.sh

$(BUILD_DIR)/share/ck-core/midi/.staged: $(wildcard assets/midi/*.mid) $(wildcard assets/midi/*.m3u)
	@mkdir -p $(BUILD_DIR)/share/ck-core/midi
	@for f in assets/midi/*.mid assets/midi/*.m3u; do \
		test -f "$$f" || continue; \
		dst="$(BUILD_DIR)/share/ck-core/midi/$$(basename "$$f")"; \
		if ! cmp -s "$$f" "$$dst" 2>/dev/null; then cp "$$f" "$$dst"; fi; \
	done
	@if test -f third_party/soundfonts/TimGM6mb.sf2; then \
		mkdir -p $(BUILD_DIR)/share/ck-core/soundfonts; \
		if ! cmp -s third_party/soundfonts/TimGM6mb.sf2 $(BUILD_DIR)/share/ck-core/soundfonts/TimGM6mb.sf2 2>/dev/null; then \
			cp third_party/soundfonts/TimGM6mb.sf2 $(BUILD_DIR)/share/ck-core/soundfonts/TimGM6mb.sf2; \
		fi; \
	fi
	@touch $@

# ck-sound
$(BIN_DIR)/ck-sound: src/ck-sound/ck-sound.c src/ck-sound/icons/ck-sound.l.pm src/ck-sound/icons/ck-sound.m.pm $(CK_MIDI_SHARED_SRCS) $(CK_MIDI_SHARED_HDRS) src/shared/midi/soundfont_download.c src/shared/session_utils.c src/shared/session_utils.h src/shared/config_utils.c src/shared/config_utils.h src/shared/about_dialog.c src/shared/about_dialog.h | $(BIN_DIR) $(BUILD_DIR)/share/ck-core/midi/.staged
	$(CC) $(CFLAGS) $(CDE_CFLAGS) $(FLUIDSYNTH_CFLAGS) $(PULSE_SIMPLE_CFLAGS) $(CURL_CFLAGS) src/ck-sound/ck-sound.c $(CK_MIDI_SHARED_SRCS) src/shared/midi/soundfont_download.c src/shared/session_utils.c src/shared/config_utils.c src/shared/about_dialog.c -o $@ $(CDE_LDFLAGS) $(CDE_LIBS) $(FLUIDSYNTH_LIBS) $(if $(PULSE_SIMPLE_LIBS),$(PULSE_SIMPLE_LIBS),-lpulse-simple -lpulse) $(if $(CURL_LIBS),$(CURL_LIBS),-lcurl) -lasound -lpthread -lm

# ck-midi
$(BIN_DIR)/ck-midi: src/ck-midi/ck-midi.c src/ck-midi/icons/ck-midi.l.pm src/ck-midi/icons/ck-midi.m.pm $(CK_MIDI_SHARED_SRCS) $(CK_MIDI_SHARED_HDRS) src/shared/session_utils.c src/shared/session_utils.h src/shared/config_utils.c src/shared/config_utils.h src/shared/about_dialog.c src/shared/about_dialog.h src/shared/cde_palette.c src/shared/cde_palette.h | $(BIN_DIR) $(BUILD_DIR)/share/ck-core/midi/.staged
	$(CC) $(CFLAGS) $(CDE_CFLAGS) $(FLUIDSYNTH_CFLAGS) src/ck-midi/ck-midi.c $(CK_MIDI_SHARED_SRCS) src/shared/session_utils.c src/shared/config_utils.c src/shared/about_dialog.c src/shared/cde_palette.c -o $@ $(CDE_LDFLAGS) $(CDE_LIBS) $(FLUIDSYNTH_LIBS) -lasound -lpthread -lm

# ck-audio
$(BIN_DIR)/ck-audio: src/ck-audio/ck-audio.c src/ck-audio/icons/ck-audio.l.pm src/ck-audio/icons/ck-audio.m.pm $(CK_AUDIO_CORE_SRCS) $(CK_AUDIO_CORE_HDRS) $(CK_MIDI_SHARED_SRCS) $(CK_MIDI_SHARED_HDRS) src/shared/session_utils.c src/shared/session_utils.h src/shared/config_utils.c src/shared/config_utils.h src/shared/about_dialog.c src/shared/about_dialog.h src/shared/cde_palette.c src/shared/cde_palette.h | $(BIN_DIR) $(BUILD_DIR)/share/ck-core/midi/.staged
	$(CC) $(CFLAGS) $(CDE_CFLAGS) $(FLUIDSYNTH_CFLAGS) $(AUDIO_FFMPEG_CFLAGS) $(PULSE_SIMPLE_CFLAGS) $(DBUS_CFLAGS) src/ck-audio/ck-audio.c $(CK_AUDIO_CORE_SRCS) $(CK_MIDI_SHARED_SRCS) src/shared/session_utils.c src/shared/config_utils.c src/shared/about_dialog.c src/shared/cde_palette.c -o $@ $(CDE_LDFLAGS) $(CDE_LIBS) $(FLUIDSYNTH_LIBS) $(AUDIO_FFMPEG_LIBS) $(if $(PULSE_SIMPLE_LIBS),$(PULSE_SIMPLE_LIBS),-lpulse-simple -lpulse) $(if $(DBUS_LIBS),$(DBUS_LIBS),-ldbus-1) -lasound -lpthread -lm

# ck-video
$(BIN_DIR)/ck-video: src/ck-video/ck-video.c src/ck-video/ck-video-wayland.c src/ck-video/ck-video-wayland.h src/ck-video/icons/ck-video.l.pm src/ck-video/icons/ck-video.m.pm $(CK_VIDEO_CORE_SRCS) $(CK_VIDEO_CORE_HDRS) $(VIEW_WL_HDRS) $(VIEW_WL_SRCS) src/shared/session_utils.c src/shared/session_utils.h src/shared/config_utils.c src/shared/config_utils.h src/shared/about_dialog.c src/shared/about_dialog.h src/shared/cde_palette.c src/shared/cde_palette.h | $(BIN_DIR)
	$(CC) $(CFLAGS) $(CDE_CFLAGS) $(VIDEO_CFLAGS) $(CAIRO_CFLAGS) $(VIEW_WL_FLAGS) $(PULSE_SIMPLE_CFLAGS) src/ck-video/ck-video.c src/ck-video/ck-video-wayland.c $(CK_VIDEO_CORE_SRCS) $(VIEW_WL_SRCS) src/shared/session_utils.c src/shared/config_utils.c src/shared/about_dialog.c src/shared/cde_palette.c -o $@ $(CDE_LDFLAGS) $(CDE_LIBS) $(if $(VIDEO_LIBS),$(VIDEO_LIBS),-lavformat -lavcodec -lswscale -lswresample -lavutil) $(if $(CAIRO_LIBS),$(CAIRO_LIBS),-lcairo) $(VIEW_WL_LIBS) $(if $(PULSE_SIMPLE_LIBS),$(PULSE_SIMPLE_LIBS),-lpulse-simple -lpulse) -lXext -lpng -lasound -lpthread -lm

# ck-clock (does not depend on CDE, only Motif/X11 + cairo)
$(BIN_DIR)/ck-clock: src/ck-clock/ck-clock.c src/ck-clock/ck-clock-time.c src/ck-clock/ck-clock-calendar.c | $(BIN_DIR)
	$(CC) $(CFLAGS) $(CDE_CFLAGS) src/ck-clock/ck-clock.c src/ck-clock/ck-clock-time.c src/ck-clock/ck-clock-calendar.c -o $@ $(CDE_LDFLAGS) -lX11 -lcairo -lXm -lXt -lm

# ck-calc
CK_CALC_SRCS := src/ck-calc/ck-calc.c src/ck-calc/app_state_utils.c src/ck-calc/clipboard.c \
                src/ck-calc/logic/display_api.c src/ck-calc/logic/input_handler.c \
                src/ck-calc/ui/keypad_layout.c src/ck-calc/ui/sci_visuals.c \
                src/ck-calc/ui/key_face.c src/ck-calc/ui/window_metrics.c \
                src/ck-calc/ui/menu_handlers.c src/ck-calc/ui/prog_mode.c \
                src/ck-calc/ui/history_panel.c src/ck-calc/ui/display_canvas.c \
                src/ck-calc/ui/constants_menu.c \
                $(CK_CALC_LOGIC) \
                src/shared/session_utils.c src/shared/about_dialog.c \
                src/shared/config_utils.c src/shared/cde_palette.c
CK_CALC_HDRS := $(wildcard src/ck-calc/*.h src/ck-calc/logic/*.h src/ck-calc/ui/*.h) \
                src/shared/session_utils.h src/shared/about_dialog.h \
                src/shared/config_utils.h src/shared/cde_palette.h

$(BIN_DIR)/ck-calc: $(CK_CALC_SRCS) $(CK_CALC_HDRS) | $(BIN_DIR)
	$(CC) $(CFLAGS) $(CDE_CFLAGS) $(CK_CALC_SRCS) -o $@ $(CDE_LDFLAGS) $(CDE_LIBS) -lm

# ck-character-map
$(BIN_DIR)/ck-character-map: src/ck-character-map/ck-character-map.c src/shared/session_utils.c src/shared/session_utils.h src/shared/about_dialog.c src/shared/about_dialog.h | $(BIN_DIR)
	$(CC) $(CFLAGS) $(CDE_CFLAGS) src/ck-character-map/ck-character-map.c src/shared/session_utils.c src/shared/about_dialog.c -o $@ $(CDE_LDFLAGS) $(CDE_LIBS)

# ck-grab (ck-grab-camera.pm is committed; use `make regen-grab-icon` when updating camera.png)
WAYLAND_CLIENT_CFLAGS := $(shell pkg-config --cflags wayland-client 2>/dev/null)
WAYLAND_CLIENT_LIBS := $(shell pkg-config --libs wayland-client 2>/dev/null)
WAYLAND_SCANNER := $(shell command -v wayland-scanner 2>/dev/null)
XDG_OUTPUT_XML := $(firstword $(wildcard /usr/share/wayland-protocols/unstable/xdg-output/xdg-output-unstable-v1.xml))
XDG_SHELL_XML := $(firstword $(wildcard /usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml))
GRAB_GEN_DIR := $(BUILD_DIR)/ck-grab-gen

ifneq ($(and $(WAYLAND_CLIENT_LIBS),$(WAYLAND_SCANNER),$(XDG_SHELL_XML)),)
  GRAB_WL_FLAGS := -DHAVE_WAYLAND_SCREENCOPY -I$(GRAB_GEN_DIR) $(WAYLAND_CLIENT_CFLAGS)
  GRAB_WL_SRCS := $(GRAB_GEN_DIR)/wlr-screencopy-unstable-v1-protocol.c \
                  $(GRAB_GEN_DIR)/wlr-layer-shell-unstable-v1-protocol.c \
                  $(GRAB_GEN_DIR)/wlr-data-control-unstable-v1-protocol.c \
                  $(GRAB_GEN_DIR)/xdg-shell-protocol.c
  GRAB_WL_HDRS := $(GRAB_GEN_DIR)/wlr-screencopy-unstable-v1-client-protocol.h \
                  $(GRAB_GEN_DIR)/wlr-layer-shell-unstable-v1-client-protocol.h \
                  $(GRAB_GEN_DIR)/wlr-data-control-unstable-v1-client-protocol.h \
                  $(GRAB_GEN_DIR)/xdg-shell-client-protocol.h
  GRAB_WL_LIBS := $(WAYLAND_CLIENT_LIBS)
  ifneq ($(XDG_OUTPUT_XML),)
    GRAB_WL_FLAGS += -DHAVE_XDG_OUTPUT_PROTOCOL
    GRAB_WL_SRCS += $(GRAB_GEN_DIR)/xdg-output-unstable-v1-protocol.c
    GRAB_WL_HDRS += $(GRAB_GEN_DIR)/xdg-output-unstable-v1-client-protocol.h
  endif
else
  GRAB_WL_FLAGS :=
  GRAB_WL_SRCS :=
  GRAB_WL_HDRS :=
  GRAB_WL_LIBS :=
endif

$(GRAB_GEN_DIR)/wlr-screencopy-unstable-v1-client-protocol.h: src/ck-grab/protocols/wlr-screencopy-unstable-v1.xml
	@mkdir -p $(GRAB_GEN_DIR)
	$(WAYLAND_SCANNER) client-header $< $@

$(GRAB_GEN_DIR)/wlr-screencopy-unstable-v1-protocol.c: src/ck-grab/protocols/wlr-screencopy-unstable-v1.xml
	@mkdir -p $(GRAB_GEN_DIR)
	$(WAYLAND_SCANNER) private-code $< $@

$(GRAB_GEN_DIR)/wlr-layer-shell-unstable-v1-client-protocol.h: src/ck-grab/protocols/wlr-layer-shell-unstable-v1.xml $(GRAB_GEN_DIR)/xdg-shell-client-protocol.h
	@mkdir -p $(GRAB_GEN_DIR)
	$(WAYLAND_SCANNER) client-header $< $@

$(GRAB_GEN_DIR)/wlr-layer-shell-unstable-v1-protocol.c: src/ck-grab/protocols/wlr-layer-shell-unstable-v1.xml $(GRAB_GEN_DIR)/xdg-shell-client-protocol.h
	@mkdir -p $(GRAB_GEN_DIR)
	$(WAYLAND_SCANNER) private-code $< $@

$(GRAB_GEN_DIR)/wlr-data-control-unstable-v1-client-protocol.h: src/ck-grab/protocols/wlr-data-control-unstable-v1.xml
	@mkdir -p $(GRAB_GEN_DIR)
	$(WAYLAND_SCANNER) client-header $< $@

$(GRAB_GEN_DIR)/wlr-data-control-unstable-v1-protocol.c: src/ck-grab/protocols/wlr-data-control-unstable-v1.xml
	@mkdir -p $(GRAB_GEN_DIR)
	$(WAYLAND_SCANNER) private-code $< $@

$(GRAB_GEN_DIR)/xdg-shell-client-protocol.h: $(XDG_SHELL_XML)
	@mkdir -p $(GRAB_GEN_DIR)
	$(WAYLAND_SCANNER) client-header $< $@

$(GRAB_GEN_DIR)/xdg-shell-protocol.c: $(XDG_SHELL_XML)
	@mkdir -p $(GRAB_GEN_DIR)
	$(WAYLAND_SCANNER) private-code $< $@

$(GRAB_GEN_DIR)/xdg-output-unstable-v1-client-protocol.h: $(XDG_OUTPUT_XML)
	@mkdir -p $(GRAB_GEN_DIR)
	$(WAYLAND_SCANNER) client-header $< $@

$(GRAB_GEN_DIR)/xdg-output-unstable-v1-protocol.c: $(XDG_OUTPUT_XML)
	@mkdir -p $(GRAB_GEN_DIR)
	$(WAYLAND_SCANNER) private-code $< $@

regen-grab-icon:
	python3 src/ck-grab/generate_xpm.py src/ck-grab/camera.png src/ck-grab/ck-grab-camera.pm

src/ck-grab/ck-grab-camera.pm: | src/ck-grab/camera.png src/ck-grab/generate_xpm.py
	python3 src/ck-grab/generate_xpm.py src/ck-grab/camera.png src/ck-grab/ck-grab-camera.pm

$(BUILD_DIR)/ck-grab-test: tests/ck_grab_test.c src/ck-grab/ck-grab-record.c src/ck-grab/ck-grab-record.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(CDE_CFLAGS) $(GRAB_REC_FLAGS) tests/ck_grab_test.c \
		src/ck-grab/ck-grab-record.c -o $@ $(CDE_LDFLAGS) -lX11 $(GRAB_REC_LIBS) -lm

$(BIN_DIR)/ck-grab: src/ck-grab/ck-grab.c src/ck-grab/ck-grab-wayland.c src/ck-grab/ck-grab-wayland.h src/ck-grab/ck-grab-record.c src/ck-grab/ck-grab-record.h src/ck-grab/ck-grab-camera.pm $(GRAB_WL_HDRS) $(GRAB_WL_SRCS) src/shared/session_utils.c src/shared/session_utils.h src/shared/about_dialog.c src/shared/about_dialog.h src/shared/config_utils.c src/shared/config_utils.h src/shared/gridlayout/gridlayout.c src/shared/gridlayout/gridlayout.h | $(BIN_DIR)
	$(CC) $(CFLAGS) $(CDE_CFLAGS) $(GRAB_WL_FLAGS) $(GRAB_REC_FLAGS) src/ck-grab/ck-grab.c src/ck-grab/ck-grab-wayland.c src/ck-grab/ck-grab-record.c $(GRAB_WL_SRCS) src/shared/session_utils.c src/shared/about_dialog.c src/shared/config_utils.c src/shared/gridlayout/gridlayout.c -o $@ $(CDE_LDFLAGS) $(CDE_LIBS) -lXfixes -lpng $(GRAB_WL_LIBS) $(GRAB_REC_LIBS)

# ck-status
$(BIN_DIR)/ck-status: src/ck-status/ck-status.c src/ck-status/ck-status-hw.c src/ck-status/ck-status-dbus.c src/ck-status/ck-status.h src/shared/session_utils.c src/shared/session_utils.h src/shared/about_dialog.c src/shared/about_dialog.h src/shared/cde_palette.c src/shared/cde_palette.h | $(BIN_DIR)
	$(CC) $(CFLAGS) $(CDE_CFLAGS) $(DBUS_CFLAGS) $(CAIRO_CFLAGS) $(PULSE_CFLAGS) src/ck-status/ck-status.c src/ck-status/ck-status-hw.c src/ck-status/ck-status-dbus.c src/shared/session_utils.c src/shared/about_dialog.c src/shared/cde_palette.c -o $@ $(CDE_LDFLAGS) $(CDE_LIBS) -lXrandr -lXss $(if $(CAIRO_LIBS),$(CAIRO_LIBS),-lcairo) $(if $(DBUS_LIBS),$(DBUS_LIBS),-ldbus-1) $(if $(PULSE_LIBS),$(PULSE_LIBS),-lpulse) -lm

# ck-admin
$(BIN_DIR)/ck-admin: src/ck-admin/ck-admin.c src/ck-admin/ck-admin-backend.c src/ck-admin/ck-admin.h src/shared/session_utils.c src/shared/session_utils.h src/shared/about_dialog.c src/shared/about_dialog.h | $(BIN_DIR)
	$(CC) $(CFLAGS) $(CDE_CFLAGS) $(DBUS_CFLAGS) $(ADMIN_CRYPT_FLAGS) src/ck-admin/ck-admin.c src/ck-admin/ck-admin-backend.c src/shared/session_utils.c src/shared/about_dialog.c -o $@ $(CDE_LDFLAGS) $(CDE_LIBS) $(if $(DBUS_LIBS),$(DBUS_LIBS),-ldbus-1) $(XCRYPT_LIBS)
	ln -sf bin/ck-admin $(BUILD_DIR)/ck-admin

# ck-launch
LAUNCH_GEN_DIR := $(BUILD_DIR)/ck-launch-gen
ifneq ($(and $(WAYLAND_CLIENT_LIBS),$(WAYLAND_SCANNER)),)
  LAUNCH_WL_FLAGS := -DHAVE_WAYLAND_TOPLEVEL -I$(LAUNCH_GEN_DIR) $(WAYLAND_CLIENT_CFLAGS)
  LAUNCH_WL_SRCS := $(LAUNCH_GEN_DIR)/wlr-foreign-toplevel-management-unstable-v1-protocol.c
  LAUNCH_WL_HDRS := $(LAUNCH_GEN_DIR)/wlr-foreign-toplevel-management-unstable-v1-client-protocol.h
  LAUNCH_WL_LIBS := $(WAYLAND_CLIENT_LIBS)
else
  LAUNCH_WL_FLAGS :=
  LAUNCH_WL_SRCS :=
  LAUNCH_WL_HDRS :=
  LAUNCH_WL_LIBS :=
endif

$(LAUNCH_GEN_DIR)/wlr-foreign-toplevel-management-unstable-v1-client-protocol.h: src/ck-launch/protocols/wlr-foreign-toplevel-management-unstable-v1.xml
	@mkdir -p $(LAUNCH_GEN_DIR)
	$(WAYLAND_SCANNER) client-header $< $@

$(LAUNCH_GEN_DIR)/wlr-foreign-toplevel-management-unstable-v1-protocol.c: src/ck-launch/protocols/wlr-foreign-toplevel-management-unstable-v1.xml
	@mkdir -p $(LAUNCH_GEN_DIR)
	$(WAYLAND_SCANNER) private-code $< $@

$(BIN_DIR)/ck-launch: src/ck-launch/ck-launch.c src/ck-launch/ck-launch-index.c src/ck-launch/ck-launch-windows.c src/ck-launch/ck-launch-index.h $(LAUNCH_WL_HDRS) $(LAUNCH_WL_SRCS) src/shared/session_utils.c src/shared/session_utils.h src/shared/about_dialog.c src/shared/about_dialog.h | $(BIN_DIR)
	$(CC) $(CFLAGS) $(CDE_CFLAGS) $(LAUNCH_WL_FLAGS) src/ck-launch/ck-launch.c src/ck-launch/ck-launch-index.c src/ck-launch/ck-launch-windows.c $(LAUNCH_WL_SRCS) src/shared/session_utils.c src/shared/about_dialog.c -o $@ $(CDE_LDFLAGS) $(CDE_LIBS) $(LAUNCH_WL_LIBS) -lm

# ck-polkit-agent
$(BIN_DIR)/ck-polkit-agent: src/ck-polkit-agent/ck-polkit-agent.c src/ck-polkit-agent/ck-polkit-agent-core.c src/ck-polkit-agent/ck-polkit-agent.h | $(BIN_DIR)
	$(CC) $(CFLAGS) $(CDE_CFLAGS) $(DBUS_CFLAGS) src/ck-polkit-agent/ck-polkit-agent.c src/ck-polkit-agent/ck-polkit-agent-core.c -o $@ $(CDE_LDFLAGS) $(CDE_LIBS) $(if $(DBUS_LIBS),$(DBUS_LIBS),-ldbus-1) -ldl

# ck-magnifier
$(BIN_DIR)/ck-magnifier: src/ck-magnifier/ck-magnifier.c | $(BIN_DIR)
	$(CC) $(CFLAGS) $(CDE_CFLAGS) src/ck-magnifier/ck-magnifier.c -o $@ $(CDE_LDFLAGS) -lXm -lXt -lXcomposite -lXfixes -lXext -lX11
	cp -f $@ $(BUILD_DIR)/ck-magnifier

# ck-eyes
$(BIN_DIR)/ck-eyes: src/ck-eyes/ck-eyes.c src/shared/session_utils.c src/shared/session_utils.h | $(BIN_DIR)
	$(CC) $(CFLAGS) $(CDE_CFLAGS) src/ck-eyes/ck-eyes.c src/shared/session_utils.c -o $@ $(CDE_LDFLAGS) $(CDE_LIBS) -lm

# ck-coins (NEW)
$(BIN_DIR)/ck-coins: src/ck-coins/ck-coins.c src/shared/session_utils.c src/shared/session_utils.h src/shared/about_dialog.c src/shared/about_dialog.h | $(BIN_DIR)
	$(CC) $(CFLAGS) $(CDE_CFLAGS) $(XFT_CFLAGS) $(CURL_CFLAGS) src/ck-coins/ck-coins.c src/shared/session_utils.c src/shared/about_dialog.c -o $@ $(CDE_LDFLAGS) $(CDE_LIBS) $(if $(XFT_LIBS),$(XFT_LIBS),-lXft) -lfontconfig -lfreetype $(if $(CURL_LIBS),$(CURL_LIBS),-lcurl) -lm

# ck-pkg-install
$(BIN_DIR)/ck-pkg-install: src/ck-pkg-install/ck-pkg-install.c src/ck-pkg-install/ck-pkg-backend.c src/ck-pkg-install/ck-pkg-backend.h src/shared/about_dialog.c src/shared/about_dialog.h | $(BIN_DIR)
	$(CC) $(CFLAGS) $(CDE_CFLAGS) src/ck-pkg-install/ck-pkg-install.c src/ck-pkg-install/ck-pkg-backend.c src/shared/about_dialog.c -o $@ $(CDE_LDFLAGS) $(CDE_LIBS)

# ck-browser
BROWSER_GEN_DIR := $(BUILD_DIR)/ck-browser-gen
WAYLAND_PROTOCOLS_DIR := $(shell pkg-config --variable=pkgdatadir wayland-protocols 2>/dev/null)
VIEWPORTER_XML := $(if $(WAYLAND_PROTOCOLS_DIR),$(wildcard $(WAYLAND_PROTOCOLS_DIR)/stable/viewporter/viewporter.xml),)
DMABUF_XML := $(if $(WAYLAND_PROTOCOLS_DIR),$(wildcard $(WAYLAND_PROTOCOLS_DIR)/stable/linux-dmabuf/linux-dmabuf-v1.xml),)
ifneq ($(WAYLAND_CLIENT_LIBS),)
  BROWSER_WL_FLAGS := -DCK_HAVE_WAYLAND_SUBSURFACE $(WAYLAND_CLIENT_CFLAGS)
  BROWSER_WL_LIBS := $(WAYLAND_CLIENT_LIBS) -Wl,--export-dynamic-symbol=ck_motif_prefer_x11
  BROWSER_WL_HDRS :=
  BROWSER_WL_SRCS :=
  BROWSER_WL_OBJS :=
  ifneq ($(and $(WAYLAND_SCANNER),$(VIEWPORTER_XML)),)
    BROWSER_WL_FLAGS += -DCK_HAVE_WAYLAND_VIEWPORTER -I$(BROWSER_GEN_DIR)
    BROWSER_WL_HDRS += $(BROWSER_GEN_DIR)/viewporter-client-protocol.h
    BROWSER_WL_SRCS += $(BROWSER_GEN_DIR)/viewporter-protocol.c
    BROWSER_WL_OBJS += $(BUILD_DIR)/ck-browser-viewporter-protocol.o
  endif
  ifneq ($(and $(WAYLAND_SCANNER),$(DMABUF_XML)),)
    BROWSER_WL_FLAGS += -DCK_HAVE_WAYLAND_DMABUF -I$(BROWSER_GEN_DIR)
    BROWSER_WL_HDRS += $(BROWSER_GEN_DIR)/linux-dmabuf-v1-client-protocol.h
    BROWSER_WL_SRCS += $(BROWSER_GEN_DIR)/linux-dmabuf-v1-protocol.c
    BROWSER_WL_OBJS += $(BUILD_DIR)/ck-browser-linux-dmabuf-protocol.o
  endif
else
  BROWSER_WL_FLAGS :=
  BROWSER_WL_HDRS :=
  BROWSER_WL_SRCS :=
  BROWSER_WL_OBJS :=
  BROWSER_WL_LIBS :=
endif

ifneq ($(VIEWPORTER_XML),)
$(BROWSER_GEN_DIR)/viewporter-client-protocol.h: $(VIEWPORTER_XML)
	@mkdir -p $(BROWSER_GEN_DIR)
	$(WAYLAND_SCANNER) client-header $< $@

$(BROWSER_GEN_DIR)/viewporter-protocol.c: $(VIEWPORTER_XML)
	@mkdir -p $(BROWSER_GEN_DIR)
	$(WAYLAND_SCANNER) private-code $< $@

$(BUILD_DIR)/ck-browser-viewporter-protocol.o: $(BROWSER_GEN_DIR)/viewporter-protocol.c $(BROWSER_GEN_DIR)/viewporter-client-protocol.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(WAYLAND_CLIENT_CFLAGS) -I$(BROWSER_GEN_DIR) -c $< -o $@
endif

ifneq ($(DMABUF_XML),)
$(BROWSER_GEN_DIR)/linux-dmabuf-v1-client-protocol.h: $(DMABUF_XML)
	@mkdir -p $(BROWSER_GEN_DIR)
	$(WAYLAND_SCANNER) client-header $< $@

$(BROWSER_GEN_DIR)/linux-dmabuf-v1-protocol.c: $(DMABUF_XML)
	@mkdir -p $(BROWSER_GEN_DIR)
	$(WAYLAND_SCANNER) private-code $< $@

$(BUILD_DIR)/ck-browser-linux-dmabuf-protocol.o: $(BROWSER_GEN_DIR)/linux-dmabuf-v1-protocol.c $(BROWSER_GEN_DIR)/linux-dmabuf-v1-client-protocol.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(WAYLAND_CLIENT_CFLAGS) -I$(BROWSER_GEN_DIR) -c $< -o $@
endif

ifneq ($(WL_DMABUF_TEST_TARGET),)
WL_DMABUF_CM_FLAGS := $(if $(WL_TEST_CM_XML),-DCK_HAVE_TEST_COLOR_MGMT,)
WL_DMABUF_SRV_HDRS := \
	$(WL_DMABUF_TEST_GEN)/xdg-shell-server-protocol.h \
	$(WL_DMABUF_TEST_GEN)/linux-dmabuf-v1-server-protocol.h \
	$(WL_DMABUF_TEST_GEN)/viewporter-server-protocol.h \
	$(WL_DMABUF_TEST_GEN)/fifo-v1-server-protocol.h \
	$(if $(WL_TEST_CM_XML),$(WL_DMABUF_TEST_GEN)/color-management-v1-server-protocol.h,)
WL_DMABUF_PROTO_SRCS := \
	$(WL_DMABUF_TEST_GEN)/xdg-shell-protocol.c \
	$(WL_DMABUF_TEST_GEN)/linux-dmabuf-v1-protocol.c \
	$(WL_DMABUF_TEST_GEN)/viewporter-protocol.c \
	$(WL_DMABUF_TEST_GEN)/fifo-v1-protocol.c \
	$(if $(WL_TEST_CM_XML),$(WL_DMABUF_TEST_GEN)/color-management-v1-protocol.c,)
WL_DMABUF_CM_PROTO_OBJ := $(if $(WL_TEST_CM_XML),$(BUILD_DIR)/ck-wl-dmabuf-cm-proto.o,)

$(WL_DMABUF_TEST_GEN)/xdg-shell-server-protocol.h: $(WL_TEST_XDG_XML)
	@mkdir -p $(WL_DMABUF_TEST_GEN)
	$(WL_TEST_SCANNER) server-header $< $@
$(WL_DMABUF_TEST_GEN)/xdg-shell-protocol.c: $(WL_TEST_XDG_XML)
	@mkdir -p $(WL_DMABUF_TEST_GEN)
	$(WL_TEST_SCANNER) private-code $< $@
$(WL_DMABUF_TEST_GEN)/linux-dmabuf-v1-server-protocol.h: $(WL_TEST_DMABUF_XML)
	@mkdir -p $(WL_DMABUF_TEST_GEN)
	$(WL_TEST_SCANNER) server-header $< $@
$(WL_DMABUF_TEST_GEN)/linux-dmabuf-v1-protocol.c: $(WL_TEST_DMABUF_XML)
	@mkdir -p $(WL_DMABUF_TEST_GEN)
	$(WL_TEST_SCANNER) private-code $< $@
$(WL_DMABUF_TEST_GEN)/viewporter-server-protocol.h: $(WL_TEST_VP_XML)
	@mkdir -p $(WL_DMABUF_TEST_GEN)
	$(WL_TEST_SCANNER) server-header $< $@
$(WL_DMABUF_TEST_GEN)/viewporter-protocol.c: $(WL_TEST_VP_XML)
	@mkdir -p $(WL_DMABUF_TEST_GEN)
	$(WL_TEST_SCANNER) private-code $< $@
$(WL_DMABUF_TEST_GEN)/fifo-v1-server-protocol.h: $(WL_TEST_FIFO_XML)
	@mkdir -p $(WL_DMABUF_TEST_GEN)
	$(WL_TEST_SCANNER) server-header $< $@
$(WL_DMABUF_TEST_GEN)/fifo-v1-protocol.c: $(WL_TEST_FIFO_XML)
	@mkdir -p $(WL_DMABUF_TEST_GEN)
	$(WL_TEST_SCANNER) private-code $< $@
ifneq ($(WL_TEST_CM_XML),)
$(WL_DMABUF_TEST_GEN)/color-management-v1-server-protocol.h: $(WL_TEST_CM_XML)
	@mkdir -p $(WL_DMABUF_TEST_GEN)
	$(WL_TEST_SCANNER) server-header $< $@
$(WL_DMABUF_TEST_GEN)/color-management-v1-protocol.c: $(WL_TEST_CM_XML)
	@mkdir -p $(WL_DMABUF_TEST_GEN)
	$(WL_TEST_SCANNER) private-code $< $@
$(BUILD_DIR)/ck-wl-dmabuf-cm-proto.o: $(WL_DMABUF_TEST_GEN)/color-management-v1-protocol.c $(WL_DMABUF_TEST_GEN)/color-management-v1-server-protocol.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(WL_TEST_SERVER_CFLAGS) -c $< -o $@
endif

$(WL_DMABUF_TEST_TARGET): tests/ck_wayland_dmabuf_test.cpp tests/ck_wayland_dmabuf_server.c \
    src/ck-browser/wayland_surface.cpp src/ck-browser/wayland_surface.h \
    src/ck-browser/wayland_input.cpp src/ck-browser/wayland_input.h \
    src/ck-view/ck-view-wayland.c src/ck-view/ck-view-wayland.h \
    $(BROWSER_WL_HDRS) $(VIEW_WL_HDRS) $(WL_DMABUF_SRV_HDRS) $(WL_DMABUF_PROTO_SRCS) $(WL_DMABUF_CM_PROTO_OBJ) | check-motif
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(WL_TEST_SERVER_CFLAGS) $(WL_DMABUF_CM_FLAGS) -I$(WL_DMABUF_TEST_GEN) -c tests/ck_wayland_dmabuf_server.c -o $(BUILD_DIR)/ck-wl-dmabuf-srv.o
	$(CC) $(CFLAGS) $(WL_TEST_SERVER_CFLAGS) -c $(WL_DMABUF_TEST_GEN)/xdg-shell-protocol.c -o $(BUILD_DIR)/ck-wl-dmabuf-xdg-proto.o
	$(CC) $(CFLAGS) $(WL_TEST_SERVER_CFLAGS) -c $(WL_DMABUF_TEST_GEN)/linux-dmabuf-v1-protocol.c -o $(BUILD_DIR)/ck-wl-dmabuf-dmabuf-proto.o
	$(CC) $(CFLAGS) $(WL_TEST_SERVER_CFLAGS) -c $(WL_DMABUF_TEST_GEN)/viewporter-protocol.c -o $(BUILD_DIR)/ck-wl-dmabuf-vp-proto.o
	$(CC) $(CFLAGS) $(WL_TEST_SERVER_CFLAGS) -c $(WL_DMABUF_TEST_GEN)/fifo-v1-protocol.c -o $(BUILD_DIR)/ck-wl-dmabuf-fifo-proto.o
	$(CC) $(CFLAGS) $(CDE_CFLAGS) $(CAIRO_CFLAGS) $(VIEW_WL_FLAGS) -c src/ck-view/ck-view-wayland.c -o $(BUILD_DIR)/ck-wl-dmabuf-view.o
	$(CXX) $(CXXFLAGS) $(CDE_CFLAGS) $(BROWSER_WL_FLAGS) -c src/ck-browser/wayland_surface.cpp -o $(BUILD_DIR)/ck-wl-dmabuf-bsurf.o
	$(CXX) $(CXXFLAGS) -c src/ck-browser/wayland_input.cpp -o $(BUILD_DIR)/ck-wl-dmabuf-binput.o
	$(CXX) $(CXXFLAGS) $(CDE_CFLAGS) $(CAIRO_CFLAGS) tests/ck_wayland_dmabuf_test.cpp \
		$(BUILD_DIR)/ck-wl-dmabuf-srv.o \
		$(BUILD_DIR)/ck-wl-dmabuf-xdg-proto.o \
		$(BUILD_DIR)/ck-wl-dmabuf-dmabuf-proto.o \
		$(BUILD_DIR)/ck-wl-dmabuf-vp-proto.o \
		$(BUILD_DIR)/ck-wl-dmabuf-fifo-proto.o \
		$(WL_DMABUF_CM_PROTO_OBJ) \
		$(BUILD_DIR)/ck-wl-dmabuf-view.o \
		$(BUILD_DIR)/ck-wl-dmabuf-bsurf.o \
		$(BUILD_DIR)/ck-wl-dmabuf-binput.o \
		-o $@ $(CDE_LDFLAGS) -lXm -lXt -lX11 $(if $(CAIRO_LIBS),$(CAIRO_LIBS),-lcairo) \
		$(VIEW_WL_LIBS) $(WL_TEST_SERVER_LIBS) -Wl,--export-dynamic-symbol=ck_motif_prefer_x11 -lm

ifneq ($(WL_VIDEO_PDF_TEST_TARGET),)
$(WL_VIDEO_PDF_TEST_TARGET): tests/ck_video_pdf_wayland_test.c tests/ck_wayland_dmabuf_server.c \
    src/ck-video/ck-video-wayland.c src/ck-video/ck-video-wayland.h \
    $(CK_VIDEO_CORE_SRCS) $(CK_VIDEO_CORE_HDRS) \
    src/ck-pdf/ck-pdf-wayland.c src/ck-pdf/ck-pdf-wayland.h src/ck-pdf/ck-pdf-doc.c src/ck-pdf/ck-pdf.h \
    $(BIN_DIR)/ck-plasma-1 \
    $(VIEW_WL_HDRS) $(WL_DMABUF_SRV_HDRS) $(WL_DMABUF_PROTO_SRCS) $(WL_DMABUF_CM_PROTO_OBJ) | check-motif
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(WL_TEST_SERVER_CFLAGS) $(WL_DMABUF_CM_FLAGS) -I$(WL_DMABUF_TEST_GEN) -c tests/ck_wayland_dmabuf_server.c -o $(BUILD_DIR)/ck-wl-vidpdf-srv.o
	$(CC) $(CFLAGS) $(WL_TEST_SERVER_CFLAGS) -c $(WL_DMABUF_TEST_GEN)/xdg-shell-protocol.c -o $(BUILD_DIR)/ck-wl-vidpdf-xdg-proto.o
	$(CC) $(CFLAGS) $(WL_TEST_SERVER_CFLAGS) -c $(WL_DMABUF_TEST_GEN)/linux-dmabuf-v1-protocol.c -o $(BUILD_DIR)/ck-wl-vidpdf-dmabuf-proto.o
	$(CC) $(CFLAGS) $(WL_TEST_SERVER_CFLAGS) -c $(WL_DMABUF_TEST_GEN)/viewporter-protocol.c -o $(BUILD_DIR)/ck-wl-vidpdf-vp-proto.o
	$(CC) $(CFLAGS) $(WL_TEST_SERVER_CFLAGS) -c $(WL_DMABUF_TEST_GEN)/fifo-v1-protocol.c -o $(BUILD_DIR)/ck-wl-vidpdf-fifo-proto.o
	$(CC) $(CFLAGS) $(CDE_CFLAGS) $(VIDEO_CFLAGS) $(PDF_CFLAGS) $(CAIRO_CFLAGS) $(VIEW_WL_FLAGS) $(PULSE_SIMPLE_CFLAGS) $(WL_DMABUF_CM_FLAGS) \
		tests/ck_video_pdf_wayland_test.c \
		src/ck-video/ck-video-wayland.c $(CK_VIDEO_CORE_SRCS) \
		src/ck-pdf/ck-pdf-wayland.c src/ck-pdf/ck-pdf-doc.c \
		$(BUILD_DIR)/ck-wl-vidpdf-srv.o \
		$(BUILD_DIR)/ck-wl-vidpdf-xdg-proto.o \
		$(BUILD_DIR)/ck-wl-vidpdf-dmabuf-proto.o \
		$(BUILD_DIR)/ck-wl-vidpdf-vp-proto.o \
		$(BUILD_DIR)/ck-wl-vidpdf-fifo-proto.o \
		$(WL_DMABUF_CM_PROTO_OBJ) \
		-o $@ $(CDE_LDFLAGS) -lXm -lXt -lX11 $(VIDEO_LIBS) $(PDF_LIBS) $(if $(CAIRO_LIBS),$(CAIRO_LIBS),-lcairo) \
		$(if $(PULSE_SIMPLE_LIBS),$(PULSE_SIMPLE_LIBS),-lpulse-simple -lpulse) -lasound -lpthread \
		$(VIEW_WL_LIBS) $(WL_TEST_SERVER_LIBS) -Wl,--export-dynamic-symbol=ck_motif_prefer_x11 -lm
endif
endif

$(BIN_DIR)/ck-browser: src/ck-browser/ck-browser.cpp \
    src/ck-browser/browser_app.cpp src/ck-browser/browser_app.h \
    src/ck-browser/browser_dialogs.cpp src/ck-browser/browser_dialogs.h \
    src/ck-browser/download_utils.cpp src/ck-browser/download_utils.h \
    src/ck-browser/permission_store.cpp src/ck-browser/permission_store.h \
    src/ck-browser/zoom_store.cpp src/ck-browser/zoom_store.h \
    src/ck-browser/error_pages.cpp src/ck-browser/error_pages.h \
    src/ck-browser/content_blocker.cpp src/ck-browser/content_blocker.h \
    src/ck-browser/ipc_server.cpp src/ck-browser/ipc_server.h \
    src/ck-browser/history_manager.cpp src/ck-browser/history_manager.h \
    src/ck-browser/history_ui.cpp src/ck-browser/history_ui.h \
    src/ck-browser/preferences_dialog.cpp src/ck-browser/preferences_dialog.h \
    src/ck-browser/wayland_input.cpp src/ck-browser/wayland_input.h \
    src/ck-browser/wayland_surface.cpp src/ck-browser/wayland_surface.h \
    src/ck-browser/x11_env.c src/ck-browser/x11_env.h \
    src/ck-browser/tab_manager.cpp src/ck-browser/tab_manager.h \
    src/ck-browser/url_utils.cpp src/ck-browser/url_utils.h \
    src/ck-browser/sandbox_utils.cpp src/ck-browser/sandbox_utils.h \
    src/ck-browser/cookie_utils.cpp src/ck-browser/cookie_utils.h \
    src/ck-browser/bookmark_manager.cpp src/ck-browser/bookmark_manager.h \
    src/ck-browser/bookmark_ui.cpp src/ck-browser/bookmark_ui.h \
    src/ck-browser/ui_builder.cpp src/ck-browser/ui_builder.h \
    src/ck-browser/browser_ui_bridge.h \
    src/shared/about_dialog.c src/shared/about_dialog.h \
    src/shared/session_utils.c src/shared/session_utils.h \
    src/shared/config_utils.c src/shared/config_utils.h \
    src/shared/toolbar_icons.c src/shared/toolbar_icons.h \
    $(BROWSER_WL_HDRS) $(BROWSER_WL_OBJS) \
    $(CEF_WRAPPER_LIB) | $(BIN_DIR)
	$(CC) $(CFLAGS) $(CDE_CFLAGS) -c src/shared/about_dialog.c -o $(BUILD_DIR)/ck-browser-about_dialog.o
	$(CC) $(CFLAGS) $(CDE_CFLAGS) -c src/shared/session_utils.c -o $(BUILD_DIR)/ck-browser-session_utils.o
	$(CC) $(CFLAGS) $(CDE_CFLAGS) -c src/shared/config_utils.c -o $(BUILD_DIR)/ck-browser-config_utils.o
	$(CC) $(CFLAGS) $(CDE_CFLAGS) $(CAIRO_CFLAGS) $(TOOLBAR_ICON_CFLAGS) -c src/shared/toolbar_icons.c -o $(BUILD_DIR)/ck-browser-toolbar_icons.o
	$(CC) $(CFLAGS) -c src/ck-browser/x11_env.c -o $(BUILD_DIR)/ck-browser-x11_env.o
	$(CXX) $(CXXFLAGS) -c src/ck-browser/download_utils.cpp -o $(BUILD_DIR)/ck-browser-download_utils.o
	$(CXX) $(CXXFLAGS) -c src/ck-browser/permission_store.cpp -o $(BUILD_DIR)/ck-browser-permission_store.o
	$(CXX) $(CXXFLAGS) -c src/ck-browser/zoom_store.cpp -o $(BUILD_DIR)/ck-browser-zoom_store.o
	$(CXX) $(CXXFLAGS) -c src/ck-browser/error_pages.cpp -o $(BUILD_DIR)/ck-browser-error_pages.o
	$(CXX) $(CXXFLAGS) -c src/ck-browser/content_blocker.cpp -o $(BUILD_DIR)/ck-browser-content_blocker.o
	$(CXX) $(CXXFLAGS) -c src/ck-browser/ipc_server.cpp -o $(BUILD_DIR)/ck-browser-ipc_server.o
	$(CXX) $(CXXFLAGS) -c src/ck-browser/history_manager.cpp -o $(BUILD_DIR)/ck-browser-history_manager.o
	$(CXX) $(CXXFLAGS) -c src/ck-browser/url_utils.cpp -o $(BUILD_DIR)/ck-browser-url_utils.o
	$(CXX) $(CXXFLAGS) -c src/ck-browser/sandbox_utils.cpp -o $(BUILD_DIR)/ck-browser-sandbox_utils.o
	$(CXX) $(CXXFLAGS) -c src/ck-browser/cookie_utils.cpp -o $(BUILD_DIR)/ck-browser-cookie_utils.o
	$(CXX) $(CXXFLAGS) -c src/ck-browser/bookmark_manager.cpp -o $(BUILD_DIR)/ck-browser-bookmark_manager.o
	$(CXX) $(CXXFLAGS) -c src/ck-browser/wayland_input.cpp -o $(BUILD_DIR)/ck-browser-wayland_input.o
	$(CXX) $(CXXFLAGS) $(CDE_CFLAGS) $(BROWSER_WL_FLAGS) -c src/ck-browser/wayland_surface.cpp -o $(BUILD_DIR)/ck-browser-wayland_surface.o
	$(CXX) $(CXXFLAGS) $(CDE_CFLAGS) $(CEF_CFLAGS) $(CEF_WRAPPER_CFLAGS) -c src/ck-browser/history_ui.cpp -o $(BUILD_DIR)/ck-browser-history_ui.o
	$(CXX) $(CXXFLAGS) $(CDE_CFLAGS) $(CEF_CFLAGS) $(CEF_WRAPPER_CFLAGS) -c src/ck-browser/preferences_dialog.cpp -o $(BUILD_DIR)/ck-browser-preferences_dialog.o
	$(CXX) $(CXXFLAGS) $(CDE_CFLAGS) $(CEF_CFLAGS) $(CEF_WRAPPER_CFLAGS) -c src/ck-browser/browser_dialogs.cpp -o $(BUILD_DIR)/ck-browser-browser_dialogs.o
	$(CXX) $(CXXFLAGS) $(CDE_CFLAGS) $(CEF_CFLAGS) $(CEF_WRAPPER_CFLAGS) -c src/ck-browser/browser_app.cpp -o $(BUILD_DIR)/ck-browser-browser_app.o
	$(CXX) $(CXXFLAGS) $(CDE_CFLAGS) $(CEF_CFLAGS) $(CEF_WRAPPER_CFLAGS) -c src/ck-browser/tab_manager.cpp -o $(BUILD_DIR)/ck-browser-tab_manager.o
	$(CXX) $(CXXFLAGS) $(CDE_CFLAGS) $(CEF_CFLAGS) $(CEF_WRAPPER_CFLAGS) -c src/ck-browser/bookmark_ui.cpp -o $(BUILD_DIR)/ck-browser-bookmark_ui.o
	$(CXX) $(CXXFLAGS) $(CDE_CFLAGS) $(CEF_CFLAGS) $(CEF_WRAPPER_CFLAGS) -c src/ck-browser/ui_builder.cpp -o $(BUILD_DIR)/ck-browser-ui_builder.o
	$(CXX) $(CXXFLAGS) $(CDE_CFLAGS) $(CEF_CFLAGS) $(CEF_WRAPPER_CFLAGS) src/ck-browser/ck-browser.cpp $(BUILD_DIR)/ck-browser-about_dialog.o $(BUILD_DIR)/ck-browser-session_utils.o $(BUILD_DIR)/ck-browser-config_utils.o $(BUILD_DIR)/ck-browser-toolbar_icons.o $(BUILD_DIR)/ck-browser-x11_env.o $(BUILD_DIR)/ck-browser-download_utils.o $(BUILD_DIR)/ck-browser-permission_store.o $(BUILD_DIR)/ck-browser-zoom_store.o $(BUILD_DIR)/ck-browser-error_pages.o $(BUILD_DIR)/ck-browser-content_blocker.o $(BUILD_DIR)/ck-browser-ipc_server.o $(BUILD_DIR)/ck-browser-history_manager.o $(BUILD_DIR)/ck-browser-url_utils.o $(BUILD_DIR)/ck-browser-sandbox_utils.o $(BUILD_DIR)/ck-browser-cookie_utils.o $(BUILD_DIR)/ck-browser-wayland_input.o $(BUILD_DIR)/ck-browser-wayland_surface.o $(BROWSER_WL_OBJS) $(BUILD_DIR)/ck-browser-history_ui.o $(BUILD_DIR)/ck-browser-preferences_dialog.o $(BUILD_DIR)/ck-browser-browser_dialogs.o $(BUILD_DIR)/ck-browser-browser_app.o $(BUILD_DIR)/ck-browser-tab_manager.o $(BUILD_DIR)/ck-browser-bookmark_manager.o $(BUILD_DIR)/ck-browser-bookmark_ui.o $(BUILD_DIR)/ck-browser-ui_builder.o $(CEF_WRAPPER_LIB) -o $@ $(CDE_LDFLAGS) $(CEF_LDFLAGS) $(CEF_RPATH) $(CDE_LIBS) $(if $(CAIRO_LIBS),$(CAIRO_LIBS),-lcairo) $(BROWSER_WL_LIBS) $(CEF_LIBS)

# ck-todo-gui (Kanban + sortable table GUI counterpart to ck-todo)
CK_TODO_CORE_SRCS := src/ck-todo-gui/todo_model.cpp \
                     src/ck-todo-gui/todo_codec.cpp \
                     src/ck-todo-gui/system_calendar_clock.cpp \
                     src/ck-todo-gui/memory_todo_repository.cpp \
                     src/ck-todo-gui/posix_todo_repository.cpp \
                     src/ck-todo-gui/todo_controller.cpp \
                     src/ck-todo-gui/todo_host.cpp \
                     src/ck-todo-gui/todo_ui_helpers.cpp
CK_TODO_CORE_HDRS := src/ck-todo-gui/todo_utf8.hpp \
                     src/ck-todo-gui/todo_model.hpp \
                     src/ck-todo-gui/todo_codec.hpp \
                     src/ck-todo-gui/calendar_clock.hpp \
                     src/ck-todo-gui/todo_repository.hpp \
                     src/ck-todo-gui/memory_todo_repository.hpp \
                     src/ck-todo-gui/posix_todo_repository.hpp \
                     src/ck-todo-gui/todo_controller.hpp \
                     src/ck-todo-gui/todo_host.hpp \
                     src/ck-todo-gui/todo_ui_helpers.hpp

$(BUILD_DIR)/ck-todo-gui-test: tests/ck_todo_gui_test.cpp $(CK_TODO_CORE_SRCS) $(CK_TODO_CORE_HDRS)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) tests/ck_todo_gui_test.cpp $(CK_TODO_CORE_SRCS) -o $@

$(BIN_DIR)/ck-todo-gui: src/ck-todo-gui/ck-todo-gui.cpp \
                        src/ck-todo-gui/todo_dynamic_icon.cpp src/ck-todo-gui/todo_dynamic_icon.hpp \
                        $(CK_TODO_CORE_SRCS) $(CK_TODO_CORE_HDRS) \
                        src/shared/about_dialog.c src/shared/about_dialog.h \
                        src/shared/config_utils.c src/shared/config_utils.h \
                        src/shared/session_utils.c src/shared/session_utils.h \
                        src/shared/toolbar_icons.c src/shared/toolbar_icons.h \
                        src/shared/ck-table/ck_table.c src/shared/ck-table/ck_table.h \
                        src/shared/table/table_widget.c src/shared/table/table_widget.h \
                        src/shared/gridlayout/gridlayout.c src/shared/gridlayout/gridlayout.h | $(BIN_DIR)
	@mkdir -p $(BUILD_DIR)/ck-todo-gui
	$(CC) $(CFLAGS) $(CDE_CFLAGS) -c src/shared/about_dialog.c -o $(BUILD_DIR)/ck-todo-gui/about_dialog.o
	$(CC) $(CFLAGS) $(CDE_CFLAGS) -c src/shared/config_utils.c -o $(BUILD_DIR)/ck-todo-gui/config_utils.o
	$(CC) $(CFLAGS) $(CDE_CFLAGS) -c src/shared/session_utils.c -o $(BUILD_DIR)/ck-todo-gui/session_utils.o
	$(CC) $(CFLAGS) $(CDE_CFLAGS) $(CAIRO_CFLAGS) $(TOOLBAR_ICON_CFLAGS) -c src/shared/toolbar_icons.c -o $(BUILD_DIR)/ck-todo-gui/toolbar_icons.o
	$(CC) $(CFLAGS) $(CDE_CFLAGS) -c src/shared/ck-table/ck_table.c -o $(BUILD_DIR)/ck-todo-gui/ck_table.o
	$(CC) $(CFLAGS) $(CDE_CFLAGS) -c src/shared/table/table_widget.c -o $(BUILD_DIR)/ck-todo-gui/table_widget.o
	$(CC) $(CFLAGS) $(CDE_CFLAGS) -c src/shared/gridlayout/gridlayout.c -o $(BUILD_DIR)/ck-todo-gui/gridlayout.o
	$(CXX) $(CXXFLAGS) $(CDE_CFLAGS) $(CAIRO_CFLAGS) src/ck-todo-gui/ck-todo-gui.cpp \
		src/ck-todo-gui/todo_dynamic_icon.cpp $(CK_TODO_CORE_SRCS) \
		$(BUILD_DIR)/ck-todo-gui/about_dialog.o \
		$(BUILD_DIR)/ck-todo-gui/config_utils.o \
		$(BUILD_DIR)/ck-todo-gui/session_utils.o \
		$(BUILD_DIR)/ck-todo-gui/toolbar_icons.o \
		$(BUILD_DIR)/ck-todo-gui/ck_table.o \
		$(BUILD_DIR)/ck-todo-gui/table_widget.o \
		$(BUILD_DIR)/ck-todo-gui/gridlayout.o \
		-o $@ $(CDE_LDFLAGS) $(CDE_LIBS) $(if $(CAIRO_LIBS),$(CAIRO_LIBS),-lcairo) -lm

# ck-nibbles (Motif/X11 game, with CDE session dependency)
$(BIN_DIR)/ck-nibbles: src/games/ck-nibbles/ck-nibbles.c src/shared/about_dialog.c src/shared/about_dialog.h src/shared/session_utils.c src/shared/session_utils.h | $(BIN_DIR)
	$(CC) $(CFLAGS) $(CDE_CFLAGS) src/games/ck-nibbles/ck-nibbles.c src/shared/about_dialog.c src/shared/session_utils.c -o $@ $(CDE_LDFLAGS) $(CDE_LIBS)

# Network play shared by the games: transport (no X11) and Motif host/join dialogs.
CK_NET_SRCS := src/shared/net/ck_net.c
CK_NET_UI_SRCS := src/shared/net/ck_net_ui.c
CK_NET_HDRS := src/shared/net/ck_net.h src/shared/net/ck_net_ui.h

$(BUILD_DIR)/ck-net-test: tests/ck_net_test.c $(CK_NET_SRCS) $(CK_NET_HDRS)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) tests/ck_net_test.c $(CK_NET_SRCS) -o $@

# ck-seabattle (Motif/X11 Sea Battle game; C++ core without X11, Cairo vector scene)
CK_SEABATTLE_DIR := src/games/ck-seabattle
CK_SEABATTLE_CORE_SRCS := $(wildcard $(CK_SEABATTLE_DIR)/core/*.cpp)
CK_SEABATTLE_VIEW_SRCS := $(CK_SEABATTLE_DIR)/ui/sea_render.cpp $(CK_SEABATTLE_DIR)/ui/board_view.cpp
CK_SEABATTLE_TEXT_SRCS := $(wildcard $(CK_SEABATTLE_DIR)/text/*.cpp)
CK_SEABATTLE_NET_SRCS := $(wildcard $(CK_SEABATTLE_DIR)/net/*.cpp)
CK_SEABATTLE_HDRS := $(wildcard $(CK_SEABATTLE_DIR)/core/*.hpp) \
                     $(wildcard $(CK_SEABATTLE_DIR)/text/*.hpp) \
                     $(wildcard $(CK_SEABATTLE_DIR)/net/*.hpp) \
                     $(wildcard $(CK_SEABATTLE_DIR)/ui/*.hpp)

$(BUILD_DIR)/ck-seabattle-core-test: tests/ck_seabattle_core_test.cpp $(CK_SEABATTLE_CORE_SRCS) $(CK_SEABATTLE_HDRS)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) tests/ck_seabattle_core_test.cpp $(CK_SEABATTLE_CORE_SRCS) -o $@

$(BUILD_DIR)/ck-seabattle-render-test: tests/ck_seabattle_render_test.cpp $(CK_SEABATTLE_CORE_SRCS) $(CK_SEABATTLE_VIEW_SRCS) $(CK_SEABATTLE_HDRS)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(CAIRO_CFLAGS) tests/ck_seabattle_render_test.cpp $(CK_SEABATTLE_CORE_SRCS) $(CK_SEABATTLE_VIEW_SRCS) -o $@ $(if $(CAIRO_LIBS),$(CAIRO_LIBS),-lcairo) -lm

$(BUILD_DIR)/ck-seabattle-net-test: tests/ck_seabattle_net_test.cpp $(CK_SEABATTLE_CORE_SRCS) $(CK_SEABATTLE_NET_SRCS) $(CK_SEABATTLE_HDRS) \
                                    $(CK_NET_SRCS) $(CK_NET_HDRS)
	@mkdir -p $(BUILD_DIR)/ck-seabattle
	$(CC) $(CFLAGS) -c src/shared/net/ck_net.c -o $(BUILD_DIR)/ck-seabattle/ck_net_test.o
	$(CXX) $(CXXFLAGS) tests/ck_seabattle_net_test.cpp $(CK_SEABATTLE_CORE_SRCS) $(CK_SEABATTLE_NET_SRCS) \
		$(BUILD_DIR)/ck-seabattle/ck_net_test.o -o $@

$(BIN_DIR)/ck-seabattle: $(CK_SEABATTLE_DIR)/ui/main.cpp $(CK_SEABATTLE_CORE_SRCS) $(CK_SEABATTLE_VIEW_SRCS) \
                         $(CK_SEABATTLE_TEXT_SRCS) $(CK_SEABATTLE_NET_SRCS) $(CK_SEABATTLE_HDRS) $(CK_SEABATTLE_DIR)/ck-seabattle.l.pm \
                         src/shared/about_dialog.c src/shared/about_dialog.h \
                         src/shared/config_utils.c src/shared/config_utils.h src/shared/dpi_utils.h \
                         $(CK_NET_SRCS) $(CK_NET_UI_SRCS) $(CK_NET_HDRS) | $(BIN_DIR)
	@mkdir -p $(BUILD_DIR)/ck-seabattle
	$(CC) $(CFLAGS) -c src/shared/net/ck_net.c -o $(BUILD_DIR)/ck-seabattle/ck_net.o
	$(CC) $(CFLAGS) $(CDE_CFLAGS) -c src/shared/net/ck_net_ui.c -o $(BUILD_DIR)/ck-seabattle/ck_net_ui.o
	$(CC) $(CFLAGS) $(CDE_CFLAGS) -c src/shared/about_dialog.c -o $(BUILD_DIR)/ck-seabattle/about_dialog.o
	$(CC) $(CFLAGS) $(CDE_CFLAGS) -c src/shared/config_utils.c -o $(BUILD_DIR)/ck-seabattle/config_utils.o
	$(CXX) $(CXXFLAGS) $(CDE_CFLAGS) $(CAIRO_CFLAGS) $(CK_SEABATTLE_DIR)/ui/main.cpp \
		$(CK_SEABATTLE_CORE_SRCS) $(CK_SEABATTLE_VIEW_SRCS) $(CK_SEABATTLE_TEXT_SRCS) $(CK_SEABATTLE_NET_SRCS) \
		$(BUILD_DIR)/ck-seabattle/about_dialog.o $(BUILD_DIR)/ck-seabattle/config_utils.o \
		$(BUILD_DIR)/ck-seabattle/ck_net.o $(BUILD_DIR)/ck-seabattle/ck_net_ui.o \
		-o $@ $(CDE_LDFLAGS) $(CDE_LIBS) $(if $(CAIRO_LIBS),$(CAIRO_LIBS),-lcairo) -lm

# The icons are committed; run this after changing tools/make_icons.cpp.
regen-seabattle-icons:
	@mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(CAIRO_CFLAGS) $(CK_SEABATTLE_DIR)/tools/make_icons.cpp -o $(BUILD_DIR)/ck-seabattle-make-icons $(if $(CAIRO_LIBS),$(CAIRO_LIBS),-lcairo) -lm
	$(BUILD_DIR)/ck-seabattle-make-icons $(CK_SEABATTLE_DIR)

# ck-mines (Motif/X11 game, with CDE session dependency)
$(BIN_DIR)/ck-mines: src/games/ck-mines/ck-mines.c src/shared/session_utils.c src/shared/session_utils.h src/shared/about_dialog.c src/shared/about_dialog.h | $(BIN_DIR)
	$(CC) $(CFLAGS) $(CDE_CFLAGS) src/games/ck-mines/ck-mines.c src/shared/session_utils.c src/shared/about_dialog.c -o $@ $(CDE_LDFLAGS) $(CDE_LIBS)

# ck-plasma-1 (dual-runtime Wayland zero-copy shm subsurface & X11 Pixmap demo)
PLASMA_WL_FLAGS := $(if $(VIEW_WAYLAND_CLIENT_LIBS),-DCK_HAVE_WAYLAND_SUBSURFACE $(VIEW_WAYLAND_CLIENT_CFLAGS) $(if $(and $(VIEW_WAYLAND_SCANNER),$(VIEW_VIEWPORTER_XML)),-DCK_HAVE_WAYLAND_VIEWPORTER -I$(VIEW_GEN_DIR),),)
PLASMA_WL_SRCS  := $(if $(and $(VIEW_WAYLAND_CLIENT_LIBS),$(VIEW_WAYLAND_SCANNER),$(VIEW_VIEWPORTER_XML)),$(VIEW_GEN_DIR)/viewporter-protocol.c,)
PLASMA_WL_HDRS  := $(if $(and $(VIEW_WAYLAND_CLIENT_LIBS),$(VIEW_WAYLAND_SCANNER),$(VIEW_VIEWPORTER_XML)),$(VIEW_GEN_DIR)/viewporter-client-protocol.h,)
PLASMA_WL_LIBS  := $(VIEW_WAYLAND_CLIENT_LIBS)

$(BIN_DIR)/ck-plasma-1: src/demos/plasma/ck-plasma-1.c src/demos/plasma/plasma_renderer.c src/shared/session_utils.c $(PLASMA_WL_HDRS) $(PLASMA_WL_SRCS) | $(BIN_DIR)
	$(CC) $(CFLAGS) $(CDE_CFLAGS) $(PLASMA_WL_FLAGS) src/demos/plasma/ck-plasma-1.c src/demos/plasma/plasma_renderer.c $(PLASMA_WL_SRCS) src/shared/session_utils.c -o $@ $(CDE_LDFLAGS) $(CDE_LIBS) $(PLASMA_WL_LIBS) -lXm -lXt -lX11 -lm

.PHONY: test-plasma-x11
test-plasma-x11: $(BIN_DIR)/ck-plasma-1
	LD_LIBRARY_PATH="$(MOTIF_LIB):$(CDE_LIB):$${LD_LIBRARY_PATH:-}" python3 tests/check_plasma_x11_runtime.py --binary "$(BIN_DIR)/ck-plasma-1"

clean:
	rm -rf $(BUILD_DIR)

# Toolbar icons: programs run from the build tree find data/icons/toolbar
# directly; an installed program looks in $(PREFIX)/share/ck-core/icons/toolbar.
PREFIX ?= /usr/local
TOOLBAR_ICON_SIZES := 16x16 24x24 32x32 48x48
TOOLBAR_ICON_SRC := data/icons/toolbar
TOOLBAR_ICON_DEST := $(DESTDIR)$(PREFIX)/share/ck-core/icons/toolbar

install-toolbar-icons:
	@set -e; for size in $(TOOLBAR_ICON_SIZES); do \
		install -d "$(TOOLBAR_ICON_DEST)/$$size"; \
		install -m 644 $(TOOLBAR_ICON_SRC)/$$size/*.png "$(TOOLBAR_ICON_DEST)/$$size/"; \
	done

uninstall-toolbar-icons:
	@set -e; for size in $(TOOLBAR_ICON_SIZES); do \
		for icon in $(TOOLBAR_ICON_SRC)/$$size/*.png; do \
			$(RM) "$(TOOLBAR_ICON_DEST)/$$size/$$(basename "$$icon")"; \
		done; \
	done

MIDI_ICON_DEST := $(DESTDIR)$(PREFIX)/share/ck-core/icons
MIDI_DEMO_DEST := $(DESTDIR)$(PREFIX)/share/ck-core/midi
SOUNDFONT_DEST := $(DESTDIR)$(PREFIX)/share/ck-core/soundfonts
DESKTOP_DEST := $(DESTDIR)$(PREFIX)/share/applications

install-midi-assets:
	install -d "$(MIDI_ICON_DEST)" "$(MIDI_DEMO_DEST)" "$(DESKTOP_DEST)"
	install -m 644 src/ck-sound/icons/ck-sound.m.pm src/ck-sound/icons/ck-sound.l.pm "$(MIDI_ICON_DEST)/"
	install -m 644 src/ck-midi/icons/ck-midi.m.pm src/ck-midi/icons/ck-midi.l.pm "$(MIDI_ICON_DEST)/"
	install -m 644 assets/midi/*.mid "$(MIDI_DEMO_DEST)/"
	install -m 644 data/applications/ck-midi.desktop data/applications/ck-sound.desktop data/applications/ck-mixer.desktop "$(DESKTOP_DEST)/"
	@if test -f third_party/soundfonts/TimGM6mb.sf2; then \
		install -d "$(SOUNDFONT_DEST)"; \
		install -m 644 third_party/soundfonts/TimGM6mb.sf2 "$(SOUNDFONT_DEST)/TimGM6mb.sf2"; \
		if test -f third_party/soundfonts/TimGM6mb.COPYING; then \
			install -m 644 third_party/soundfonts/TimGM6mb.COPYING "$(SOUNDFONT_DEST)/TimGM6mb.COPYING"; \
		fi; \
	fi

uninstall-midi-assets:
	$(RM) "$(MIDI_ICON_DEST)/ck-sound.m.pm" "$(MIDI_ICON_DEST)/ck-sound.l.pm"
	$(RM) "$(MIDI_ICON_DEST)/ck-midi.m.pm" "$(MIDI_ICON_DEST)/ck-midi.l.pm"
	$(RM) "$(MIDI_DEMO_DEST)/canyon-horizon.mid" "$(MIDI_DEMO_DEST)/bach-prelude-c.mid"
	$(RM) "$(DESKTOP_DEST)/ck-midi.desktop" "$(DESKTOP_DEST)/ck-sound.desktop" "$(DESKTOP_DEST)/ck-mixer.desktop"
	$(RM) "$(SOUNDFONT_DEST)/TimGM6mb.sf2" "$(SOUNDFONT_DEST)/TimGM6mb.COPYING"

install-audio-assets:
	install -d "$(MIDI_ICON_DEST)" "$(MIDI_DEMO_DEST)" "$(DESKTOP_DEST)"
	install -m 644 src/ck-audio/icons/ck-audio.m.pm src/ck-audio/icons/ck-audio.l.pm "$(MIDI_ICON_DEST)/"
	install -m 644 assets/midi/*.mid assets/midi/*.m3u assets/midi/CREDITS.md "$(MIDI_DEMO_DEST)/"
	install -m 644 data/applications/ck-audio.desktop "$(DESKTOP_DEST)/"

uninstall-audio-assets:
	$(RM) "$(MIDI_ICON_DEST)/ck-audio.m.pm" "$(MIDI_ICON_DEST)/ck-audio.l.pm"
	$(RM) "$(MIDI_DEMO_DEST)/bach-masterworks.m3u" \
	      "$(MIDI_DEMO_DEST)/smetana-masterworks.m3u" \
	      "$(MIDI_DEMO_DEST)/mozart-masterworks.m3u" \
	      "$(MIDI_DEMO_DEST)/japan-yatsuhashi-kengyo.m3u" \
	      "$(MIDI_DEMO_DEST)/japan-rentaro-taki.m3u" \
	      "$(MIDI_DEMO_DEST)/japan-classical-tradition.m3u" \
	      "$(MIDI_DEMO_DEST)/china-abing.m3u" \
	      "$(MIDI_DEMO_DEST)/china-liu-tianhua.m3u" \
	      "$(MIDI_DEMO_DEST)/china-classical-tradition.m3u" \
	      "$(MIDI_DEMO_DEST)/CREDITS.md"
	$(RM) "$(DESKTOP_DEST)/ck-audio.desktop"

install-video-assets:
	install -d "$(MIDI_ICON_DEST)" "$(DESKTOP_DEST)"
	install -m 644 src/ck-video/icons/ck-video.m.pm src/ck-video/icons/ck-video.l.pm "$(MIDI_ICON_DEST)/"
	install -m 644 data/applications/ck-video.desktop "$(DESKTOP_DEST)/"

uninstall-video-assets:
	$(RM) "$(MIDI_ICON_DEST)/ck-video.m.pm" "$(MIDI_ICON_DEST)/ck-video.l.pm"
	$(RM) "$(DESKTOP_DEST)/ck-video.desktop"

BROWSER_LIB_DEST := $(DESTDIR)$(PREFIX)/lib/ck-browser

install-browser: $(BIN_DIR)/ck-browser
	install -d "$(DESTDIR)$(PREFIX)/bin" "$(BROWSER_LIB_DEST)/resources" "$(BROWSER_LIB_DEST)/locales" "$(DESKTOP_DEST)"
	install -m 755 "$(BIN_DIR)/ck-browser" "$(DESTDIR)$(PREFIX)/bin/ck-browser"
	cp -a "$(CEF_DIR)/lib/." "$(BROWSER_LIB_DEST)/"
	cp -a "$(CEF_DIR)/resources/." "$(BROWSER_LIB_DEST)/resources/"
	cp -a "$(CEF_DIR)/locales/." "$(BROWSER_LIB_DEST)/locales/"
	install -m 644 data/applications/ck-browser.desktop "$(DESKTOP_DEST)/ck-browser.desktop"
	@if test -f docs/images/icon-sizes/browser-48.png; then \
		install -d "$(DESTDIR)$(PREFIX)/share/icons/hicolor/48x48/apps" "$(DESTDIR)$(PREFIX)/share/icons/hicolor/32x32/apps"; \
		install -m 644 docs/images/icon-sizes/browser-48.png "$(DESTDIR)$(PREFIX)/share/icons/hicolor/48x48/apps/ck-browser.png"; \
		install -m 644 docs/images/icon-sizes/browser-32.png "$(DESTDIR)$(PREFIX)/share/icons/hicolor/32x32/apps/ck-browser.png"; \
	fi

CDE_PANEL_TYPES_DEST := $(DESTDIR)/etc/dt/appconfig/types/C
CDE_PANEL_ICONS_DEST := $(DESTDIR)/etc/dt/appconfig/icons/C
CDE_PANEL_ICONS := \
	src/ck-audio/icons/ck-audio.l.pm \
	src/ck-audio/icons/ck-audio.m.pm \
	src/ck-video/icons/ck-video.l.pm \
	src/ck-video/icons/ck-video.m.pm \
	src/ck-midi/icons/ck-midi.l.pm \
	src/ck-midi/icons/ck-midi.m.pm \
	src/ck-sound/icons/ck-sound.l.pm \
	src/ck-sound/icons/ck-sound.m.pm \
	src/shared/ck-core.l.pm \
	src/shared/ck-core.m.pm \
	src/games/ck-nibbles/images/ck-nibbles.l.pm \
	src/games/ck-nibbles/images/ck-nibbles.m.pm \
	src/games/ck-nibbles/images/ck-nibbles.s.pm \
	src/games/ck-mines/ck-mines.l.pm \
	src/games/ck-mines/ck-mines.m.pm \
	src/games/ck-seabattle/ck-seabattle.l.pm \
	src/games/ck-seabattle/ck-seabattle.m.pm

install-cde-panel:
	install -d "$(CDE_PANEL_TYPES_DEST)" "$(CDE_PANEL_ICONS_DEST)"
	install -m 644 data/cde/ck-core-apps.fp "$(CDE_PANEL_TYPES_DEST)/ck-core-apps.fp"
	install -m 644 data/cde/ck-core-apps.dt "$(CDE_PANEL_TYPES_DEST)/ck-core-apps.dt"
	install -m 644 $(CDE_PANEL_ICONS) "$(CDE_PANEL_ICONS_DEST)/"
	@if test -z "$(DESTDIR)" && test -n "$${DISPLAY:-}" && command -v dtaction >/dev/null 2>&1; then \
		dtaction ReloadActions >/dev/null 2>&1 || true; \
	fi

uninstall-cde-panel:
	$(RM) "$(CDE_PANEL_TYPES_DEST)/ck-core-apps.fp" "$(CDE_PANEL_TYPES_DEST)/ck-core-apps.dt"
	@for icon in $(CDE_PANEL_ICONS); do \
		$(RM) "$(CDE_PANEL_ICONS_DEST)/$$(basename "$$icon")"; \
	done
	@if test -z "$(DESTDIR)" && test -n "$${DISPLAY:-}" && command -v dtaction >/dev/null 2>&1; then \
		dtaction ReloadActions >/dev/null 2>&1 || true; \
	fi
