/**
 **************************************************************************************************
 *@file               :   eeprom_slot_bench_app.c
 *@brief              :   Run the isolated EEPROM slot reset test at startup.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include "eeprom_slot_bench_app.h"
#include "FreeRTOS.h"
#include "task.h"
#include "board_eeprom_layout.h"
#include "plat_log.h"
#include "eeprom_slot_service.h"

/* define   -------------------------------------------------------------------------------------*/
#define SLOT_BENCH_BYTES (2429U)
#define SLOT_BENCH_HALF (SLOT_BENCH_BYTES / 2U)

/* variables ------------------------------------------------------------------------------------*/
_Static_assert(0U == (BOARD_EEPROM_SLOT_BENCH_BASE_ADDRESS % EEPROM_SLOT_REGION_BYTES) &&
                   BOARD_EEPROM_SLOT_BENCH_SIZE_BYTES == 2U * EEPROM_SLOT_REGION_BYTES,
               "EEPROM bench area requires two aligned slots");
static void                      slot_bench_wait(uint32_t delay_ms);
static const eeprom_slot_store_t s_store = {
    .base          = BOARD_EEPROM_SLOT_BENCH_BASE_ADDRESS,
    .pf_wait_ready = slot_bench_wait,
};
/* Owned by the one-shot startup test; one configuration-sized buffer. */
static uint8_t s_data[SLOT_BENCH_BYTES];

/* private  functions  --------------------------------------------------------------------------*/
static void slot_bench_wait(uint32_t delay_ms) {
    vTaskDelay(pdMS_TO_TICKS(delay_ms) + 1U);
}

static uint8_t slot_bench_byte(uint16_t index, uint8_t slot) {
    return (uint8_t)((index * 29U + (index >> 3U)) ^ ((0U == slot) ? 0xA5U : 0x5AU));
}

static uint8_t slot_bench_matches(const eeprom_slot_record_t *p_record, uint8_t slot) {
    if (NULL == p_record || p_record->slot != slot || SLOT_BENCH_BYTES != p_record->size) {
        return 0U;
    }
    for (uint16_t index = 0U; index < SLOT_BENCH_BYTES; index++) {
        if (s_data[index] != slot_bench_byte(index, slot)) {
            return 0U;
        }
    }
    return 1U;
}

static uint8_t slot_bench_write(uint8_t slot, uint16_t bytes, eeprom_slot_record_t *p_record) {
    if (NULL == p_record || slot > 1U || 0U == bytes || bytes > SLOT_BENCH_BYTES) {
        return 0U;
    }
    eeprom_slot_write_t write = {0};
    eeprom_slot_ret_t   ret   = eeprom_slot_begin(&s_store, SLOT_BENCH_BYTES, &write);
    if (EEPROM_SLOT_OK == ret && slot != write.record.slot) {
        ret = EEPROM_SLOT_PARAM;
    }
    if (EEPROM_SLOT_OK == ret) {
        for (uint16_t index = 0U; index < bytes; index++) {
            s_data[index] = slot_bench_byte(index, slot);
        }
        ret = eeprom_slot_append(&write, s_data, bytes);
    }
    if (EEPROM_SLOT_OK == ret && SLOT_BENCH_BYTES == bytes) {
        ret = eeprom_slot_commit(&write);
    }
    if (EEPROM_SLOT_OK != ret || write.written != bytes) {
        plat_log_e("E2P_SLOT FAIL write: slot=%u ret=%u bytes=%u", (unsigned)slot, (unsigned)ret,
                   (unsigned)write.written);
        return 0U;
    }
    *p_record = write.record;
    return 1U;
}

static uint8_t slot_bench_verify(uint8_t slot, uint32_t sequence) {
    eeprom_slot_record_t    record = {0};
    const eeprom_slot_ret_t ret    = eeprom_slot_load(&s_store, s_data, sizeof(s_data), &record);
    if (EEPROM_SLOT_OK != ret || record.sequence != sequence ||
        0U == slot_bench_matches(&record, slot)) {
        plat_log_e("E2P_SLOT FAIL verify: slot=%u seq=%lu ret=%u", (unsigned)record.slot,
                   (unsigned long)record.sequence, (unsigned)ret);
        return 0U;
    }
    return 1U;
}

/* exported functions ---------------------------------------------------------------------------*/
void eeprom_slot_bench_app_run(eeprom_slot_bench_phase_t phase) {
    eeprom_slot_record_t    record = {0};
    const eeprom_slot_ret_t ret    = eeprom_slot_load(&s_store, s_data, sizeof(s_data), &record);

    if (EEPROM_SLOT_BENCH_HALF == phase) {
        if (EEPROM_SLOT_EMPTY == ret ||
            (EEPROM_SLOT_OK == ret && 0U != slot_bench_matches(&record, 1U))) {
            if (0U == slot_bench_write(0U, SLOT_BENCH_BYTES, &record) ||
                0U == slot_bench_verify(0U, record.sequence)) {
                return;
            }
        } else if (EEPROM_SLOT_OK != ret || 0U == slot_bench_matches(&record, 0U)) {
            plat_log_e("E2P_SLOT FAIL unknown test contents: ret=%u", (unsigned)ret);
            return;
        }
        plat_log_i("E2P_SLOT A_READY seq=%lu bytes=%u", (unsigned long)record.sequence,
                   (unsigned)SLOT_BENCH_BYTES);
        if (0U != slot_bench_write(1U, SLOT_BENCH_HALF, &record)) {
            plat_log_i("E2P_SLOT HALF_READY seq=%lu bytes=%u/%u stack_free=%lu",
                       (unsigned long)record.sequence, (unsigned)SLOT_BENCH_HALF,
                       (unsigned)SLOT_BENCH_BYTES,
                       (unsigned long)uxTaskGetStackHighWaterMark(NULL));
        }
        return;
    }

    const uint8_t expected_slot = (EEPROM_SLOT_BENCH_RECOVER == phase) ? 0U : 1U;
    if ((EEPROM_SLOT_BENCH_RECOVER != phase && EEPROM_SLOT_BENCH_VERIFY != phase) ||
        EEPROM_SLOT_OK != ret || 0U == slot_bench_matches(&record, expected_slot)) {
        plat_log_e("E2P_SLOT FAIL reboot: phase=%u ret=%u slot=%u seq=%lu", (unsigned)phase,
                   (unsigned)ret, (unsigned)record.slot, (unsigned long)record.sequence);
        return;
    }
    if (EEPROM_SLOT_BENCH_VERIFY == phase) {
        plat_log_i("E2P_SLOT B_RELOADED seq=%lu bytes=%u", (unsigned long)record.sequence,
                   (unsigned)record.size);
        return;
    }

    plat_log_i("E2P_SLOT A_RECOVERED seq=%lu bytes=%u", (unsigned long)record.sequence,
               (unsigned)record.size);
    const uint32_t next_sequence = record.sequence + 1U;
    if (0U != slot_bench_write(1U, SLOT_BENCH_BYTES, &record) &&
        0U != slot_bench_verify(1U, next_sequence)) {
        plat_log_i("E2P_SLOT B_READY seq=%lu bytes=%u stack_free=%lu",
                   (unsigned long)record.sequence, (unsigned)record.size,
                   (unsigned long)uxTaskGetStackHighWaterMark(NULL));
    }
}

/* end of file ----------------------------------------------------------------------------------*/
