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
#include "plat_error.h"
#include "qspi_access_port.h"
#include "audio_catalog_service.h"
#include "storage_filesystem_service.h"

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ---------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/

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
    audio_import_result_t deletion;
    uint8_t               mp3_no_space;
} audio_import_batch_result_t;

/* Called with the shared QSPI lock held. Return nonzero on successful save. */
typedef uint8_t (*audio_import_save_config_t)(const uint8_t *p_data, uint32_t size);

/* variables ------------------------------------------------------------------------------------*/

/* function  ------------------------------------------------------------------------------------*/

/* Startup only, after filesystem mount and before the media worker starts. */
void audio_import_app_log_catalog(void);
/* Read the RAM catalog without opening LittleFS. Offset at the end returns an empty page. */
platform_err_t audio_import_app_catalog_page(uint8_t               offset,
                                             uint8_t               budget,
                                             uint8_t               entry_overhead,
                                             audio_catalog_page_t *p_page);
/* Zero checks for a nonempty catalog; PARAM indicates no matching track. */
platform_err_t audio_import_app_catalog_check(uint32_t id);
/* Copy the sorted track IDs for playback. A failed snapshot has zero tracks. */
platform_err_t audio_import_app_catalog_snapshot(audio_catalog_t *p_snapshot);

/* Media worker only. In a full catalog an existing ID may still be replaced. */
storage_filesystem_service_ret_t audio_import_app_catalog_accept(uint32_t id);
/* Media worker with the QSPI lock held. Input is a closed, verified staging file. */
storage_filesystem_service_ret_t audio_import_app_publish_staged(
    const char *p_temp_path, uint32_t id, const audio_catalog_title_t *p_title);
/* Media worker with the QSPI lock held. Zero deletes the library and its temporary files.
 * For delete all, a successful step with *p_more set must be followed by another step. */
storage_filesystem_service_ret_t audio_import_app_delete_stored_step(uint32_t id, uint8_t *p_more);

/* Called by the media worker. NULL media selects TF. Media and lock are copied;
 * the media name must remain valid for the batch. */
uint8_t audio_import_app_request(const qspi_access_t           *p_lock,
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
