/**
 **************************************************************************************************
 *@file               :   eeprom_slot_bench_app.h
 *@brief              :   Run the isolated EEPROM slot reset test at startup.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef EEPROM_SLOT_BENCH_APP_H
#define EEPROM_SLOT_BENCH_APP_H

/* includes -------------------------------------------------------------------------------------*/

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* typedef --------------------------------------------------------------------------------------*/
typedef enum EEPROM_SLOT_BENCH_PHASE_T {
    EEPROM_SLOT_BENCH_HALF = 1U,
    EEPROM_SLOT_BENCH_RECOVER,
    EEPROM_SLOT_BENCH_VERIFY,
} eeprom_slot_bench_phase_t;

void eeprom_slot_bench_app_run(eeprom_slot_bench_phase_t phase);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* EEPROM_SLOT_BENCH_APP_H */
/* end of file ----------------------------------------------------------------------------------*/
