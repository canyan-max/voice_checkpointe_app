/**
 **************************************************************************************************
 *@file               :   qspi_access_port.h
 *@brief              :   Serialize task access to the shared QSPI flash.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef QSPI_ACCESS_PORT_H
#define QSPI_ACCESS_PORT_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ---------------------------------------------------------------------------------------*/

/* 0 ms tries once; this value waits until the owner releases the lock. */
#define QSPI_ACCESS_WAIT_FOREVER (UINT32_MAX)

/* typedef --------------------------------------------------------------------------------------*/
/* Task context only. Only the task that acquired the lock may unlock it. */
typedef struct QSPI_ACCESS_T {
    uint8_t (*pf_lock)(uint32_t timeout_ms);
    void (*pf_unlock)(void);
} qspi_access_t;

/* variables ------------------------------------------------------------------------------------*/

/* function  ------------------------------------------------------------------------------------*/
/* Call during startup. Returns a program-lifetime interface or NULL on failure. */
const qspi_access_t *qspi_access_port_init(void);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* QSPI_ACCESS_PORT_H */
/* end of file ----------------------------------------------------------------------------------*/
