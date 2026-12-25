/**
 **************************************************************************************************
 *@file               :   proto_config.h
 *@brief              :   Declare the standalone CFG maintenance protocol.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef PROTO_CONFIG_H
#define PROTO_CONFIG_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus

/* define ---------------------------------------------------------------------------------------*/
#define PROTO_CONFIG_LINE_MAX (256U) /* Bytes after CFG:, before CRLF. */
#define PROTO_CONFIG_ACCESS_ID_BYTES (16U)
#define PROTO_CONFIG_IMEI_BYTES (15U)
#define PROTO_CONFIG_ICCID_BYTES (20U)
#define PROTO_CONFIG_IMSI_BYTES (15U)
#define PROTO_CONFIG_HOST_MAX (128U)
#define PROTO_CONFIG_SSID_MAX (32U)
#define PROTO_CONFIG_PASSWORD_MAX (63U)
#define PROTO_CONFIG_WIFI_VERSION_MAX (31U)
#define PROTO_CONFIG_RTC_ALARM_SLOTS (4U)

/* typedef --------------------------------------------------------------------------------------*/
typedef enum PROTO_CONFIG_RESULT_T {
    PROTO_CONFIG_MORE = 0U,
    PROTO_CONFIG_NO_MATCH,
    PROTO_CONFIG_FRAME,
    PROTO_CONFIG_INVALID,
} proto_config_result_t;

typedef enum PROTO_CONFIG_REPLY_T {
    PROTO_CONFIG_REPLY_ERROR = 0U,
    PROTO_CONFIG_REPLY_ACCEPTED,
    PROTO_CONFIG_REPLY_BUSY,
    PROTO_CONFIG_REPLY_OK,
} proto_config_reply_t;

typedef struct PROTO_CONFIG_PARSER_T {
    uint8_t *p_data; /* Caller storage for the payload plus CR. */
    uint8_t  prefix_size;
    uint16_t data_size;
} proto_config_parser_t;

typedef struct PROTO_CONFIG_BYTES_T {
    const uint8_t *p_data;
    uint16_t       size;
} proto_config_bytes_t;

typedef enum PROTO_CONFIG_COMMAND_T {
    PROTO_CONFIG_4G_SET = 0U,
    PROTO_CONFIG_WIFI_SET,
    PROTO_CONFIG_WIFI_FACTORY_RESET,
    PROTO_CONFIG_4G_READ_CONFIG,
    PROTO_CONFIG_WIFI_READ_CONFIG,
    PROTO_CONFIG_4G_READ_IDENTITY,
    PROTO_CONFIG_RTC_SET,
    PROTO_CONFIG_RTC_READ_TIME,
    PROTO_CONFIG_RTC_ALARM_SET,
    PROTO_CONFIG_RTC_READ_ALARM,
} proto_config_command_t;

typedef struct PROTO_CONFIG_WIFI_T {
    char ssid[PROTO_CONFIG_SSID_MAX + 1U];
    char password[PROTO_CONFIG_PASSWORD_MAX + 1U];
    char version[PROTO_CONFIG_WIFI_VERSION_MAX + 1U]; /* Read-only. */
} proto_config_wifi_t;

typedef struct PROTO_CONFIG_MODEM_T {
    char     access_id[PROTO_CONFIG_ACCESS_ID_BYTES + 1U];
    char     host[PROTO_CONFIG_HOST_MAX + 1U];
    uint16_t port; /* Zero represents an omitted or empty field on SET. */
} proto_config_modem_t;

typedef struct PROTO_CONFIG_MODEM_IDENTITY_T {
    char    imei[PROTO_CONFIG_IMEI_BYTES + 1U];
    char    iccid[PROTO_CONFIG_ICCID_BYTES + 1U];
    char    imsi[PROTO_CONFIG_IMSI_BYTES + 1U];
    uint8_t signal_present;
    uint8_t signal_rssi;
    uint8_t signal_ber;
} proto_config_modem_identity_t;

typedef struct PROTO_CONFIG_RTC_T {
    uint16_t year;
    uint8_t  month;
    uint8_t  day;
    uint8_t  hour;
    uint8_t  minute;
    uint8_t  second;
} proto_config_rtc_t;

typedef enum PROTO_CONFIG_ALARM_TYPE_T {
    PROTO_CONFIG_ALARM_MP3 = 0U,
    PROTO_CONFIG_ALARM_TTS,
} proto_config_alarm_type_t;

typedef struct PROTO_CONFIG_ALARM_T {
    uint32_t                  id; /* Zero on an enable-only request or in an unused slot. */
    uint32_t                  time_s;
    proto_config_alarm_type_t type;
    uint8_t                   slot;
    uint8_t                   enabled;
} proto_config_alarm_t;

typedef struct PROTO_CONFIG_REQUEST_T {
    proto_config_command_t command;
    union {
        proto_config_wifi_t           wifi;
        proto_config_modem_t          modem;
        proto_config_modem_identity_t identity;
        proto_config_rtc_t            rtc;
        proto_config_alarm_t          alarm;
        proto_config_alarm_t          alarms[PROTO_CONFIG_RTC_ALARM_SLOTS];
    } value;
} proto_config_request_t;

/* variables ------------------------------------------------------------------------------------*/

/* function -------------------------------------------------------------------------------------*/
/* Supply at least PROTO_CONFIG_LINE_MAX + 1 bytes for the parser's lifetime. */
uint8_t proto_config_init(proto_config_parser_t *p_parser, uint8_t *p_storage, uint16_t capacity);
/* Reset after an RX gap/error without changing the storage. */
void     proto_config_reset(proto_config_parser_t *p_parser);
uint16_t proto_config_partial_size(const proto_config_parser_t *p_parser);

/* Only probe at frame boundaries. FRAME yields borrowed payload (until the next feed).
 * NO_MATCH yields prefix bytes to replay before the current byte to a different parser.
 * INVALID means a CFG: line was consumed but failed its length or CRLF check. */
proto_config_result_t
proto_config_feed(proto_config_parser_t *p_parser, uint8_t byte, proto_config_bytes_t *p_bytes);

/* Decode the maintenance payload after CFG: and before CRLF. */
uint8_t proto_config_decode(const proto_config_bytes_t *p_bytes, proto_config_request_t *p_request);

/* Returns encoded bytes including CRLF, or zero if values or capacity are invalid. */
uint16_t proto_config_encode_read(const proto_config_request_t *p_config,
                                  uint8_t                      *p_data,
                                  uint16_t                      capacity);

/* Return a static reply including CRLF, without the C terminator. */
proto_config_bytes_t proto_config_reply_bytes(proto_config_reply_t reply);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* PROTO_CONFIG_H */
/* end of file ----------------------------------------------------------------------------------*/
