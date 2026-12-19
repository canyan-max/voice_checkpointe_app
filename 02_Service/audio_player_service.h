/**
 ******************************************************************************
 *@file               :   audio_player_service.h
 *@brief              :   Own the common audio output state and PCM DMA buffer.
 *@version            :   V1.0
 ******************************************************************************
 */
#ifndef AUDIO_PLAYER_SERVICE_H
#define AUDIO_PLAYER_SERVICE_H

#ifdef __cplusplus
extern "C"
{
#endif

#include <stdint.h>
#include "audio_pcm_block.h"
#include "bsp_audio_output.h"
#include "bsp_voice_synthesis.h"
#include "plat_error.h"

#define AUDIO_PLAYER_DMA_HALF_FRAMES    AUDIO_PCM_MAX_FRAMES_PER_BLOCK
#define AUDIO_PLAYER_DMA_HALF_SAMPLES   \
    (AUDIO_PLAYER_DMA_HALF_FRAMES * AUDIO_PCM_CHANNEL_COUNT)
#define AUDIO_PLAYER_DMA_SAMPLE_COUNT   (AUDIO_PLAYER_DMA_HALF_SAMPLES * 2U)
#define AUDIO_PLAYER_VOICE_REPEAT_MAX   (16U)

typedef enum AUDIO_PLAYER_SERVICE_STATE_T
{
    AUDIO_PLAYER_SERVICE_STATE_IDLE = 0U,
    AUDIO_PLAYER_SERVICE_STATE_PREPARING,
    AUDIO_PLAYER_SERVICE_STATE_PLAYING_CS4344,
    AUDIO_PLAYER_SERVICE_STATE_PLAYING_VOICE_SYNTHESIS,
    AUDIO_PLAYER_SERVICE_STATE_EMERGENCY,
    AUDIO_PLAYER_SERVICE_STATE_ERROR
} audio_player_service_state_t;

typedef enum AUDIO_PLAYER_VOICE_PHASE_T {
    AUDIO_PLAYER_VOICE_WAIT_CONFIRM = 0U,
    AUDIO_PLAYER_VOICE_WAIT_END,
    AUDIO_PLAYER_VOICE_HANDOFF_WAIT_BUSY,
    AUDIO_PLAYER_VOICE_HANDOFF_WAIT_IDLE,
    AUDIO_PLAYER_VOICE_ROUND_GAP,
} audio_player_voice_phase_t;

typedef enum AUDIO_PLAYER_VOICE_EVENT_T {
    AUDIO_PLAYER_VOICE_EVENT_NONE        = 0U,
    AUDIO_PLAYER_VOICE_EVENT_ACCEPTED    = (1U << 0U),
    AUDIO_PLAYER_VOICE_EVENT_SPEAKING    = (1U << 1U),
    AUDIO_PLAYER_VOICE_EVENT_COMPLETED   = (1U << 2U),
    AUDIO_PLAYER_VOICE_EVENT_REJECTED    = (1U << 3U),
    AUDIO_PLAYER_VOICE_EVENT_INTERRUPTED = (1U << 4U),
} audio_player_voice_event_t;

/* phase_started_ms is shared by all phases in one round, until the gap. */
typedef struct AUDIO_PLAYER_VOICE_SESSION_T {
    const uint8_t                 *p_text;
    bsp_voice_synthesis_encoding_t encoding;
    audio_player_voice_phase_t     phase;
    uint32_t                       phase_started_ms;
    uint32_t                       send_timeout_ms;
    uint16_t                       text_size;
    uint8_t                        remaining;
} audio_player_voice_session_t;

typedef struct AUDIO_PLAYER_SERVICE_T {
    audio_player_service_state_t state;
    uint32_t session_id;
    uint32_t                     sample_rate_hz;
    uint32_t                     underrun_count;
    uint16_t                     dma_half_frames;
    uint8_t                      half_has_audio[2];
    uint8_t voice_ready;
    uint8_t voice_probe_sent;
    uint8_t voice_handoff_pending;
    uint8_t speaker_disabled; /* Normal playback only; emergency has its own path. */
    audio_player_voice_session_t voice;
    uint16_t dma_samples[AUDIO_PLAYER_DMA_SAMPLE_COUNT];
} audio_player_service_t;

platform_err_t audio_player_service_init(audio_player_service_t              *p_service,
                                         bsp_audio_output_cb_t                output_callback,
                                         const bsp_voice_synthesis_tx_sync_t *p_voice_tx_sync);

platform_err_t audio_player_service_prepare(
    audio_player_service_t *p_service,
    uint32_t                session_id);

platform_err_t audio_player_service_start(
    audio_player_service_t   *p_service,
    const audio_pcm_block_t  *p_first_block,
    const audio_pcm_block_t  *p_second_block);

platform_err_t audio_player_service_unmute(
    audio_player_service_t *p_service);

/* Poll readiness while idle. BUSY means no qualifying reply yet.
 * A nonzero probe_timeout_ms permits one status request on this call. */
platform_err_t audio_player_service_voice_ready_poll(audio_player_service_t *p_service,
                                                     uint32_t probe_timeout_ms);

/* After stopping TTS, wait the command gap before polling for hardware idle. */
uint8_t        audio_player_service_voice_handoff_required(const audio_player_service_t *p_service);
platform_err_t audio_player_service_voice_handoff_poll(audio_player_service_t *p_service);

/* Text remains owned by the caller until the whole request ends. */
platform_err_t audio_player_service_voice_synthesis_start(
    audio_player_service_t        *p_service,
    bsp_voice_synthesis_encoding_t encoding,
    const uint8_t                 *p_text,
    uint16_t                       text_size,
    uint8_t                        repeat_count,
    uint32_t                       now_ms,
    uint32_t                       timeout_ms);

/* Reports playback events, which may be combined in one poll.
 * COMPLETED means the whole request ended. REJECTED means the request was
 * declined and cleanup succeeded. Other failures return an error, with
 * INTERRUPTED set if playback was reset. */
platform_err_t audio_player_service_voice_synthesis_process(audio_player_service_t     *p_service,
                                                            uint32_t                    now_ms,
                                                            audio_player_voice_event_t *p_event);

platform_err_t audio_player_service_refill(
    audio_player_service_t  *p_service,
    bsp_audio_output_event_t output_event,
    const audio_pcm_block_t  *p_block,
    uint8_t                   count_underrun);

platform_err_t audio_player_service_stop(audio_player_service_t *p_service);

platform_err_t audio_player_service_emergency_set(
    audio_player_service_t *p_service,
    uint8_t                 is_active);

audio_player_service_state_t audio_player_service_state_get(
    const audio_player_service_t *p_service);

uint8_t audio_player_service_has_pending_audio(
    const audio_player_service_t *p_service);

#ifdef __cplusplus
}
#endif

#endif /* AUDIO_PLAYER_SERVICE_H */
