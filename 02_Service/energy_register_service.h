/**
 **************************************************************************************************
 *@file               :   energy_register_service.h
 *@brief              :   Publish project energy readings and serve their register mapping.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef ENERGY_REGISTER_SERVICE_H
#define ENERGY_REGISTER_SERVICE_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>
#include "proto_modbus.h"

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ---------------------------------------------------------------------------------------*/
#define ENERGY_PV_REGISTER_COUNT       (8U)
#define ENERGY_BMS_POLL_REGISTER_COUNT (0x002EU) /* 0x0000 through 0x002D */

/* typedef --------------------------------------------------------------------------------------*/
typedef enum ENERGY_POLL_TARGET_T {
    ENERGY_POLL_PV = 0U,
    ENERGY_POLL_BMS,
    ENERGY_POLL_TARGET_COUNT,
} energy_poll_target_t;

typedef struct ENERGY_PV_SAMPLE_T {
    uint16_t battery_voltage_cv;
    uint16_t load_current_ca;
    uint16_t panel_voltage_cv;
    uint16_t panel_current_ca;
    uint16_t daily_generation_cah;
    uint16_t daily_discharge_cah;
    uint16_t soc_centi_pct;
} energy_pv_sample_t;

/* Fields expressed as raw words preserve the BMS representation until acquisition decodes it. */
typedef struct ENERGY_BMS_SAMPLE_T {
    uint16_t rated_capacity_deci_ah;
    uint16_t hardware_version;
    uint16_t software_version;
    uint16_t full_voltage_mv;
    uint16_t overvoltage_trip_mv;
    uint16_t overvoltage_release_mv;
    uint16_t undervoltage_trip_mv;
    uint16_t undervoltage_release_mv;
    uint16_t charge_high_temperature_raw;
    uint16_t discharge_high_temperature_raw;
    uint16_t charge_low_temperature_raw;
    uint16_t discharge_low_temperature_raw;
    uint16_t short_circuit_current_a;
    uint16_t overcurrent_a;
    uint16_t battery_voltage_mv;
    uint16_t highest_cell_mv;
    uint16_t lowest_cell_mv;
    uint16_t battery_current_high_word;
    uint16_t battery_current_low_word;
    uint16_t soc_pct;
    uint16_t mos_temperature_raw;
    uint16_t ntc1_temperature_raw;
    uint16_t ntc2_temperature_raw;
    uint16_t ntc3_temperature_raw;
    uint16_t cell_voltage_mv[8U];
    uint16_t charge_cycles;
    uint16_t remaining_capacity_deci_ah;
    uint16_t charge_mos_status_raw;
    uint16_t discharge_mos_status_raw;
    uint16_t system_flags;
    uint16_t protection_flags;
    uint16_t serial_number_words[8U];
} energy_bms_sample_t;

/* variables ------------------------------------------------------------------------------------*/

/* function -------------------------------------------------------------------------------------*/
/* The caller serializes publishing a complete sample with register reads. */
void energy_register_service_pv_publish(const energy_pv_sample_t *p_sample);
void energy_register_service_bms_publish(const energy_bms_sample_t *p_sample);

/* Build requests for the RS485 master port. */
uint8_t energy_register_service_poll_request(energy_poll_target_t    target,
                                             proto_modbus_request_t *p_request);
uint8_t energy_register_service_pv_decode(const uint16_t     *p_values,
                                          size_t              count,
                                          energy_pv_sample_t *p_sample);
uint8_t energy_register_service_bms_decode(const uint16_t      *p_values,
                                           size_t               count,
                                           energy_bms_sample_t *p_sample);

proto_modbus_read_result_t energy_register_service_read(
    void *p_context, uint8_t unit, uint16_t first_register, uint16_t count, uint16_t *p_values);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* ENERGY_REGISTER_SERVICE_H */
/* end of file ----------------------------------------------------------------------------------*/
