/**
 ******************************************************************************
 *@file               :   bsp_storage_flash.c
 *@brief              :   Bind the board QSPI storage Flash capability.
 *@version            :   V1.0
 ******************************************************************************
 */

#include <stddef.h>
#include "board_resources.h"
#include "bsp_storage_flash.h"
#include "spi_nor.h"
#include "plat_log.h"
#include "plat_qspi.h"
#include "plat_sys.h"

static spi_nor_device_t storage_flash_device;

_Static_assert(BSP_STORAGE_FLASH_CAPACITY_BYTES ==
                   SPI_NOR_CAPACITY_BYTES,
               "Storage Flash capacity mismatch");
_Static_assert(BSP_STORAGE_FLASH_PAGE_SIZE_BYTES ==
                   SPI_NOR_PAGE_SIZE_BYTES,
               "Storage Flash page size mismatch");
_Static_assert(BSP_STORAGE_FLASH_SECTOR_SIZE_BYTES ==
                   SPI_NOR_SECTOR_SIZE_BYTES,
               "Storage Flash sector size mismatch");
_Static_assert(BSP_STORAGE_FLASH_JEDEC_ID_SIZE ==
                   SPI_NOR_JEDEC_ID_SIZE,
               "Storage Flash JEDEC ID size mismatch");

static spi_nor_ret_t bsp_storage_flash_ret_from_platform(platform_err_t ret)
{
    switch(ret)
    {
        case PLATFORM_ERR_OK:
            return SPI_NOR_RET_OK;
        case PLATFORM_ERR_PARAM:
            return SPI_NOR_RET_PARAM;
        case PLATFORM_ERR_BUSY:
            return SPI_NOR_RET_BUSY;
        case PLATFORM_ERR_TIMEOUT:
            return SPI_NOR_RET_TIMEOUT;
        default:
            return SPI_NOR_RET_IO;
    }
}

static platform_err_t bsp_storage_flash_ret_to_platform(spi_nor_ret_t ret)
{
    switch(ret)
    {
        case SPI_NOR_RET_OK:
            return PLATFORM_ERR_OK;
        case SPI_NOR_RET_PARAM:
            return PLATFORM_ERR_PARAM;
        case SPI_NOR_RET_BUSY:
            return PLATFORM_ERR_BUSY;
        case SPI_NOR_RET_TIMEOUT:
            return PLATFORM_ERR_TIMEOUT;
        default:
            return PLATFORM_ERR_HW;
    }
}

static spi_nor_ret_t bsp_storage_flash_command_convert(
    const spi_nor_command_t *p_source,
    plat_qspi_command_t       *p_target)
{
    if((NULL == p_source) || (NULL == p_target))
    {
        return SPI_NOR_RET_PARAM;
    }

    p_target->instruction = p_source->instruction;
    p_target->address = p_source->address;
    p_target->address_size = p_source->address_size;
    p_target->dummy_cycles = p_source->dummy_cycles;
    switch(p_source->transfer_mode)
    {
        case SPI_NOR_TRANSFER_1_1_1:
            p_target->transfer_mode = PLAT_QSPI_TRANSFER_1_1_1;
            break;
        case SPI_NOR_TRANSFER_1_1_4:
            p_target->transfer_mode = PLAT_QSPI_TRANSFER_1_1_4;
            break;
        default:
            return SPI_NOR_RET_PARAM;
    }
    return SPI_NOR_RET_OK;
}

static spi_nor_ret_t bsp_storage_flash_command(
    void                       *p_context,
    const spi_nor_command_t  *p_command,
    uint32_t                    timeout_ms)
{
    plat_qspi_command_t command;
    spi_nor_ret_t ret;

    (void)p_context;
    ret = bsp_storage_flash_command_convert(p_command, &command);
    if(SPI_NOR_RET_OK != ret)
    {
        return ret;
    }
    return bsp_storage_flash_ret_from_platform(
        plat_qspi_command(BOARD_QSPI_STORAGE, &command, timeout_ms));
}

static spi_nor_ret_t bsp_storage_flash_qspi_read(
    void                       *p_context,
    const spi_nor_command_t  *p_command,
    uint8_t                    *p_data,
    uint32_t                    data_size,
    uint32_t                    timeout_ms)
{
    plat_qspi_command_t command;
    spi_nor_ret_t ret;

    (void)p_context;
    ret = bsp_storage_flash_command_convert(p_command, &command);
    if(SPI_NOR_RET_OK != ret)
    {
        return ret;
    }
    return bsp_storage_flash_ret_from_platform(
        plat_qspi_read(BOARD_QSPI_STORAGE,
                       &command,
                       p_data,
                       data_size,
                       timeout_ms));
}

static spi_nor_ret_t bsp_storage_flash_qspi_write(
    void                       *p_context,
    const spi_nor_command_t  *p_command,
    const uint8_t              *p_data,
    uint32_t                    data_size,
    uint32_t                    timeout_ms)
{
    plat_qspi_command_t command;
    spi_nor_ret_t ret;

    (void)p_context;
    ret = bsp_storage_flash_command_convert(p_command, &command);
    if(SPI_NOR_RET_OK != ret)
    {
        return ret;
    }
    return bsp_storage_flash_ret_from_platform(
        plat_qspi_write(BOARD_QSPI_STORAGE,
                        &command,
                        p_data,
                        data_size,
                        timeout_ms));
}

static uint32_t bsp_storage_flash_tick_ms(void *p_context)
{
    (void)p_context;
    return plat_tick_get_ms();
}

static void bsp_storage_flash_delay_ms(void *p_context, uint32_t delay_ms)
{
    (void)p_context;
    plat_delay_ms(delay_ms);
}

platform_err_t bsp_storage_flash_init(uint32_t timeout_ms)
{
    static const spi_nor_io_t io =
    {
        bsp_storage_flash_command,
        bsp_storage_flash_qspi_read,
        bsp_storage_flash_qspi_write,
        bsp_storage_flash_tick_ms,
        bsp_storage_flash_delay_ms,
        NULL
    };

    const spi_nor_ret_t ret = spi_nor_init(&storage_flash_device, &io, timeout_ms);
    if (SPI_NOR_RET_OK == ret) {
        const char *p_mode = "1-1-1";
        if (0U != storage_flash_device.quad_probe_pending) {
            p_mode = "1-1-1 (quad check pending)";
        } else if (SPI_NOR_TRANSFER_1_1_4 == storage_flash_device.read_mode) {
            p_mode = "1-1-4";
        }
        plat_log_i("Storage QSPI read: %s", p_mode);
    }
    return bsp_storage_flash_ret_to_platform(ret);
}

platform_err_t bsp_storage_flash_info_get(
    bsp_storage_flash_info_t *p_info)
{
    spi_nor_ret_t ret;

    if(NULL == p_info)
    {
        return PLATFORM_ERR_PARAM;
    }
    p_info->capacity_bytes = 0U;
    p_info->page_size_bytes = 0U;
    p_info->sector_size_bytes = 0U;
    p_info->jedec_id[0] = 0U;
    p_info->jedec_id[1] = 0U;
    p_info->jedec_id[2] = 0U;
    ret = spi_nor_jedec_id_get(&storage_flash_device,
                                 p_info->jedec_id,
                                 BSP_STORAGE_FLASH_JEDEC_ID_SIZE);
    if(SPI_NOR_RET_OK == ret)
    {
        p_info->capacity_bytes = BSP_STORAGE_FLASH_CAPACITY_BYTES;
        p_info->page_size_bytes = BSP_STORAGE_FLASH_PAGE_SIZE_BYTES;
        p_info->sector_size_bytes = BSP_STORAGE_FLASH_SECTOR_SIZE_BYTES;
    }
    return bsp_storage_flash_ret_to_platform(ret);
}

platform_err_t bsp_storage_flash_read(uint32_t address,
                                      uint8_t *p_data,
                                      uint32_t data_size,
                                      uint32_t timeout_ms)
{
    const uint8_t probe_pending = storage_flash_device.quad_probe_pending;
    const spi_nor_transfer_mode_t mode = storage_flash_device.read_mode;
    const spi_nor_ret_t ret =
        spi_nor_read(&storage_flash_device, address, p_data, data_size, timeout_ms);
    if (0U != probe_pending && 0U == storage_flash_device.quad_probe_pending) {
        if (SPI_NOR_TRANSFER_1_1_4 == storage_flash_device.read_mode) {
            plat_log_i("Storage QSPI read: 1-1-4 verified");
        } else {
            plat_log_w("Storage QSPI quad check failed, using 1-1-1");
        }
    } else if (mode != storage_flash_device.read_mode) {
        plat_log_w("Storage QSPI quad read failed, using 1-1-1");
    }
    return bsp_storage_flash_ret_to_platform(ret);
}

platform_err_t bsp_storage_flash_program(uint32_t address,
                                         const uint8_t *p_data,
                                         uint32_t data_size,
                                         uint32_t timeout_ms)
{
    return bsp_storage_flash_ret_to_platform(
        spi_nor_program(&storage_flash_device,
                          address,
                          p_data,
                          data_size,
                          timeout_ms));
}

platform_err_t bsp_storage_flash_sector_erase(uint32_t address,
                                              uint32_t timeout_ms)
{
    return bsp_storage_flash_ret_to_platform(
        spi_nor_sector_erase(&storage_flash_device,
                               address,
                               timeout_ms));
}

platform_err_t bsp_storage_flash_sector_erase_with_wait(uint32_t address,
                                                        uint32_t timeout_ms,
                                                        void (*pf_wait_ms)(uint32_t)) {
    return bsp_storage_flash_ret_to_platform(
        spi_nor_sector_erase_with_wait(&storage_flash_device, address, timeout_ms, pf_wait_ms));
}
