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
#include "button.h"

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

/* typedef --------------------------------------------------------------------------------------*/
typedef enum BOARD_MEDIA_REQUEST_T {
    BOARD_MEDIA_REQUEST_TF = 1U,
    BOARD_MEDIA_REQUEST_USB,
    BOARD_MEDIA_REQUEST_AUDIO_IMPORT_TF,
    BOARD_MEDIA_REQUEST_AUDIO_IMPORT_USB,
} board_media_request_t;

/* Return nonzero only when the media worker accepted the request. */
typedef uint8_t (*board_media_submit_t)(board_media_request_t request);

/* variables ------------------------------------------------------------------------------------*/

/* function  ------------------------------------------------------------------------------------*/
/* Both functions run only in the board key task. Pass zero events when the worker is idle. */
void board_media_app_poll(uint32_t events, uint32_t now_ms);

/* Returns nonzero when the menu consumes the event. */
uint8_t board_media_app_handle_key(uint8_t              button_index,
                                   button_event_t       event,
                                   uint32_t             now_ms,
                                   board_media_submit_t pf_submit);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* BOARD_MEDIA_APP_H */
/* end of file ----------------------------------------------------------------------------------*/
