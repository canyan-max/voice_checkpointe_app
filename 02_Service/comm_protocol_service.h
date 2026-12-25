/**
 **************************************************************************************************
 *@file               :   comm_protocol_service.h
 *@brief              :   Dispatch serial protocol requests through synchronous callbacks.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef COMM_PROTOCOL_SERVICE_H
#define COMM_PROTOCOL_SERVICE_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>
#include "plat_error.h"
#include "proto_rx.h"
#include "audio_catalog_service.h"

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ---------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/
typedef enum COMM_PROTOCOL_REPLY_KIND_T {
    COMM_PROTOCOL_REPLY_CHECKPOINT = 0U,
    COMM_PROTOCOL_REPLY_CONFIG,
    COMM_PROTOCOL_REPLY_MODBUS,
    COMM_PROTOCOL_REPLY_MP3,
} comm_protocol_reply_kind_t;

typedef struct COMM_PROTOCOL_MP3_STATUS_T {
    uint32_t          track_id;
    proto_mp3_state_t state;
    proto_mp3_mode_t  mode;
} comm_protocol_mp3_status_t;

/* Send or copy the borrowed data before returning. Return the actual send result. */
typedef platform_err_t (*comm_protocol_send_fn_t)(comm_protocol_reply_kind_t kind,
                                                  const uint8_t             *p_data,
                                                  uint16_t                   size);
/* Return after transmission completes; the reply buffer is only borrowed. */
typedef platform_err_t (*comm_checkpoint_send_fn_t)(void          *p_context,
                                                    const uint8_t *p_data,
                                                    uint16_t       size);
typedef void (*comm_checkpoint_handle_fn_t)(const proto_checkpoint_request_t *p_request,
                                            uint8_t                           checksum_ok,
                                            comm_checkpoint_send_fn_t         pf_send,
                                            void                             *p_send_context);

/* Pure command dispatch; the caller supplies the App callbacks and synchronization. */
typedef struct COMM_CHECKPOINT_ACTIONS_T {
    void *p_context;
    platform_err_t (*pf_voice_set)(void          *p_context,
                                   uint8_t        item_number,
                                   const uint8_t *p_text,
                                   uint16_t       text_size);
    platform_err_t (*pf_voice_repeat_set)(void *p_context, uint8_t repeat_count);
    platform_err_t (*pf_display_repeat_set)(void *p_context, uint8_t repeat_count);
    platform_err_t (*pf_display_set)(void          *p_context,
                                     uint8_t        item_number,
                                     const uint8_t *p_text,
                                     uint16_t       text_size);
    platform_err_t (*pf_play)(void *p_context, uint8_t item_number);
    platform_err_t (*pf_stop)(void *p_context);
    platform_err_t (*pf_pir_enable_set)(void *p_context, uint8_t enabled);
    platform_err_t (*pf_pir_item_set)(void *p_context, uint8_t item_number);
    platform_err_t (*pf_setting_get)(void *p_context, uint8_t command, uint8_t *p_value);
    platform_err_t (*pf_output_setting_set)(void *p_context, uint8_t command, uint8_t value);
} comm_checkpoint_actions_t;

typedef struct COMM_PROTOCOL_ACTIONS_T {
    comm_checkpoint_handle_fn_t pf_checkpoint;
    uint8_t (*pf_checkpoint_id)(void);
    platform_err_t (*pf_mp3_stop)(void);
    platform_err_t (*pf_modem_config_request)(const uint8_t *p_id,
                                              uint16_t       size,
                                              const char    *p_host,
                                              uint16_t       port);
    platform_err_t (*pf_wifi_config_set)(const char *p_ssid, const char *p_password);
    platform_err_t (*pf_wifi_factory_reset)(void);
    platform_err_t (*pf_modem_config_get)(proto_config_modem_t *p_config);
    platform_err_t (*pf_modem_identity_get)(proto_config_modem_identity_t *p_identity);
    platform_err_t (*pf_wifi_config_get)(proto_config_wifi_t *p_config);
    platform_err_t (*pf_rtc_time_set)(const proto_config_rtc_t *p_time);
    platform_err_t (*pf_rtc_time_get)(proto_config_rtc_t *p_time);
    platform_err_t (*pf_rtc_alarm_set)(const proto_config_alarm_t *p_alarm);
    platform_err_t (*pf_rtc_alarms_get)(proto_config_alarm_t *p_alarms, size_t capacity);
    proto_modbus_read_fn_t pf_modbus_read;
    void                  *p_modbus_context;
    proto_mp3_result_t (*pf_mp3_list)(uint8_t               offset,
                                      uint8_t               budget,
                                      uint8_t               entry_overhead,
                                      audio_catalog_page_t *p_page);
    comm_protocol_mp3_status_t (*pf_mp3_status)(void);
    proto_mp3_result_t (*pf_mp3_play)(proto_mp3_mode_t mode, uint32_t id);
    proto_mp3_result_t (*pf_mp3_delete)(uint32_t id); /* Zero means delete all. */
    void (*pf_file_receive)(const proto_file_frame_t *p_frame);
    proto_rx_recovery_t recovery; /* Zero keeps idle-gap recovery for RS485. */
} comm_protocol_actions_t;

typedef struct COMM_PROTOCOL_SERVICE_T {
    proto_rx_parser_t       rx;
    comm_protocol_actions_t actions;
    comm_protocol_send_fn_t pf_send;
    uint16_t               *p_storage;
    uint16_t                storage_words;
} comm_protocol_service_t;

/* variables ------------------------------------------------------------------------------------*/

/* function -------------------------------------------------------------------------------------*/
/* Storage and callback context must outlive the service instance. One owner feeds each stream. */
platform_err_t comm_protocol_service_init(comm_protocol_service_t       *p_service,
                                          const comm_protocol_actions_t *p_actions,
                                          comm_protocol_send_fn_t        pf_send,
                                          uint16_t                      *p_storage,
                                          uint16_t                       storage_words);
void           comm_protocol_service_feed(comm_protocol_service_t *p_service,
                                          const uint8_t           *p_data,
                                          uint16_t                 size);
void           comm_protocol_service_reset(comm_protocol_service_t *p_service);
uint32_t       comm_protocol_service_partial_size(const comm_protocol_service_t *p_service);
uint8_t        comm_protocol_service_checkpoint_id(const comm_protocol_service_t *p_service);
/* Dispatch a validated non-address command and return its legacy reply byte. */
uint8_t comm_protocol_service_checkpoint_status(const comm_checkpoint_actions_t  *p_actions,
                                                const proto_checkpoint_request_t *p_request);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* COMM_PROTOCOL_SERVICE_H */
/* end of file ----------------------------------------------------------------------------------*/
