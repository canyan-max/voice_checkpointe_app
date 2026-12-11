/**
 **************************************************************************************************
 *@file               :   firmware_upgrade_app.c
 *@brief              :   Stage and verify one firmware image at a time.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include <string.h>
#include "firmware_upgrade_app.h"
#include "board_ota_public_key.h"
#include "board_storage_layout.h"
#include "firmware_staging_service.h"
#include "led_indicator_app.h"
#include "monocypher-ed25519.h"
#include "plat_log.h"
#include "plat_sys.h"
#include "tinycrypt/constants.h"
#include "tinycrypt/sha256.h"
/* define   -------------------------------------------------------------------------------------*/

#define FIRMWARE_UPGRADE_BLOCK_BYTES (512U)
#define FIRMWARE_UPGRADE_FLASH_TIMEOUT_MS (500U)
#define FIRMWARE_UPGRADE_MAGIC_VCP2 (0x32504356U)
#define FIRMWARE_UPGRADE_TYPE_APP (1U)
#define FIRMWARE_UPGRADE_VERSION_OFFSET (4U)
#define FIRMWARE_UPGRADE_TYPE_OFFSET (8U)
#define FIRMWARE_UPGRADE_SIZE_OFFSET (12U)
#define FIRMWARE_UPGRADE_DIGEST_OFFSET (16U)
#define FIRMWARE_UPGRADE_SIGNATURE_OFFSET (FIRMWARE_UPGRADE_DIGEST_OFFSET + TC_SHA256_DIGEST_SIZE)
#define FIRMWARE_UPGRADE_SIGNATURE_BYTES (64U)
#define FIRMWARE_UPGRADE_HEADER_BYTES                                                             \
    (FIRMWARE_UPGRADE_SIGNATURE_OFFSET + FIRMWARE_UPGRADE_SIGNATURE_BYTES)
#define FIRMWARE_UPGRADE_MIN_IMAGE_BYTES (10U)

/* typedef --------------------------------------------------------------------------------------*/

typedef enum FIRMWARE_UPGRADE_STAGE_T {
    FIRMWARE_UPGRADE_IDLE = 0U,
    FIRMWARE_UPGRADE_ERASE_METADATA,
    FIRMWARE_UPGRADE_ERASE_IMAGE,
    FIRMWARE_UPGRADE_READ_SOURCE,
    FIRMWARE_UPGRADE_WRITE_IMAGE,
    FIRMWARE_UPGRADE_VERIFY_IMAGE,
    FIRMWARE_UPGRADE_PUBLISH,
} firmware_upgrade_stage_t;

typedef struct FIRMWARE_UPGRADE_SESSION_T {
    firmware_upgrade_io_t         io;
    firmware_upgrade_stage_t      stage;
    uint32_t                      image_size;
    uint32_t                      offset;
    uint32_t                      flash_crc;
    uint32_t                      lock_wait_started_ms;
    uint32_t                      erase_max_ms;
    uint32_t                      write_max_ms;
    uint32_t                      read_max_ms;
    uint8_t                       lock_waiting;
    struct tc_sha256_state_struct sha256;
    uint8_t                       expected_digest[TC_SHA256_DIGEST_SIZE];
} firmware_upgrade_session_t;

/* variables ------------------------------------------------------------------------------------*/

static qspi_access_t              s_lock;
static firmware_upgrade_session_t s_session;
static const uint8_t              s_public_key[] = BOARD_OTA_PUBLIC_KEY_BYTES;
_Static_assert(sizeof(s_public_key) == 32U, "Ed25519 public key must be 32 bytes");
/* Owned by this session; reused for source data and QSPI verification. */
static uint8_t s_block[FIRMWARE_UPGRADE_BLOCK_BYTES];

/* private  functions  --------------------------------------------------------------------------*/

static uint32_t firmware_upgrade_read_u32_le(const uint8_t *p_data) {
    return (uint32_t)p_data[0U] | ((uint32_t)p_data[1U] << 8U) | ((uint32_t)p_data[2U] << 16U) |
           ((uint32_t)p_data[3U] << 24U);
}

static uint32_t firmware_upgrade_crc32(uint32_t crc, const uint8_t *p_data, uint32_t size) {
    for (uint32_t i = 0U; i < size; ++i) {
        crc ^= p_data[i];
        for (uint32_t bit = 0U; bit < 8U; ++bit) {
            crc = (crc >> 1U) ^ ((0U != (crc & 1U)) ? 0xEDB88320UL : 0U);
        }
    }
    return crc;
}

static void firmware_upgrade_check_indicator(platform_err_t ret) {
    if (PLATFORM_ERR_OK != ret) {
        plat_log_w("Firmware upgrade indicator failed: ret=%u", (unsigned int)ret);
    }
}

static firmware_upgrade_progress_t firmware_upgrade_complete(firmware_upgrade_progress_t progress) {
    s_session.stage = FIRMWARE_UPGRADE_IDLE;
    firmware_upgrade_check_indicator(led_indicator_app_upgrade_stop());
    return progress;
}

static firmware_upgrade_progress_t firmware_upgrade_fail(const char *p_area, platform_err_t ret) {
    plat_log_w("Firmware upgrade %s failed: ret=%u stage=%u offset=%lu", p_area, (unsigned int)ret,
               (unsigned int)s_session.stage, (unsigned long)s_session.offset);
    return firmware_upgrade_complete(FIRMWARE_UPGRADE_PROGRESS_FAILED);
}

static firmware_upgrade_progress_t firmware_upgrade_read_source(uint32_t size) {
    const platform_err_t ret = s_session.io.pf_read(s_session.io.p_context, s_block, size);
    if (PLATFORM_ERR_OK == ret) {
        s_session.stage = FIRMWARE_UPGRADE_WRITE_IMAGE;
    } else if (PLATFORM_ERR_BUSY != ret) {
        return firmware_upgrade_fail("source", ret);
    }
    return FIRMWARE_UPGRADE_PROGRESS_WORKING;
}

static firmware_upgrade_progress_t firmware_upgrade_verify_readback(uint32_t size) {
    if (TC_CRYPTO_SUCCESS != tc_sha256_update(&s_session.sha256, s_block, size)) {
        return firmware_upgrade_fail("SHA-256 update", PLATFORM_ERR_HW);
    }
    s_session.flash_crc = firmware_upgrade_crc32(s_session.flash_crc, s_block, size);
    s_session.offset += size;
    if (s_session.offset == s_session.image_size) {
        uint8_t digest[TC_SHA256_DIGEST_SIZE] = {0};
        if (TC_CRYPTO_SUCCESS != tc_sha256_final(digest, &s_session.sha256)) {
            return firmware_upgrade_fail("SHA-256 final", PLATFORM_ERR_HW);
        }
        if (0 != memcmp(digest, s_session.expected_digest, sizeof(digest))) {
            plat_log_w("Firmware upgrade SHA-256 mismatch: staged image does not match signature");
            return firmware_upgrade_complete(FIRMWARE_UPGRADE_PROGRESS_INVALID);
        }
        s_session.stage = FIRMWARE_UPGRADE_PUBLISH;
    }
    return FIRMWARE_UPGRADE_PROGRESS_WORKING;
}

static firmware_upgrade_progress_t firmware_upgrade_process_flash(uint32_t size) {
    if (0U == s_lock.pf_lock(0U)) {
        if (0U != s_session.io.lock_wait_timeout_ms) {
            const uint32_t now_ms = plat_tick_get_ms();
            if (0U == s_session.lock_waiting) {
                s_session.lock_waiting         = 1U;
                s_session.lock_wait_started_ms = now_ms;
            } else if ((now_ms - s_session.lock_wait_started_ms) >=
                       s_session.io.lock_wait_timeout_ms) {
                return firmware_upgrade_fail("QSPI lock", PLATFORM_ERR_TIMEOUT);
            }
        }
        return FIRMWARE_UPGRADE_PROGRESS_WORKING;
    }
    s_session.lock_waiting = 0U;
    if ((FIRMWARE_UPGRADE_ERASE_METADATA == s_session.stage ||
         FIRMWARE_UPGRADE_ERASE_IMAGE == s_session.stage) &&
        NULL != s_session.io.pf_erase_allowed && 0U == s_session.io.pf_erase_allowed()) {
        s_lock.pf_unlock();
        return FIRMWARE_UPGRADE_PROGRESS_ERASE_DEFERRED;
    }
    const uint32_t started_ms = plat_tick_get_ms();
    uint32_t      *p_max_ms   = NULL;
    platform_err_t ret        = PLATFORM_ERR_PARAM;
    switch (s_session.stage) {
        case FIRMWARE_UPGRADE_ERASE_METADATA:
            p_max_ms = &s_session.erase_max_ms;
            ret      = firmware_staging_erase_metadata(FIRMWARE_UPGRADE_FLASH_TIMEOUT_MS,
                                                       s_session.io.pf_erase_wait_ms);
            break;
        case FIRMWARE_UPGRADE_ERASE_IMAGE:
            p_max_ms = &s_session.erase_max_ms;
            ret      = firmware_staging_erase(s_session.offset, FIRMWARE_UPGRADE_FLASH_TIMEOUT_MS,
                                              s_session.io.pf_erase_wait_ms);
            break;
        case FIRMWARE_UPGRADE_WRITE_IMAGE:
            p_max_ms = &s_session.write_max_ms;
            ret      = firmware_staging_write(s_session.offset, s_block, size,
                                              FIRMWARE_UPGRADE_FLASH_TIMEOUT_MS);
            break;
        case FIRMWARE_UPGRADE_VERIFY_IMAGE:
            p_max_ms = &s_session.read_max_ms;
            ret      = firmware_staging_read(s_session.offset, s_block, size,
                                             FIRMWARE_UPGRADE_FLASH_TIMEOUT_MS);
            break;
        case FIRMWARE_UPGRADE_PUBLISH:
            ret = firmware_staging_publish(s_session.image_size, s_session.flash_crc ^ UINT32_MAX,
                                           FIRMWARE_UPGRADE_FLASH_TIMEOUT_MS);
            break;
        default:
            break;
    }
    const uint32_t elapsed_ms = plat_tick_get_ms() - started_ms;
    s_lock.pf_unlock();
    if (NULL != p_max_ms && elapsed_ms > *p_max_ms) {
        *p_max_ms = elapsed_ms;
    }
    if (PLATFORM_ERR_OK != ret) {
        return firmware_upgrade_fail("QSPI", ret);
    }

    switch (s_session.stage) {
        case FIRMWARE_UPGRADE_ERASE_METADATA:
            s_session.stage = FIRMWARE_UPGRADE_ERASE_IMAGE;
            break;
        case FIRMWARE_UPGRADE_ERASE_IMAGE:
            s_session.offset += firmware_staging_sector_size();
            if (s_session.offset >= s_session.image_size) {
                s_session.offset = 0U;
                s_session.stage  = FIRMWARE_UPGRADE_READ_SOURCE;
            }
            break;
        case FIRMWARE_UPGRADE_WRITE_IMAGE:
            s_session.offset += size;
            if (s_session.offset == s_session.image_size) {
                s_session.offset = 0U;
                s_session.stage  = FIRMWARE_UPGRADE_VERIFY_IMAGE;
            } else {
                s_session.stage = FIRMWARE_UPGRADE_READ_SOURCE;
            }
            break;
        case FIRMWARE_UPGRADE_VERIFY_IMAGE:
            return firmware_upgrade_verify_readback(size);
        case FIRMWARE_UPGRADE_PUBLISH:
            if (NULL != s_session.io.pf_erase_allowed) {
                plat_log_i("Firmware upgrade QSPI max: erase=%lu ms write=%lu ms read=%lu ms",
                           (unsigned long)s_session.erase_max_ms,
                           (unsigned long)s_session.write_max_ms,
                           (unsigned long)s_session.read_max_ms);
            }
            return firmware_upgrade_complete(FIRMWARE_UPGRADE_PROGRESS_DONE);
        default:
            break;
    }
    return FIRMWARE_UPGRADE_PROGRESS_WORKING;
}

/* exported functions ---------------------------------------------------------------------------*/

void firmware_upgrade_app_init(const qspi_access_t *p_lock) {
    if (NULL != p_lock && FIRMWARE_UPGRADE_IDLE == s_session.stage) {
        s_lock = *p_lock;
    }
}

uint8_t firmware_upgrade_app_package_size_valid(uint32_t package_size) {
    return package_size >= FIRMWARE_UPGRADE_HEADER_BYTES + FIRMWARE_UPGRADE_MIN_IMAGE_BYTES &&
           package_size - FIRMWARE_UPGRADE_HEADER_BYTES <= BOARD_OTA_APP_SIZE_BYTES &&
           package_size - FIRMWARE_UPGRADE_HEADER_BYTES <= firmware_staging_capacity();
}

platform_err_t firmware_upgrade_app_start(uint32_t                         package_size,
                                          const firmware_upgrade_io_t     *p_io,
                                          firmware_upgrade_package_info_t *p_info) {
    if (FIRMWARE_UPGRADE_IDLE != s_session.stage) {
        return PLATFORM_ERR_BUSY;
    }
    if (NULL == p_io || NULL == p_io->pf_read || NULL == p_info) {
        return PLATFORM_ERR_PARAM;
    }
    if (NULL == s_lock.pf_lock || NULL == s_lock.pf_unlock) {
        return PLATFORM_ERR_HW;
    }
    if (0U == firmware_upgrade_app_package_size_valid(package_size)) {
        plat_log_w("Firmware upgrade invalid package size: bytes=%lu", (unsigned long)package_size);
        return PLATFORM_ERR_PARAM;
    }

    uint8_t              header[FIRMWARE_UPGRADE_HEADER_BYTES] = {0};
    const platform_err_t ret = p_io->pf_read(p_io->p_context, header, sizeof(header));
    if (PLATFORM_ERR_OK != ret) {
        return ret;
    }
    const uint32_t magic      = firmware_upgrade_read_u32_le(header);
    const uint32_t image_type = firmware_upgrade_read_u32_le(&header[FIRMWARE_UPGRADE_TYPE_OFFSET]);
    const uint32_t image_size = firmware_upgrade_read_u32_le(&header[FIRMWARE_UPGRADE_SIZE_OFFSET]);
    if (FIRMWARE_UPGRADE_MAGIC_VCP2 != magic || FIRMWARE_UPGRADE_TYPE_APP != image_type ||
        package_size - FIRMWARE_UPGRADE_HEADER_BYTES != image_size) {
        plat_log_w("Firmware upgrade invalid VCP2 header: magic=%08lX type=%lu image_bytes=%lu",
                   (unsigned long)magic, (unsigned long)image_type, (unsigned long)image_size);
        return PLATFORM_ERR_PARAM;
    }
    plat_log_i("Firmware upgrade VCP2 verifying signature");
    if (0 != crypto_ed25519_check(&header[FIRMWARE_UPGRADE_SIGNATURE_OFFSET], s_public_key, header,
                                  FIRMWARE_UPGRADE_SIGNATURE_OFFSET)) {
        plat_log_w("Firmware upgrade VCP2 signature rejected");
        return PLATFORM_ERR_PARAM;
    }
    plat_log_i("Firmware upgrade VCP2 signature accepted");
    if (TC_CRYPTO_SUCCESS != tc_sha256_init(&s_session.sha256)) {
        return PLATFORM_ERR_HW;
    }

    p_info->version      = firmware_upgrade_read_u32_le(&header[FIRMWARE_UPGRADE_VERSION_OFFSET]);
    p_info->image_size     = image_size;
    s_session.io           = *p_io;
    s_session.image_size   = image_size;
    s_session.offset       = 0U;
    s_session.flash_crc    = UINT32_MAX;
    s_session.lock_waiting = 0U;
    s_session.erase_max_ms = 0U;
    s_session.write_max_ms = 0U;
    s_session.read_max_ms  = 0U;
    memcpy(s_session.expected_digest, &header[FIRMWARE_UPGRADE_DIGEST_OFFSET],
           sizeof(s_session.expected_digest));
    s_session.stage = FIRMWARE_UPGRADE_ERASE_METADATA;
    firmware_upgrade_check_indicator(led_indicator_app_upgrade_start(plat_tick_get_ms()));
    return PLATFORM_ERR_OK;
}

firmware_upgrade_progress_t firmware_upgrade_app_poll(uint32_t *p_verified_crc32) {
    if (FIRMWARE_UPGRADE_IDLE == s_session.stage) {
        return FIRMWARE_UPGRADE_PROGRESS_IDLE;
    }
    firmware_upgrade_check_indicator(led_indicator_app_upgrade_poll(plat_tick_get_ms()));
    uint32_t size = s_session.image_size - s_session.offset;
    if (size > sizeof(s_block)) {
        size = sizeof(s_block);
    }
    if (FIRMWARE_UPGRADE_READ_SOURCE == s_session.stage) {
        return firmware_upgrade_read_source(size);
    }

    const firmware_upgrade_progress_t progress = firmware_upgrade_process_flash(size);
    if (FIRMWARE_UPGRADE_PROGRESS_DONE == progress && NULL != p_verified_crc32) {
        *p_verified_crc32 = s_session.flash_crc ^ UINT32_MAX;
    }
    return progress;
}

void firmware_upgrade_app_cancel(void) {
    if (FIRMWARE_UPGRADE_IDLE != s_session.stage) {
        (void)firmware_upgrade_complete(FIRMWARE_UPGRADE_PROGRESS_IDLE);
    }
}

/* end of file ----------------------------------------------------------------------------------*/
