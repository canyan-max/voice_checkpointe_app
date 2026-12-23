/**
 ******************************************************************************
 *@file               :   storage_filesystem_service.h
 *@brief              :   Nonvolatile storage filesystem service.
 *@version            :   V1.0
 ******************************************************************************
 */
#ifndef STORAGE_FILESYSTEM_SERVICE_H
#define STORAGE_FILESYSTEM_SERVICE_H

#ifdef __cplusplus
extern "C"
{
#endif

#include <stdint.h>
#include "board_storage_layout.h"

#define STORAGE_FILESYSTEM_SERVICE_BASE_ADDRESS      \
    BOARD_STORAGE_FILESYSTEM_BASE_ADDRESS
#define STORAGE_FILESYSTEM_SERVICE_REGION_SIZE_BYTES \
    BOARD_STORAGE_FILESYSTEM_SIZE_BYTES

typedef enum STORAGE_FILESYSTEM_SERVICE_RET_T
{
    STORAGE_FILESYSTEM_SERVICE_RET_OK = 0,
    STORAGE_FILESYSTEM_SERVICE_RET_PARAM,
    STORAGE_FILESYSTEM_SERVICE_RET_HW,
    STORAGE_FILESYSTEM_SERVICE_RET_BUSY,
    STORAGE_FILESYSTEM_SERVICE_RET_TIMEOUT,
    STORAGE_FILESYSTEM_SERVICE_RET_NOT_FOUND,
    STORAGE_FILESYSTEM_SERVICE_RET_CORRUPT,
    STORAGE_FILESYSTEM_SERVICE_RET_STATE,
    STORAGE_FILESYSTEM_SERVICE_RET_NO_SPACE
} storage_filesystem_service_ret_t;

typedef enum STORAGE_FILESYSTEM_SERVICE_OPEN_MODE_T
{
    STORAGE_FILESYSTEM_SERVICE_OPEN_READ = 0,
    STORAGE_FILESYSTEM_SERVICE_OPEN_WRITE_TRUNCATE
} storage_filesystem_service_open_mode_t;

/**
 * @brief Initialize the storage Flash and mount its filesystem.
 * @note If mounting fails, formatting is allowed only when the complete
 *       reserved region is blank. The module owns one filesystem instance and
 *       separate short-file and streaming handles; callers must serialize access.
 */
storage_filesystem_service_ret_t storage_filesystem_service_init(
    uint32_t timeout_ms,
    uint8_t *p_was_formatted);

storage_filesystem_service_ret_t storage_filesystem_service_deinit(void);

/* Destructively recreate and mount the filesystem partition. Caller owns the FS lock. */
storage_filesystem_service_ret_t storage_filesystem_service_format(void);

storage_filesystem_service_ret_t storage_filesystem_service_file_open(
    const char *p_path,
    storage_filesystem_service_open_mode_t mode);

storage_filesystem_service_ret_t storage_filesystem_service_file_size_get(
    uint32_t *p_size);

storage_filesystem_service_ret_t storage_filesystem_service_file_read(
    uint8_t *p_data,
    uint32_t data_size,
    uint32_t *p_read_size);

storage_filesystem_service_ret_t storage_filesystem_service_file_write(
    const uint8_t *p_data,
    uint32_t data_size,
    uint32_t *p_write_size);

storage_filesystem_service_ret_t storage_filesystem_service_file_sync(void);

storage_filesystem_service_ret_t storage_filesystem_service_file_close(void);

/* Replace the destination in one filesystem operation; both files must be closed. */
storage_filesystem_service_ret_t storage_filesystem_service_file_replace(const char *p_source,
                                                                        const char *p_destination);

/* Attach metadata to a closed staging file, then replace the destination in one rename. */
storage_filesystem_service_ret_t storage_filesystem_service_file_publish(const char *p_source,
                                                                         const char *p_destination,
                                                                         uint8_t     attribute,
                                                                         const uint8_t *p_data,
                                                                         uint32_t       size);

/* Estimated free allocation bytes. File overhead may reduce usable payload. */
storage_filesystem_service_ret_t storage_filesystem_service_space_get(uint32_t *p_free_bytes);
/* Remove one regular file; a missing file returns NOT_FOUND. Both calls require the FS lock. */
storage_filesystem_service_ret_t storage_filesystem_service_file_remove(const char *p_path);

/* Separate streaming writer so callers can save short config files between chunks.
 * Serialize every call to this service with the same filesystem/Flash lock. */
storage_filesystem_service_ret_t storage_filesystem_service_directory_ensure(const char *p_path);

storage_filesystem_service_ret_t storage_filesystem_service_stream_open(const char *p_temp_path);

/* Reader and writer share one stream, separate from short config I/O.
 * Serialize each call with the filesystem/Flash lock, as for writes. */
storage_filesystem_service_ret_t storage_filesystem_service_reader_open(const char *p_path);
/* Caller holds the same lock as reader open/close. */
uint8_t storage_filesystem_service_reader_is_open(void);
storage_filesystem_service_ret_t
storage_filesystem_service_reader_read(uint8_t *p_data, uint32_t capacity, uint32_t *p_read_size);
storage_filesystem_service_ret_t storage_filesystem_service_reader_seek(uint32_t offset);
storage_filesystem_service_ret_t storage_filesystem_service_reader_close(void);

storage_filesystem_service_ret_t storage_filesystem_service_stream_write(const uint8_t *p_data,
                                                                         uint32_t size);

/* Flush and close the writer, leaving its temporary file for readback. */
storage_filesystem_service_ret_t storage_filesystem_service_stream_close(void);

/* NULL destination aborts and removes the temporary file. On publication,
 * attach the attribute before renaming so the previous destination stays intact
 * until the new content and attribute are ready. */
storage_filesystem_service_ret_t storage_filesystem_service_stream_finish(
    const char *p_destination, uint8_t attribute, const uint8_t *p_data, uint32_t size);

storage_filesystem_service_ret_t storage_filesystem_service_attribute_read(
    const char *p_path, uint8_t attribute, uint8_t *p_data, uint32_t capacity, uint32_t *p_size);

/* Visit regular files directly in the directory. Return zero to stop visiting.
 * The name is borrowed; the callback may read attributes but must not modify the filesystem. */
typedef uint8_t (*storage_filesystem_service_file_visitor_t)(const char *p_name, void *p_context);

storage_filesystem_service_ret_t storage_filesystem_service_directory_visit_files(
    const char *p_path, storage_filesystem_service_file_visitor_t pf_visit, void *p_context);

#ifdef __cplusplus
}
#endif

#endif /* STORAGE_FILESYSTEM_SERVICE_H */
