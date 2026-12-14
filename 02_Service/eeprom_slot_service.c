/**
 **************************************************************************************************
 *@file               :   eeprom_slot_service.c
 *@brief              :   Validate and publish two alternating EEPROM configuration records.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include <string.h>
#include "eeprom_slot_service.h"
#include "board_eeprom_layout.h"
#include "bsp_eeprom.h"

/* define   -------------------------------------------------------------------------------------*/
#define SLOT_TRANSFER_MS (50U)
#define SLOT_META_OFFSET (8U)
#define SLOT_META_BYTES (16U)
#define SLOT_CRC_OFFSET (12U)
#define SLOT_BODY_OFFSET (32U)
#define SLOT_SCAN_CHUNK (64U)
#define SLOT_CRC_SEED (0xFFFFFFFFU)
#define SLOT_CRC_POLY (0xEDB88320U)

/* typedef --------------------------------------------------------------------------------------*/
typedef struct SLOT_ENTRY_T {
    eeprom_slot_record_t record;
    uint32_t             crc;
    uint8_t              meta[SLOT_META_BYTES];
} slot_entry_t;

/* variables ------------------------------------------------------------------------------------*/
static const uint8_t s_commit[]                  = {0xA7U, 0xC3U, 0x3CU, 0x58U};
static const uint8_t s_invalid[sizeof(s_commit)] = {0};
static const uint8_t s_erased[]                  = {0xFFU, 0xFFU, 0xFFU, 0xFFU};
static const uint8_t s_version[]                 = {'E', '2', 'P', '1'};

/* private  functions  --------------------------------------------------------------------------*/
static uint8_t slot_store_valid(const eeprom_slot_store_t *p_store) {
    return NULL != p_store && 0U == (p_store->base % EEPROM_SLOT_REGION_BYTES) &&
           p_store->base <= (BOARD_EEPROM_CAPACITY_BYTES - 2U * EEPROM_SLOT_REGION_BYTES);
}

static uint16_t slot_address(const eeprom_slot_store_t *p_store, uint8_t index) {
    return p_store->base + index * EEPROM_SLOT_REGION_BYTES;
}

static uint32_t slot_load_le32(const uint8_t *p_data) {
    return (uint32_t)p_data[0U] | ((uint32_t)p_data[1U] << 8U) | ((uint32_t)p_data[2U] << 16U) |
           ((uint32_t)p_data[3U] << 24U);
}

static void slot_store_le32(uint8_t *p_data, uint32_t value) {
    for (uint8_t index = 0U; index < 4U; index++) {
        p_data[index] = (uint8_t)(value >> (index * 8U));
    }
}

static uint32_t slot_crc_update(uint32_t crc, const uint8_t *p_data, uint16_t size) {
    for (uint16_t index = 0U; index < size; index++) {
        crc ^= p_data[index];
        for (uint8_t bit = 0U; bit < 8U; bit++) {
            crc = (0U != (crc & 1U)) ? ((crc >> 1U) ^ SLOT_CRC_POLY) : (crc >> 1U);
        }
    }
    return crc;
}

static eeprom_slot_ret_t slot_read(uint16_t address, uint8_t *p_data, uint16_t size) {
    return (PLATFORM_ERR_OK == bsp_eeprom_read(address, p_data, size, SLOT_TRANSFER_MS))
               ? EEPROM_SLOT_OK
               : EEPROM_SLOT_IO;
}

static eeprom_slot_ret_t slot_write(const eeprom_slot_store_t *p_store,
                                    uint16_t                   address,
                                    const uint8_t             *p_data,
                                    uint16_t                   size) {
    return (PLATFORM_ERR_OK ==
            bsp_eeprom_write(address, p_data, size, SLOT_TRANSFER_MS, p_store->pf_wait_ready))
               ? EEPROM_SLOT_OK
               : EEPROM_SLOT_IO;
}

static eeprom_slot_ret_t
slot_marker_set(const eeprom_slot_store_t *p_store, uint16_t address, const uint8_t *p_marker) {
    uint8_t           readback[sizeof(s_commit)] = {0};
    eeprom_slot_ret_t ret = slot_write(p_store, address, p_marker, sizeof(readback));
    if (EEPROM_SLOT_OK == ret) {
        ret = slot_read(address, readback, sizeof(readback));
    }
    if (EEPROM_SLOT_OK == ret && 0 != memcmp(readback, p_marker, sizeof(readback))) {
        ret = EEPROM_SLOT_IO;
    }
    return ret;
}

static void slot_meta_encode(uint8_t *p_meta, const eeprom_slot_record_t *p_record) {
    memcpy(p_meta, s_version, sizeof(s_version));
    slot_store_le32(&p_meta[4U], p_record->sequence);
    slot_store_le32(&p_meta[8U], p_record->size);
}

static eeprom_slot_ret_t
slot_entry_read(const eeprom_slot_store_t *p_store, uint8_t index, slot_entry_t *p_entry) {
    const uint16_t    address                  = slot_address(p_store, index);
    uint8_t           marker[sizeof(s_commit)] = {0};
    eeprom_slot_ret_t ret                      = slot_read(address, marker, sizeof(marker));
    if (EEPROM_SLOT_OK != ret) {
        return ret;
    }
    if (0 == memcmp(marker, s_erased, sizeof(marker)) ||
        0 == memcmp(marker, s_invalid, sizeof(marker))) {
        return EEPROM_SLOT_EMPTY;
    }
    if (0 != memcmp(marker, s_commit, sizeof(marker))) {
        return EEPROM_SLOT_CORRUPT;
    }

    ret = slot_read(address + SLOT_META_OFFSET, p_entry->meta, sizeof(p_entry->meta));
    if (EEPROM_SLOT_OK != ret) {
        return ret;
    }
    const uint32_t size = slot_load_le32(&p_entry->meta[8U]);
    if (0 != memcmp(p_entry->meta, s_version, sizeof(s_version)) || 0U == size ||
        size > EEPROM_SLOT_DATA_MAX) {
        return EEPROM_SLOT_CORRUPT;
    }
    p_entry->record.slot     = index;
    p_entry->record.size     = (uint16_t)size;
    p_entry->record.sequence = slot_load_le32(&p_entry->meta[4U]);
    p_entry->crc             = slot_load_le32(&p_entry->meta[SLOT_CRC_OFFSET]);
    return EEPROM_SLOT_OK;
}

static eeprom_slot_ret_t slot_body_check(const eeprom_slot_store_t *p_store,
                                         const slot_entry_t        *p_entry,
                                         uint8_t                   *p_data,
                                         uint16_t                   capacity) {
    uint8_t        scratch[SLOT_SCAN_CHUNK] = {0};
    uint32_t       crc     = slot_crc_update(SLOT_CRC_SEED, p_entry->meta, SLOT_CRC_OFFSET);
    const uint16_t address = slot_address(p_store, p_entry->record.slot) + SLOT_BODY_OFFSET;
    for (uint16_t offset = 0U; offset < p_entry->record.size;) {
        const uint16_t          remaining = p_entry->record.size - offset;
        const uint16_t          chunk = (remaining > sizeof(scratch)) ? sizeof(scratch) : remaining;
        const eeprom_slot_ret_t ret   = slot_read(address + offset, scratch, chunk);
        if (EEPROM_SLOT_OK != ret) {
            return ret;
        }
        crc = slot_crc_update(crc, scratch, chunk);
        if (NULL != p_data && capacity >= p_entry->record.size) {
            memcpy(&p_data[offset], scratch, chunk);
        }
        offset += chunk;
    }
    return (p_entry->crc == (crc ^ SLOT_CRC_SEED)) ? EEPROM_SLOT_OK : EEPROM_SLOT_CORRUPT;
}

static eeprom_slot_ret_t slot_select(const eeprom_slot_store_t *p_store,
                                     uint8_t                   *p_data,
                                     uint16_t                   capacity,
                                     eeprom_slot_record_t      *p_record) {
    slot_entry_t      entries[2U] = {0};
    eeprom_slot_ret_t status[2U]  = {
        slot_entry_read(p_store, 0U, &entries[0U]),
        slot_entry_read(p_store, 1U, &entries[1U]),
    };
    if (EEPROM_SLOT_IO == status[0U] || EEPROM_SLOT_IO == status[1U]) {
        return EEPROM_SLOT_IO;
    }
    uint8_t        first    = 0U;
    const uint32_t distance = entries[1U].record.sequence - entries[0U].record.sequence;
    if (EEPROM_SLOT_OK == status[1U] &&
        (EEPROM_SLOT_OK != status[0U] || (0U != distance && distance < 0x80000000U))) {
        first = 1U;
    }
    for (uint8_t count = 0U; count < 2U; count++) {
        const uint8_t index = first ^ count;
        if (EEPROM_SLOT_OK == status[index]) {
            status[index] = slot_body_check(p_store, &entries[index], p_data, capacity);
            if (EEPROM_SLOT_OK == status[index]) {
                if (NULL != p_data && capacity < entries[index].record.size) {
                    return EEPROM_SLOT_PARAM;
                }
                *p_record = entries[index].record;
                return EEPROM_SLOT_OK;
            }
            if (EEPROM_SLOT_IO == status[index]) {
                return EEPROM_SLOT_IO;
            }
        }
    }
    return (EEPROM_SLOT_EMPTY == status[0U] && EEPROM_SLOT_EMPTY == status[1U])
               ? EEPROM_SLOT_EMPTY
               : EEPROM_SLOT_CORRUPT;
}

/* exported functions ---------------------------------------------------------------------------*/
eeprom_slot_ret_t eeprom_slot_load(const eeprom_slot_store_t *p_store,
                                   uint8_t                   *p_data,
                                   uint16_t                   capacity,
                                   eeprom_slot_record_t      *p_record) {
    if (0U == slot_store_valid(p_store) || NULL == p_data || 0U == capacity || NULL == p_record) {
        return EEPROM_SLOT_PARAM;
    }
    return slot_select(p_store, p_data, capacity, p_record);
}

eeprom_slot_ret_t
eeprom_slot_begin(const eeprom_slot_store_t *p_store, uint16_t size, eeprom_slot_write_t *p_write) {
    if (0U == slot_store_valid(p_store) || NULL == p_store->pf_wait_ready || NULL == p_write ||
        0U == size || size > EEPROM_SLOT_DATA_MAX) {
        return EEPROM_SLOT_PARAM;
    }
    *p_write                         = (eeprom_slot_write_t){0};
    eeprom_slot_record_t    previous = {0};
    const eeprom_slot_ret_t ret      = slot_select(p_store, NULL, 0U, &previous);
    if (EEPROM_SLOT_OK != ret && EEPROM_SLOT_EMPTY != ret && EEPROM_SLOT_CORRUPT != ret) {
        return ret;
    }

    const eeprom_slot_record_t next = {
        .sequence = (EEPROM_SLOT_OK == ret) ? previous.sequence + 1U : 1U,
        .size     = size,
        .slot     = (EEPROM_SLOT_OK == ret) ? previous.slot ^ 1U : 0U,
    };
    /* Invalidate and verify before touching the old payload in the target slot. */
    const eeprom_slot_ret_t invalidate = slot_marker_set(p_store, slot_address(p_store, next.slot),
                                                         s_invalid);
    if (EEPROM_SLOT_OK != invalidate) {
        return invalidate;
    }
    uint8_t meta[SLOT_META_BYTES] = {0};
    slot_meta_encode(meta, &next);
    p_write->store    = *p_store;
    p_write->record   = next;
    p_write->data_crc = slot_crc_update(SLOT_CRC_SEED, meta, SLOT_CRC_OFFSET);
    p_write->active   = 1U;
    return EEPROM_SLOT_OK;
}

eeprom_slot_ret_t
eeprom_slot_append(eeprom_slot_write_t *p_write, const uint8_t *p_data, uint16_t size) {
    if (NULL == p_write || 0U == p_write->active || NULL == p_data || 0U == size ||
        size > (p_write->record.size - p_write->written)) {
        return EEPROM_SLOT_PARAM;
    }
    const uint16_t address = slot_address(&p_write->store, p_write->record.slot) + SLOT_BODY_OFFSET;
    const eeprom_slot_ret_t ret = slot_write(&p_write->store, address + p_write->written, p_data,
                                             size);
    if (EEPROM_SLOT_OK != ret) {
        p_write->active = 0U;
        return ret;
    }
    p_write->data_crc = slot_crc_update(p_write->data_crc, p_data, size);
    p_write->written += size;
    return EEPROM_SLOT_OK;
}

eeprom_slot_ret_t eeprom_slot_commit(eeprom_slot_write_t *p_write) {
    if (NULL == p_write || 0U == p_write->active || p_write->written != p_write->record.size) {
        return EEPROM_SLOT_PARAM;
    }
    p_write->active    = 0U;
    slot_entry_t entry = {.record = p_write->record, .crc = p_write->data_crc ^ SLOT_CRC_SEED};
    slot_meta_encode(entry.meta, &entry.record);
    slot_store_le32(&entry.meta[SLOT_CRC_OFFSET], entry.crc);

    const uint16_t    address = slot_address(&p_write->store, entry.record.slot);
    eeprom_slot_ret_t ret     = slot_write(&p_write->store, address + SLOT_META_OFFSET, entry.meta,
                                           sizeof(entry.meta));
    if (EEPROM_SLOT_OK == ret) {
        uint8_t readback[SLOT_META_BYTES] = {0};
        ret = slot_read(address + SLOT_META_OFFSET, readback, sizeof(readback));
        if (EEPROM_SLOT_OK == ret && 0 != memcmp(readback, entry.meta, sizeof(readback))) {
            ret = EEPROM_SLOT_CORRUPT;
        }
    }
    if (EEPROM_SLOT_OK == ret) {
        ret = slot_body_check(&p_write->store, &entry, NULL, 0U);
    }
    return (EEPROM_SLOT_OK == ret) ? slot_marker_set(&p_write->store, address, s_commit) : ret;
}

/* end of file ----------------------------------------------------------------------------------*/
