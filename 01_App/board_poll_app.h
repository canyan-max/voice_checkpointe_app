/**
 **************************************************************************************************
 *@file               :   board_poll_app.h
 *@brief              :   Run the periodic board input and media feedback checks.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef BOARD_POLL_APP_H
#define BOARD_POLL_APP_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ---------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/

/* function  ------------------------------------------------------------------------------------*/
/* Startup only, after preparing volume and starting the media App. */
uint8_t board_poll_app_start(void (*pf_pir_poll)(uint32_t now_ms));

/* Media task context only. Merge result bits for the next poll without waiting. */
void board_poll_app_post_media_events(uint32_t events);

/* Task-context ownership shared by the board alarm poll and both CFG endpoints. */
uint8_t board_poll_app_rtc_try_acquire(void);
void    board_poll_app_rtc_release(void);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* BOARD_POLL_APP_H */
/* end of file ----------------------------------------------------------------------------------*/
