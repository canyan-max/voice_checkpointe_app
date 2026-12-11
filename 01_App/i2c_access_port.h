/**
 **************************************************************************************************
 *@file               :   i2c_access_port.h
 *@brief              :   Initialize task serialization for the shared I2C bus.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef I2C_ACCESS_PORT_H
#define I2C_ACCESS_PORT_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>
#include "plat_error.h"

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ---------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/

/* function  ------------------------------------------------------------------------------------*/
/* Call once during startup before the shared I2C bus is used. */
platform_err_t i2c_access_port_init(void);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* I2C_ACCESS_PORT_H */
/* end of file ----------------------------------------------------------------------------------*/
