/**
 **************************************************************************************************
 *@file               :   eeprom_self_test_service.h
 *@brief              :   Read, test and restore a reserved EEPROM window.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef EEPROM_SELF_TEST_SERVICE_H
#define EEPROM_SELF_TEST_SERVICE_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>
#include "plat_error.h"

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ---------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/
typedef enum EEPROM_SELF_TEST_STEP_T {
    EEPROM_SELF_TEST_BACKUP = 0U,
    EEPROM_SELF_TEST_WRITE,
    EEPROM_SELF_TEST_READBACK,
    EEPROM_SELF_TEST_DONE,
} eeprom_self_test_step_t;

/* variables ------------------------------------------------------------------------------------*/

/* function  ------------------------------------------------------------------------------------*/
/* Only one task may access the EEPROM during the test. The caller supplies the write-cycle delay.
 * p_restore_ret separately reports recovery after any attempted write. */
platform_err_t eeprom_self_test_service_run(void (*pf_wait_ready)(uint32_t delay_ms),
                                            eeprom_self_test_step_t *p_step,
                                            platform_err_t          *p_restore_ret);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* EEPROM_SELF_TEST_SERVICE_H */
/* end of file ----------------------------------------------------------------------------------*/
