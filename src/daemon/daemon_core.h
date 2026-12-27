#ifndef DAEMON_CORE_H
#define DAEMON_CORE_H

#include <stddef.h>
#include <stdint.h>
#include <pthread.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MB_DEFAULT_BRIDGE_DIR         "/var/mobile/Library/IMBridge"
#define MB_ENV_BRIDGE_DIR             "IMBRIDGE_DIR"
#define MB_DEFAULT_LISTEN_PORT        8788
#define MB_ENV_LISTEN_PORT            "IMBRIDGE_PORT"
#define MB_DEFAULT_INJECT_PORT        8789
#define MB_ENV_INJECT_PORT            "IMBRIDGE_INJECT_PORT"
#define MB_DEFAULT_NOTIFY_INTERVAL_MS 1300
#define MB_ENV_NOTIFY_INTERVAL_MS     "IMBRIDGE_NOTIFY_INTERVAL_MS"

#define MB_NOTIFY_START               "com.local.imbridge.start"
#define MB_NOTIFY_STOP                "com.local.imbridge.stop"
#define MB_NOTIFY_TOGGLE              "com.local.imbridge.toggle"
#define MB_NOTIFY_BANNER              "com.local.imbridge.notify"
#define MB_NOTIFY_STATE_SYNC          "com.local.imbridge.state"

#define MB_PID_FILENAME               "imbridged.pid"
#define MB_STATE_FILENAME             "state"
#define MB_NOTIFY_PLIST_FILENAME      "notify.plist"
#define MB_BANNER_PLIST_FILENAME      "banner.plist"
#define MB_LOG_FILENAME               "imbridged.log"

#define MB_DEFAULT_SMS_APP_ID           "com.apple.MobileSMS"
#define MB_DEFAULT_SMS_BANNER_SENDER    "com.apple.mobilesms-banner"
#define MB_DEFAULT_PHOTOS_APP_ID        "com.apple.mobileslideshow"
#define MB_DEFAULT_PHOTOS_BANNER_SENDER "com.apple.mobileslideshow-banner"
#define MB_BANNER_SENDER_SUFFIX         "-banner"
#define MB_BANNER_MAX_APPS              32
#define MB_SEQUENCE_COUNT               3

#define MB_BANNER_DEFAULT_APP_NAME        MB_DEFAULT_SMS_APP_ID
#define MB_BANNER_DEFAULT_TOP_OFFSET      900.0
#define MB_BANNER_DEFAULT_SHOW_TITLE      0
#define MB_BANNER_DEFAULT_FONT_NAME       ""
#define MB_BANNER_DEFAULT_FONT_SIZE       15.0

#define MB_BANNER_PHOTOS_TOP_OFFSET       700.0
#define MB_BANNER_PHOTOS_SHOW_TITLE       1
#define MB_BANNER_PHOTOS_FONT_SIZE        13.0

#define MB_HTTP_MAX_HEADER_BYTES      65536U
#define MB_HTTP_MAX_BODY_BYTES        (1024U * 1024U)
#define MB_QUEUE_CAP                  64

typedef struct {
    char bridge_dir[512];
    int listen_port;
    int inject_port;
    int notify_interval_ms;
} mb_daemon_config_t;

typedef struct {
    char app_name[128];
    double top_offset;
    int show_title;
    double font_size;
    char font_name[64];
} mb_banner_app_rule_t;

typedef struct {
    mb_banner_app_rule_t apps[MB_BANNER_MAX_APPS];
    size_t count;
} mb_banner_store_t;

typedef enum {
    MB_HTTP_METHOD_UNKNOWN = 0,
    MB_HTTP_METHOD_GET,
    MB_HTTP_METHOD_POST,
    MB_HTTP_METHOD_HEAD,
    MB_HTTP_METHOD_OPTIONS
} mb_http_method_t;

typedef enum {
    MB_ROUTE_NOT_FOUND = 0,
    MB_ROUTE_HEALTH,
    MB_ROUTE_TRIGGER,
    MB_ROUTE_UPLINK
} mb_route_t;

typedef struct {
    mb_http_method_t method;
    char path[256];
    char query[256];
    long long content_length;
    size_t header_len;
    size_t body_offset;
    int payload_too_large;
} mb_http_request_head_t;

typedef struct {
    int status_code;
    char content_type[64];
    char body[2048];
    size_t body_len;
} mb_http_response_t;

typedef enum {
    MB_JOB_SEQUENCE = 1,
    MB_JOB_DOWNLINK = 2
} mb_job_type_t;

typedef struct {
    mb_job_type_t type;
    char sender[128];
    char text[1024];
    int seq_index;
    uint64_t generation;
    int delay_before_ms;
} mb_delivery_job_t;

typedef struct mb_daemon_ctx mb_daemon_ctx_t;

typedef void (*mb_deliver_fn)(const mb_delivery_job_t *job,
                              const mb_daemon_config_t *cfg,
                              void *userdata);
typedef void (*mb_state_change_fn)(int active, void *userdata);
typedef void (*mb_log_fn)(const char *line, void *userdata);

struct mb_daemon_ctx {
    mb_daemon_config_t config;
    char pid_path[576];
    char state_path[576];
    char notify_plist_path[576];
    char banner_plist_path[576];
    char log_path[576];

    pthread_mutex_t mu;
    pthread_mutex_t banner_mu;
    pthread_cond_t cv;
    pthread_t worker_thread;
    int worker_started;
    int stopping;

    int active;
    uint64_t seq_generation;
    int seq_in_flight;
    uint64_t last_activation_ms;

    mb_delivery_job_t queue[MB_QUEUE_CAP];
    size_t q_head;
    size_t q_tail;
    size_t q_count;

    mb_deliver_fn deliver_cb;
    void *deliver_userdata;
    mb_state_change_fn state_cb;
    void *state_userdata;
    mb_log_fn log_cb;
    void *log_userdata;
};

/* Configuration & Paths */
void mb_daemon_config_init(mb_daemon_config_t *cfg);
int mb_build_path(char *out, size_t out_cap, const char *dir, const char *filename);
int mb_ensure_dir(const char *dir);

/* PID single-instance lock & state persistence */
int mb_acquire_pid_lock(const char *pid_path, int *out_fd);
void mb_release_pid_lock(int fd, const char *pid_path);
int mb_read_state(const char *state_path);
int mb_write_state(const char *state_path, int active);

/* Multi-app banner.plist & JSON configuration helpers */
void mb_banner_app_rule_init(mb_banner_app_rule_t *rule, const char *app_name);
void mb_banner_store_init(mb_banner_store_t *store);
int mb_banner_store_find_index(const mb_banner_store_t *store, const char *app_name);
mb_banner_app_rule_t *mb_banner_store_upsert(mb_banner_store_t *store, const char *app_name);
int mb_make_banner_sender_for_app(const char *app_name, char *out_sender, size_t out_cap);
int mb_extract_banner_app_from_recipient(const char *recipient,
                                         char *out_app_id,
                                         size_t out_app_cap,
                                         char *out_sender,
                                         size_t out_sender_cap);
int mb_read_banner_plist(const char *plist_path, mb_banner_store_t *out_store);
int mb_write_banner_plist(const char *plist_path, const mb_banner_store_t *store);
int mb_format_banner_rule_json(const mb_banner_app_rule_t *rule,
                               char *out,
                               size_t out_cap);
int mb_apply_banner_rule_json(mb_banner_app_rule_t *rule,
                              const char *json_or_fenced,
                              size_t len,
                              char *err_buf,
                              size_t err_cap);

/* Notification plist & TCP downlink helpers */
int mb_write_notify_plist(const char *plist_path,
                          const char *title,
                          const char *message,
                          const char *sender,
                          int seq_index,
                          double timestamp_sec);
int mb_build_inject_payload(const char *sender,
                            const char *text,
                            char *out,
                            size_t out_cap);
int mb_send_tcp_line(const char *host,
                     int port,
                     const char *data,
                     size_t len,
                     int timeout_ms);

/* JSON helpers */
int mb_json_escape(const char *src, char *dst, size_t dst_cap);
int mb_json_extract_string(const char *json,
                           size_t json_len,
                           const char *key,
                           char *out,
                           size_t out_cap);

/* HTTP parsing & routing */
int mb_http_parse_request_head(const char *buf,
                               size_t len,
                               mb_http_request_head_t *out_head);
mb_route_t mb_http_match_route(mb_http_method_t method,
                               const char *path,
                               int *out_method_not_allowed);
const char *mb_http_reason_phrase(int status_code);
int mb_http_format_response(const mb_http_response_t *resp,
                            char *out_buf,
                            size_t out_cap);

/* Daemon context, sequencer & request execution */
int mb_daemon_ctx_init(mb_daemon_ctx_t *ctx, const mb_daemon_config_t *cfg);
void mb_daemon_ctx_set_callbacks(mb_daemon_ctx_t *ctx,
                                 mb_deliver_fn deliver_cb,
                                 void *deliver_userdata,
                                 mb_state_change_fn state_cb,
                                 void *state_userdata,
                                 mb_log_fn log_cb,
                                 void *log_userdata);
int mb_daemon_ctx_start_worker(mb_daemon_ctx_t *ctx);
void mb_daemon_ctx_shutdown(mb_daemon_ctx_t *ctx);

int mb_daemon_is_active(mb_daemon_ctx_t *ctx);
int mb_daemon_trigger_activation(mb_daemon_ctx_t *ctx, int from_darwin_notify);
void mb_daemon_deactivate(mb_daemon_ctx_t *ctx);
int mb_daemon_handle_toggle_sync(mb_daemon_ctx_t *ctx, int target_state);
int mb_daemon_enqueue_uplink_reply(mb_daemon_ctx_t *ctx,
                                   const char *recipient,
                                   const char *text,
                                   char *out_reply,
                                   size_t out_reply_cap);

void mb_daemon_handle_http_request(mb_daemon_ctx_t *ctx,
                                   const mb_http_request_head_t *head,
                                   const char *body,
                                   size_t body_len,
                                   mb_http_response_t *out_resp);

const char *mb_sequence_message_at(size_t index);

#ifdef __cplusplus
}
#endif

#endif /* DAEMON_CORE_H */
