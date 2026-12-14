/**
 **************************************************************************************************
 *@file               :   logger.c
 *@brief              :   Format and dispatch bounded log records without hardware dependencies.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include <stdarg.h>
#include <stdio.h>
#include "logger.h"
/* define   -------------------------------------------------------------------------------------*/
#define LOGGER_PREFIX_BYTES   (2U)
#define LOGGER_CRLF_BYTES     (2U)
#define LOGGER_MARK_BYTES     (3U)
#define LOGGER_HEX_BYTE_CHARS (3U)
#define LOGGER_HEX_WIDTH_MAX  (32U)

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/
static const char       s_level_chars[LOGGER_LEVEL_COUNT] = {'E', 'W', 'I', 'D', 'V'};
static logger_now_ms_fn pf_clock_now_ms;

#if LOGGER_USE_OS
static logger_submit_fn pf_submit_record;
#else
static logger_send_fn pf_send_record;
static void          *p_sender_context;
#endif

_Static_assert(LOGGER_RECORD_BYTES >= 64U && LOGGER_RECORD_BYTES <= UINT16_MAX &&
                   sizeof(logger_record_t) == LOGGER_RECORD_BYTES,
               "Invalid logger record size");
_Static_assert((unsigned int)LOGGER_MAX_LEVEL < LOGGER_LEVEL_COUNT, "Invalid logger level");
_Static_assert(LOGGER_SEND_TIMEOUT_MS > 0U, "Logger timeout must be positive");

/* private  functions  --------------------------------------------------------------------------*/
static bool logger_enabled(logger_level_t level) {
#if LOGGER_USE_OS
    const bool ready = NULL != pf_submit_record;
#else
    const bool ready = NULL != pf_send_record;
#endif
    return ready && ((unsigned int)level <= (unsigned int)LOGGER_MAX_LEVEL);
}

static void logger_dispatch(const logger_record_t *p_record) {
#if LOGGER_USE_OS
    pf_submit_record(p_record);
#else
    (void)pf_send_record(p_sender_context, p_record->data, p_record->size, LOGGER_SEND_TIMEOUT_MS);
#endif
}

static size_t logger_vformat(
    uint8_t *p_data, size_t capacity, logger_level_t level, const char *p_format, va_list args) {
    if ((NULL == p_data) || (NULL == p_format) ||
        (capacity < LOGGER_PREFIX_BYTES + LOGGER_MARK_BYTES + LOGGER_CRLF_BYTES) ||
        ((unsigned int)level >= LOGGER_LEVEL_COUNT)) {
        return 0U;
    }

    size_t prefix_size = LOGGER_PREFIX_BYTES;
    if (NULL != pf_clock_now_ms) {
        const uint32_t now_ms = pf_clock_now_ms();
        /* Preserve room for a truncation marker and CRLF after the timestamp. */
        const size_t stamp_capacity = capacity - prefix_size - LOGGER_MARK_BYTES -
                                      LOGGER_CRLF_BYTES + 1U;
        const int stamp_size = snprintf((char *)(p_data + prefix_size), stamp_capacity, "[%lu ms] ",
                                        (unsigned long)now_ms);
        if ((stamp_size < 0) || ((size_t)stamp_size >= stamp_capacity)) {
            return 0U;
        }
        prefix_size += (size_t)stamp_size;
    }

    const size_t body_capacity = capacity - prefix_size - LOGGER_CRLF_BYTES;
    uint8_t     *p_body        = p_data + prefix_size;
    /* The formatter's NUL can occupy space reserved for CRLF. */
    const int result = vsnprintf((char *)p_body, body_capacity + 1U, p_format, args);
    if (result < 0) {
        return 0U;
    }

    size_t body_size = (size_t)result;
    if (body_size > body_capacity) {
        body_size = body_capacity;
        for (size_t i = body_size - LOGGER_MARK_BYTES; i < body_size; ++i) {
            p_body[i] = '.';
        }
    }
    for (size_t i = 0U; i < body_size; ++i) {
        if ((p_body[i] < 0x20U) || (0x7FU == p_body[i])) {
            p_body[i] = ' ';
        }
    }

    p_data[0U]             = (uint8_t)s_level_chars[level];
    p_data[1U]             = ' ';
    p_body[body_size]      = '\r';
    p_body[body_size + 1U] = '\n';
    return prefix_size + body_size + LOGGER_CRLF_BYTES;
}

/* exported functions ---------------------------------------------------------------------------*/
void logger_set_clock(logger_now_ms_fn pf_now_ms) {
    pf_clock_now_ms = pf_now_ms;
}

#if LOGGER_USE_OS
bool logger_bind(logger_submit_fn pf_submit) {
    if ((NULL == pf_submit) || (NULL != pf_submit_record)) {
        return false;
    }

    pf_submit_record = pf_submit;
    return true;
}
#else
bool logger_init(logger_send_fn pf_send, void *p_context) {
    if ((NULL == pf_send) || (NULL != pf_send_record)) {
        return false;
    }

    p_sender_context = p_context;
    pf_send_record   = pf_send;
    return true;
}
#endif

size_t
logger_format(uint8_t *p_data, size_t capacity, logger_level_t level, const char *p_format, ...) {
    va_list args;
    va_start(args, p_format);
    const size_t size = logger_vformat(p_data, capacity, level, p_format, args);
    va_end(args);
    return size;
}

void logger_write(logger_level_t level, const char *p_format, ...) {
    if (!logger_enabled(level)) {
        return;
    }

    logger_record_t record;
    va_list         args;
    va_start(args, p_format);
    record.size = (uint16_t)logger_vformat(record.data, sizeof(record.data), level, p_format, args);
    va_end(args);
    if (0U != record.size) {
        logger_dispatch(&record);
    }
}

void logger_hexdump(const char *p_name, uint8_t width, const void *p_buf, uint16_t size) {
    if (!logger_enabled(LOGGER_LEVEL_DEBUG) || (NULL == p_name) || (NULL == p_buf) ||
        (0U == width) || (0U == size)) {
        return;
    }

    static const char s_hex[] = "0123456789ABCDEF";
    const uint8_t    *p_bytes = p_buf;
    logger_record_t   record;
    for (size_t offset = 0U; offset < size;) {
        const size_t prefix_size = logger_format(record.data, sizeof(record.data),
                                                 LOGGER_LEVEL_DEBUG, "%.32s %04X:", p_name,
                                                 (unsigned int)offset);
        if (prefix_size < LOGGER_CRLF_BYTES) {
            return;
        }

        size_t       pos        = prefix_size - LOGGER_CRLF_BYTES;
        const size_t room       = (sizeof(record.data) - prefix_size) / LOGGER_HEX_BYTE_CHARS;
        const size_t line_limit = (width < LOGGER_HEX_WIDTH_MAX) ? width : LOGGER_HEX_WIDTH_MAX;
        const size_t count      = (line_limit < room) ? line_limit : room;
        if (0U == count) {
            return;
        }

        for (size_t i = 0U; (i < count) && (offset < size); ++i, ++offset) {
            const uint8_t value = p_bytes[offset];
            record.data[pos++]  = ' ';
            record.data[pos++]  = (uint8_t)s_hex[value >> 4U];
            record.data[pos++]  = (uint8_t)s_hex[value & 0x0FU];
        }
        record.data[pos++] = '\r';
        record.data[pos++] = '\n';
        record.size        = (uint16_t)pos;
        logger_dispatch(&record);
    }
}

/* end of file ----------------------------------------------------------------------------------*/
