/**
 **************************************************************************************************
 *@file               :   wifi_link_service.h
 *@brief              :   Decode link notifications and manage ESP hotspot configuration.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef WIFI_LINK_SERVICE_H
#define WIFI_LINK_SERVICE_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "plat_error.h"
#include "proto_wifi_link.h"

#ifdef __cplusplus
extern "C" {
#endif
/* define ---------------------------------------------------------------------------------------*/
#define WIFI_LINK_SSID_MAX     (32U)
#define WIFI_LINK_PASSWORD_MAX (63U)
#define WIFI_LINK_VERSION_MAX (31U)
#define WIFI_LINK_CONTROL_LINE_MAX \
    (sizeof("+APCFG:\"\",\"\"") - 1U + WIFI_LINK_SSID_MAX + WIFI_LINK_PASSWORD_MAX)

/* typedef --------------------------------------------------------------------------------------*/
typedef enum WIFI_LINK_PROBE_T {
    WIFI_LINK_PROBE_IDLE      = 0U,
    WIFI_LINK_PROBE_PENDING   = 1U,
    WIFI_LINK_PROBE_PASSED    = 2U,
    WIFI_LINK_PROBE_REJECTED  = 3U,
    WIFI_LINK_PROBE_TX_FAILED = 4U,
    WIFI_LINK_PROBE_TIMEOUT   = 5U,
    WIFI_LINK_PROBE_VERSION_IDLE,
    WIFI_LINK_PROBE_VERSION_PENDING,
} wifi_link_probe_t;

typedef enum WIFI_LINK_CONFIG_STATUS_T {
    WIFI_LINK_CONFIG_IDLE = 0U,
    WIFI_LINK_CONFIG_WAIT_REPLY,
    WIFI_LINK_CONFIG_WAIT_READY,
    WIFI_LINK_CONFIG_APPLIED,
    WIFI_LINK_CONFIG_REJECTED,
    WIFI_LINK_CONFIG_TX_FAILED,
    WIFI_LINK_CONFIG_TIMEOUT,
    WIFI_LINK_CONFIG_INTERRUPTED,
} wifi_link_config_status_t;

typedef struct WIFI_LINK_APCFG_T {
    char ssid[WIFI_LINK_SSID_MAX + 1U];
    char password[WIFI_LINK_PASSWORD_MAX + 1U];
} wifi_link_apcfg_t;

typedef struct WIFI_LINK_INFO_T {
    wifi_link_apcfg_t apcfg;
    char version[WIFI_LINK_VERSION_MAX + 1U]; /* Empty until the optional read succeeds. */
} wifi_link_info_t;

typedef void (*wifi_link_business_fn_t)(const uint8_t *p_data, size_t size);
typedef void (*wifi_link_reset_fn_t)(void);
typedef void (*wifi_link_log_session_fn_t)(bool connected);

typedef struct WIFI_LINK_SERVICE_T {
    wifi_link_business_fn_t    pf_business;
    wifi_link_reset_fn_t       pf_reset_business;
    wifi_link_log_session_fn_t pf_log_session;
    wifi_link_probe_t          probe;
    wifi_link_config_status_t  config_status;
    uint32_t                   esp_error_count;
    uint32_t                   rx_loss_count;
    uint32_t                   business_connection; /* Nonzero generation, owned by link task. */
    bool                       ready;
    bool                       connected;
    bool                       log_connected;
    bool                       apcfg_seen;
    bool                       apcfg_valid;
    bool                       config_sync_lost; /* An unconfirmed reply must not ACK a retry. */
    /* Publish only after OK; credentials remain in RAM owned by the link task. */
    wifi_link_info_t     info;
    wifi_link_apcfg_t    pending_apcfg;
    proto_wifi_link_rx_t rx;
    uint8_t              tx_frame[PROTO_WIFI_LINK_FRAME_MAX];
    char                 line[WIFI_LINK_CONTROL_LINE_MAX];
    size_t               line_size;
} wifi_link_service_t;

typedef void (*wifi_link_rx_notify_fn_t)(void);

/* variables ------------------------------------------------------------------------------------*/

/* function -------------------------------------------------------------------------------------*/
platform_err_t wifi_link_service_start(wifi_link_rx_notify_fn_t pf_rx_notify);
/* Read and parse one bounded chunk. p_more means continue draining immediately. */
platform_err_t wifi_link_service_poll(wifi_link_service_t *p_link, uint16_t *p_size, bool *p_more);
bool           wifi_link_service_frame_pending(const wifi_link_service_t *p_link);
void           wifi_link_service_frame_timeout(wifi_link_service_t *p_link);
platform_err_t wifi_link_service_probe(wifi_link_service_t *p_link);
void           wifi_link_service_probe_timeout(wifi_link_service_t *p_link);
/* Validate ESP credential limits and copy NUL-terminated strings into a request. */
platform_err_t
wifi_link_apcfg_prepare(wifi_link_apcfg_t *p_config, const char *p_ssid, const char *p_password);
bool wifi_link_service_config_pending(const wifi_link_service_t *p_link);
bool wifi_link_service_config_ready(const wifi_link_service_t *p_link);
/* The link task owns sending and receiving. NULL p_config requests a factory reset. */
platform_err_t wifi_link_service_config(wifi_link_service_t     *p_link,
                                        const wifi_link_apcfg_t *p_config);
void           wifi_link_service_config_timeout(wifi_link_service_t *p_link);
/* Sends through the current TCP session. Call only from the link task. */
platform_err_t
wifi_link_service_send(wifi_link_service_t *p_link, const uint8_t *p_data, uint16_t size);
/* Sends one complete log record; only the link task may call this. */
platform_err_t
wifi_link_service_send_log(wifi_link_service_t *p_link, const uint8_t *p_data, uint16_t size);

#ifdef __cplusplus
}
#endif

#endif /* WIFI_LINK_SERVICE_H */

/* end of file ----------------------------------------------------------------------------------*/
