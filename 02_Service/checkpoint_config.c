/**
 **************************************************************************************************
 *@file               :   checkpoint_config.c
 *@brief              :   Validate and update checkpoint configuration data.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include <string.h>
#include "checkpoint_config.h"
/* define   -------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/

/* private  functions  --------------------------------------------------------------------------*/
static uint8_t checkpoint_config_item_valid(uint8_t item_number) {
    return (0U != item_number) && (item_number <= CHECKPOINT_CONFIG_ITEM_COUNT);
}

/* exported functions ---------------------------------------------------------------------------*/
uint8_t checkpoint_config_device_id_valid(uint8_t device_id) {
    return (uint8_t)(0x01U != device_id && 0x08U != device_id && 0xFFU != device_id);
}

void checkpoint_config_defaults(checkpoint_config_t *p_config, uint8_t device_id) {
    if (NULL == p_config) {
        return;
    }
    memset(p_config, 0, sizeof(*p_config));
    p_config->device_id       = device_id;
    p_config->voice_repeat    = CHECKPOINT_CONFIG_VOICE_REPEAT_DEFAULT;
    p_config->display_repeat  = CHECKPOINT_CONFIG_DISPLAY_REPEAT_DEFAULT;
    p_config->pir_enabled     = CHECKPOINT_CONFIG_PIR_ENABLED_DEFAULT;
    p_config->pir_item_number = CHECKPOINT_CONFIG_PIR_ITEM_DEFAULT;
    p_config->led_mode        = CHECKPOINT_CONFIG_LED_MODE_DEFAULT;
    p_config->volume_level    = CHECKPOINT_CONFIG_VOLUME_DEFAULT;
    p_config->features        = CHECKPOINT_CONFIG_FEATURE_DEFAULT;
}

platform_err_t checkpoint_config_voice_set(checkpoint_config_t *p_config,
                                           uint8_t              item_number,
                                           const uint8_t       *p_text,
                                           uint16_t             text_size) {
    if ((NULL == p_config) || (0U == checkpoint_config_item_valid(item_number)) ||
        (text_size > CHECKPOINT_CONFIG_VOICE_TEXT_MAX_BYTES) ||
        ((0U != text_size) && (NULL == p_text))) {
        return PLATFORM_ERR_PARAM;
    }

    checkpoint_item_config_t *p_item = &p_config->items[item_number - 1U];
    if (0U != text_size) {
        memmove(p_item->voice_text, p_text, text_size);
    }
    p_item->voice_text_size = text_size;
    return PLATFORM_ERR_OK;
}

platform_err_t checkpoint_config_display_set(checkpoint_config_t *p_config,
                                             uint8_t              item_number,
                                             const uint8_t       *p_text,
                                             uint16_t             text_size) {
    if ((NULL == p_config) || (0U == checkpoint_config_item_valid(item_number)) ||
        (text_size > CHECKPOINT_CONFIG_DISPLAY_TEXT_MAX_BYTES) ||
        ((0U != text_size) && (NULL == p_text))) {
        return PLATFORM_ERR_PARAM;
    }

    checkpoint_item_config_t *p_item = &p_config->items[item_number - 1U];
    if (0U != text_size) {
        memmove(p_item->display_text, p_text, text_size);
    }
    p_item->display_text_size = text_size;
    return PLATFORM_ERR_OK;
}

const checkpoint_item_config_t *checkpoint_config_item_get(const checkpoint_config_t *p_config,
                                                           uint8_t                    item_number) {
    if ((NULL == p_config) || (0U == checkpoint_config_item_valid(item_number))) {
        return NULL;
    }
    return &p_config->items[item_number - 1U];
}

platform_err_t checkpoint_config_voice_item_get(const checkpoint_config_t *p_config,
                                                uint8_t                    item_number,
                                                checkpoint_voice_item_t   *p_voice_item) {
    if ((NULL == p_config) || (NULL == p_voice_item)) {
        return PLATFORM_ERR_PARAM;
    }
    const checkpoint_item_config_t *p_item = checkpoint_config_item_get(p_config, item_number);
    if ((NULL == p_item) || (0U == p_item->voice_text_size)) {
        return PLATFORM_ERR_PARAM;
    }
    *p_voice_item = (checkpoint_voice_item_t){
        .p_voice_text      = p_item->voice_text,
        .p_display_text    = p_item->display_text,
        .voice_text_size   = p_item->voice_text_size,
        .display_text_size = p_item->display_text_size,
        .voice_repeat      = p_config->voice_repeat,
        .display_cycles    = (0U == p_config->display_repeat) ? 1U : p_config->display_repeat,
    };
    return PLATFORM_ERR_OK;
}

platform_err_t checkpoint_config_voice_repeat_set(checkpoint_config_t *p_config,
                                                  uint8_t              repeat_count) {
    if ((NULL == p_config) || (repeat_count > CHECKPOINT_CONFIG_VOICE_REPEAT_MAX)) {
        return PLATFORM_ERR_PARAM;
    }
    p_config->voice_repeat = repeat_count;
    return PLATFORM_ERR_OK;
}

platform_err_t checkpoint_config_display_repeat_set(checkpoint_config_t *p_config,
                                                    uint8_t              repeat_count) {
    if ((NULL == p_config) || (repeat_count > CHECKPOINT_CONFIG_DISPLAY_REPEAT_MAX)) {
        return PLATFORM_ERR_PARAM;
    }
    p_config->display_repeat = repeat_count;
    return PLATFORM_ERR_OK;
}

platform_err_t checkpoint_config_pir_enable_set(checkpoint_config_t *p_config, uint8_t enabled) {
    if ((NULL == p_config) || (enabled > 1U)) {
        return PLATFORM_ERR_PARAM;
    }
    p_config->pir_enabled = enabled;
    return PLATFORM_ERR_OK;
}

platform_err_t checkpoint_config_pir_item_set(checkpoint_config_t *p_config, uint8_t item_number) {
    if ((NULL == p_config) || (0U == checkpoint_config_item_valid(item_number))) {
        return PLATFORM_ERR_PARAM;
    }
    p_config->pir_item_number = item_number;
    return PLATFORM_ERR_OK;
}

platform_err_t checkpoint_config_led_mode_set(checkpoint_config_t *p_config, uint8_t mode) {
    if ((NULL == p_config) || (mode > 1U)) {
        return PLATFORM_ERR_PARAM;
    }
    p_config->led_mode = mode;
    return PLATFORM_ERR_OK;
}

platform_err_t checkpoint_config_features_set(checkpoint_config_t *p_config, uint8_t features) {
    if ((NULL == p_config) || (features > 0x0FU)) {
        return PLATFORM_ERR_PARAM;
    }
    /* Accept the reserved bit in the input; do not store or apply it. */
    p_config->features = (uint8_t)(features & CHECKPOINT_CONFIG_FEATURE_DEFAULT);
    return PLATFORM_ERR_OK;
}

/* end of file ----------------------------------------------------------------------------------*/
