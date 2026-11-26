/*
 * ck-status.h - System Status, Desktop Notifications, Laptop Hardware,
 *               Native Wi-Fi/VPN Onboarding, BlueZ Pairing Agent, MPRIS &
 *               StatusNotifier Host for CK Core CDE (Wayland & X11/XLibre).
 */

#ifndef CK_STATUS_H
#define CK_STATUS_H

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

#define CK_STATUS_MAX_NOTIFICATIONS 64
#define CK_STATUS_MAX_NOTIF_ACTIONS 4
#define CK_STATUS_MAX_SNI_ITEMS     24
#define CK_STATUS_MAX_WIFI_APS      24
#define CK_STATUS_MAX_VPNS          16
#define CK_STATUS_MAX_BT_DEVICES    24

typedef enum {
    CK_TAB_OVERVIEW = 0,
    CK_TAB_NOTIFICATIONS = 1,
    CK_TAB_POWER = 2,
    CK_TAB_NETWORK = 3,
    CK_TAB_BLUETOOTH = 4,
    CK_TAB_COUNT = 5
} CkStatusTab;

typedef enum {
    CK_WIFI_SEC_OPEN    = 0,
    CK_WIFI_SEC_WPA_PSK = 1,
    CK_WIFI_SEC_WPA_EAP = 2
} CkWifiSecurity;

typedef struct {
    bool present;
    bool ac_online;
    bool charging;
    bool discharging;
    bool full;
    int capacity_pct;       /* 0..100, or -1 if no battery */
    int power_mw;           /* milliwatts draw/charge if reported */
    int minutes_remaining;  /* >0 when known, else -1 */
    char bat_name[32];
    char model_name[64];
    char status_text[32];
    char power_profile[32]; /* power-saver, balanced, performance, or n/a */
} CkBatteryState;

typedef struct {
    char power_profile[32]; /* "power-saver", "balanced", "performance" */
    int  ac_suspend_sec;    /* 0 (Never), 900 (15m), 1800 (30m), 3600 (60m) */
    int  bat_suspend_sec;   /* 0 (Never), 300 (5m), 600 (10m), 900 (15m), 1800 (30m) */
    char lid_action[32];    /* "docked-clamshell", "suspend", "lock", "nothing" */
} CkPowerPolicy;

typedef struct {
    char ssid[64];
    int signal_pct;
    bool secured;
    CkWifiSecurity security;
    bool rsn_sae;
    bool saved;
    bool in_use;
    char ap_dbus_path[128];
    char device_dbus_path[128];
    char saved_conn_path[128];
} CkWifiAp;

typedef struct {
    char id[96];
    char type[32]; /* "vpn" or "wireguard" */
    char conn_path[128];
    char active_conn_path[128];
    bool active;
} CkVpnProfile;

typedef struct {
    bool connected;
    bool ethernet_up;
    bool wifi_present;
    bool wifi_enabled;
    bool nm_available;
    char primary_iface[32];
    char wifi_device_path[128];
    char active_wifi_conn_path[128];
    char ssid[64];
    int signal_pct;
    char ipv4[48];
    char ipv6[64];
    uint64_t rx_bytes;
    uint64_t tx_bytes;
    int ap_count;
    CkWifiAp aps[CK_STATUS_MAX_WIFI_APS];
    int vpn_count;
    CkVpnProfile vpns[CK_STATUS_MAX_VPNS];
} CkNetState;

typedef struct {
    char ssid[64];
    char device_path[128];
    char ap_path[128];
    CkWifiSecurity security;
    bool rsn_sae;
    bool hidden;
    char psk[256];
    char eap_method[16];     /* "peap" or "ttls" */
    char phase2_auth[24];    /* "mschapv2" or "pap" */
    char identity[128];
    char anon_identity[128];
    char ca_cert_path[256];
    bool system_ca_certs;
    char password[256];
} CkWifiOnboardingReq;

typedef struct {
    char dbus_path[128];
    char address[24];
    char name[64];
    char icon[32];
    bool paired;
    bool trusted;
    bool connected;
    int16_t rssi;
} CkBtDevice;

typedef struct {
    bool adapter_present;
    bool powered;
    bool discovering;
    bool bluez_available;
    char adapter_path[128];
    char adapter_name[64];
    int device_count;
    CkBtDevice devices[CK_STATUS_MAX_BT_DEVICES];
} CkBtState;

typedef struct {
    bool available;
    char bus_name[128];
    char identity[64];
    char playback_status[24]; /* Playing, Paused, Stopped */
    char title[128];
    char artist[128];
    bool can_play;
    bool can_pause;
    bool can_next;
    bool can_prev;
} CkMprisState;

typedef struct {
    bool available;
    char sink_desc[128];
    int  sink_vol_pct;
    bool sink_muted;
    char source_desc[128];
    int  source_vol_pct;
    bool source_muted;
} CkAudioQuickState;

typedef struct {
    uint32_t id;
    char app_name[64];
    char summary[128];
    char body[512];
    uint8_t urgency; /* 0=Low, 1=Normal, 2=Critical */
    int32_t expire_ms;
    char time_str[16];
    bool unread;
    bool resident;
    int action_count;
    char action_keys[CK_STATUS_MAX_NOTIF_ACTIONS][64];
    char action_labels[CK_STATUS_MAX_NOTIF_ACTIONS][64];
} CkNotification;

typedef struct {
    char bus_name[128];
    char object_path[128];
    char owner[64];
    char id[64];
    char title[128];
    char status[24]; /* Passive, Active, NeedsAttention */
    char icon_name[64];
    int icon_w;
    int icon_h;
    uint32_t *argb_pixels; /* ARGB32 host-endian */
} CkSniItem;

typedef struct {
    double load_1m;
    double load_5m;
    double load_15m;
    int cpu_usage_pct;
    int cpu_cores;
} CkSystemLoadState;

typedef struct {
    bool available;
    int total_updates;
    int security_updates;
    char summary[128];
    char store_cmd[128];
    char store_label[64];
} CkUpdateState;

typedef struct {
    CkBatteryState battery;
    CkPowerPolicy power_policy;
    bool upower_lid_present;
    bool upower_lid_closed;
    CkSystemLoadState load;
    CkUpdateState updates;
    CkNetState net;
    CkBtState bt;
    CkMprisState mpris;
    CkAudioQuickState audio;

    bool dnd_enabled;
    uint32_t next_notif_id;
    int notif_count;
    int unread_count;
    CkNotification notifs[CK_STATUS_MAX_NOTIFICATIONS];

    int sni_count;
    CkSniItem sni_items[CK_STATUS_MAX_SNI_ITEMS];
} CkStatusModel;

/* SecretAgent & BlueZ Agent1 async prompt descriptors */
typedef struct {
    char conn_id[96];
    char conn_type[48];
    char conn_path[128];
    char setting_name[64];
    char secret_key[64];
    bool is_vpn;
} CkSecretRequest;

typedef enum {
    CK_BT_AGENT_CONFIRM_PASSKEY = 0,
    CK_BT_AGENT_REQ_PINCODE     = 1,
    CK_BT_AGENT_REQ_PASSKEY     = 2,
    CK_BT_AGENT_DISPLAY_PIN     = 3,
    CK_BT_AGENT_AUTHORIZE       = 4
} CkBtAgentReqType;

typedef struct {
    CkBtAgentReqType type;
    char device_path[128];
    char device_label[96];
    uint32_t passkey;
    char pincode[32];
    char service_uuid[64];
} CkBtAgentRequest;

/* Hardware & system state polling / actions (ck-status-hw.c) */
void ck_status_hw_poll(CkStatusModel *model);
void ck_status_power_load_policy(CkPowerPolicy *policy);
bool ck_status_power_save_policy(const CkPowerPolicy *policy);
bool ck_status_power_set_profile(CkStatusModel *model, const char *profile);
bool ck_status_power_invoke_suspend(void);
bool ck_status_power_poll_upower_lid(bool *out_lid_present, bool *out_lid_closed);
bool ck_status_net_set_wifi_enabled(CkStatusModel *model, bool enabled);
bool ck_status_net_activate_saved(const char *conn_path, const char *device_path, const char *specific_obj);
bool ck_status_net_deactivate_active(const char *active_conn_path);
bool ck_status_net_add_and_activate_wifi(const CkWifiOnboardingReq *req);

bool ck_status_bt_set_powered(CkStatusModel *model, bool powered);
bool ck_status_bt_set_discovery(CkStatusModel *model, bool discovering);
bool ck_status_bt_set_device_connected(const char *device_dbus_path, bool connect);
bool ck_status_bt_set_device_trusted(const char *device_dbus_path, bool trusted);
bool ck_status_bt_pair_device(const char *device_dbus_path);
bool ck_status_bt_remove_device(const char *adapter_path, const char *device_dbus_path);

bool ck_status_mpris_action(const CkMprisState *mpris, const char *method);
void ck_status_sync_unread_file(const CkStatusModel *model);

/* D-Bus Notifications + StatusNotifierWatcher + SecretAgent + BlueZ Agent1 (ck-status-dbus.c) */
typedef void (*CkStatusToastFn)(const CkNotification *notif, void *userdata);
typedef void (*CkStatusChangedFn)(void *userdata);
typedef void (*CkStatusSecretPromptFn)(const CkSecretRequest *req, void *userdata);
typedef void (*CkStatusSecretCancelFn)(const char *conn_path, void *userdata);
typedef void (*CkStatusBtAgentPromptFn)(const CkBtAgentRequest *req, void *userdata);
typedef void (*CkStatusBtAgentCancelFn)(void *userdata);

bool ck_status_dbus_init(
    CkStatusModel *model,
    CkStatusToastFn on_toast,
    CkStatusChangedFn on_changed,
    void *userdata
);
void ck_status_dbus_set_agent_callbacks(
    CkStatusSecretPromptFn on_secret_prompt,
    CkStatusSecretCancelFn on_secret_cancel,
    CkStatusBtAgentPromptFn on_bt_prompt,
    CkStatusBtAgentCancelFn on_bt_cancel
);
void ck_status_dbus_secret_reply(bool accepted, const char *secret_value);
void ck_status_dbus_bt_agent_reply(bool accepted, const char *entered_value);

void ck_status_dbus_step(void);
int  ck_status_dbus_get_fd(void);
int  ck_status_dbus_get_sys_fd(void);
void ck_status_dbus_sni_activate(const CkSniItem *item, int x, int y, int button);
bool ck_status_dbus_invoke_action(CkStatusModel *model, uint32_t id, const char *action_key);
void ck_status_dbus_raise_existing(const char *tab_name);
void ck_status_dbus_shutdown(CkStatusModel *model);

/* Model helpers (testable headless) */
uint32_t ck_status_model_add_notification(
    CkStatusModel *model,
    uint32_t replaces_id,
    const char *app_name,
    const char *summary,
    const char *body,
    uint8_t urgency,
    int32_t expire_ms
);
CkNotification *ck_status_model_find_notification(CkStatusModel *model, uint32_t id);
bool ck_status_model_remove_notification(CkStatusModel *model, uint32_t id);
void ck_status_model_mark_all_read(CkStatusModel *model);
void ck_status_model_clear_notifications(CkStatusModel *model);

#endif /* CK_STATUS_H */
