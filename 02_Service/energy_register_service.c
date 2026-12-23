/**
 **************************************************************************************************
 *@file               :   energy_register_service.c
 *@brief              :   Map photovoltaic and BMS samples to holding-register ranges.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include <string.h>
#include "energy_register_service.h"
/* define ---------------------------------------------------------------------------------------*/
#define ENERGY_PV_UNIT   (0x01U)
#define ENERGY_BMS_UNIT  (0x08U)
#define ENERGY_BMS_EXPOSED_REGISTER_COUNT (0x0034U) /* Preserve the upstream register range. */
#define ENERGY_PV_FIRST  (0x0002U)

/* Offset zero is reserved for unmapped registers. */
#define PV_FIELD(field)  (offsetof(energy_pv_sample_t, field) + 1U)
#define BMS_FIELD(field) (offsetof(energy_bms_sample_t, field) + 1U)

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/
static energy_pv_sample_t  s_pv_sample;
static energy_bms_sample_t s_bms_sample;

static const uint16_t s_pv_offsets[ENERGY_PV_REGISTER_COUNT] = {
    [0x0002U - ENERGY_PV_FIRST] = PV_FIELD(battery_voltage_cv),
    [0x0003U - ENERGY_PV_FIRST] = PV_FIELD(load_current_ca),
    [0x0004U - ENERGY_PV_FIRST] = PV_FIELD(panel_voltage_cv),
    [0x0005U - ENERGY_PV_FIRST] = PV_FIELD(panel_current_ca),
    /* 0x0006 is unlisted and returns zero. */
    [0x0007U - ENERGY_PV_FIRST] = PV_FIELD(daily_generation_cah),
    [0x0008U - ENERGY_PV_FIRST] = PV_FIELD(daily_discharge_cah),
    [0x0009U - ENERGY_PV_FIRST] = PV_FIELD(soc_centi_pct),
};

static const uint16_t s_bms_offsets[ENERGY_BMS_EXPOSED_REGISTER_COUNT] = {
    [0x0000U] = BMS_FIELD(rated_capacity_deci_ah),
    [0x0001U] = BMS_FIELD(hardware_version),
    [0x0002U] = BMS_FIELD(software_version),
    [0x0003U] = BMS_FIELD(full_voltage_mv),
    [0x0004U] = BMS_FIELD(overvoltage_trip_mv),
    [0x0005U] = BMS_FIELD(overvoltage_release_mv),
    [0x0006U] = BMS_FIELD(undervoltage_trip_mv),
    [0x0007U] = BMS_FIELD(undervoltage_release_mv),
    [0x0008U] = BMS_FIELD(charge_high_temperature_raw),
    [0x0009U] = BMS_FIELD(discharge_high_temperature_raw),
    [0x000AU] = BMS_FIELD(charge_low_temperature_raw),
    [0x000BU] = BMS_FIELD(discharge_low_temperature_raw),
    [0x000CU] = BMS_FIELD(short_circuit_current_a),
    [0x000DU] = BMS_FIELD(overcurrent_a),
    [0x000EU] = BMS_FIELD(battery_voltage_mv),
    [0x000FU] = BMS_FIELD(highest_cell_mv),
    [0x0010U] = BMS_FIELD(lowest_cell_mv),
    [0x0011U] = BMS_FIELD(battery_current_high_word),
    [0x0012U] = BMS_FIELD(battery_current_low_word),
    [0x0013U] = BMS_FIELD(soc_pct),
    [0x0014U] = BMS_FIELD(mos_temperature_raw),
    [0x0015U] = BMS_FIELD(ntc1_temperature_raw),
    [0x0016U] = BMS_FIELD(ntc2_temperature_raw),
    [0x0017U] = BMS_FIELD(ntc3_temperature_raw),
    [0x0018U] = BMS_FIELD(cell_voltage_mv[0U]),
    [0x0019U] = BMS_FIELD(cell_voltage_mv[1U]),
    [0x001AU] = BMS_FIELD(cell_voltage_mv[2U]),
    [0x001BU] = BMS_FIELD(cell_voltage_mv[3U]),
    [0x001CU] = BMS_FIELD(cell_voltage_mv[4U]),
    [0x001DU] = BMS_FIELD(cell_voltage_mv[5U]),
    [0x001EU] = BMS_FIELD(cell_voltage_mv[6U]),
    [0x001FU] = BMS_FIELD(cell_voltage_mv[7U]),
    [0x0020U] = BMS_FIELD(charge_cycles),
    [0x0021U] = BMS_FIELD(remaining_capacity_deci_ah),
    [0x0022U] = BMS_FIELD(charge_mos_status_raw),
    [0x0023U] = BMS_FIELD(discharge_mos_status_raw),
    [0x0024U] = BMS_FIELD(system_flags),
    [0x0025U] = BMS_FIELD(protection_flags),
    [0x0026U] = BMS_FIELD(serial_number_words[0U]),
    [0x0027U] = BMS_FIELD(serial_number_words[1U]),
    [0x0028U] = BMS_FIELD(serial_number_words[2U]),
    [0x0029U] = BMS_FIELD(serial_number_words[3U]),
    [0x002AU] = BMS_FIELD(serial_number_words[4U]),
    [0x002BU] = BMS_FIELD(serial_number_words[5U]),
    [0x002CU] = BMS_FIELD(serial_number_words[6U]),
    [0x002DU] = BMS_FIELD(serial_number_words[7U]),
    /* 0x002E through 0x0033 are not polled and return zero. */
};

/* private functions ----------------------------------------------------------------------------*/
static proto_modbus_read_result_t copy_registers(const void     *p_sample,
                                                 const uint16_t *p_offsets,
                                                 size_t          register_count,
                                                 uint16_t        offset,
                                                 uint16_t        count,
                                                 uint16_t       *p_values) {
    if (offset >= register_count || count > register_count - offset) {
        return PROTO_MODBUS_READ_BAD_ADDRESS;
    }

    const unsigned char *p_sample_bytes = p_sample;
    for (uint16_t i = 0U; i < count; ++i) {
        const uint16_t field_offset = p_offsets[offset + i];
        p_values[i]                 = 0U;
        if (0U != field_offset) {
            /* Copy one native uint16_t; the Modbus codec sets the wire byte order. */
            memcpy(&p_values[i], &p_sample_bytes[field_offset - 1U], sizeof(p_values[i]));
        }
    }
    return PROTO_MODBUS_READ_OK;
}

static void
decode_sample(const uint16_t *p_values, const uint16_t *p_offsets, size_t count, void *p_sample) {
    unsigned char *p_sample_bytes = p_sample;
    for (size_t i = 0U; i < count; ++i) {
        const uint16_t field_offset = p_offsets[i];
        if (0U != field_offset) {
            memcpy(&p_sample_bytes[field_offset - 1U], &p_values[i], sizeof(p_values[i]));
        }
    }
}

/* exported functions ---------------------------------------------------------------------------*/
uint8_t energy_register_service_poll_request(energy_poll_target_t    target,
                                             proto_modbus_request_t *p_request) {
    if (NULL == p_request) {
        return 0U;
    }
    switch (target) {
        case ENERGY_POLL_PV:
            *p_request = (proto_modbus_request_t){ENERGY_PV_FIRST, ENERGY_PV_REGISTER_COUNT,
                                                  ENERGY_PV_UNIT};
            return 1U;
        case ENERGY_POLL_BMS:
            *p_request = (proto_modbus_request_t){0U, ENERGY_BMS_POLL_REGISTER_COUNT,
                                                  ENERGY_BMS_UNIT};
            return 1U;
        default:
            return 0U;
    }
}

uint8_t energy_register_service_pv_decode(const uint16_t     *p_values,
                                          size_t              count,
                                          energy_pv_sample_t *p_sample) {
    if (NULL == p_values || ENERGY_PV_REGISTER_COUNT != count || NULL == p_sample) {
        return 0U;
    }
    decode_sample(p_values, s_pv_offsets, count, p_sample);
    return 1U;
}

uint8_t energy_register_service_bms_decode(const uint16_t      *p_values,
                                           size_t               count,
                                           energy_bms_sample_t *p_sample) {
    if (NULL == p_values || ENERGY_BMS_POLL_REGISTER_COUNT != count || NULL == p_sample) {
        return 0U;
    }
    decode_sample(p_values, s_bms_offsets, count, p_sample);
    return 1U;
}

void energy_register_service_pv_publish(const energy_pv_sample_t *p_sample) {
    if (NULL != p_sample) {
        s_pv_sample = *p_sample;
    }
}

void energy_register_service_bms_publish(const energy_bms_sample_t *p_sample) {
    if (NULL != p_sample) {
        s_bms_sample = *p_sample;
    }
}

proto_modbus_read_result_t energy_register_service_read(
    void *p_context, uint8_t unit, uint16_t first_register, uint16_t count, uint16_t *p_values) {
    (void)p_context;
    if (NULL == p_values || 0U == count) {
        return PROTO_MODBUS_READ_BAD_ADDRESS;
    }

    if (ENERGY_PV_UNIT == unit && ENERGY_PV_FIRST <= first_register) {
        return copy_registers(&s_pv_sample, s_pv_offsets,
                              sizeof(s_pv_offsets) / sizeof(s_pv_offsets[0U]),
                              (uint16_t)(first_register - ENERGY_PV_FIRST), count, p_values);
    }
    if (ENERGY_BMS_UNIT == unit) {
        return copy_registers(&s_bms_sample, s_bms_offsets,
                              sizeof(s_bms_offsets) / sizeof(s_bms_offsets[0U]), first_register,
                              count, p_values);
    }
    return PROTO_MODBUS_READ_BAD_ADDRESS;
}

/* end of file ----------------------------------------------------------------------------------*/
