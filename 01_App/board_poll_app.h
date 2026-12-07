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
typedef void (*board_poll_hook_t)(void);

/* variables ------------------------------------------------------------------------------------*/

/* function  ------------------------------------------------------------------------------------*/
/* Prepare board volume before audio startup. Call only from startup. */
void board_poll_app_prepare(void);

/* Startup only, after preparing volume and starting the media App.
 * The optional diagnostic hook runs on the poll task. */
uint8_t board_poll_app_start(board_poll_hook_t pf_gpio_poll);

/* Media task context only. Merge result bits for the next poll without waiting. */
void board_poll_app_post_media_events(uint32_t events);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* BOARD_POLL_APP_H */
/* end of file ----------------------------------------------------------------------------------*/
