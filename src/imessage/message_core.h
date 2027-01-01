#ifndef AIRIMESSAGE7_MESSAGE_CORE_H
#define AIRIMESSAGE7_MESSAGE_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define IMB_APP_BUNDLE_ID "com.local.airimessage7"
#define IMB_DEFAULT_BRIDGE_HANDLE "airimessage7@air"
#define IMB_DEFAULT_BRIDGE_DIR "/var/mobile/Library/AirImessage7"
#define IMB_DEFAULT_DAEMON_PORT 8788
#define IMB_DEFAULT_INJECT_PORT 8789

#define IMB_REG_STATUS_REGISTERED 5
#define IMB_LOGIN_STATUS_LOGGED_IN 4
#define IMB_IDS_STATUS_VALID 1

/* iOS 7 FZMessage flags bitmask constants */
#define IMB_FZ_FLAG_FINISHED  (1ULL << 0)
#define IMB_FZ_FLAG_DELIVERED (1ULL << 1)
#define IMB_FZ_FLAG_FROM_ME   (1ULL << 2)
#define IMB_FZ_FLAG_INCOMING_DEFAULT (IMB_FZ_FLAG_FINISHED | IMB_FZ_FLAG_DELIVERED)
#define IMB_FZ_FLAG_OUTGOING_DELIVERED (IMB_FZ_FLAG_FINISHED | IMB_FZ_FLAG_DELIVERED | IMB_FZ_FLAG_FROM_ME)

typedef struct {
    bool bridge_enabled;
    bool orig_connected;
    bool orig_active;
    int orig_reg_status;
    int orig_login_status;
} imb_account_raw_state_t;

typedef struct {
    bool is_connected;
    bool is_active;
    int registration_status;
    int login_status;
    bool can_send_imessage;
    bool bypass_login_wizard;
} imb_account_effective_state_t;

typedef struct {
    char sender[128];
    char text[4096];
    char guid[64];
    uint64_t flags;
    double timestamp;
    bool valid;
} imb_fz_message_spec_t;

/* Environment / state helpers */
const char *imb_get_bridge_dir(void);
uint16_t imb_get_daemon_port(void);
uint16_t imb_get_inject_port(void);
int imb_read_bridge_state_from_dir(const char *dir_path);

/* Stage 1: iMessage account spoofing & login wizard bypass */
void imb_eval_account_state(const imb_account_raw_state_t *raw, imb_account_effective_state_t *out);
bool imb_should_spoof_capability(bool bridge_enabled, const char *capability_name);
bool imb_is_imessage_service_name(const char *service_name);

/* Stage 2: Outgoing airimessage7 routing & uplink serialization */
bool imb_is_bridge_handle(const char *handle);
bool imb_is_local_virtual_handle(const char *handle);
bool imb_should_intercept_outgoing(bool bridge_enabled,
                                   const char *recipient,
                                   const char *chat_guid,
                                   const char *text);
bool imb_should_intercept_outgoing_for_account(bool bridge_enabled,
                                               bool has_real_account,
                                               const char *recipient,
                                               const char *chat_guid,
                                               const char *text);
uint64_t imb_compute_outgoing_delivered_flags(uint64_t existing_flags);

int imb_json_escape_string(const char *src, char *dst, size_t dst_cap);
int imb_build_uplink_json(const char *recipient,
                          const char *text,
                          const char *guid,
                          char *out,
                          size_t out_cap);
int imb_build_http_post(const char *host,
                        uint16_t port,
                        const char *path,
                        const char *json_body,
                        char *out,
                        size_t out_cap);

/* Stage 3: Downlink JSON parsing & FZMessage spec preparation */
int imb_parse_downlink_payload(const char *raw_payload,
                               size_t len,
                               imb_fz_message_spec_t *out_spec);
int imb_prepare_fz_message_spec(const char *sender,
                                const char *text,
                                const char *guid_or_null,
                                double timestamp,
                                imb_fz_message_spec_t *out_spec);
bool imb_validate_fz_message_spec(const imb_fz_message_spec_t *spec);
void imb_generate_uuid_v4(char *out_buf, size_t out_cap);

#ifdef __cplusplus
}
#endif

#endif /* AIRIMESSAGE7_MESSAGE_CORE_H */
