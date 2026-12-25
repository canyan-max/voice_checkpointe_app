/**
 ******************************************************************************
 *@file               :   audio_playback_app.h
 *@brief              :   Connect the audio services to FreeRTOS tasks.
 *@version            :   V1.0
 ******************************************************************************
 */
#ifndef AUDIO_PLAYBACK_APP_H
#define AUDIO_PLAYBACK_APP_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include "audio_data_source.h"
#include "bsp_voice_synthesis.h"
#include "plat_error.h"
#include "qspi_access_port.h"

#define AUDIO_PLAYBACK_APP_VOICE_TEXT_MAX_BYTES  512U
#define AUDIO_PLAYBACK_APP_CAPTION_MAX_BYTES     (400U)

/* Optional callback runs in the player task; keep it nonblocking.
 * OK indicates the final speech completed; an error indicates it did not. */
typedef void (*audio_playback_voice_complete_t)(platform_err_t result);

/* Trigger source, independent of the media and the communication transport.
 * LOCAL keeps the existing busy behavior for prompts and board tests.
 * Emergency takeover uses audio_playback_app_emergency_set(). */
typedef enum AUDIO_PLAYBACK_ORIGIN_T {
    AUDIO_PLAYBACK_ORIGIN_LOCAL = 0U,
    AUDIO_PLAYBACK_ORIGIN_COMM,
    AUDIO_PLAYBACK_ORIGIN_PIR,
    AUDIO_PLAYBACK_ORIGIN_RTC,
    AUDIO_PLAYBACK_ORIGIN_MEDIA, /* Prompts for import and firmware upgrade. */
    AUDIO_PLAYBACK_ORIGIN_NUM,
} audio_playback_origin_t;

typedef enum AUDIO_PLAYBACK_MODE_T {
    AUDIO_PLAYBACK_MODE_NONE = 0U,
    AUDIO_PLAYBACK_MODE_SINGLE,
    AUDIO_PLAYBACK_MODE_LOOP,
    AUDIO_PLAYBACK_MODE_SEQUENCE,
} audio_playback_mode_t;

/* State of the audio path. Captions and voice LEDs may outlast an audio session. */
typedef enum AUDIO_PLAYBACK_STATE_T {
    AUDIO_PLAYBACK_IDLE = 0U,
    AUDIO_PLAYBACK_PREPARING,
    AUDIO_PLAYBACK_PLAYING,
    AUDIO_PLAYBACK_STOPPING,
    AUDIO_PLAYBACK_UNAVAILABLE,
} audio_playback_state_t;

typedef struct AUDIO_PLAYBACK_STATUS_T {
    uint32_t track_id;
    audio_playback_mode_t mode;
    audio_playback_state_t state;
} audio_playback_status_t;

typedef struct AUDIO_PLAYBACK_VOICE_REQUEST_T {
    bsp_voice_synthesis_encoding_t  encoding;
    const uint8_t                  *p_text;
    uint16_t                        text_size;
    uint8_t                         repeat_count;
    const uint8_t                  *p_caption_gbk;
    uint16_t                        caption_size;
    uint8_t                         caption_cycles; /* Zero follows audio end. */
    uint8_t                         voice_only;     /* Local feedback without captions or LEDs. */
    audio_playback_voice_complete_t pf_complete;
    audio_playback_origin_t         origin;
} audio_playback_voice_request_t;

/* NULL disables QSPI playback. A supplied interface must outlive the audio tasks. */
platform_err_t audio_playback_app_init(const qspi_access_t *p_storage_access);
platform_err_t audio_playback_app_play(const audio_data_source_t *p_source);
/* COMM keeps the latest TTS/MP3 request. RTC accepts QSPI single play while idle.
 * OK means submitted, not started. */
platform_err_t          audio_playback_app_play_control(audio_playback_mode_t   mode,
                                                        uint32_t                track_id,
                                                        audio_playback_origin_t origin);
audio_playback_status_t audio_playback_app_status_get(void);
/* Built-in SD source: BUSY until card presence is confirmed, HW when absent.
 * OK means request enqueued; presence is checked again before startup. */
platform_err_t audio_playback_app_play_default(void);
/* Copies voice and caption text before returning. Zero caption size uses the
 * voice text as caption. 0 or 1 plays once; 2 to 16 repeats as requested.
 * COMM replaces the pending COMM request and must leave pf_complete NULL.
 * OK means submitted; the player task can still reject a busy or failed start. */
platform_err_t audio_playback_app_voice_request(const audio_playback_voice_request_t *p_request);
platform_err_t audio_playback_app_voice_speak(bsp_voice_synthesis_encoding_t encoding,
                                              const uint8_t                 *p_text,
                                              uint16_t                       text_size);
/* Queue a stop for normal playback and discard its pending restart or replacement. */
platform_err_t audio_playback_app_stop(void);
/* The board media flow owns this window. Stops normal playback asynchronously;
 * ready means the player has handled the stop and the decoder has released its source. */
uint8_t audio_playback_app_media_begin(void);
uint8_t audio_playback_app_media_ready(void);
void    audio_playback_app_media_end(void);
/* Reserve against local media selection; OTA allows normal playback. */
uint8_t audio_playback_app_remote_media_try_begin(void);
/* Also reserve the stored audio stream; never interrupt an existing QSPI track. */
uint8_t audio_playback_app_qspi_edit_try_begin(void);
/* Release either remote reservation. */
void    audio_playback_app_remote_media_end(void);
/* With the QSPI lock held, consume at most one sector grant from fresh buffered PCM. */
uint8_t        audio_playback_app_qspi_erase_allowed(void);
platform_err_t audio_playback_app_emergency_set(uint8_t is_active);
/* Normal playback samples these settings when it starts. */
void    audio_playback_app_outputs_set(uint8_t features, uint8_t led_mode);
uint8_t audio_playback_app_is_playing(void);

#ifdef __cplusplus
}
#endif

#endif /* AUDIO_PLAYBACK_APP_H */
