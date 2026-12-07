/**
 **************************************************************************************************
 *@file               :   tf_upgrade_port.h
 *@brief              :   Declare the TF card firmware upgrade entry points.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef TF_UPGRADE_PORT_H
#define TF_UPGRADE_PORT_H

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

/* All three calls belong to the board media task. */
void    tf_upgrade_port_request(void);
void    tf_upgrade_port_poll(void);
uint8_t tf_upgrade_port_is_active(void);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* TF_UPGRADE_PORT_H */
/* end of file ----------------------------------------------------------------------------------*/
