/**
 ******************************************************************************
 *@file               :   spi_nor.h
 *@brief              :   Serial NOR Flash driver for the board storage geometry.
 *@version            :   V1.0
 ******************************************************************************
 */
#ifndef SPI_NOR_H
#define SPI_NOR_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>

#define SPI_NOR_CAPACITY_BYTES       (0x01000000UL)
#define SPI_NOR_PAGE_SIZE_BYTES      (256U)
#define SPI_NOR_SECTOR_SIZE_BYTES    (4096U)
#define SPI_NOR_JEDEC_ID_SIZE        (3U)

typedef enum SPI_NOR_RET_T {
    SPI_NOR_RET_OK = 0U,
    SPI_NOR_RET_PARAM,
    SPI_NOR_RET_IO,
    SPI_NOR_RET_BUSY,
    SPI_NOR_RET_TIMEOUT,
    SPI_NOR_RET_NOT_READY,
    SPI_NOR_RET_DEVICE
} spi_nor_ret_t;

typedef enum SPI_NOR_TRANSFER_MODE_T {
    SPI_NOR_TRANSFER_1_1_1 = 0U,
    SPI_NOR_TRANSFER_1_1_4
} spi_nor_transfer_mode_t;

typedef struct SPI_NOR_COMMAND_T {
    uint8_t                 instruction;
    uint32_t                address;
    uint8_t                 address_size;
    uint8_t                 dummy_cycles;
    spi_nor_transfer_mode_t transfer_mode;
} spi_nor_command_t;

typedef spi_nor_ret_t (*spi_nor_command_fn_t)(void                    *p_context,
                                              const spi_nor_command_t *p_command,
                                              uint32_t                 timeout_ms);

typedef spi_nor_ret_t (*spi_nor_read_t)(void                    *p_context,
                                        const spi_nor_command_t *p_command,
                                        uint8_t                 *p_data,
                                        uint32_t                 data_size,
                                        uint32_t                 timeout_ms);

typedef spi_nor_ret_t (*spi_nor_write_t)(void                    *p_context,
                                         const spi_nor_command_t *p_command,
                                         const uint8_t           *p_data,
                                         uint32_t                 data_size,
                                         uint32_t                 timeout_ms);

typedef uint32_t (*spi_nor_tick_ms_t)(void *p_context);
typedef void (*spi_nor_delay_ms_t)(void *p_context, uint32_t delay_ms);

typedef struct SPI_NOR_IO_T {
    spi_nor_command_fn_t command;
    spi_nor_read_t       read;
    spi_nor_write_t      write;
    spi_nor_tick_ms_t    tick_ms;
    spi_nor_delay_ms_t   delay_ms;
    void                *p_context;
} spi_nor_io_t;

typedef struct SPI_NOR_DEVICE_T {
    spi_nor_io_t            io;
    uint8_t                 jedec_id[SPI_NOR_JEDEC_ID_SIZE];
    uint8_t                 is_initialized;
    uint8_t                 quad_probe_pending;
    spi_nor_transfer_mode_t read_mode;
} spi_nor_device_t;

spi_nor_ret_t
spi_nor_init(spi_nor_device_t *p_device, const spi_nor_io_t *p_io, uint32_t timeout_ms);

spi_nor_ret_t
spi_nor_jedec_id_get(const spi_nor_device_t *p_device, uint8_t *p_id, uint8_t id_size);

/**
 * @brief Read an arbitrary range; GD quad is used after comparison with standard data.
 */
spi_nor_ret_t spi_nor_read(spi_nor_device_t *p_device,
                           uint32_t          address,
                           uint8_t          *p_data,
                           uint32_t          data_size,
                           uint32_t          timeout_ms);

/**
 * @brief Program an arbitrary range, splitting at 256-byte page boundaries.
 * @note The target range must have been erased by the caller. Programming can
 *       only change bits from 1 to 0.
 */
spi_nor_ret_t spi_nor_program(spi_nor_device_t *p_device,
                              uint32_t          address,
                              const uint8_t    *p_data,
                              uint32_t          data_size,
                              uint32_t          timeout_ms);

/**
 * @brief Erase one aligned 4 KiB sector.
 */
spi_nor_ret_t
spi_nor_sector_erase(spi_nor_device_t *p_device, uint32_t address, uint32_t timeout_ms);

/* Optional per-operation wait between busy polls; NULL uses the configured delay. */
spi_nor_ret_t spi_nor_sector_erase_with_wait(spi_nor_device_t *p_device,
                                             uint32_t          address,
                                             uint32_t          timeout_ms,
                                             void (*pf_wait_ms)(uint32_t));

#ifdef __cplusplus
}
#endif

#endif /* SPI_NOR_H */
