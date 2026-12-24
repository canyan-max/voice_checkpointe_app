/**
 **************************************************************************************************
 *@file               :   audio_import_app.c
 *@brief              :   Import numbered MP3 files and UTF-8 titles from removable media.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include <stdio.h>
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "ff.h"
#include "audio_import_app.h"
#include "board_media_layout.h"
#include "checkpoint_config_storage.h"
#include "plat_log.h"
#include "plat_sys.h"
#include "sd_card_presence_app.h"
#include "sd_disk_state.h"
#include "storage_filesystem_service.h"
/* define   -------------------------------------------------------------------------------------*/

#define AUDIO_IMPORT_TITLE_ATTR (1U)
/* 255 UTF-16 units, at most three UTF-8 bytes per unit, plus the log terminator. */
#define AUDIO_IMPORT_TITLE_CAPACITY (FF_MAX_LFN * 3U + 1U)
#define AUDIO_IMPORT_NAME_CAPACITY (FF_LFN_BUF + 1U)
#define AUDIO_IMPORT_CONFIG_PATH _T("0:") BOARD_MEDIA_CFG_PATH
#define AUDIO_IMPORT_MP3_DIRECTORY _T("0:") BOARD_MEDIA_MP3_PATH
#define AUDIO_IMPORT_MP3_PREFIX AUDIO_IMPORT_MP3_DIRECTORY _T("/")
#define AUDIO_IMPORT_DELETE_LIST_PATH _T("0:") BOARD_MEDIA_MP3_DELETE_PATH
#define AUDIO_IMPORT_MP3_PREFIX_LENGTH (sizeof(AUDIO_IMPORT_MP3_PREFIX) / sizeof(TCHAR) - 1U)
#define AUDIO_IMPORT_PATH_CAPACITY (AUDIO_IMPORT_MP3_PREFIX_LENGTH + AUDIO_IMPORT_NAME_CAPACITY)
#define AUDIO_IMPORT_CHUNK_BYTES (4096U)
#define AUDIO_IMPORT_DELETE_LIST_MAX_BYTES (1024U)
#define AUDIO_IMPORT_PROGRESS_MS (2000U)
#define AUDIO_IMPORT_MAX_IDS (128U)
#define AUDIO_IMPORT_MAX_DELETE_IDS (32U)
#define AUDIO_IMPORT_FREE_MARGIN_BYTES (16U * 1024U)
#define AUDIO_IMPORT_CATALOG_LOCK_MS (100U)

_Static_assert(1 == FF_LFN_UNICODE, "Audio import expects FatFs UTF-16 file names");
_Static_assert(sizeof(FSIZE_t) <= sizeof(uint32_t), "Audio import expects 32-bit file sizes");
_Static_assert(AUDIO_IMPORT_CHUNK_BYTES >= AUDIO_IMPORT_DELETE_LIST_MAX_BYTES,
               "The shared import buffer must fit the delete list");

/* typedef --------------------------------------------------------------------------------------*/

typedef enum AUDIO_IMPORT_STATE_T {
    AUDIO_IMPORT_IDLE = 0U,
    AUDIO_IMPORT_DELETE_LIST,
    AUDIO_IMPORT_FORMAT,
    AUDIO_IMPORT_DELETE,
    AUDIO_IMPORT_CONFIG,
    AUDIO_IMPORT_SCAN,
    AUDIO_IMPORT_FIND,
    AUDIO_IMPORT_OPEN_DESTINATION,
    AUDIO_IMPORT_COPY,
    AUDIO_IMPORT_PUBLISH,
    AUDIO_IMPORT_DISCARD,
} audio_import_state_t;

typedef struct AUDIO_IMPORT_ENTRY_T {
    uint32_t id;
    uint8_t  duplicate;
} audio_import_entry_t;

/* variables ------------------------------------------------------------------------------------*/

static audio_import_state_t       s_state;
static audio_import_save_config_t pf_save_config;
static audio_import_result_t      s_config_result;
static audio_import_result_t      s_delete_result;
static uint8_t                    s_config_data[CHECKPOINT_CONFIG_FILE_MAX_BYTES];
static qspi_access_t              s_lock;
/* Boot and the media worker are the only writers. Readers hold a short critical section. */
static audio_catalog_t s_catalog;
/* Cached title prefixes, in the same order as s_catalog.ids. */
static audio_catalog_title_t      s_catalog_titles[AUDIO_CATALOG_MAX_TRACKS];
static platform_err_t             s_catalog_result = PLATFORM_ERR_HW;
static void                       audio_import_catalog_refresh(uint8_t log_titles);
static audio_import_app_media_t   s_media;
static FATFS                      s_fs;
static DIR                        s_dir;
static FIL                        s_file;
static FILINFO                    s_info;
/* The media worker owns all buffers and handles for the current batch. */
static audio_import_entry_t s_ids[AUDIO_IMPORT_MAX_IDS];
static uint32_t             s_delete_ids[AUDIO_IMPORT_MAX_DELETE_IDS];
static TCHAR                s_source_path[AUDIO_IMPORT_PATH_CAPACITY];
static TCHAR                s_drive[3U];
/* Both sources share this buffer; SDIO reads into a word-aligned address. */
_Alignas(uint32_t) static uint8_t s_chunk[AUDIO_IMPORT_CHUNK_BYTES];
static uint8_t              s_title[AUDIO_IMPORT_TITLE_CAPACITY];
static char                 s_destination[AUDIO_LIBRARY_TRACK_PATH_CAPACITY];
static uint32_t             s_generation;
static uint32_t             s_id_count;
static uint32_t             s_id;
static uint32_t             s_title_size;
static uint32_t             s_remaining;
static uint32_t             s_file_size;
static uint32_t             s_free_before_copy;
static uint32_t             s_batch_start_ms;
static uint32_t             s_file_start_ms;
static uint32_t             s_last_progress_ms;
static uint32_t             s_imported;
static uint32_t             s_conflicts;
static uint32_t             s_failed;
static uint32_t             s_delete_count;
static uint32_t             s_delete_index;
static UINT                 s_chunk_size;
static uint8_t              s_format_requested;
static uint8_t              s_no_space;
static uint8_t              s_dir_open;
static uint8_t              s_file_open;
static uint8_t              s_stream_open;
static uint8_t              s_stop_after_discard;

/* private  functions  --------------------------------------------------------------------------*/

static uint8_t audio_import_tf_acquire(void) {
    uint8_t present = 0U;
    if (PLATFORM_ERR_OK != sd_card_presence_app_snapshot_get(&present, &s_generation) ||
        0U == present || 0U == sd_card_presence_app_slot_try_acquire()) {
        return 0U;
    }
    sd_disk_invalidate();
    return 1U;
}

static uint8_t audio_import_tf_present(void) {
    uint8_t  present    = 0U;
    uint32_t generation = 0U;
    return PLATFORM_ERR_OK == sd_card_presence_app_snapshot_get(&present, &generation) &&
           0U != present && generation == s_generation;
}

static void audio_import_tf_release(void) {
    sd_disk_invalidate();
    sd_card_presence_app_slot_release();
}

static const audio_import_app_media_t s_tf_media = {
    .p_name     = "TF",
    .volume     = 0U,
    .pf_acquire = audio_import_tf_acquire,
    .pf_present = audio_import_tf_present,
    .pf_release = audio_import_tf_release,
};

static uint8_t audio_import_utf8_append(uint32_t cp, uint32_t *p_size) {
    const uint32_t bytes = (cp < 0x80U) ? 1U : (cp < 0x800U) ? 2U : (cp < 0x10000U) ? 3U : 4U;
    if (*p_size + bytes >= sizeof(s_title)) {
        return 0U;
    }
    static const uint8_t s_prefix[] = {0U, 0U, 0xC0U, 0xE0U, 0xF0U};
    uint8_t             *p_dest     = &s_title[*p_size];
    for (uint32_t i = bytes - 1U; 0U != i; --i) {
        p_dest[i] = (uint8_t)(0x80U | (cp & 0x3FU));
        cp >>= 6U;
    }
    p_dest[0] = (uint8_t)(s_prefix[bytes] | cp);
    *p_size += bytes;
    return 1U;
}

static uint8_t audio_import_name_parse(const TCHAR *p_name, uint32_t *p_id, uint32_t *p_size) {
    if (NULL == p_name || NULL == p_id || NULL == p_size) {
        return 0U;
    }

    uint32_t length = 0U;
    while (length < AUDIO_IMPORT_NAME_CAPACITY && 0U != p_name[length]) {
        ++length;
    }
    if (length < 7U || AUDIO_IMPORT_NAME_CAPACITY == length || '.' != p_name[length - 4U] ||
        ('m' != p_name[length - 3U] && 'M' != p_name[length - 3U]) ||
        ('p' != p_name[length - 2U] && 'P' != p_name[length - 2U]) || '3' != p_name[length - 1U]) {
        return 0U;
    }

    const uint32_t end = length - 4U;
    uint32_t       id  = 0U;
    uint32_t       i   = 0U;
    while (i < end && p_name[i] >= '0' && p_name[i] <= '9') {
        const uint32_t digit = (uint32_t)p_name[i++] - '0';
        if (id > (UINT32_MAX - digit) / 10U) {
            return 0U;
        }
        id = id * 10U + digit;
    }
    if (0U == id || i + 1U >= end || '-' != p_name[i]) {
        return 0U;
    }

    uint32_t size = 0U;
    for (++i; i < end; ++i) {
        uint32_t cp = p_name[i];
        if (cp >= 0xD800U && cp <= 0xDBFFU) {
            if (++i == end || p_name[i] < 0xDC00U || p_name[i] > 0xDFFFU) {
                return 0U;
            }
            cp = 0x10000U + ((cp - 0xD800U) << 10U) + (p_name[i] - 0xDC00U);
        } else if (cp >= 0xDC00U && cp <= 0xDFFFU) {
            return 0U;
        }
        if (cp < 0x20U || 0x7FU == cp || 0U == audio_import_utf8_append(cp, &size)) {
            return 0U;
        }
    }
    s_title[size] = 0U;
    *p_id         = id;
    *p_size       = size;
    return 1U;
}

static audio_import_entry_t *audio_import_entry_find(uint32_t id) {
    for (uint32_t i = 0U; i < s_id_count; ++i) {
        if (s_ids[i].id == id) {
            return &s_ids[i];
        }
    }
    return NULL;
}

static FRESULT audio_import_source_close(void) {
    if (0U == s_file_open) {
        return FR_OK;
    }
    s_file_open = 0U;
    return (0U != s_media.pf_present()) ? f_close(&s_file) : FR_NOT_READY;
}

static void audio_import_complete(const char *p_status) {
    const FRESULT file_ret = audio_import_source_close();
    if (FR_OK != file_ret && FR_NOT_READY != file_ret) {
        plat_log_w("AUDIO_IMPORT close file: ret=%u", (unsigned int)file_ret);
    }
    if (0U != s_dir_open && 0U != s_media.pf_present()) {
        const FRESULT dir_ret = f_closedir(&s_dir);
        if (FR_OK != dir_ret) {
            plat_log_w("AUDIO_IMPORT close directory: ret=%u", (unsigned int)dir_ret);
        }
    }
    s_dir_open              = 0U;
    const FRESULT mount_ret = f_mount(NULL, s_drive, 0U);
    if (FR_OK != mount_ret) {
        plat_log_w("AUDIO_IMPORT unmount: ret=%u", (unsigned int)mount_ret);
    }
    if (0U != s_lock.pf_lock(AUDIO_IMPORT_CATALOG_LOCK_MS)) {
        audio_import_catalog_refresh(0U);
        s_lock.pf_unlock();
    } else {
        taskENTER_CRITICAL();
        s_catalog_result = PLATFORM_ERR_HW;
        taskEXIT_CRITICAL();
        plat_log_w("AUDIO_CATALOG refresh_failed reason=lock_timeout");
    }
    s_media.pf_release();
    s_state                   = AUDIO_IMPORT_IDLE;
    const uint32_t elapsed_ms = plat_tick_get_ms() - s_batch_start_ms;
    plat_log_i(
        "AUDIO_IMPORT %s: imported=%lu conflicts=%lu failed=%lu took=%lu ms stack_free=%lu words",
        p_status, (unsigned long)s_imported, (unsigned long)s_conflicts, (unsigned long)s_failed,
        (unsigned long)elapsed_ms, (unsigned long)uxTaskGetStackHighWaterMark(NULL));
}

static void audio_import_discard(const char *p_reason, unsigned int detail, uint8_t stop) {
    ++s_failed;
    plat_log_w("AUDIO_IMPORT id=%lu %s: ret=%u", (unsigned long)s_id, p_reason, detail);
    s_stop_after_discard = stop;
    s_state              = AUDIO_IMPORT_DISCARD;
}

static void audio_import_no_space(void) {
    s_no_space = 1U;
    plat_log_e(
        "AUDIO_IMPORT id=%lu no space: file=%lu bytes free_before_copy~%lu bytes; file not saved",
        (unsigned long)s_id, (unsigned long)s_file_size, (unsigned long)s_free_before_copy);
    ++s_failed;
    s_stop_after_discard = 0U;
    s_state              = AUDIO_IMPORT_DISCARD;
}

static uint8_t audio_import_delete_separator(uint8_t ch) {
    return ' ' == ch || '\t' == ch || '\r' == ch || '\n' == ch;
}

/* Decode the entire media command before any QSPI write. */
static uint8_t audio_import_delete_list_parse(uint32_t size) {
    if (0U == size || size > AUDIO_IMPORT_DELETE_LIST_MAX_BYTES) {
        return 0U;
    }
    uint32_t pos = (size >= 3U && 0xEFU == s_chunk[0U] && 0xBBU == s_chunk[1U] &&
                    0xBFU == s_chunk[2U])
                       ? 3U
                       : 0U;
    while (pos < size && 0U != audio_import_delete_separator(s_chunk[pos])) {
        ++pos;
    }
    while (pos < size && 0U != audio_import_delete_separator(s_chunk[size - 1U])) {
        --size;
    }
    if (sizeof("FORMAT") - 1U == size - pos &&
        0 == memcmp(&s_chunk[pos], "FORMAT", sizeof("FORMAT") - 1U)) {
        s_format_requested = 1U;
        return 1U;
    }

    uint32_t count = 0U;
    while (pos < size) {
        if (0U != audio_import_delete_separator(s_chunk[pos])) {
            ++pos;
            continue;
        }
        if (s_chunk[pos] < '1' || s_chunk[pos] > '9' || AUDIO_IMPORT_MAX_DELETE_IDS == count) {
            return 0U;
        }
        uint32_t id = 0U;
        do {
            const uint32_t digit = (uint32_t)(s_chunk[pos++] - '0');
            if (id > (UINT32_MAX - digit) / 10U) {
                return 0U;
            }
            id = id * 10U + digit;
        } while (pos < size && s_chunk[pos] >= '0' && s_chunk[pos] <= '9');
        if (pos < size && 0U == audio_import_delete_separator(s_chunk[pos])) {
            return 0U;
        }
        for (uint32_t i = 0U; i < count; ++i) {
            if (id == s_delete_ids[i]) {
                return 0U;
            }
        }
        s_delete_ids[count++] = id;
    }
    s_delete_count = count;
    return 0U != count;
}

static void audio_import_delete_list_step(void) {
    TCHAR path[]           = AUDIO_IMPORT_DELETE_LIST_PATH;
    path[0U]               = s_drive[0U];
    const FRESULT open_ret = f_open(&s_file, path, FA_READ);
    if (FR_NO_FILE == open_ret) {
        s_state = AUDIO_IMPORT_CONFIG;
        return;
    }
    s_delete_result = AUDIO_IMPORT_RESULT_FAILED;
    if (FR_OK != open_ret) {
        plat_log_e("AUDIO_DELETE cannot open " BOARD_MEDIA_MP3_DELETE_PATH ": ret=%u",
                   (unsigned int)open_ret);
        audio_import_complete("delete list rejected");
        return;
    }

    s_file_open             = 1U;
    const FSIZE_t size      = f_size(&s_file);
    UINT          got       = 0U;
    const FRESULT read_ret  = (0U != size && size <= AUDIO_IMPORT_DELETE_LIST_MAX_BYTES)
                                  ? f_read(&s_file, s_chunk, (UINT)size, &got)
                                  : FR_INVALID_PARAMETER;
    const FRESULT close_ret = audio_import_source_close();
    if (FR_OK != read_ret || FR_OK != close_ret || got != size ||
        0U == audio_import_delete_list_parse(got)) {
        plat_log_e("AUDIO_DELETE invalid " BOARD_MEDIA_MP3_DELETE_PATH
                   ": no files deleted (read=%u close=%u)",
                   (unsigned int)read_ret, (unsigned int)close_ret);
        audio_import_complete("delete list rejected");
        return;
    }
    if (0U != s_format_requested) {
        s_state = AUDIO_IMPORT_FORMAT;
        plat_log_i("AUDIO_DELETE FORMAT: rebuilding LittleFS before import");
    } else {
        s_state = AUDIO_IMPORT_DELETE;
        plat_log_i("AUDIO_DELETE accepted: ids=%lu; deleting before import",
                   (unsigned long)s_delete_count);
    }
}

static void audio_import_format_step(void) {
    if (0U == s_lock.pf_lock(0U)) {
        return;
    }
    const storage_filesystem_service_ret_t ret = storage_filesystem_service_format();
    s_lock.pf_unlock();
    if (STORAGE_FILESYSTEM_SERVICE_RET_OK != ret) {
        plat_log_e("AUDIO_DELETE FORMAT failed: ret=%u", (unsigned int)ret);
        audio_import_complete("format failed");
        return;
    }

    s_delete_result = AUDIO_IMPORT_RESULT_OK;
    s_state         = AUDIO_IMPORT_CONFIG;
    plat_log_i("AUDIO_DELETE FORMAT complete: LittleFS ready");
}

static void audio_import_delete_step(void) {
    if (s_delete_index >= s_delete_count) {
        audio_import_complete("invalid delete state");
        return;
    }
    const uint32_t id     = s_delete_ids[s_delete_index];
    const int      length = snprintf(s_destination, sizeof(s_destination),
                                     AUDIO_LIBRARY_TRACK_PATH_FORMAT, (unsigned long)id);
    if (length < 0 || (size_t)length >= sizeof(s_destination)) {
        audio_import_complete("invalid delete path");
        return;
    }
    if (0U == s_lock.pf_lock(0U)) {
        return;
    }
    const storage_filesystem_service_ret_t ret = storage_filesystem_service_file_remove(
        s_destination);
    s_lock.pf_unlock();
    if (STORAGE_FILESYSTEM_SERVICE_RET_OK == ret ||
        STORAGE_FILESYSTEM_SERVICE_RET_NOT_FOUND == ret) {
        ++s_delete_index;
        plat_log_i("AUDIO_DELETE id=%lu %s", (unsigned long)id,
                   (STORAGE_FILESYSTEM_SERVICE_RET_OK == ret) ? "removed" : "already absent");
        if (s_delete_index == s_delete_count) {
            s_delete_result = AUDIO_IMPORT_RESULT_OK;
            s_state         = AUDIO_IMPORT_CONFIG;
        }
    } else {
        plat_log_e("AUDIO_DELETE id=%lu stopped: ret=%u completed=%lu/%lu", (unsigned long)id,
                   (unsigned int)ret, (unsigned long)s_delete_index, (unsigned long)s_delete_count);
        audio_import_complete("deletion stopped");
    }
}

static void audio_import_entry_open(void) {
    memcpy(s_source_path, AUDIO_IMPORT_MP3_PREFIX, sizeof(AUDIO_IMPORT_MP3_PREFIX));
    s_source_path[0U] = s_drive[0U];
    memcpy(&s_source_path[AUDIO_IMPORT_MP3_PREFIX_LENGTH], s_info.fname, sizeof(s_info.fname));

    const FRESULT ret = f_open(&s_file, s_source_path, FA_READ);
    if (FR_OK != ret) {
        ++s_failed;
        plat_log_w("AUDIO_IMPORT open id=%lu: ret=%u", (unsigned long)s_id, (unsigned int)ret);
        return;
    }
    s_file_open        = 1U;
    const FSIZE_t size = f_size(&s_file);
    if (0U == size) {
        audio_import_discard("invalid file size", 0U, 0U);
        return;
    }
    s_remaining     = (uint32_t)size;
    s_file_size     = s_remaining;
    s_chunk_size    = 0U;
    const int count = snprintf(s_destination, sizeof(s_destination),
                               AUDIO_LIBRARY_TRACK_PATH_FORMAT, (unsigned long)s_id);
    if (count < 0 || (size_t)count >= sizeof(s_destination)) {
        audio_import_discard("invalid destination", 0U, 0U);
        return;
    }
    s_state            = AUDIO_IMPORT_OPEN_DESTINATION;
}

static void audio_import_config_step(void) {
    TCHAR path[]           = AUDIO_IMPORT_CONFIG_PATH;
    path[0U]               = s_drive[0U];
    const FRESULT open_ret = f_open(&s_file, path, FA_READ);
    if (FR_NO_FILE == open_ret || FR_NO_PATH == open_ret) {
        s_state = AUDIO_IMPORT_SCAN;
        return;
    }
    s_config_result = AUDIO_IMPORT_RESULT_FAILED;
    if (FR_OK != open_ret) {
        plat_log_w("CONFIG_IMPORT open: ret=%u", (unsigned int)open_ret);
        s_state = AUDIO_IMPORT_SCAN;
        return;
    }
    s_file_open            = 1U;
    const FSIZE_t size     = f_size(&s_file);
    UINT          got      = 0U;
    FRESULT       read_ret = FR_INVALID_PARAMETER;
    if (0U != size && size <= sizeof(s_config_data)) {
        read_ret = f_read(&s_file, s_config_data, (UINT)size, &got);
    }
    const FRESULT close_ret = audio_import_source_close();
    if (FR_OK != read_ret || size != got || FR_OK != close_ret) {
        plat_log_w("CONFIG_IMPORT read failed: ret=%u close=%u bytes=%u",
                   (unsigned int)read_ret, (unsigned int)close_ret, (unsigned int)got);
        s_state = AUDIO_IMPORT_SCAN;
        return;
    }
    if (0U != pf_save_config(s_config_data, (uint32_t)got)) {
        s_config_result = AUDIO_IMPORT_RESULT_OK;
    }
    s_state = AUDIO_IMPORT_SCAN;
}

static void audio_import_directory_step(void) {
    if (0U == s_dir_open) {
        audio_import_complete("done");
        return;
    }
    const FRESULT ret = f_readdir(&s_dir, &s_info);
    if (FR_OK != ret) {
        ++s_failed;
        plat_log_w("AUDIO_IMPORT read directory: ret=%u", (unsigned int)ret);
        audio_import_complete("stopped");
        return;
    }
    if (0U == s_info.fname[0]) {
        if (AUDIO_IMPORT_FIND == s_state || 0U == s_id_count) {
            audio_import_complete("done");
        } else {
            const FRESULT rewind_ret = f_rewinddir(&s_dir);
            if (FR_OK != rewind_ret) {
                ++s_failed;
                plat_log_w("AUDIO_IMPORT rewind directory: ret=%u", (unsigned int)rewind_ret);
                audio_import_complete("stopped");
            } else {
                s_state = AUDIO_IMPORT_FIND;
            }
        }
        return;
    }

    if (0U != (s_info.fattrib & AM_DIR) ||
        0U == audio_import_name_parse(s_info.fname, &s_id, &s_title_size)) {
        return;
    }

    audio_import_entry_t *p_entry = audio_import_entry_find(s_id);
    if (AUDIO_IMPORT_SCAN == s_state) {
        if (NULL == p_entry && s_id_count < AUDIO_IMPORT_MAX_IDS) {
            s_ids[s_id_count++] = (audio_import_entry_t){.id = s_id, .duplicate = 0U};
        } else if (NULL == p_entry) {
            ++s_failed;
            plat_log_w("AUDIO_IMPORT too many IDs: max=%u", AUDIO_IMPORT_MAX_IDS);
            audio_import_complete("stopped before copying");
        } else if (0U == p_entry->duplicate) {
            p_entry->duplicate = 1U;
            ++s_conflicts;
            plat_log_w("AUDIO_IMPORT duplicate id=%lu, skipped", (unsigned long)s_id);
        }
    } else if (NULL != p_entry && 0U == p_entry->duplicate) {
        audio_import_entry_open();
    }
}

static void audio_import_open_destination(void) {
    if (0U == s_lock.pf_lock(0U)) {
        return;
    }
    /* A reset during a previous import can leave an incomplete temp file behind. */
    storage_filesystem_service_ret_t ret = storage_filesystem_service_file_remove(
        AUDIO_LIBRARY_LOCAL_TEMP_PATH);
    if (STORAGE_FILESYSTEM_SERVICE_RET_OK == ret ||
        STORAGE_FILESYSTEM_SERVICE_RET_NOT_FOUND == ret) {
        ret = storage_filesystem_service_space_get(&s_free_before_copy);
    }
    const uint8_t too_large = STORAGE_FILESYSTEM_SERVICE_RET_OK == ret &&
                              (s_free_before_copy < AUDIO_IMPORT_FREE_MARGIN_BYTES ||
                               s_file_size > s_free_before_copy - AUDIO_IMPORT_FREE_MARGIN_BYTES);
    if (STORAGE_FILESYSTEM_SERVICE_RET_OK == ret && 0U == too_large) {
        ret = storage_filesystem_service_directory_ensure(AUDIO_LIBRARY_DIRECTORY);
    }
    if (STORAGE_FILESYSTEM_SERVICE_RET_OK == ret && 0U == too_large) {
        ret = storage_filesystem_service_stream_open(AUDIO_LIBRARY_LOCAL_TEMP_PATH);
    }
    s_lock.pf_unlock();
    if (0U != too_large || STORAGE_FILESYSTEM_SERVICE_RET_NO_SPACE == ret) {
        audio_import_no_space();
    } else if (STORAGE_FILESYSTEM_SERVICE_RET_OK != ret) {
        audio_import_discard("open QSPI temporary file", (unsigned int)ret, 1U);
    } else {
        s_stream_open      = 1U;
        s_file_start_ms    = plat_tick_get_ms();
        s_last_progress_ms = s_file_start_ms;
        s_state       = AUDIO_IMPORT_COPY;
        plat_log_i("AUDIO_IMPORT copying id=%lu bytes=%lu", (unsigned long)s_id,
                   (unsigned long)s_file_size);
    }
}

static void audio_import_copy_step(void) {
    if (0U == s_chunk_size) {
        const UINT    expected = (s_remaining < sizeof(s_chunk)) ? (UINT)s_remaining
                                                                 : sizeof(s_chunk);
        const FRESULT ret      = f_read(&s_file, s_chunk, expected, &s_chunk_size);
        if (FR_OK != ret || expected != s_chunk_size) {
            audio_import_discard("read source file", (unsigned int)ret, 1U);
            return;
        }
    }

    if (0U == s_lock.pf_lock(0U)) {
        return;
    }
    const storage_filesystem_service_ret_t
        ret = storage_filesystem_service_stream_write(s_chunk, s_chunk_size);
    s_lock.pf_unlock();
    if (STORAGE_FILESYSTEM_SERVICE_RET_NO_SPACE == ret) {
        audio_import_no_space();
        return;
    }
    if (STORAGE_FILESYSTEM_SERVICE_RET_OK != ret) {
        audio_import_discard("write QSPI", (unsigned int)ret, 1U);
        return;
    }
    s_remaining -= s_chunk_size;
    s_chunk_size = 0U;
    if (0U == s_remaining) {
        const FRESULT close_ret = audio_import_source_close();
        if (FR_OK != close_ret) {
            audio_import_discard("close source file", (unsigned int)close_ret, 1U);
        } else {
            s_state = AUDIO_IMPORT_PUBLISH;
        }
    } else {
        const uint32_t now_ms = plat_tick_get_ms();
        if (now_ms - s_last_progress_ms >= AUDIO_IMPORT_PROGRESS_MS) {
            s_last_progress_ms = now_ms;
            plat_log_i("AUDIO_IMPORT progress id=%lu bytes=%lu/%lu elapsed=%lu ms",
                       (unsigned long)s_id, (unsigned long)(s_file_size - s_remaining),
                       (unsigned long)s_file_size, (unsigned long)(now_ms - s_file_start_ms));
        }
    }
}

static void audio_import_publish(void) {
    if (0U == s_lock.pf_lock(0U)) {
        return;
    }

    const storage_filesystem_service_ret_t
        ret       = storage_filesystem_service_stream_finish(s_destination, AUDIO_IMPORT_TITLE_ATTR,
                                                             s_title, s_title_size);
    s_stream_open = 0U;
    uint32_t                         title_size = 0U;
    storage_filesystem_service_ret_t title_ret  = STORAGE_FILESYSTEM_SERVICE_RET_STATE;
    if (STORAGE_FILESYSTEM_SERVICE_RET_OK == ret) {
        title_ret = storage_filesystem_service_attribute_read(s_destination,
                                                              AUDIO_IMPORT_TITLE_ATTR, s_title,
                                                              sizeof(s_title) - 1U, &title_size);
    }
    s_lock.pf_unlock();

    if (STORAGE_FILESYSTEM_SERVICE_RET_NO_SPACE == ret) {
        audio_import_no_space();
        return;
    }
    if (STORAGE_FILESYSTEM_SERVICE_RET_OK != ret) {
        audio_import_discard("publish QSPI file", (unsigned int)ret, 1U);
        return;
    }
    ++s_imported;
    const uint32_t elapsed_ms = plat_tick_get_ms() - s_file_start_ms;
    if (STORAGE_FILESYSTEM_SERVICE_RET_OK == title_ret) {
        s_title[title_size] = 0U;
        plat_log_i("AUDIO_IMPORT saved id=%lu bytes=%lu took=%lu ms title=%s", (unsigned long)s_id,
                   (unsigned long)s_file_size, (unsigned long)elapsed_ms, (const char *)s_title);
    } else {
        plat_log_w("AUDIO_IMPORT saved id=%lu bytes=%lu took=%lu ms, title readback failed: ret=%u",
                   (unsigned long)s_id, (unsigned long)s_file_size, (unsigned long)elapsed_ms,
                   (unsigned int)title_ret);
    }
    s_state = AUDIO_IMPORT_FIND;
}

static void audio_import_cleanup_step(void) {
    if (0U != s_stream_open) {
        if (0U == s_lock.pf_lock(0U)) {
            return;
        }
        const storage_filesystem_service_ret_t ret = storage_filesystem_service_stream_finish(NULL,
                                                                                              0U,
                                                                                              NULL,
                                                                                              0U);
        s_lock.pf_unlock();
        s_stream_open = 0U;
        if (STORAGE_FILESYSTEM_SERVICE_RET_OK != ret) {
            plat_log_w("AUDIO_IMPORT remove temporary file: ret=%u", (unsigned int)ret);
            s_stop_after_discard = 1U;
        }
    }

    const FRESULT ret = audio_import_source_close();
    if (0U != s_stop_after_discard || FR_OK != ret) {
        audio_import_complete("stopped");
    } else {
        s_state = AUDIO_IMPORT_FIND;
    }
}

/* exported functions ---------------------------------------------------------------------------*/

static uint8_t audio_import_catalog_visit(const char *p_name, void *p_context) {
    const uint32_t id         = audio_catalog_stored_id_get(p_name);
    uint8_t       *p_overflow = p_context;
    if (0U != id && NULL != p_overflow && 0U == audio_catalog_add(&s_catalog, id)) {
        *p_overflow = 1U;
    }
    return 1U;
}

static void audio_import_catalog_title_read(size_t index, uint8_t log_title) {
    const uint32_t id                     = s_catalog.ids[index];
    s_catalog_titles[index].size          = 0U;
    char      path[sizeof(s_destination)] = {0};
    const int length = snprintf(path, sizeof(path), AUDIO_LIBRARY_TRACK_PATH_FORMAT,
                                (unsigned long)id);
    if (length < 0 || (size_t)length >= sizeof(path)) {
        return;
    }

    uint32_t title_size = 0U;
    const storage_filesystem_service_ret_t
        ret = storage_filesystem_service_attribute_read(path, AUDIO_IMPORT_TITLE_ATTR, s_title,
                                                        sizeof(s_title) - 1U, &title_size);
    if (STORAGE_FILESYSTEM_SERVICE_RET_OK == ret && 0U != title_size &&
        NULL == memchr(s_title, 0, title_size)) {
        audio_catalog_title_set(&s_catalog_titles[index], s_title, title_size);
        if (0U != log_title) {
            s_title[title_size] = 0U;
            plat_log_i("AUDIO_CATALOG id=%lu title=%s", (unsigned long)id, (const char *)s_title);
        }
    } else if (0U != log_title) {
        plat_log_w("AUDIO_CATALOG id=%lu title unavailable: ret=%u bytes=%lu", (unsigned long)id,
                   (unsigned int)ret, (unsigned long)title_size);
    }
}

static void audio_import_catalog_refresh(uint8_t log_titles) {
    taskENTER_CRITICAL();
    s_catalog_result = PLATFORM_ERR_BUSY;
    taskEXIT_CRITICAL();
    s_catalog.count  = 0U;
    uint8_t overflow = 0U;
    const storage_filesystem_service_ret_t
                  ret = storage_filesystem_service_directory_visit_files(AUDIO_LIBRARY_DIRECTORY,
                                                                         audio_import_catalog_visit,
                                                                         &overflow);
    const uint8_t ready = (0U == overflow) && (STORAGE_FILESYSTEM_SERVICE_RET_OK == ret ||
                                               STORAGE_FILESYSTEM_SERVICE_RET_NOT_FOUND == ret);
    if (0U != ready) {
        for (size_t i = 0U; i < s_catalog.count; ++i) {
            audio_import_catalog_title_read(i, log_titles);
        }
    }
    taskENTER_CRITICAL();
    s_catalog_result = (0U != ready) ? PLATFORM_ERR_OK : PLATFORM_ERR_HW;
    taskEXIT_CRITICAL();
    if (0U != ready) {
        plat_log_i("AUDIO_CATALOG count=%lu", (unsigned long)s_catalog.count);
    } else {
        plat_log_w("AUDIO_CATALOG scan_failed ret=%u overflow=%u", (unsigned int)ret,
                   (unsigned int)overflow);
    }
}

void audio_import_app_log_catalog(void) {
    audio_import_catalog_refresh(1U);
}

platform_err_t audio_import_app_catalog_page(uint8_t               offset,
                                             uint8_t               budget,
                                             uint8_t               entry_overhead,
                                             audio_catalog_page_t *p_page) {
    if (NULL == p_page || 0U == budget) {
        return PLATFORM_ERR_PARAM;
    }
    taskENTER_CRITICAL();
    platform_err_t ret = s_catalog_result;
    if (PLATFORM_ERR_OK == ret && 0U == audio_catalog_page_get(&s_catalog, s_catalog_titles, offset,
                                                               budget, entry_overhead, p_page)) {
        ret = PLATFORM_ERR_PARAM;
    }
    taskEXIT_CRITICAL();
    return ret;
}

platform_err_t audio_import_app_catalog_check(uint32_t id) {
    taskENTER_CRITICAL();
    platform_err_t ret = s_catalog_result;
    if (PLATFORM_ERR_OK == ret) {
        size_t first = 0U;
        size_t end   = s_catalog.count;
        while (first < end) {
            const size_t mid = first + (end - first) / 2U;
            if (s_catalog.ids[mid] < id) {
                first = mid + 1U;
            } else {
                end = mid;
            }
        }
        if (first == s_catalog.count || (0U != id && s_catalog.ids[first] != id)) {
            ret = PLATFORM_ERR_PARAM;
        }
    }
    taskEXIT_CRITICAL();
    return ret;
}

platform_err_t audio_import_app_catalog_snapshot(audio_catalog_t *p_snapshot) {
    if (NULL == p_snapshot) {
        return PLATFORM_ERR_PARAM;
    }
    p_snapshot->count = 0U;
    taskENTER_CRITICAL();
    const platform_err_t ret = s_catalog_result;
    if (PLATFORM_ERR_OK == ret) {
        memcpy(p_snapshot->ids, s_catalog.ids, s_catalog.count * sizeof(s_catalog.ids[0]));
        p_snapshot->count = s_catalog.count;
    }
    taskEXIT_CRITICAL();
    return ret;
}

/* Boot and the media task are the only writers; lookups here run in the media task. */
static size_t audio_import_catalog_insert_index(uint32_t id) {
    size_t index = 0U;
    while (index < s_catalog.count && s_catalog.ids[index] < id) {
        ++index;
    }
    return index;
}

static uint8_t audio_import_find_stored(const char *p_name, void *p_context) {
    uint32_t *p_id = p_context;
    *p_id          = audio_catalog_stored_id_get(p_name);
    return 0U == *p_id;
}

static storage_filesystem_service_ret_t audio_import_remove_temporary_files(void) {
    static const char *const         p_paths[] = {AUDIO_LIBRARY_LOCAL_TEMP_PATH,
                                                  AUDIO_LIBRARY_REMOTE_TEMP_PATH,
                                                  AUDIO_LIBRARY_LEGACY_TEMP_PATH};
    storage_filesystem_service_ret_t failure   = STORAGE_FILESYSTEM_SERVICE_RET_OK;
    for (size_t i = 0U; i < sizeof(p_paths) / sizeof(p_paths[0U]); ++i) {
        const storage_filesystem_service_ret_t ret = storage_filesystem_service_file_remove(
            p_paths[i]);
        if (STORAGE_FILESYSTEM_SERVICE_RET_OK != ret &&
            STORAGE_FILESYSTEM_SERVICE_RET_NOT_FOUND != ret) {
            failure = ret;
        }
    }
    return failure;
}

static void audio_import_catalog_remove(uint32_t id) {
    const size_t index = audio_import_catalog_insert_index(id);
    if (index == s_catalog.count || id != s_catalog.ids[index]) {
        return;
    }
    taskENTER_CRITICAL();
    const platform_err_t previous = s_catalog_result;
    s_catalog_result              = PLATFORM_ERR_BUSY;
    taskEXIT_CRITICAL();
    for (size_t pos = index + 1U; pos < s_catalog.count; ++pos) {
        s_catalog.ids[pos - 1U]    = s_catalog.ids[pos];
        s_catalog_titles[pos - 1U] = s_catalog_titles[pos];
    }
    --s_catalog.count;
    taskENTER_CRITICAL();
    s_catalog_result = previous;
    taskEXIT_CRITICAL();
}

storage_filesystem_service_ret_t audio_import_app_delete_stored_step(uint32_t id, uint8_t *p_more) {
    if (NULL == p_more || AUDIO_IMPORT_IDLE != s_state) {
        return STORAGE_FILESYSTEM_SERVICE_RET_STATE;
    }
    *p_more           = 0U;
    const uint8_t all = (0U == id);
    if (0U != all) {
        const storage_filesystem_service_ret_t
            ret = storage_filesystem_service_directory_visit_files(AUDIO_LIBRARY_DIRECTORY,
                                                                   audio_import_find_stored, &id);
        if (STORAGE_FILESYSTEM_SERVICE_RET_OK != ret &&
            STORAGE_FILESYSTEM_SERVICE_RET_NOT_FOUND != ret) {
            return ret;
        }
        if (0U == id) {
            /* Scanning the disk also handles a catalog that overflowed before deletion. */
            taskENTER_CRITICAL();
            s_catalog.count  = 0U;
            s_catalog_result = PLATFORM_ERR_OK;
            taskEXIT_CRITICAL();
            return audio_import_remove_temporary_files();
        }
    }

    char      path[AUDIO_LIBRARY_TRACK_PATH_CAPACITY] = {0};
    const int length = snprintf(path, sizeof(path), AUDIO_LIBRARY_TRACK_PATH_FORMAT,
                                (unsigned long)id);
    if (length < 0 || (size_t)length >= sizeof(path)) {
        return STORAGE_FILESYSTEM_SERVICE_RET_PARAM;
    }
    const storage_filesystem_service_ret_t ret = storage_filesystem_service_file_remove(path);
    if (STORAGE_FILESYSTEM_SERVICE_RET_OK == ret ||
        STORAGE_FILESYSTEM_SERVICE_RET_NOT_FOUND == ret) {
        audio_import_catalog_remove(id);
    }
    *p_more = (0U != all && STORAGE_FILESYSTEM_SERVICE_RET_OK == ret);
    return ret;
}

storage_filesystem_service_ret_t audio_import_app_catalog_accept(uint32_t id) {
    if (0U == id) {
        return STORAGE_FILESYSTEM_SERVICE_RET_PARAM;
    }
    if (AUDIO_IMPORT_IDLE != s_state || PLATFORM_ERR_OK != s_catalog_result) {
        return STORAGE_FILESYSTEM_SERVICE_RET_STATE;
    }
    if (s_catalog.count == AUDIO_CATALOG_MAX_TRACKS) {
        const size_t index = audio_import_catalog_insert_index(id);
        if (index == s_catalog.count || id != s_catalog.ids[index]) {
            return STORAGE_FILESYSTEM_SERVICE_RET_NO_SPACE;
        }
    }
    return STORAGE_FILESYSTEM_SERVICE_RET_OK;
}

storage_filesystem_service_ret_t audio_import_app_publish_staged(
    const char *p_temp_path, uint32_t id, const audio_catalog_title_t *p_title) {
    if (NULL == p_temp_path || NULL == p_title || 0U == p_title->size ||
        p_title->size > sizeof(p_title->bytes)) {
        return STORAGE_FILESYSTEM_SERVICE_RET_PARAM;
    }
    const storage_filesystem_service_ret_t allowed = audio_import_app_catalog_accept(id);
    if (STORAGE_FILESYSTEM_SERVICE_RET_OK != allowed) {
        return allowed;
    }
    char      path[AUDIO_LIBRARY_TRACK_PATH_CAPACITY] = {0};
    const int length = snprintf(path, sizeof(path), AUDIO_LIBRARY_TRACK_PATH_FORMAT,
                                (unsigned long)id);
    if (length < 0 || (size_t)length >= sizeof(path) || 0 == strcmp(p_temp_path, path)) {
        return STORAGE_FILESYSTEM_SERVICE_RET_PARAM;
    }

    const size_t index = audio_import_catalog_insert_index(id);
    taskENTER_CRITICAL();
    s_catalog_result = PLATFORM_ERR_BUSY;
    taskEXIT_CRITICAL();

    const storage_filesystem_service_ret_t
        ret = storage_filesystem_service_file_publish(p_temp_path, path, AUDIO_IMPORT_TITLE_ATTR,
                                                      p_title->bytes, p_title->size);
    if (STORAGE_FILESYSTEM_SERVICE_RET_OK == ret) {
        /* Once the file is committed, update the same RAM catalog used by list and playback. */
        if (index == s_catalog.count || id != s_catalog.ids[index]) {
            for (size_t pos = s_catalog.count; pos > index; --pos) {
                s_catalog.ids[pos]    = s_catalog.ids[pos - 1U];
                s_catalog_titles[pos] = s_catalog_titles[pos - 1U];
            }
            s_catalog.ids[index] = id;
            ++s_catalog.count;
        }
        s_catalog_titles[index] = *p_title;
    }
    taskENTER_CRITICAL();
    s_catalog_result = PLATFORM_ERR_OK;
    taskEXIT_CRITICAL();
    return ret;
}

uint8_t audio_import_app_request(const qspi_access_t           *p_lock,
                                 const audio_import_app_media_t *p_media,
                                 audio_import_save_config_t      pf_config_save) {
    if (NULL == p_lock || NULL == p_lock->pf_lock || NULL == p_lock->pf_unlock ||
        NULL == pf_config_save || AUDIO_IMPORT_IDLE != s_state) {
        plat_log_w("AUDIO_IMPORT unavailable or busy");
        return 0U;
    }
    const audio_import_app_media_t *p_source = (NULL != p_media) ? p_media : &s_tf_media;
    if (NULL == p_source->p_name || p_source->volume >= FF_VOLUMES || p_source->volume > 9U ||
        NULL == p_source->pf_acquire || NULL == p_source->pf_present ||
        NULL == p_source->pf_release) {
        return 0U;
    }
    if (0U == p_source->pf_acquire()) {
        plat_log_w("AUDIO_IMPORT %s not ready or busy", p_source->p_name);
        return 0U;
    }
    s_media          = *p_source;
    taskENTER_CRITICAL();
    s_catalog_result = PLATFORM_ERR_BUSY;
    taskEXIT_CRITICAL();
    s_drive[0U]      = (TCHAR)('0' + s_media.volume);
    s_drive[1U]      = ':';
    s_drive[2U]      = 0U;
    s_lock           = *p_lock;
    pf_save_config   = pf_config_save;
    s_config_result  = AUDIO_IMPORT_RESULT_NOT_FOUND;
    s_delete_result  = AUDIO_IMPORT_RESULT_NOT_FOUND;
    s_delete_count   = 0U;
    s_delete_index   = 0U;
    s_format_requested = 0U;
    s_no_space       = 0U;
    s_imported       = 0U;
    s_conflicts      = 0U;
    s_failed         = 0U;
    s_id_count       = 0U;
    s_id             = 0U;
    s_state          = AUDIO_IMPORT_DELETE_LIST;
    s_batch_start_ms = plat_tick_get_ms();
    plat_log_i("AUDIO_IMPORT mounting %s: chunk=%u bytes", s_media.p_name,
               AUDIO_IMPORT_CHUNK_BYTES);
    FRESULT ret = f_mount(&s_fs, s_drive, 1U);
    if (FR_OK == ret) {
        TCHAR directory[] = AUDIO_IMPORT_MP3_DIRECTORY;
        directory[0U]     = s_drive[0U];
        ret               = f_opendir(&s_dir, directory);
        if (FR_NO_PATH == ret) {
            s_state = AUDIO_IMPORT_CONFIG;
            return 1U;
        }
    }
    if (FR_OK != ret) {
        ++s_failed;
        plat_log_w("AUDIO_IMPORT mount or open " BOARD_MEDIA_MP3_PATH ": ret=%u",
                   (unsigned int)ret);
        audio_import_complete("stopped");
        return 0U;
    }
    s_dir_open = 1U;
    return 1U;
}

uint8_t audio_import_app_is_active(void) {
    return AUDIO_IMPORT_IDLE != s_state;
}

audio_import_batch_result_t audio_import_app_result(void) {
    audio_import_result_t mp3 = AUDIO_IMPORT_RESULT_NOT_FOUND;
    if (0U != s_conflicts || 0U != s_failed) {
        mp3 = AUDIO_IMPORT_RESULT_FAILED;
    } else if (0U != s_imported) {
        mp3 = AUDIO_IMPORT_RESULT_OK;
    }
    return (audio_import_batch_result_t){.config       = s_config_result,
                                         .mp3          = mp3,
                                         .deletion     = s_delete_result,
                                         .mp3_no_space = s_no_space};
}

void audio_import_app_poll(void) {
    if (AUDIO_IMPORT_IDLE == s_state) {
        return;
    }
    if (AUDIO_IMPORT_DISCARD != s_state && 0U == s_media.pf_present()) {
        plat_log_w("AUDIO_IMPORT %s removed", s_media.p_name);
        audio_import_discard("source removed", 0U, 1U);
    }
    switch (s_state) {
        case AUDIO_IMPORT_DELETE_LIST:
            audio_import_delete_list_step();
            break;
        case AUDIO_IMPORT_FORMAT:
            audio_import_format_step();
            break;
        case AUDIO_IMPORT_DELETE:
            audio_import_delete_step();
            break;
        case AUDIO_IMPORT_CONFIG:
            audio_import_config_step();
            break;
        case AUDIO_IMPORT_SCAN:
        case AUDIO_IMPORT_FIND:
            audio_import_directory_step();
            break;
        case AUDIO_IMPORT_OPEN_DESTINATION:
            audio_import_open_destination();
            break;
        case AUDIO_IMPORT_COPY:
            audio_import_copy_step();
            break;
        case AUDIO_IMPORT_PUBLISH:
            audio_import_publish();
            break;
        case AUDIO_IMPORT_DISCARD:
            audio_import_cleanup_step();
            break;
        default:
            break;
    }
}

/* end of file ----------------------------------------------------------------------------------*/
