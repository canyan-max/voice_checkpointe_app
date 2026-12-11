/**
 ******************************************************************************
 *@file               :   spi_nor.c
 *@brief              :   Implement board serial NOR Flash operations.
 *@version            :   V1.0
 ******************************************************************************
 */

#include <stddef.h>
#include <string.h>
#include "spi_nor.h"

#define SPI_NOR_COMMAND_WREN             (0x06U)
#define SPI_NOR_COMMAND_RDSR             (0x05U)
#define SPI_NOR_HG_COMMAND_WRSR          (0x01U)
#define SPI_NOR_COMMAND_RDID             (0x9FU)
#define SPI_NOR_COMMAND_SFDP             (0x5AU)
#define SPI_NOR_COMMAND_READ             (0x03U)
#define SPI_NOR_COMMAND_QUAD_READ        (0x6BU)
#define SPI_NOR_COMMAND_PAGE_PROGRAM     (0x02U)
#define SPI_NOR_COMMAND_SECTOR_ERASE     (0x20U)
#define SPI_NOR_ADDRESS_SIZE             (3U)
#define SPI_NOR_QUAD_READ_DUMMY_CYCLES   (8U)
#define SPI_NOR_STATUS_WIP_MASK          (0x01U)
#define SPI_NOR_STATUS_WEL_MASK          (0x02U)
#define SPI_NOR_HG_STATUS_QE_MASK        (0x40U)
#define SPI_NOR_GD_COMMAND_RDSR2         (0x35U)
#define SPI_NOR_GD_COMMAND_WRSR2         (0x31U)
#define SPI_NOR_GD_STATUS_QE_MASK        (0x02U)
#define SPI_NOR_QUAD_LEGACY_QER         (UINT8_MAX)
#define SPI_NOR_QUAD_PROBE_BYTES         (32U)
#define SPI_NOR_POWER_UP_DELAY_MS        (1U)
#define SPI_NOR_POLL_DELAY_MS            (1U)
#define SPI_NOR_SFDP_DUMMY_CYCLES       (8U)
#define SPI_NOR_SFDP_ADDRESS_LIMIT      (0x01000000UL)
#define SPI_NOR_SFDP_BFPT_DWORDS        (11U)
#define SPI_NOR_SFDP_QUAD_DWORDS        (15U)
#define SPI_NOR_SFDP_DENSITY_EXP_16MIB  (0x8000001BUL)

static spi_nor_ret_t spi_nor_io_validate(const spi_nor_io_t *p_io) {
    if ((NULL == p_io) || (NULL == p_io->command) || (NULL == p_io->read) ||
        (NULL == p_io->write) || (NULL == p_io->tick_ms) || (NULL == p_io->delay_ms)) {
        return SPI_NOR_RET_PARAM;
    }
    return SPI_NOR_RET_OK;
}

static spi_nor_ret_t spi_nor_validate(const spi_nor_device_t *p_device) {
    if (NULL == p_device) {
        return SPI_NOR_RET_PARAM;
    }
    if ((0U == p_device->is_initialized) ||
        (SPI_NOR_RET_OK != spi_nor_io_validate(&p_device->io))) {
        return SPI_NOR_RET_NOT_READY;
    }
    return SPI_NOR_RET_OK;
}

static spi_nor_ret_t spi_nor_range_validate(uint32_t address, uint32_t data_size) {
    if ((0U == data_size) || (address >= SPI_NOR_CAPACITY_BYTES) ||
        (data_size > (SPI_NOR_CAPACITY_BYTES - address))) {
        return SPI_NOR_RET_PARAM;
    }
    return SPI_NOR_RET_OK;
}

static spi_nor_ret_t spi_nor_timeout_remaining(spi_nor_device_t *p_device,
                                               uint32_t          start_ms,
                                               uint32_t          timeout_ms,
                                               uint32_t         *p_remaining_ms) {
    uint32_t elapsed_ms;

    if ((NULL == p_remaining_ms) || (0U == timeout_ms)) {
        return SPI_NOR_RET_PARAM;
    }
    elapsed_ms = p_device->io.tick_ms(p_device->io.p_context) - start_ms;
    if (elapsed_ms >= timeout_ms) {
        return SPI_NOR_RET_TIMEOUT;
    }
    *p_remaining_ms = timeout_ms - elapsed_ms;
    return SPI_NOR_RET_OK;
}

static spi_nor_ret_t
spi_nor_status_read_raw(spi_nor_device_t *p_device, uint8_t *p_status, uint32_t timeout_ms) {
    const spi_nor_command_t command = {SPI_NOR_COMMAND_RDSR, 0U, 0U, 0U, SPI_NOR_TRANSFER_1_1_1};

    return p_device->io.read(p_device->io.p_context, &command, p_status, 1U, timeout_ms);
}

static spi_nor_ret_t spi_nor_wait_ready_with_delay(spi_nor_device_t *p_device,
                                                   uint32_t          start_ms,
                                                   uint32_t          timeout_ms,
                                                   void (*pf_wait_ms)(uint32_t)) {
    spi_nor_ret_t ret;
    uint32_t      remaining_ms;
    uint8_t       status;

    for (;;) {
        ret = spi_nor_timeout_remaining(p_device, start_ms, timeout_ms, &remaining_ms);
        if (SPI_NOR_RET_OK != ret) {
            return ret;
        }
        ret = spi_nor_status_read_raw(p_device, &status, remaining_ms);
        if (SPI_NOR_RET_OK != ret) {
            return ret;
        }
        if (0U == (status & SPI_NOR_STATUS_WIP_MASK)) {
            return SPI_NOR_RET_OK;
        }
        if (NULL != pf_wait_ms) {
            pf_wait_ms(SPI_NOR_POLL_DELAY_MS);
        } else {
            p_device->io.delay_ms(p_device->io.p_context, SPI_NOR_POLL_DELAY_MS);
        }
    }
}

static spi_nor_ret_t
spi_nor_wait_ready(spi_nor_device_t *p_device, uint32_t start_ms, uint32_t timeout_ms) {
    return spi_nor_wait_ready_with_delay(p_device, start_ms, timeout_ms, NULL);
}

static spi_nor_ret_t
spi_nor_write_enable(spi_nor_device_t *p_device, uint32_t start_ms, uint32_t timeout_ms) {
    const spi_nor_command_t command = {SPI_NOR_COMMAND_WREN, 0U, 0U, 0U, SPI_NOR_TRANSFER_1_1_1};
    spi_nor_ret_t           ret;
    uint32_t                remaining_ms;
    uint8_t                 status;

    ret = spi_nor_timeout_remaining(p_device, start_ms, timeout_ms, &remaining_ms);
    if (SPI_NOR_RET_OK != ret) {
        return ret;
    }
    ret = p_device->io.command(p_device->io.p_context, &command, remaining_ms);
    if (SPI_NOR_RET_OK != ret) {
        return ret;
    }
    ret = spi_nor_timeout_remaining(p_device, start_ms, timeout_ms, &remaining_ms);
    if (SPI_NOR_RET_OK != ret) {
        return ret;
    }
    ret = spi_nor_status_read_raw(p_device, &status, remaining_ms);
    if (SPI_NOR_RET_OK != ret) {
        return ret;
    }
    if (0U == (status & SPI_NOR_STATUS_WEL_MASK)) {
        return SPI_NOR_RET_IO;
    }
    return SPI_NOR_RET_OK;
}

static spi_nor_ret_t
spi_nor_hg_quad_enable(spi_nor_device_t *p_device, uint32_t start_ms, uint32_t timeout_ms) {
    const spi_nor_command_t command = {SPI_NOR_HG_COMMAND_WRSR, 0U, 0U, 0U, SPI_NOR_TRANSFER_1_1_1};
    spi_nor_ret_t           ret;
    uint32_t                remaining_ms;
    uint8_t                 status;
    uint8_t                 new_status;

    ret = spi_nor_timeout_remaining(p_device, start_ms, timeout_ms, &remaining_ms);
    if (SPI_NOR_RET_OK != ret) {
        return ret;
    }
    ret = spi_nor_status_read_raw(p_device, &status, remaining_ms);
    if (SPI_NOR_RET_OK != ret) {
        return ret;
    }
    if (0U != (status & SPI_NOR_HG_STATUS_QE_MASK)) {
        return SPI_NOR_RET_OK;
    }

    ret = spi_nor_write_enable(p_device, start_ms, timeout_ms);
    if (SPI_NOR_RET_OK != ret) {
        return ret;
    }
    ret = spi_nor_timeout_remaining(p_device, start_ms, timeout_ms, &remaining_ms);
    if (SPI_NOR_RET_OK != ret) {
        return ret;
    }
    new_status = status | SPI_NOR_HG_STATUS_QE_MASK;
    ret = p_device->io.write(p_device->io.p_context, &command, &new_status, 1U, remaining_ms);
    if (SPI_NOR_RET_OK != ret) {
        return ret;
    }
    ret = spi_nor_wait_ready(p_device, start_ms, timeout_ms);
    if (SPI_NOR_RET_OK != ret) {
        return ret;
    }
    ret = spi_nor_timeout_remaining(p_device, start_ms, timeout_ms, &remaining_ms);
    if (SPI_NOR_RET_OK != ret) {
        return ret;
    }
    ret = spi_nor_status_read_raw(p_device, &status, remaining_ms);
    if ((SPI_NOR_RET_OK == ret) && (0U == (status & SPI_NOR_HG_STATUS_QE_MASK))) {
        ret = SPI_NOR_RET_IO;
    }
    return ret;
}

static spi_nor_ret_t spi_nor_sfdp_read(spi_nor_device_t *p_device,
                                       uint32_t          address,
                                       uint8_t          *p_data,
                                       uint32_t          size,
                                       uint32_t          start_ms,
                                       uint32_t          timeout_ms) {
    const spi_nor_command_t command = {
        SPI_NOR_COMMAND_SFDP,   address, SPI_NOR_ADDRESS_SIZE, SPI_NOR_SFDP_DUMMY_CYCLES,
        SPI_NOR_TRANSFER_1_1_1,
    };
    uint32_t      remaining_ms = 0U;
    spi_nor_ret_t ret = spi_nor_timeout_remaining(p_device, start_ms, timeout_ms, &remaining_ms);
    if (SPI_NOR_RET_OK != ret) {
        return ret;
    }
    return p_device->io.read(p_device->io.p_context, &command, p_data, size, remaining_ms);
}

static spi_nor_ret_t spi_nor_gd_status2_read(spi_nor_device_t *p_device,
                                             uint8_t          *p_status2,
                                             uint32_t          start_ms,
                                             uint32_t          timeout_ms) {
    const spi_nor_command_t command      = {SPI_NOR_GD_COMMAND_RDSR2, 0U, 0U, 0U,
                                            SPI_NOR_TRANSFER_1_1_1};
    uint32_t                remaining_ms = 0U;
    const spi_nor_ret_t     ret          = spi_nor_timeout_remaining(p_device, start_ms, timeout_ms,
                                                                     &remaining_ms);
    if (SPI_NOR_RET_OK != ret) {
        return ret;
    }
    return p_device->io.read(p_device->io.p_context, &command, p_status2, 1U, remaining_ms);
}

static spi_nor_ret_t
spi_nor_gd_quad_enable(spi_nor_device_t *p_device, uint32_t start_ms, uint32_t timeout_ms) {
    const spi_nor_command_t command      = {SPI_NOR_GD_COMMAND_WRSR2, 0U, 0U, 0U,
                                            SPI_NOR_TRANSFER_1_1_1};
    uint8_t                 status2      = 0U;
    uint32_t                remaining_ms = 0U;
    spi_nor_ret_t           ret = spi_nor_gd_status2_read(p_device, &status2, start_ms, timeout_ms);
    if (SPI_NOR_RET_OK != ret || 0U != (status2 & SPI_NOR_GD_STATUS_QE_MASK)) {
        return ret;
    }

    ret = spi_nor_write_enable(p_device, start_ms, timeout_ms);
    if (SPI_NOR_RET_OK != ret) {
        return ret;
    }
    ret = spi_nor_timeout_remaining(p_device, start_ms, timeout_ms, &remaining_ms);
    if (SPI_NOR_RET_OK != ret) {
        return ret;
    }
    /* Preserve the other status bits; use only the GD single-byte SR2 command. */
    const uint8_t requested = status2 | SPI_NOR_GD_STATUS_QE_MASK;
    ret = p_device->io.write(p_device->io.p_context, &command, &requested, 1U, remaining_ms);
    if (SPI_NOR_RET_OK != ret) {
        return ret;
    }
    ret = spi_nor_wait_ready(p_device, start_ms, timeout_ms);
    if (SPI_NOR_RET_OK != ret) {
        return ret;
    }
    ret = spi_nor_gd_status2_read(p_device, &status2, start_ms, timeout_ms);
    if (SPI_NOR_RET_OK == ret && 0U == (status2 & SPI_NOR_GD_STATUS_QE_MASK)) {
        return SPI_NOR_RET_IO;
    }
    return ret;
}

typedef spi_nor_ret_t (*spi_nor_quad_enable_t)(spi_nor_device_t *p_device,
                                               uint32_t          start_ms,
                                               uint32_t          timeout_ms);

typedef struct SPI_NOR_QUAD_PART_T {
    uint8_t               jedec_id[SPI_NOR_JEDEC_ID_SIZE];
    uint8_t               required_qer;
    spi_nor_quad_enable_t pf_enable_quad;
} spi_nor_quad_part_t;

/* Entries share 1-1-4 read 0x6B, zero mode clocks and eight wait clocks. */
static const spi_nor_quad_part_t s_quad_parts[] = {
    {{0xC2U, 0x20U, 0x18U}, SPI_NOR_QUAD_LEGACY_QER, spi_nor_hg_quad_enable}, /* HG25Q128B */
    {{0xC8U, 0x40U, 0x18U}, 6U, spi_nor_gd_quad_enable},                      /* GD */
};

static const spi_nor_quad_part_t *spi_nor_quad_part_find(const spi_nor_device_t *p_device) {
    for (size_t i = 0U; i < sizeof(s_quad_parts) / sizeof(s_quad_parts[0U]); ++i) {
        if (0 == memcmp(s_quad_parts[i].jedec_id, p_device->jedec_id, SPI_NOR_JEDEC_ID_SIZE)) {
            return &s_quad_parts[i];
        }
    }
    return NULL;
}

static spi_nor_ret_t spi_nor_sfdp_check(spi_nor_device_t          *p_device,
                                        const spi_nor_quad_part_t *p_part,
                                        uint32_t                   start_ms,
                                        uint32_t                   timeout_ms) {
    uint8_t       header[16U] = {0U};
    spi_nor_ret_t ret         = spi_nor_sfdp_read(p_device, 0U, header, sizeof(header), start_ms,
                                                  timeout_ms);
    if (SPI_NOR_RET_OK != ret) {
        return ret;
    }
    if (0x53U != header[0U] || 0x46U != header[1U] || 0x44U != header[2U] || 0x50U != header[3U] ||
        1U != header[5U] || 0U != header[8U] || 1U != header[10U] ||
        SPI_NOR_SFDP_BFPT_DWORDS > header[11U] || 0xFFU != header[15U]) {
        return SPI_NOR_RET_DEVICE;
    }

    const uint32_t table_address = (uint32_t)header[12U] | ((uint32_t)header[13U] << 8U) |
                                   ((uint32_t)header[14U] << 16U);
    const uint32_t header_end    = 8U + 8U * ((uint32_t)header[6U] + 1U);
    const uint32_t table_size    = (uint32_t)header[11U] * 4U;
    if (header_end > table_address || 0U != (table_address & 3U) ||
        table_size > SPI_NOR_SFDP_ADDRESS_LIMIT - table_address) {
        return SPI_NOR_RET_DEVICE;
    }

    uint8_t        table[SPI_NOR_SFDP_QUAD_DWORDS * 4U] = {0U};
    const uint32_t read_size = table_size < sizeof(table) ? table_size : sizeof(table);
    ret = spi_nor_sfdp_read(p_device, table_address, table, read_size, start_ms, timeout_ms);
    if (SPI_NOR_RET_OK != ret) {
        return ret;
    }

    /* Keep the existing 16 MiB layout, three-byte addressing and 256-byte pages. */
    const uint32_t density  = (uint32_t)table[4U] | ((uint32_t)table[5U] << 8U) |
                              ((uint32_t)table[6U] << 16U) | ((uint32_t)table[7U] << 24U);
    const uint32_t page_exp = (table[40U] >> 4U) & 0x0FU;
    if ((SPI_NOR_CAPACITY_BYTES * 8U - 1U != density &&
         SPI_NOR_SFDP_DENSITY_EXP_16MIB != density) ||
        0U != (table[2U] & 0x06U) || 1U != (table[0U] & 3U) ||
        SPI_NOR_COMMAND_SECTOR_ERASE != table[1U] || SPI_NOR_PAGE_SIZE_BYTES != (1UL << page_exp)) {
        return SPI_NOR_RET_DEVICE;
    }
    if (NULL != p_part && read_size == sizeof(table) && 0U != (table[2U] & 0x40U) &&
        SPI_NOR_COMMAND_QUAD_READ == table[11U] && SPI_NOR_QUAD_READ_DUMMY_CYCLES == table[10U] &&
        p_part->required_qer == ((table[58U] >> 4U) & 7U)) {
        /* Quad is optional. A QE failure leaves a usable standard read path. */
        p_device->quad_probe_pending = SPI_NOR_RET_OK ==
                                       p_part->pf_enable_quad(p_device, start_ms, timeout_ms);
    }
    return SPI_NOR_RET_OK;
}

spi_nor_ret_t
spi_nor_init(spi_nor_device_t *p_device, const spi_nor_io_t *p_io, uint32_t timeout_ms) {
    const spi_nor_command_t command = {SPI_NOR_COMMAND_RDID, 0U, 0U, 0U, SPI_NOR_TRANSFER_1_1_1};
    spi_nor_ret_t           ret;
    uint32_t                start_ms;
    uint32_t                remaining_ms;

    if ((NULL == p_device) || (0U == timeout_ms) || (SPI_NOR_RET_OK != spi_nor_io_validate(p_io))) {
        return SPI_NOR_RET_PARAM;
    }

    p_device->io                 = *p_io;
    p_device->is_initialized     = 0U;
    p_device->read_mode          = SPI_NOR_TRANSFER_1_1_1;
    p_device->quad_probe_pending = 0U;
    p_device->io.delay_ms(p_device->io.p_context, SPI_NOR_POWER_UP_DELAY_MS);
    start_ms = p_device->io.tick_ms(p_device->io.p_context);
    ret      = spi_nor_timeout_remaining(p_device, start_ms, timeout_ms, &remaining_ms);
    if (SPI_NOR_RET_OK == ret) {
        ret = p_device->io.read(p_device->io.p_context, &command, p_device->jedec_id,
                                SPI_NOR_JEDEC_ID_SIZE, remaining_ms);
    }
    if (SPI_NOR_RET_OK != ret) {
        return ret;
    }
    const spi_nor_quad_part_t *p_part = spi_nor_quad_part_find(p_device);
    if (NULL != p_part && SPI_NOR_QUAD_LEGACY_QER == p_part->required_qer) {
        /* Retain the validated HG startup path. */
        ret = p_part->pf_enable_quad(p_device, start_ms, timeout_ms);
        if (SPI_NOR_RET_OK == ret) {
            p_device->read_mode = SPI_NOR_TRANSFER_1_1_4;
        }
    } else {
        ret = spi_nor_wait_ready(p_device, start_ms, timeout_ms);
        if (SPI_NOR_RET_OK == ret) {
            ret = spi_nor_sfdp_check(p_device, p_part, start_ms, timeout_ms);
        }
    }
    if (SPI_NOR_RET_OK == ret) {
        p_device->is_initialized = 1U;
    }
    return ret;
}

static void spi_nor_try_quad(spi_nor_device_t *p_device,
                             uint32_t          address,
                             const uint8_t    *p_data,
                             uint32_t          data_size,
                             uint32_t          start_ms,
                             uint32_t          timeout_ms) {
    uint8_t        sample[SPI_NOR_QUAD_PROBE_BYTES] = {0U};
    const uint32_t size  = (data_size < sizeof(sample)) ? data_size : sizeof(sample);
    uint32_t       index = 1U;
    while (index < size && p_data[index] == p_data[0U]) {
        ++index;
    }
    /* A blank or uniform range cannot distinguish quad data from stuck lines. */
    if (index >= size) {
        return;
    }

    uint32_t remaining_ms = 0U;
    if (SPI_NOR_RET_OK !=
        spi_nor_timeout_remaining(p_device, start_ms, timeout_ms, &remaining_ms)) {
        return;
    }

    const spi_nor_command_t command = {SPI_NOR_COMMAND_QUAD_READ, address, SPI_NOR_ADDRESS_SIZE,
                                       SPI_NOR_QUAD_READ_DUMMY_CYCLES, SPI_NOR_TRANSFER_1_1_4};
    p_device->quad_probe_pending    = 0U;
    if (SPI_NOR_RET_OK ==
            p_device->io.read(p_device->io.p_context, &command, sample, size, remaining_ms) &&
        0 == memcmp(p_data, sample, size)) {
        p_device->read_mode = SPI_NOR_TRANSFER_1_1_4;
    }
}

spi_nor_ret_t
spi_nor_jedec_id_get(const spi_nor_device_t *p_device, uint8_t *p_id, uint8_t id_size) {
    spi_nor_ret_t ret;
    uint8_t       index;

    if ((NULL == p_id) || (SPI_NOR_JEDEC_ID_SIZE != id_size)) {
        return SPI_NOR_RET_PARAM;
    }
    ret = spi_nor_validate(p_device);
    if (SPI_NOR_RET_OK != ret) {
        return ret;
    }
    for (index = 0U; index < SPI_NOR_JEDEC_ID_SIZE; index++) {
        p_id[index] = p_device->jedec_id[index];
    }
    return SPI_NOR_RET_OK;
}

spi_nor_ret_t spi_nor_read(spi_nor_device_t *p_device,
                           uint32_t          address,
                           uint8_t          *p_data,
                           uint32_t          data_size,
                           uint32_t          timeout_ms) {
    spi_nor_command_t command = {SPI_NOR_COMMAND_READ, address, SPI_NOR_ADDRESS_SIZE, 0U,
                                 SPI_NOR_TRANSFER_1_1_1};
    spi_nor_ret_t     ret;
    uint32_t          start_ms;
    uint32_t          remaining_ms;

    if ((NULL == p_data) || (0U == timeout_ms)) {
        return SPI_NOR_RET_PARAM;
    }
    ret = spi_nor_validate(p_device);
    if (SPI_NOR_RET_OK != ret) {
        return ret;
    }
    ret = spi_nor_range_validate(address, data_size);
    if (SPI_NOR_RET_OK != ret) {
        return ret;
    }
    if (SPI_NOR_TRANSFER_1_1_4 == p_device->read_mode) {
        command.instruction   = SPI_NOR_COMMAND_QUAD_READ;
        command.dummy_cycles  = SPI_NOR_QUAD_READ_DUMMY_CYCLES;
        command.transfer_mode = SPI_NOR_TRANSFER_1_1_4;
    }
    start_ms = p_device->io.tick_ms(p_device->io.p_context);
    ret      = spi_nor_wait_ready(p_device, start_ms, timeout_ms);
    if (SPI_NOR_RET_OK != ret) {
        return ret;
    }
    ret = spi_nor_timeout_remaining(p_device, start_ms, timeout_ms, &remaining_ms);
    if (SPI_NOR_RET_OK != ret) {
        return ret;
    }
    ret = p_device->io.read(p_device->io.p_context, &command, p_data, data_size, remaining_ms);
    if (SPI_NOR_RET_OK == ret && 0U != p_device->quad_probe_pending) {
        spi_nor_try_quad(p_device, address, p_data, data_size, start_ms, timeout_ms);
    } else if (SPI_NOR_RET_OK != ret && SPI_NOR_TRANSFER_1_1_4 == command.transfer_mode) {
        const spi_nor_quad_part_t *p_part = spi_nor_quad_part_find(p_device);
        if (NULL == p_part || SPI_NOR_QUAD_LEGACY_QER == p_part->required_qer) {
            return ret;
        }
        p_device->read_mode = SPI_NOR_TRANSFER_1_1_1;
        if (SPI_NOR_RET_OK ==
            spi_nor_timeout_remaining(p_device, start_ms, timeout_ms, &remaining_ms)) {
            command.instruction   = SPI_NOR_COMMAND_READ;
            command.dummy_cycles  = 0U;
            command.transfer_mode = SPI_NOR_TRANSFER_1_1_1;
            ret = p_device->io.read(p_device->io.p_context, &command, p_data, data_size,
                                    remaining_ms);
        }
    }
    return ret;
}

spi_nor_ret_t spi_nor_program(spi_nor_device_t *p_device,
                              uint32_t          address,
                              const uint8_t    *p_data,
                              uint32_t          data_size,
                              uint32_t          timeout_ms) {
    spi_nor_command_t command = {SPI_NOR_COMMAND_PAGE_PROGRAM, address, SPI_NOR_ADDRESS_SIZE, 0U,
                                 SPI_NOR_TRANSFER_1_1_1};
    spi_nor_ret_t     ret;
    uint32_t          start_ms;
    uint32_t          remaining_ms;
    uint32_t          page_remaining;
    uint32_t          chunk_size;

    if ((NULL == p_data) || (0U == timeout_ms)) {
        return SPI_NOR_RET_PARAM;
    }
    ret = spi_nor_validate(p_device);
    if (SPI_NOR_RET_OK != ret) {
        return ret;
    }
    ret = spi_nor_range_validate(address, data_size);
    if (SPI_NOR_RET_OK != ret) {
        return ret;
    }

    start_ms = p_device->io.tick_ms(p_device->io.p_context);
    ret      = spi_nor_wait_ready(p_device, start_ms, timeout_ms);
    if (SPI_NOR_RET_OK != ret) {
        return ret;
    }
    while (0U != data_size) {
        page_remaining = SPI_NOR_PAGE_SIZE_BYTES - (address % SPI_NOR_PAGE_SIZE_BYTES);
        chunk_size     = (data_size < page_remaining) ? data_size : page_remaining;
        ret            = spi_nor_write_enable(p_device, start_ms, timeout_ms);
        if (SPI_NOR_RET_OK != ret) {
            return ret;
        }
        ret = spi_nor_timeout_remaining(p_device, start_ms, timeout_ms, &remaining_ms);
        if (SPI_NOR_RET_OK != ret) {
            return ret;
        }
        command.address = address;
        ret             = p_device->io.write(p_device->io.p_context, &command, p_data, chunk_size,
                                             remaining_ms);
        if (SPI_NOR_RET_OK != ret) {
            return ret;
        }
        ret = spi_nor_wait_ready(p_device, start_ms, timeout_ms);
        if (SPI_NOR_RET_OK != ret) {
            return ret;
        }
        address += chunk_size;
        p_data += chunk_size;
        data_size -= chunk_size;
    }
    return SPI_NOR_RET_OK;
}

spi_nor_ret_t
spi_nor_sector_erase(spi_nor_device_t *p_device, uint32_t address, uint32_t timeout_ms) {
    return spi_nor_sector_erase_with_wait(p_device, address, timeout_ms, NULL);
}

spi_nor_ret_t spi_nor_sector_erase_with_wait(spi_nor_device_t *p_device,
                                             uint32_t          address,
                                             uint32_t          timeout_ms,
                                             void (*pf_wait_ms)(uint32_t)) {
    spi_nor_command_t command = {SPI_NOR_COMMAND_SECTOR_ERASE, address, SPI_NOR_ADDRESS_SIZE, 0U,
                                 SPI_NOR_TRANSFER_1_1_1};
    spi_nor_ret_t     ret;
    uint32_t          start_ms;
    uint32_t          remaining_ms;

    if ((0U == timeout_ms) || (0U != (address % SPI_NOR_SECTOR_SIZE_BYTES)) ||
        (address >= SPI_NOR_CAPACITY_BYTES)) {
        return SPI_NOR_RET_PARAM;
    }
    ret = spi_nor_validate(p_device);
    if (SPI_NOR_RET_OK != ret) {
        return ret;
    }

    start_ms = p_device->io.tick_ms(p_device->io.p_context);
    ret      = spi_nor_wait_ready_with_delay(p_device, start_ms, timeout_ms, pf_wait_ms);
    if (SPI_NOR_RET_OK != ret) {
        return ret;
    }
    ret = spi_nor_write_enable(p_device, start_ms, timeout_ms);
    if (SPI_NOR_RET_OK != ret) {
        return ret;
    }
    ret = spi_nor_timeout_remaining(p_device, start_ms, timeout_ms, &remaining_ms);
    if (SPI_NOR_RET_OK != ret) {
        return ret;
    }
    ret = p_device->io.command(p_device->io.p_context, &command, remaining_ms);
    if (SPI_NOR_RET_OK != ret) {
        return ret;
    }
    return spi_nor_wait_ready_with_delay(p_device, start_ms, timeout_ms, pf_wait_ms);
}
