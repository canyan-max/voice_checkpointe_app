/**
 ******************************************************************************
 *@file               :   audio_volume_service.c
 *@brief              :   Apply and verify logical audio volume changes.
 *@version            :   V1.0
 ******************************************************************************
 */

#include <stddef.h>
#include <string.h>
#include "audio_volume_service.h"
#include "bsp_audio_volume.h"

_Static_assert(AUDIO_VOLUME_SERVICE_LEVEL_MIN == BSP_AUDIO_VOLUME_LEVEL_MIN,
               "Audio volume minimum mismatch");
_Static_assert(AUDIO_VOLUME_SERVICE_LEVEL_MAX == BSP_AUDIO_VOLUME_LEVEL_MAX,
               "Audio volume maximum mismatch");

platform_err_t audio_volume_service_init(audio_volume_service_t *p_service, uint32_t timeout_ms) {
    platform_err_t ret;
    uint8_t        level = AUDIO_VOLUME_SERVICE_LEVEL_DEFAULT;

    if ((NULL == p_service) || (0U == timeout_ms)) {
        return PLATFORM_ERR_PARAM;
    }

    p_service->level          = AUDIO_VOLUME_SERVICE_LEVEL_DEFAULT;
    p_service->is_initialized = 0U;
    ret                       = bsp_audio_volume_init(timeout_ms);
    if (PLATFORM_ERR_OK == ret) {
        ret = bsp_audio_volume_level_get(&level, timeout_ms);
    }
    if (PLATFORM_ERR_OK == ret) {
        p_service->level          = level;
        p_service->is_initialized = 1U;
    }
    return ret;
}

platform_err_t audio_volume_service_step(audio_volume_service_t *p_service,
                                         int8_t                  step,
                                         uint32_t                timeout_ms,
                                         uint8_t                *p_level) {
    platform_err_t ret;
    int16_t        requested_level;

    if ((NULL == p_service) || (NULL == p_level) || (0 == step) || (0U == timeout_ms)) {
        return PLATFORM_ERR_PARAM;
    }
    if (0U == p_service->is_initialized) {
        return PLATFORM_ERR_HW;
    }

    requested_level = (int16_t)p_service->level + step;
    if (requested_level < (int16_t)AUDIO_VOLUME_SERVICE_LEVEL_MIN) {
        requested_level = (int16_t)AUDIO_VOLUME_SERVICE_LEVEL_MIN;
    } else if (requested_level > (int16_t)AUDIO_VOLUME_SERVICE_LEVEL_MAX) {
        requested_level = (int16_t)AUDIO_VOLUME_SERVICE_LEVEL_MAX;
    }

    ret = audio_volume_service_level_set(p_service, (uint8_t)requested_level, timeout_ms);
    if (PLATFORM_ERR_OK == ret) {
        *p_level = p_service->level;
    }
    return ret;
}

platform_err_t audio_volume_service_level_set(audio_volume_service_t *p_service,
                                              uint8_t                 level,
                                              uint32_t                timeout_ms) {
    if ((NULL == p_service) || (level > AUDIO_VOLUME_SERVICE_LEVEL_MAX) || (0U == timeout_ms)) {
        return PLATFORM_ERR_PARAM;
    }
    if (0U == p_service->is_initialized) {
        return PLATFORM_ERR_HW;
    }
    if (level == p_service->level) {
        return PLATFORM_ERR_OK;
    }

    uint8_t        readback = 0U;
    platform_err_t ret      = bsp_audio_volume_level_set(level, timeout_ms);
    if (PLATFORM_ERR_OK == ret) {
        ret = bsp_audio_volume_level_get(&readback, timeout_ms);
    }
    if ((PLATFORM_ERR_OK == ret) && (readback != level)) {
        ret = PLATFORM_ERR_HW;
    }
    if (PLATFORM_ERR_OK == ret) {
        p_service->level = readback;
    } else {
        p_service->is_initialized = 0U;
    }
    return ret;
}

platform_err_t audio_volume_service_level_get(const audio_volume_service_t *p_service,
                                              uint8_t                      *p_level) {
    if ((NULL == p_service) || (NULL == p_level)) {
        return PLATFORM_ERR_PARAM;
    }
    if (0U == p_service->is_initialized) {
        return PLATFORM_ERR_HW;
    }

    *p_level = p_service->level;
    return PLATFORM_ERR_OK;
}

uint16_t audio_volume_service_prompt_gbk(uint8_t level, uint8_t *p_text, uint16_t capacity) {
    static const uint8_t s_prefix[]     = {0xD2U, 0xF4U, 0xC1U, 0xBFU}; /* 音量 */
    static const uint8_t s_digits[][2U] = {
        {0xC1U, 0xE3U}, {0xD2U, 0xBBU}, {0xB6U, 0xFEU}, {0xC8U, 0xFDU}, {0xCBU, 0xC4U},
        {0xCEU, 0xE5U}, {0xC1U, 0xF9U}, {0xC6U, 0xDFU}, {0xB0U, 0xCBU}, {0xBEU, 0xC5U},
    };
    if (NULL == p_text || level > AUDIO_VOLUME_SERVICE_LEVEL_MAX ||
        capacity < AUDIO_VOLUME_SERVICE_PROMPT_MAX_BYTES) {
        return 0U;
    }

    memcpy(p_text, s_prefix, sizeof(s_prefix));
    uint16_t      size = sizeof(s_prefix);
    const uint8_t tens = level / 10U;
    const uint8_t ones = level % 10U;
    if (tens > 1U) {
        p_text[size++] = s_digits[tens][0U];
        p_text[size++] = s_digits[tens][1U];
    }
    if (0U != tens) {
        p_text[size++] = 0xCAU; /* 十 */
        p_text[size++] = 0xAEU;
    }
    if ((0U == tens) || (0U != ones)) {
        p_text[size++] = s_digits[ones][0U];
        p_text[size++] = s_digits[ones][1U];
    }
    return size;
}
