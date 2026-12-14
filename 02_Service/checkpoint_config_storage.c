/**
 **************************************************************************************************
 *@file               :   checkpoint_config_storage.c
 *@brief              :   Persist checkpoint settings in EEPROM and decode media imports.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include <string.h>
#include "checkpoint_config_storage.h"

/* define   -------------------------------------------------------------------------------------*/
/* Keep the format byte aligned with the configuration tool and existing EEPROM records. */
#define CONFIG_VERSION       (2U)
#define CONFIG_MAGIC_BYTES   (4U)
#define CONFIG_HEADER_BYTES  (13U)
#define CONFIG_CRC_BYTES     (4U)
#define CONFIG_LENGTH_BYTES  (2U)
#define CONFIG_MIN_BYTES     (CONFIG_HEADER_BYTES + CONFIG_CRC_BYTES + \
                              CHECKPOINT_CONFIG_ITEM_COUNT * 2U * CONFIG_LENGTH_BYTES)
#define CONFIG_MAX_BYTES     (CONFIG_MIN_BYTES + \
                              CHECKPOINT_CONFIG_ITEM_COUNT * \
                              (CHECKPOINT_CONFIG_VOICE_TEXT_MAX_BYTES + \
                               CHECKPOINT_CONFIG_DISPLAY_TEXT_MAX_BYTES))

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/
/* Startup load and runtime saves are serialized; no large RTOS stack buffer. */
_Static_assert(CONFIG_MAX_BYTES == CHECKPOINT_CONFIG_FILE_MAX_BYTES, "Configuration size mismatch");
_Static_assert(CONFIG_MAX_BYTES <= EEPROM_SLOT_DATA_MAX, "Configuration does not fit EEPROM slot");
static uint8_t             s_config_file[CONFIG_MAX_BYTES];
static checkpoint_config_t s_import_config;
static uint8_t             s_import_pending;
static const uint8_t       s_config_magic[CONFIG_MAGIC_BYTES] = {'C', 'P', 'C', 'F'};
/* Distinguish an active EEPROM configuration from the previous shadow copy. */
static const uint8_t s_eeprom_magic[CONFIG_MAGIC_BYTES] = {'C', 'P', 'E', '2'};

/* private  functions  --------------------------------------------------------------------------*/
static uint32_t config_crc(const uint8_t *p_data, uint32_t size) {
    uint32_t crc = 0xFFFFFFFFU;
    for (uint32_t i = 0U; i < size; i++) {
        crc ^= p_data[i];
        for (uint32_t bit = 0U; bit < 8U; bit++) {
            crc = (crc >> 1U) ^ ((0U != (crc & 1U)) ? 0xEDB88320U : 0U);
        }
    }
    return ~crc;
}

static uint8_t config_settings_valid(uint8_t voice_repeat,
                                     uint8_t display_repeat,
                                     uint8_t pir_enabled,
                                     uint8_t pir_item_number) {
    return (voice_repeat <= CHECKPOINT_CONFIG_VOICE_REPEAT_MAX) &&
           (display_repeat <= CHECKPOINT_CONFIG_DISPLAY_REPEAT_MAX) && (pir_enabled <= 1U) &&
           (pir_item_number >= 1U) && (pir_item_number <= CHECKPOINT_CONFIG_ITEM_COUNT);
}

static uint8_t config_outputs_valid(uint8_t led_mode, uint8_t volume, uint8_t features) {
    return (led_mode <= 1U) && (volume <= CHECKPOINT_CONFIG_VOLUME_MAX) &&
           (features <= CHECKPOINT_CONFIG_FEATURE_DEFAULT);
}

static uint32_t config_encode(const checkpoint_config_t *p_config) {
    if (0U == config_settings_valid(p_config->voice_repeat, p_config->display_repeat,
                                    p_config->pir_enabled, p_config->pir_item_number) ||
        (0U ==
         config_outputs_valid(p_config->led_mode, p_config->volume_level, p_config->features))) {
        return 0U;
    }
    memcpy(s_config_file, s_eeprom_magic, CONFIG_MAGIC_BYTES);
    s_config_file[4U]  = CONFIG_VERSION;
    s_config_file[5U]  = p_config->device_id;
    s_config_file[6U]  = p_config->voice_repeat;
    s_config_file[7U]  = p_config->display_repeat;
    s_config_file[8U]  = p_config->pir_enabled;
    s_config_file[9U]  = p_config->pir_item_number;
    s_config_file[10U] = p_config->led_mode;
    s_config_file[11U] = p_config->volume_level;
    s_config_file[12U] = p_config->features;

    uint32_t offset = CONFIG_HEADER_BYTES;
    for (uint32_t i = 0U; i < CHECKPOINT_CONFIG_ITEM_COUNT; i++) {
        const checkpoint_item_config_t *p_item = &p_config->items[i];
        if ((p_item->voice_text_size > CHECKPOINT_CONFIG_VOICE_TEXT_MAX_BYTES) ||
            (p_item->display_text_size > CHECKPOINT_CONFIG_DISPLAY_TEXT_MAX_BYTES)) {
            return 0U;
        }
        const uint8_t *p_text[]  = {p_item->voice_text, p_item->display_text};
        const uint16_t lengths[] = {p_item->voice_text_size, p_item->display_text_size};
        for (uint32_t j = 0U; j < sizeof(lengths) / sizeof(lengths[0U]); j++) {
            const uint16_t length   = lengths[j];
            s_config_file[offset++] = (uint8_t)length;
            s_config_file[offset++] = (uint8_t)(length >> 8U);
            memcpy(&s_config_file[offset], p_text[j], length);
            offset += length;
        }
    }
    const uint32_t crc = config_crc(s_config_file, offset);
    for (uint32_t i = 0U; i < CONFIG_CRC_BYTES; i++) {
        s_config_file[offset++] = (uint8_t)(crc >> (8U * i));
    }
    return offset;
}

static uint8_t config_decode(checkpoint_config_t *p_config,
                             const uint8_t       *p_data,
                             uint32_t             size,
                             const uint8_t       *p_magic) {
    if ((size < CONFIG_MIN_BYTES) || (size > CONFIG_MAX_BYTES) ||
        (0 != memcmp(p_data, p_magic, CONFIG_MAGIC_BYTES)) || (CONFIG_VERSION != p_data[4U]) ||
        (0U == config_settings_valid(p_data[6U], p_data[7U], p_data[8U], p_data[9U])) ||
        (0U == config_outputs_valid(p_data[10U], p_data[11U], p_data[12U]))) {
        return 0U;
    }
    const uint32_t end          = size - CONFIG_CRC_BYTES;
    uint32_t       expected_crc = 0U;
    for (uint32_t i = 0U; i < CONFIG_CRC_BYTES; i++) {
        expected_crc |= (uint32_t)p_data[end + i] << (8U * i);
    }
    if (expected_crc != config_crc(p_data, end)) {
        return 0U;
    }

    uint32_t       offset                                    = CONFIG_HEADER_BYTES;
    uint16_t       lengths[CHECKPOINT_CONFIG_ITEM_COUNT][2U] = {0};
    uint32_t       offsets[CHECKPOINT_CONFIG_ITEM_COUNT][2U] = {0};
    const uint16_t limits[] = {CHECKPOINT_CONFIG_VOICE_TEXT_MAX_BYTES,
                               CHECKPOINT_CONFIG_DISPLAY_TEXT_MAX_BYTES};
    for (uint32_t i = 0U; i < CHECKPOINT_CONFIG_ITEM_COUNT; i++) {
        for (uint32_t j = 0U; j < sizeof(limits) / sizeof(limits[0U]); j++) {
            if (CONFIG_LENGTH_BYTES > (end - offset)) {
                return 0U;
            }
            const uint16_t length = (uint16_t)((uint16_t)p_data[offset] |
                                               ((uint16_t)p_data[offset + 1U] << 8U));
            offset += CONFIG_LENGTH_BYTES;
            if ((length > limits[j]) || (length > (end - offset))) {
                return 0U;
            }
            lengths[i][j] = length;
            offsets[i][j] = offset;
            offset += length;
        }
    }
    if (end != offset) {
        return 0U;
    }

    /* Only apply after every field has passed validation. */
    p_config->device_id       = p_data[5U];
    p_config->voice_repeat    = p_data[6U];
    p_config->display_repeat  = p_data[7U];
    p_config->pir_enabled     = p_data[8U];
    p_config->pir_item_number = p_data[9U];
    p_config->led_mode        = p_data[10U];
    p_config->volume_level    = p_data[11U];
    p_config->features        = p_data[12U];
    for (uint32_t i = 0U; i < CHECKPOINT_CONFIG_ITEM_COUNT; i++) {
        checkpoint_item_config_t *p_item = &p_config->items[i];
        p_item->voice_text_size          = lengths[i][0U];
        p_item->display_text_size        = lengths[i][1U];
        memcpy(p_item->voice_text, &p_data[offsets[i][0U]], p_item->voice_text_size);
        memcpy(p_item->display_text, &p_data[offsets[i][1U]], p_item->display_text_size);
    }
    return 1U;
}

static eeprom_slot_ret_t config_save(const eeprom_slot_store_t *p_store,
                                     const checkpoint_config_t *p_config) {
    const uint32_t size = config_encode(p_config);
    if (0U == size) {
        return EEPROM_SLOT_PARAM;
    }
    eeprom_slot_write_t write = {0};
    eeprom_slot_ret_t   ret   = eeprom_slot_begin(p_store, (uint16_t)size, &write);
    if (EEPROM_SLOT_OK == ret) {
        ret = eeprom_slot_append(&write, s_config_file, (uint16_t)size);
    }
    return (EEPROM_SLOT_OK == ret) ? eeprom_slot_commit(&write) : ret;
}

/* exported functions ---------------------------------------------------------------------------*/
eeprom_slot_ret_t checkpoint_config_storage_load(const eeprom_slot_store_t *p_store,
                                                 checkpoint_config_t       *p_config,
                                                 eeprom_slot_record_t      *p_record) {
    if (NULL == p_config || NULL == p_record) {
        return EEPROM_SLOT_PARAM;
    }
    const eeprom_slot_ret_t ret = eeprom_slot_load(p_store, s_config_file, sizeof(s_config_file),
                                                   p_record);
    if (EEPROM_SLOT_OK != ret) {
        return ret;
    }
    /* Ignore the test snapshot and allow the first active configuration to be saved. */
    if (p_record->size >= CONFIG_MAGIC_BYTES &&
        0 == memcmp(s_config_file, s_config_magic, CONFIG_MAGIC_BYTES)) {
        return EEPROM_SLOT_EMPTY;
    }
    return (0U != config_decode(p_config, s_config_file, p_record->size, s_eeprom_magic))
               ? EEPROM_SLOT_OK
               : EEPROM_SLOT_CORRUPT;
}

eeprom_slot_ret_t checkpoint_config_storage_save(const eeprom_slot_store_t *p_store,
                                                 const checkpoint_config_t *p_config,
                                                 uint8_t                   *p_saved) {
    if (NULL == p_config || NULL == p_saved) {
        return EEPROM_SLOT_PARAM;
    }
    *p_saved = 0U;
    if (0U != s_import_pending) {
        return EEPROM_SLOT_OK;
    }
    const eeprom_slot_ret_t ret = config_save(p_store, p_config);
    *p_saved                    = (EEPROM_SLOT_OK == ret) ? 1U : 0U;
    return ret;
}

eeprom_slot_ret_t checkpoint_config_storage_import(const eeprom_slot_store_t *p_store,
                                                   const uint8_t             *p_data,
                                                   uint32_t                   size) {
    if (NULL == p_data) {
        return EEPROM_SLOT_PARAM;
    }
    eeprom_slot_record_t    record = {0};
    const eeprom_slot_ret_t ret    = checkpoint_config_storage_load(p_store, &s_import_config,
                                                                    &record);
    if (EEPROM_SLOT_OK != ret && EEPROM_SLOT_EMPTY != ret) {
        return ret;
    }

    const uint8_t saved_id = s_import_config.device_id;
    if (0U == config_decode(&s_import_config, p_data, size, s_config_magic)) {
        return EEPROM_SLOT_CORRUPT;
    }
    if (EEPROM_SLOT_OK == ret) {
        s_import_config.device_id = saved_id;
    }
    const eeprom_slot_ret_t save_ret = config_save(p_store, &s_import_config);
    if (EEPROM_SLOT_OK == save_ret) {
        s_import_pending = 1U;
    }
    return save_ret;
}

/* end of file ----------------------------------------------------------------------------------*/
