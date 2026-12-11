/**
 **************************************************************************************************
 *@file               :   firmware_upgrade_app.h
 *@brief              :   Stage and verify one firmware image at a time.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef FIRMWARE_UPGRADE_APP_H
#define FIRMWARE_UPGRADE_APP_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
// #include <stddef.h>
#include "plat_error.h"
#include "qspi_access_port.h"

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ---------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/

typedef struct FIRMWARE_UPGRADE_IO_T {
    /* Fill exactly size bytes; BUSY means the next block is not ready yet. */
    platform_err_t (*pf_read)(void *p_context, uint8_t *p_data, uint32_t size);
    void *p_context;
    /* Optional, nonblocking policy checked with the QSPI lock held before erase. */
    uint8_t (*pf_erase_allowed)(void);
    /* Optional task wait between busy polls. Called with the QSPI mutex held. */
    void (*pf_erase_wait_ms)(uint32_t);
    /* Maximum continuous wait for QSPI ownership; zero keeps the local media behavior. */
    uint32_t lock_wait_timeout_ms;
} firmware_upgrade_io_t;

typedef struct FIRMWARE_UPGRADE_PACKAGE_INFO_T {
    uint32_t version;
    uint32_t image_size;
} firmware_upgrade_package_info_t;

typedef enum FIRMWARE_UPGRADE_PROGRESS_T {
    FIRMWARE_UPGRADE_PROGRESS_IDLE = 0U,
    FIRMWARE_UPGRADE_PROGRESS_WORKING,
    FIRMWARE_UPGRADE_PROGRESS_DONE,
    FIRMWARE_UPGRADE_PROGRESS_FAILED,
    FIRMWARE_UPGRADE_PROGRESS_INVALID,
    FIRMWARE_UPGRADE_PROGRESS_ERASE_DEFERRED,
} firmware_upgrade_progress_t;

/* variables ------------------------------------------------------------------------------------*/

/* function  ------------------------------------------------------------------------------------*/

/* All session calls belong to one task. Sources in other tasks must hand work to it. */
void firmware_upgrade_app_init(const qspi_access_t *p_lock);
uint8_t firmware_upgrade_app_package_size_valid(uint32_t package_size);
/* Start verifies the VCP2 header before touching QSPI. The source starts at byte 0. */
platform_err_t firmware_upgrade_app_start(uint32_t                         package_size,
                                          const firmware_upgrade_io_t     *p_io,
                                          firmware_upgrade_package_info_t *p_info);
/* The optional CRC output is written only when verification succeeds. */
firmware_upgrade_progress_t firmware_upgrade_app_poll(uint32_t *p_verified_crc32);
void                        firmware_upgrade_app_cancel(void);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* FIRMWARE_UPGRADE_APP_H */
/* end of file ----------------------------------------------------------------------------------*/
