/**
 **************************************************************************************************
 *@file               :   tf_upgrade_port.c
 *@brief              :   Connect the TF card to the firmware upgrade App.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include <limits.h>
#include "FreeRTOS.h"
#include "task.h"
#include "ff.h"
#include "tf_upgrade_port.h"
#include "board_media_layout.h"
#include "firmware_upgrade_app.h"
#include "plat_log.h"
#include "plat_sys.h"
#include "sd_card_presence_app.h"
#include "sd_disk_state.h"
/* define   -------------------------------------------------------------------------------------*/

#define TF_UPGRADE_DRIVE _T("0:")
#define TF_UPGRADE_IMAGE_PATH TF_UPGRADE_DRIVE BOARD_MEDIA_UPGRADE_PATH

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/

/* The startup task owns the mount and file from acquisition through cleanup. */
static FATFS    s_fs;
static FIL      s_file;
static uint8_t  s_file_open;
static uint8_t  s_active;
static uint32_t s_generation;
static uint32_t s_started_ms;
static uint32_t s_size;

/* private  functions  --------------------------------------------------------------------------*/

static uint8_t tf_upgrade_port_media_valid(void) {
    uint8_t  present    = 0U;
    uint32_t generation = 0U;
    return (PLATFORM_ERR_OK == sd_card_presence_app_snapshot_get(&present, &generation)) &&
           (0U != present) && (s_generation == generation);
}

/* Only called while this port owns the TF slot. An immediate mount can
 * register s_fs even if it cannot read the card. */
static void tf_upgrade_port_finish(void) {
    if (0U != s_file_open && 0U != tf_upgrade_port_media_valid()) {
        const FRESULT ret = f_close(&s_file);
        if (FR_OK != ret) {
            plat_log_w("TF_OTA close failed: ret=%u", (unsigned int)ret);
        }
    }
    s_file_open       = 0U;
    const FRESULT ret = f_mount(NULL, TF_UPGRADE_DRIVE, 0U);
    if (FR_OK != ret) {
        plat_log_w("TF_OTA unmount failed: ret=%u", (unsigned int)ret);
    }
    sd_disk_invalidate();
    s_active = 0U;
    sd_card_presence_app_slot_release();
}

static void tf_upgrade_port_fail(const char *p_stage, unsigned int detail) {
    plat_log_w("TF_OTA failed: %s ret=%u", p_stage, detail);
    tf_upgrade_port_finish();
}

static platform_err_t tf_upgrade_port_read(void *p_context, uint8_t *p_data, uint32_t size) {
    (void)p_context;
    if (NULL == p_data || 0U == size || size > UINT_MAX || 0U == s_file_open) {
        return PLATFORM_ERR_PARAM;
    }
    if (0U == tf_upgrade_port_media_valid()) {
        return PLATFORM_ERR_HW;
    }

    UINT          received = 0U;
    const FRESULT ret      = f_read(&s_file, p_data, (UINT)size, &received);
    if (FR_OK != ret || received != size) {
        plat_log_w("TF_OTA " BOARD_MEDIA_UPGRADE_FILENAME
                   " read failed: ret=%u got=%u expected=%lu",
                   (unsigned int)ret, (unsigned int)received, (unsigned long)size);
        return PLATFORM_ERR_HW;
    }
    return PLATFORM_ERR_OK;
}

/* exported functions ---------------------------------------------------------------------------*/

void tf_upgrade_port_request(void) {
    static const firmware_upgrade_io_t s_io = {
        .pf_read   = tf_upgrade_port_read,
        .p_context = NULL,
    };

    if (0U != s_active) {
        plat_log_w("TF_OTA staging in progress");
        return;
    }
    uint8_t present = 0U;
    if (PLATFORM_ERR_OK != sd_card_presence_app_snapshot_get(&present, &s_generation) ||
        0U == present) {
        plat_log_w("TF_OTA card not ready");
        return;
    }
    if (0U == sd_card_presence_app_slot_try_acquire()) {
        plat_log_w("TF_OTA card busy; retry after MP3 stops");
        return;
    }

    s_started_ms = plat_tick_get_ms();
    sd_disk_invalidate();
    plat_log_i("TF_OTA mounting drive, stack_free=%lu words",
               (unsigned long)uxTaskGetStackHighWaterMark(NULL));
    FRESULT ret = f_mount(&s_fs, TF_UPGRADE_DRIVE, 1U);
    if (FR_OK != ret) {
        tf_upgrade_port_fail("mount", (unsigned int)ret);
        return;
    }
    plat_log_i("TF_OTA mount OK, opening " BOARD_MEDIA_UPGRADE_PATH);
    ret = f_open(&s_file, TF_UPGRADE_IMAGE_PATH, FA_READ);
    if (FR_OK != ret) {
        tf_upgrade_port_fail("open " BOARD_MEDIA_UPGRADE_PATH, (unsigned int)ret);
        return;
    }
    s_file_open = 1U;

    const FSIZE_t package_size = f_size(&s_file);
    if (package_size != (uint32_t)package_size) {
        tf_upgrade_port_fail("size", 0U);
        return;
    }
    firmware_upgrade_package_info_t info = {0};
    const platform_err_t start_ret       = firmware_upgrade_app_start((uint32_t)package_size, &s_io,
                                                                      &info);
    if (PLATFORM_ERR_OK != start_ret) {
        tf_upgrade_port_fail("start", (unsigned int)start_ret);
        return;
    }

    s_size   = info.image_size;
    s_active = 1U;
    plat_log_i("TF_OTA staging " BOARD_MEDIA_UPGRADE_FILENAME
               ": version=%lu.%lu.%lu bytes=%lu stack_free=%lu words",
               (unsigned long)(info.version >> 16U), (unsigned long)((info.version >> 8U) & 0xFFU),
               (unsigned long)(info.version & 0xFFU), (unsigned long)s_size,
               (unsigned long)uxTaskGetStackHighWaterMark(NULL));
}

void tf_upgrade_port_poll(void) {
    if (0U == s_active) {
        return;
    }
    if (0U == tf_upgrade_port_media_valid()) {
        firmware_upgrade_app_cancel();
        tf_upgrade_port_fail("card removed", 0U);
        return;
    }

    uint32_t                          crc32    = 0U;
    const firmware_upgrade_progress_t progress = firmware_upgrade_app_poll(&crc32);
    if (FIRMWARE_UPGRADE_PROGRESS_DONE == progress) {
        tf_upgrade_port_finish();
        plat_log_i("TF_OTA verified: bytes=%lu crc=%08lX took=%lu ms stack_free=%lu words",
                   (unsigned long)s_size, (unsigned long)crc32,
                   (unsigned long)(plat_tick_get_ms() - s_started_ms),
                   (unsigned long)uxTaskGetStackHighWaterMark(NULL));
        plat_log_i("TF_OTA rebooting into Boot");
        plat_system_reset();
    } else if (FIRMWARE_UPGRADE_PROGRESS_WORKING != progress) {
        tf_upgrade_port_fail("staging or verification", (unsigned int)progress);
    }
}

uint8_t tf_upgrade_port_is_active(void) {
    return s_active;
}

/* end of file ----------------------------------------------------------------------------------*/
