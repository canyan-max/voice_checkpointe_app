/**
 **************************************************************************************************
 *@file               :   board_media_app.h
 *@brief              :   Board menu and voice feedback for media import and firmware upgrades.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef BOARD_MEDIA_APP_H
#define BOARD_MEDIA_APP_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>
#include "audio_import_app.h"
#include "button.h"
#include "remote_file_app.h"

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ---------------------------------------------------------------------------------------*/

#define BOARD_MEDIA_SW3_INDEX                (0U)
#define BOARD_MEDIA_SW4_INDEX                (1U)
#define BOARD_MEDIA_EVENT_STARTED (1UL << 0U)
#define BOARD_MEDIA_EVENT_START_FAILED (1UL << 1U)
#define BOARD_MEDIA_EVENT_RUN_FAILED (1UL << 2U)
#define BOARD_MEDIA_EVENT_IMPORT_STARTED (1UL << 3U)
#define BOARD_MEDIA_EVENT_IMPORT_DONE (1UL << 4U)
#define BOARD_MEDIA_EVENT_IMPORT_FAILED (1UL << 5U)
#define BOARD_MEDIA_EVENT_CONFIG_OK     (1UL << 6U)
#define BOARD_MEDIA_EVENT_CONFIG_FAILED (1UL << 7U)
#define BOARD_MEDIA_EVENT_MP3_OK        (1UL << 8U)
#define BOARD_MEDIA_EVENT_MP3_FAILED    (1UL << 9U)
#define BOARD_MEDIA_EVENT_MP3_NO_SPACE  (1UL << 10U)
#define BOARD_MEDIA_EVENT_DELETE_OK     (1UL << 11U)
#define BOARD_MEDIA_EVENT_DELETE_FAILED (1UL << 12U)

/* typedef --------------------------------------------------------------------------------------*/
typedef struct BOARD_MEDIA_UPGRADE_PORT_T {
    void (*pf_request)(void);
    void (*pf_poll)(void);
    uint8_t (*pf_is_active)(void);
} board_media_upgrade_port_t;

typedef struct BOARD_MEDIA_IO_T {
    void (*pf_usb_host_poll)(void);
    board_media_upgrade_port_t tf_upgrade;
    board_media_upgrade_port_t usb_upgrade;
    audio_import_app_media_t   usb_import;
    void (*pf_post_events)(uint32_t events);
    remote_file_send_t      pf_remote_send;
    remote_file_wifi_send_t pf_wifi_file_send;
} board_media_io_t;

/* variables ------------------------------------------------------------------------------------*/

/* function  ------------------------------------------------------------------------------------*/
/* Call once at startup. The descriptors are copied; usb_import.p_name must
 * remain valid for the life of the task. NULL import lock disables import.
 * pf_post_events runs in the media task and must return without blocking. */
uint8_t board_media_app_start(const board_media_io_t    *p_io,
                              const qspi_access_t       *p_import_lock,
                              audio_import_save_config_t pf_config_save);

/* Both functions run only in the board poll task. Pass zero without new results. */
void board_media_app_poll(uint32_t events, uint32_t now_ms);

/* Queue deletion in the media worker. Zero selects all; PARAM means ID not found. */
platform_err_t board_media_app_mp3_delete_request(uint32_t id);
uint8_t        board_media_app_mp3_delete_active(void);

/* Returns nonzero when the menu consumes the event. */
uint8_t board_media_app_handle_key(uint8_t button_index, button_event_t event, uint32_t now_ms);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* BOARD_MEDIA_APP_H */
/* end of file ----------------------------------------------------------------------------------*/
