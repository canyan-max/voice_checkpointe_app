/**
 ******************************************************************************
 *@file               :   audio_volume_service.h
 *@brief              :   Manage the 32 audio volume levels (0..31).
 *@version            :   V1.0
 ******************************************************************************
 */
#ifndef AUDIO_VOLUME_SERVICE_H
#define AUDIO_VOLUME_SERVICE_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include "plat_error.h"

#define AUDIO_VOLUME_SERVICE_LEVEL_MIN     (0U)
#define AUDIO_VOLUME_SERVICE_LEVEL_MAX     (31U)
#define AUDIO_VOLUME_SERVICE_LEVEL_DEFAULT AUDIO_VOLUME_SERVICE_LEVEL_MIN
#define AUDIO_VOLUME_SERVICE_PROMPT_MAX_BYTES (10U)

typedef struct AUDIO_VOLUME_SERVICE_T {
    uint8_t level;
    uint8_t is_initialized;
} audio_volume_service_t;

platform_err_t audio_volume_service_init(audio_volume_service_t *p_service, uint32_t timeout_ms);

platform_err_t audio_volume_service_step(audio_volume_service_t *p_service,
                                         int8_t                  step,
                                         uint32_t                timeout_ms,
                                         uint8_t                *p_level);

platform_err_t audio_volume_service_level_set(audio_volume_service_t *p_service,
                                              uint8_t                 level,
                                              uint32_t                timeout_ms);
platform_err_t audio_volume_service_level_get(const audio_volume_service_t *p_service,
                                              uint8_t                      *p_level);

/* Format the Chinese volume prompt in GBK. Returns the byte count, or 0 on failure. */
uint16_t audio_volume_service_prompt_gbk(uint8_t level, uint8_t *p_text, uint16_t capacity);

#ifdef __cplusplus
}
#endif

#endif /* AUDIO_VOLUME_SERVICE_H */
