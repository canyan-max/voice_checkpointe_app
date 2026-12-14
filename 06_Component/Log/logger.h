/**
 **************************************************************************************************
 *@file               :   logger.h
 *@brief              :   Configure and use the portable plain text logger.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef LOGGER_H
#define LOGGER_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif
/* define ---------------------------------------------------------------------------------------*/
#ifndef LOGGER_USE_OS
#define LOGGER_USE_OS (0U) /* 0 = direct send; 1 = hand off to a task/queue adapter. */
#endif

#ifndef LOGGER_RECORD_BYTES
#define LOGGER_RECORD_BYTES (192U) /* Total record size, including length. */
#endif

#ifndef LOGGER_MAX_LEVEL
#define LOGGER_MAX_LEVEL (LOGGER_LEVEL_INFO)
#endif

#ifndef LOGGER_SEND_TIMEOUT_MS
#define LOGGER_SEND_TIMEOUT_MS (50U)
#endif

#if (0U != LOGGER_USE_OS) && (1U != LOGGER_USE_OS)
#error "LOGGER_USE_OS must be 0 or 1"
#endif

#define logger_e(...) logger_write(LOGGER_LEVEL_ERROR, __VA_ARGS__)
#define logger_w(...) logger_write(LOGGER_LEVEL_WARN, __VA_ARGS__)
#define logger_i(...) logger_write(LOGGER_LEVEL_INFO, __VA_ARGS__)
#define logger_d(...) logger_write(LOGGER_LEVEL_DEBUG, __VA_ARGS__)
#define logger_v(...) logger_write(LOGGER_LEVEL_VERBOSE, __VA_ARGS__)

/* typedef --------------------------------------------------------------------------------------*/
typedef enum LOGGER_LEVEL_T {
    LOGGER_LEVEL_ERROR = 0U,
    LOGGER_LEVEL_WARN,
    LOGGER_LEVEL_INFO,
    LOGGER_LEVEL_DEBUG,
    LOGGER_LEVEL_VERBOSE,
    LOGGER_LEVEL_COUNT
} logger_level_t;

typedef struct LOGGER_RECORD_T {
    uint16_t size;
    uint8_t  data[LOGGER_RECORD_BYTES - sizeof(uint16_t)];
} logger_record_t;

/* Transport borrows data until it returns. True means the entire record was sent. */
typedef bool (*logger_send_fn)(void          *p_context,
                               const uint8_t *p_data,
                               uint16_t       size,
                               uint32_t       timeout_ms);

/* The adapter must copy the record before returning and must not wait for transport. */
typedef void (*logger_submit_fn)(const logger_record_t *p_record);

/* Read the current uptime in milliseconds without blocking or logging. */
typedef uint32_t (*logger_now_ms_fn)(void);

/* variables ------------------------------------------------------------------------------------*/

/* function  ------------------------------------------------------------------------------------*/
/* Configure before starting the logger. Omit or pass NULL for untimed output. */
void logger_set_clock(logger_now_ms_fn pf_now_ms);

#if LOGGER_USE_OS
/* Bind the queue/consumer once at startup, before concurrent calls. */
bool logger_bind(logger_submit_fn pf_submit);
#else
/* Bind once after UART init. Writes run the sender in the calling context. */
bool logger_init(logger_send_fn pf_send, void *p_context);
#endif

/* Call from task/main context outside critical sections; ignored before binding. */
void logger_write(logger_level_t level, const char *p_format, ...);
void logger_hexdump(const char *p_name, uint8_t width, const void *p_buf, uint16_t size);

/* Format for an adapter's own diagnostics with the configured clock, without submitting.
 * Returns size including CRLF, or zero for invalid input. No trailing NUL is required.
 */
size_t
logger_format(uint8_t *p_data, size_t capacity, logger_level_t level, const char *p_format, ...);

#ifdef __cplusplus
}
#endif

#endif /* LOGGER_H */
/* end of file ----------------------------------------------------------------------------------*/
