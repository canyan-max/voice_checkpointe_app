/**
 **************************************************************************************************
 *@file               :   wifi_link_service.c
 *@brief              :   Route Wi-Fi frames and manage ESP hotspot configuration.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include <string.h>
#include "wifi_link_service.h"
#include "bsp_wifi_link.h"
/* define ---------------------------------------------------------------------------------------*/
#define WIFI_LINK_READ_BYTES      (128U)
#define WIFI_LINK_SEND_TIMEOUT_MS (40U)
#define WIFI_LINK_LOG_TIMEOUT_MS  (25U) /* A maximal frame takes about 22 ms on the wire. */
#define WIFI_LINK_PASSWORD_MIN (8U)
#define WIFI_LINK_SET_PREFIX "AT+APCFG=\""
#define WIFI_LINK_SET_SEPARATOR "\",\""
#define WIFI_LINK_SET_END "\"\r\n"
#define WIFI_LINK_SET_MAX \
    (sizeof(WIFI_LINK_SET_PREFIX WIFI_LINK_SET_SEPARATOR WIFI_LINK_SET_END) - 1U + \
     WIFI_LINK_SSID_MAX + WIFI_LINK_PASSWORD_MAX)

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/
static const char    s_ready[]            = "+ESP:READY";
static const char    s_connected[]        = "+ESP:CONNECTED";
static const char    s_disconnected[]     = "+ESP:DISCONNECTED";
static const char    s_log_connected[]    = "+ESP:LOG_CONNECTED";
static const char    s_log_disconnected[] = "+ESP:LOG_DISCONNECTED";
static const char    s_link_error[]       = "+ESP:ERROR,";
static const char    s_query_error[]      = "ERROR:";
static const char    s_apcfg[]            = "+APCFG:\"";
static const char    s_ok[]               = "OK";
static const uint8_t s_query[]            = "AT+APCFG?\r\n";
static const uint8_t s_factory_reset[]    = "AT+RESET\r\n";
static const uint8_t s_version_query[]    = "AT+VER?\r\n";

/* private functions ----------------------------------------------------------------------------*/
static bool
wifi_link_matches(const wifi_link_service_t *p_link, const char *p_token, size_t size, bool exact) {
    return (exact ? p_link->line_size == size : p_link->line_size >= size) &&
           0 == memcmp(p_link->line, p_token, size);
}

static void wifi_link_reset_business(const wifi_link_service_t *p_link) {
    if (NULL != p_link->pf_reset_business) {
        p_link->pf_reset_business();
    }
}

static void wifi_link_log_session(wifi_link_service_t *p_link, bool connected) {
    if (connected != p_link->log_connected) {
        p_link->log_connected = connected;
        if (NULL != p_link->pf_log_session) {
            p_link->pf_log_session(connected);
        }
    }
}

static bool wifi_link_parse_apcfg(wifi_link_service_t *p_link) {
    const size_t start = sizeof(s_apcfg) - 1U;
    if (p_link->line_size > sizeof(p_link->line) || p_link->line_size <= start) {
        return false;
    }

    const char *p_ssid = &p_link->line[start];
    const char *p_end  = &p_link->line[p_link->line_size];
    const char *p_sep  = memchr(p_ssid, '"', (size_t)(p_end - p_ssid));
    if (NULL == p_sep || p_end - p_sep < 4 || ',' != p_sep[1U] || '"' != p_sep[2U] ||
        '"' != p_end[-1]) {
        return false;
    }
    const char  *p_password = &p_sep[3U];
    const size_t ssid_size  = (size_t)(p_sep - p_ssid);
    const size_t pass_size  = (size_t)((p_end - 1) - p_password);
    if (0U == ssid_size || ssid_size > WIFI_LINK_SSID_MAX || 0U == pass_size ||
        pass_size > WIFI_LINK_PASSWORD_MAX || NULL != memchr(p_ssid, '\0', ssid_size) ||
        NULL != memchr(p_password, '\0', pass_size) || NULL != memchr(p_password, '"', pass_size)) {
        return false;
    }

    memset(&p_link->pending_apcfg, 0, sizeof(p_link->pending_apcfg));
    memcpy(p_link->pending_apcfg.ssid, p_ssid, ssid_size);
    memcpy(p_link->pending_apcfg.password, p_password, pass_size);
    return true;
}

static size_t wifi_link_credential_size(const char *p_text, size_t max, bool password) {
    for (size_t i = 0U; i <= max; ++i) {
        const uint8_t byte = (uint8_t)p_text[i];
        if (0U == byte) {
            return i;
        }
        if (i == max || byte < 0x20U || 0x7FU == byte || '"' == byte ||
            (password && byte > 0x7EU)) {
            break;
        }
    }
    return 0U;
}

static bool
wifi_link_handle_version(wifi_link_service_t *p_link, const uint8_t *p_data, size_t size) {
    static const char s_prefix[]  = "+VER:";
    static const char s_suffix[]  = "\r\nOK\r\n";
    const size_t      prefix_size = sizeof(s_prefix) - 1U;
    const size_t      suffix_size = sizeof(s_suffix) - 1U;
    if (size < prefix_size || 0 != memcmp(p_data, s_prefix, prefix_size)) {
        return false;
    }
    /* Consume late and malformed version frames too: their OK is not a config ACK. */
    if (WIFI_LINK_PROBE_VERSION_PENDING != p_link->probe || size <= prefix_size + suffix_size) {
        return true;
    }
    const size_t version_size = size - prefix_size - suffix_size;
    if (version_size > WIFI_LINK_VERSION_MAX ||
        0 != memcmp(&p_data[size - suffix_size], s_suffix, suffix_size)) {
        return true;
    }
    for (size_t i = 0U; i < version_size; ++i) {
        const uint8_t byte = p_data[prefix_size + i];
        if (byte < 0x20U || byte > 0x7EU) {
            return true;
        }
    }
    memcpy(p_link->info.version, &p_data[prefix_size], version_size);
    p_link->info.version[version_size] = '\0';
    p_link->probe                      = WIFI_LINK_PROBE_PASSED;
    return true;
}

static void wifi_link_check_line(wifi_link_service_t *p_link) {
    if (wifi_link_matches(p_link, s_ready, sizeof(s_ready) - 1U, true)) {
        wifi_link_reset_business(p_link);
        wifi_link_log_session(p_link, false);
        p_link->ready            = true;
        p_link->connected        = false;
        p_link->probe            = WIFI_LINK_PROBE_IDLE;
        p_link->apcfg_seen       = false;
        p_link->apcfg_valid      = false;
        p_link->config_sync_lost = false;
        p_link->info.version[0U] = '\0';
        if (WIFI_LINK_CONFIG_WAIT_READY == p_link->config_status) {
            p_link->config_status = WIFI_LINK_CONFIG_APPLIED;
        } else if (WIFI_LINK_CONFIG_WAIT_REPLY == p_link->config_status) {
            p_link->config_status = WIFI_LINK_CONFIG_INTERRUPTED;
        }
    } else if (wifi_link_matches(p_link, s_connected, sizeof(s_connected) - 1U, true)) {
        wifi_link_reset_business(p_link);
        p_link->connected = p_link->ready;
        if (p_link->connected && 0U == ++p_link->business_connection) {
            p_link->business_connection = 1U;
        }
    } else if (wifi_link_matches(p_link, s_disconnected, sizeof(s_disconnected) - 1U, true)) {
        wifi_link_reset_business(p_link);
        p_link->connected = false;
    } else if (wifi_link_matches(p_link, s_log_connected, sizeof(s_log_connected) - 1U, true)) {
        wifi_link_log_session(p_link, p_link->ready);
    } else if (wifi_link_matches(p_link, s_log_disconnected, sizeof(s_log_disconnected) - 1U,
                                 true)) {
        wifi_link_log_session(p_link, false);
    } else if (wifi_link_matches(p_link, s_link_error, sizeof(s_link_error) - 1U, false)) {
        wifi_link_reset_business(p_link);
        wifi_link_log_session(p_link, false);
        p_link->ready       = false;
        p_link->connected   = false;
        p_link->apcfg_valid = false;
        p_link->info.version[0U] = '\0';
        ++p_link->esp_error_count;
        if (WIFI_LINK_PROBE_PENDING == p_link->probe ||
            WIFI_LINK_PROBE_VERSION_PENDING == p_link->probe) {
            p_link->probe = WIFI_LINK_PROBE_REJECTED;
        }
        if (wifi_link_service_config_pending(p_link)) {
            p_link->config_status = WIFI_LINK_CONFIG_INTERRUPTED;
        }
    } else if (WIFI_LINK_CONFIG_WAIT_REPLY == p_link->config_status) {
        if (wifi_link_matches(p_link, s_ok, sizeof(s_ok) - 1U, true)) {
            /* The ESP saves to NVS before OK and immediately restarts. */
            p_link->config_status = WIFI_LINK_CONFIG_WAIT_READY;
            p_link->ready         = false;
            p_link->connected     = false;
            p_link->apcfg_valid   = false;
            p_link->info.version[0U] = '\0';
            wifi_link_reset_business(p_link);
            wifi_link_log_session(p_link, false);
        } else if (wifi_link_matches(p_link, s_query_error, sizeof(s_query_error) - 1U, false)) {
            p_link->config_status = WIFI_LINK_CONFIG_REJECTED;
            ++p_link->esp_error_count;
        }
    } else if (WIFI_LINK_PROBE_VERSION_PENDING == p_link->probe) {
        if (wifi_link_matches(p_link, s_query_error, sizeof(s_query_error) - 1U, false) ||
            wifi_link_matches(p_link, "ERROR", sizeof("ERROR") - 1U, true)) {
            p_link->probe = WIFI_LINK_PROBE_PASSED;
        }
    } else if (WIFI_LINK_PROBE_PENDING == p_link->probe) {
        if (wifi_link_matches(p_link, s_apcfg, sizeof(s_apcfg) - 1U, false)) {
            p_link->apcfg_seen = wifi_link_parse_apcfg(p_link);
        } else if (p_link->apcfg_seen && wifi_link_matches(p_link, s_ok, sizeof(s_ok) - 1U, true)) {
            p_link->info.apcfg  = p_link->pending_apcfg;
            p_link->apcfg_valid = true;
            p_link->probe       = WIFI_LINK_PROBE_VERSION_IDLE;
        } else if (wifi_link_matches(p_link, s_query_error, sizeof(s_query_error) - 1U, false)) {
            ++p_link->esp_error_count;
            p_link->probe = WIFI_LINK_PROBE_REJECTED;
        }
    }
}

static void wifi_link_feed_control(wifi_link_service_t *p_link, uint8_t byte) {
    if ('\r' == byte || '\n' == byte) {
        wifi_link_check_line(p_link);
        p_link->line_size = 0U;
    } else if (p_link->line_size <= sizeof(p_link->line)) {
        if (p_link->line_size < sizeof(p_link->line)) {
            p_link->line[p_link->line_size] = (char)byte;
        }
        ++p_link->line_size;
    }
}

static void wifi_link_on_frame(void *p_context, uint8_t type, const uint8_t *p_data, size_t size) {
    wifi_link_service_t *p_link = p_context;
    if (PROTO_WIFI_LINK_CONTROL == type) {
        if (wifi_link_handle_version(p_link, p_data, size)) {
            return;
        }
        for (size_t i = 0U; i < size; ++i) {
            wifi_link_feed_control(p_link, p_data[i]);
        }
    } else if (PROTO_WIFI_LINK_BUSINESS == type && p_link->connected &&
               NULL != p_link->pf_business && 0U != size) {
        p_link->pf_business(p_data, size);
    }
}

static void wifi_link_on_loss(void *p_context) {
    wifi_link_service_t *p_link = p_context;
    p_link->line_size           = 0U;
    if (WIFI_LINK_PROBE_PENDING == p_link->probe) {
        p_link->apcfg_seen = false;
    }
    ++p_link->rx_loss_count;
    wifi_link_reset_business(p_link);
}

static platform_err_t wifi_link_send_frame(wifi_link_service_t   *p_link,
                                           proto_wifi_link_type_t type,
                                           const uint8_t         *p_data,
                                           size_t                 size,
                                           uint32_t               timeout_ms) {
    const size_t encoded = proto_wifi_link_encode(type, p_data, size, p_link->tx_frame,
                                                  sizeof(p_link->tx_frame));
    if (0U == encoded) {
        return PLATFORM_ERR_PARAM;
    }
    return bsp_wifi_link_send(p_link->tx_frame, (uint16_t)encoded, timeout_ms);
}

/* exported functions ---------------------------------------------------------------------------*/
platform_err_t wifi_link_service_start(wifi_link_rx_notify_fn_t pf_rx_notify) {
    return bsp_wifi_link_start(pf_rx_notify);
}

platform_err_t wifi_link_service_poll(wifi_link_service_t *p_link, uint16_t *p_size, bool *p_more) {
    if (NULL == p_link || NULL == p_size || NULL == p_more) {
        return PLATFORM_ERR_PARAM;
    }

    uint8_t              data[WIFI_LINK_READ_BYTES];
    uint16_t             size = 0U;
    const platform_err_t ret  = bsp_wifi_link_read(data, sizeof(data), &size);
    *p_size                   = 0U;
    *p_more                   = false;
    if (PLATFORM_ERR_OK != ret) {
        p_link->rx.used = 0U;
        wifi_link_on_loss(p_link);
        /* A driver RX fault can leave fresh bytes behind the discarded ones. */
        *p_more = (PLATFORM_ERR_HW == ret);
        return ret;
    }

    proto_wifi_link_feed(&p_link->rx, data, size, wifi_link_on_frame, wifi_link_on_loss, p_link);
    *p_size = size;
    *p_more = sizeof(data) == size;
    return PLATFORM_ERR_OK;
}

bool wifi_link_service_frame_pending(const wifi_link_service_t *p_link) {
    return NULL != p_link && 0U != p_link->rx.used;
}

void wifi_link_service_frame_timeout(wifi_link_service_t *p_link) {
    if (NULL != p_link) {
        proto_wifi_link_expire(&p_link->rx, wifi_link_on_frame, wifi_link_on_loss, p_link);
    }
}

platform_err_t wifi_link_service_probe(wifi_link_service_t *p_link) {
    if (NULL == p_link) {
        return PLATFORM_ERR_PARAM;
    }
    const bool query_version = WIFI_LINK_PROBE_VERSION_IDLE == p_link->probe;
    if (!p_link->ready || (WIFI_LINK_PROBE_IDLE != p_link->probe && !query_version) ||
        wifi_link_service_config_pending(p_link)) {
        return PLATFORM_ERR_BUSY;
    }

    const uint8_t       *p_query = query_version ? s_version_query : s_query;
    const size_t         size = query_version ? sizeof(s_version_query) - 1U : sizeof(s_query) - 1U;
    const platform_err_t ret  = wifi_link_send_frame(p_link, PROTO_WIFI_LINK_CONTROL, p_query, size,
                                                     WIFI_LINK_SEND_TIMEOUT_MS);
    if (query_version) {
        p_link->probe = (PLATFORM_ERR_OK == ret) ? WIFI_LINK_PROBE_VERSION_PENDING
                                                 : WIFI_LINK_PROBE_PASSED;
    } else {
        p_link->probe = (PLATFORM_ERR_OK == ret) ? WIFI_LINK_PROBE_PENDING
                                                 : WIFI_LINK_PROBE_TX_FAILED;
    }
    return ret;
}

platform_err_t
wifi_link_service_send(wifi_link_service_t *p_link, const uint8_t *p_data, uint16_t size) {
    if (NULL == p_link || NULL == p_data || 0U == size) {
        return PLATFORM_ERR_PARAM;
    }
    if (!p_link->connected) {
        return PLATFORM_ERR_BUSY;
    }
    while (0U != size) {
        const uint16_t count = (size > PROTO_WIFI_LINK_PAYLOAD_MAX) ? PROTO_WIFI_LINK_PAYLOAD_MAX
                                                                    : size;
        const platform_err_t ret = wifi_link_send_frame(p_link, PROTO_WIFI_LINK_BUSINESS, p_data,
                                                        count, WIFI_LINK_SEND_TIMEOUT_MS);
        if (PLATFORM_ERR_OK != ret) {
            return ret;
        }
        p_data += count;
        size -= count;
    }
    return PLATFORM_ERR_OK;
}

platform_err_t
wifi_link_service_send_log(wifi_link_service_t *p_link, const uint8_t *p_data, uint16_t size) {
    if (NULL == p_link || NULL == p_data || 0U == size || size > PROTO_WIFI_LINK_PAYLOAD_MAX) {
        return PLATFORM_ERR_PARAM;
    }
    if (!p_link->log_connected) {
        return PLATFORM_ERR_BUSY;
    }
    return wifi_link_send_frame(p_link, PROTO_WIFI_LINK_LOG, p_data, size,
                                WIFI_LINK_LOG_TIMEOUT_MS);
}

void wifi_link_service_probe_timeout(wifi_link_service_t *p_link) {
    if (NULL == p_link) {
        return;
    }
    if (WIFI_LINK_PROBE_PENDING == p_link->probe) {
        p_link->probe = WIFI_LINK_PROBE_TIMEOUT;
    } else if (WIFI_LINK_PROBE_VERSION_PENDING == p_link->probe) {
        p_link->probe = WIFI_LINK_PROBE_PASSED;
    }
}

platform_err_t
wifi_link_apcfg_prepare(wifi_link_apcfg_t *p_config, const char *p_ssid, const char *p_password) {
    if (NULL == p_config || NULL == p_ssid || NULL == p_password) {
        return PLATFORM_ERR_PARAM;
    }
    const size_t ssid_size = wifi_link_credential_size(p_ssid, WIFI_LINK_SSID_MAX, false);
    const size_t pass_size = wifi_link_credential_size(p_password, WIFI_LINK_PASSWORD_MAX, true);
    if (0U == ssid_size || pass_size < WIFI_LINK_PASSWORD_MIN) {
        return PLATFORM_ERR_PARAM;
    }
    *p_config = (wifi_link_apcfg_t){0};
    memcpy(p_config->ssid, p_ssid, ssid_size);
    memcpy(p_config->password, p_password, pass_size);
    return PLATFORM_ERR_OK;
}

bool wifi_link_service_config_pending(const wifi_link_service_t *p_link) {
    return NULL != p_link && (WIFI_LINK_CONFIG_WAIT_REPLY == p_link->config_status ||
                              WIFI_LINK_CONFIG_WAIT_READY == p_link->config_status);
}

bool wifi_link_service_config_ready(const wifi_link_service_t *p_link) {
    return NULL != p_link && p_link->ready &&
           (WIFI_LINK_PROBE_PASSED == p_link->probe || WIFI_LINK_PROBE_REJECTED == p_link->probe) &&
           !wifi_link_service_config_pending(p_link) && !p_link->config_sync_lost;
}

platform_err_t wifi_link_service_config(wifi_link_service_t     *p_link,
                                        const wifi_link_apcfg_t *p_config) {
    if (NULL == p_link) {
        return PLATFORM_ERR_PARAM;
    }
    if (!wifi_link_service_config_ready(p_link)) {
        return PLATFORM_ERR_BUSY;
    }

    const uint8_t *p_command = s_factory_reset;
    size_t         size      = sizeof(s_factory_reset) - 1U;
    uint8_t        line[WIFI_LINK_SET_MAX];
    if (NULL != p_config) {
        const size_t ssid_size = wifi_link_credential_size(p_config->ssid, WIFI_LINK_SSID_MAX,
                                                           false);
        const size_t pass_size = wifi_link_credential_size(p_config->password,
                                                           WIFI_LINK_PASSWORD_MAX, true);
        if (0U == ssid_size || pass_size < WIFI_LINK_PASSWORD_MIN) {
            return PLATFORM_ERR_PARAM;
        }
        size = sizeof(WIFI_LINK_SET_PREFIX) - 1U;
        memcpy(line, WIFI_LINK_SET_PREFIX, size);
        memcpy(&line[size], p_config->ssid, ssid_size);
        size += ssid_size;
        memcpy(&line[size], WIFI_LINK_SET_SEPARATOR, sizeof(WIFI_LINK_SET_SEPARATOR) - 1U);
        size += sizeof(WIFI_LINK_SET_SEPARATOR) - 1U;
        memcpy(&line[size], p_config->password, pass_size);
        size += pass_size;
        memcpy(&line[size], WIFI_LINK_SET_END, sizeof(WIFI_LINK_SET_END) - 1U);
        size += sizeof(WIFI_LINK_SET_END) - 1U;
        p_command = line;
    }
    const platform_err_t ret = wifi_link_send_frame(p_link, PROTO_WIFI_LINK_CONTROL, p_command,
                                                    size, WIFI_LINK_SEND_TIMEOUT_MS);
    p_link->config_status    = (PLATFORM_ERR_OK == ret) ? WIFI_LINK_CONFIG_WAIT_REPLY
                                                        : WIFI_LINK_CONFIG_TX_FAILED;
    p_link->config_sync_lost = (PLATFORM_ERR_OK != ret);
    return ret;
}

void wifi_link_service_config_timeout(wifi_link_service_t *p_link) {
    if (wifi_link_service_config_pending(p_link)) {
        p_link->config_status    = WIFI_LINK_CONFIG_TIMEOUT;
        p_link->config_sync_lost = true;
    }
}

/* end of file ----------------------------------------------------------------------------------*/
