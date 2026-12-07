/**
 **************************************************************************************************
 *@file               :   audio_import_app.h
 *@brief              :   Import numbered MP3 assets into persistent storage.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef AUDIO_IMPORT_APP_H
#define AUDIO_IMPORT_APP_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ---------------------------------------------------------------------------------------*/

#define AUDIO_LIBRARY_DIRECTORY "/audio"
#define AUDIO_LIBRARY_TRACK_PATH_FORMAT AUDIO_LIBRARY_DIRECTORY "/%lu.mp3"
#define AUDIO_LIBRARY_TRACK_PATH_CAPACITY (sizeof(AUDIO_LIBRARY_DIRECTORY "/4294967295.mp3"))

/* typedef --------------------------------------------------------------------------------------*/

typedef struct AUDIO_IMPORT_APP_LOCK_T {
    uint8_t (*pf_try_lock)(void);
    void (*pf_unlock)(void);
} audio_import_app_lock_t;

typedef struct AUDIO_IMPORT_APP_MEDIA_T {
    const char *p_name;
    uint8_t     volume;
    uint8_t (*pf_acquire)(void);
    uint8_t (*pf_present)(void);
    void (*pf_release)(void);
} audio_import_app_media_t;

typedef enum AUDIO_IMPORT_RESULT_T {
    AUDIO_IMPORT_RESULT_NOT_FOUND = 0U,
    AUDIO_IMPORT_RESULT_OK,
    AUDIO_IMPORT_RESULT_FAILED,
} audio_import_result_t;

typedef struct AUDIO_IMPORT_BATCH_RESULT_T {
    audio_import_result_t config;
    audio_import_result_t mp3;
} audio_import_batch_result_t;

/* Called with the shared QSPI lock held. Return nonzero on successful save. */
typedef uint8_t (*audio_import_save_config_t)(const uint8_t *p_data, uint32_t size);

/* variables ------------------------------------------------------------------------------------*/

/* function  ------------------------------------------------------------------------------------*/

/* Startup only, after filesystem mount and before the media worker starts. */
void audio_import_app_log_catalog(void);

/* Called by the media worker. NULL media selects TF. Media and lock are copied;
 * the media name must remain valid for the batch. */
uint8_t audio_import_app_request(const audio_import_app_lock_t  *p_lock,
                                 const audio_import_app_media_t *p_media,
                                 audio_import_save_config_t      pf_save_config);
uint8_t audio_import_app_is_active(void);
/* Read from the media worker after an accepted batch returns to idle. */
audio_import_batch_result_t audio_import_app_result(void);
void                        audio_import_app_poll(void);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* AUDIO_IMPORT_APP_H */
/* end of file ----------------------------------------------------------------------------------*/
