/**
 **************************************************************************************************
 *@file               :   audio_catalog_service.c
 *@brief              :   Parse stored track IDs and keep a catalog in numeric order.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include <string.h>
#include "audio_catalog_service.h"
/* define   -------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/

/* private functions ----------------------------------------------------------------------------*/

/* exported functions ---------------------------------------------------------------------------*/

uint32_t audio_catalog_stored_id_get(const char *p_name) {
    if (NULL == p_name || *p_name < '1' || *p_name > '9') {
        return 0U;
    }
    uint32_t id = 0U;
    while (*p_name >= '0' && *p_name <= '9') {
        const uint32_t digit = (uint32_t)(*p_name++ - '0');
        if (id > (UINT32_MAX - digit) / 10U) {
            return 0U;
        }
        id = id * 10U + digit;
    }
    return (0 == strcmp(p_name, ".mp3")) ? id : 0U;
}

uint8_t audio_catalog_add(audio_catalog_t *p_catalog, uint32_t id) {
    if (NULL == p_catalog || 0U == id || p_catalog->count > AUDIO_CATALOG_MAX_TRACKS) {
        return 0U;
    }
    size_t pos = 0U;
    while (pos < p_catalog->count && p_catalog->ids[pos] < id) {
        ++pos;
    }
    if (pos < p_catalog->count && id == p_catalog->ids[pos]) {
        return 1U;
    }
    if (AUDIO_CATALOG_MAX_TRACKS == p_catalog->count) {
        return 0U;
    }
    for (size_t i = p_catalog->count; i > pos; --i) {
        p_catalog->ids[i] = p_catalog->ids[i - 1U];
    }
    p_catalog->ids[pos] = id;
    ++p_catalog->count;
    return 1U;
}

void audio_catalog_title_set(audio_catalog_title_t *p_title, const uint8_t *p_text, size_t size) {
    if (NULL == p_title) {
        return;
    }
    p_title->size = 0U;
    if (NULL == p_text) {
        return;
    }
    const size_t limit = (size < sizeof(p_title->bytes)) ? size : sizeof(p_title->bytes);
    size_t       pos   = 0U;
    while (pos < limit) {
        const uint8_t head = p_text[pos];
        size_t        width;
        if (head >= 0x20U && head < 0x7FU) {
            width = 1U;
        } else if (head >= 0xC2U && head <= 0xDFU) {
            width = 2U;
        } else if (head >= 0xE0U && head <= 0xEFU) {
            width = 3U;
        } else if (head >= 0xF0U && head <= 0xF4U) {
            width = 4U;
        } else {
            break;
        }
        if (width > limit - pos) {
            break;
        }
        if (width > 1U) {
            const uint8_t next = p_text[pos + 1U];
            const uint8_t min  = (0xE0U == head) ? 0xA0U : (0xF0U == head) ? 0x90U : 0x80U;
            const uint8_t max  = (0xEDU == head) ? 0x9FU : (0xF4U == head) ? 0x8FU : 0xBFU;
            if (next < min || next > max) {
                break;
            }
            if ((width >= 3U && 0x80U != (p_text[pos + 2U] & 0xC0U)) ||
                (4U == width && 0x80U != (p_text[pos + 3U] & 0xC0U))) {
                break;
            }
        }
        pos += width;
    }
    memcpy(p_title->bytes, p_text, pos);
    p_title->size = (uint8_t)pos;
}

uint8_t audio_catalog_page_get(const audio_catalog_t       *p_catalog,
                               const audio_catalog_title_t *p_titles,
                               uint8_t                      offset,
                               uint8_t                      budget,
                               uint8_t                      entry_overhead,
                               audio_catalog_page_t        *p_page) {
    if (NULL == p_catalog || NULL == p_titles || NULL == p_page ||
        p_catalog->count > AUDIO_CATALOG_MAX_TRACKS || offset > p_catalog->count) {
        return 0U;
    }
    size_t title_offset = 0U;
    p_page->total       = (uint8_t)p_catalog->count;
    p_page->count       = 0U;
    for (size_t i = offset; i < p_catalog->count && p_page->count < AUDIO_CATALOG_PAGE_MAX_TRACKS;
         ++i) {
        const size_t title_size = p_titles[i].size;
        const size_t entry_size = entry_overhead + title_size;
        if (entry_size > budget || title_size > sizeof(p_page->titles) - title_offset) {
            break;
        }
        p_page->ids[p_page->count]         = p_catalog->ids[i];
        p_page->title_sizes[p_page->count] = (uint8_t)title_size;
        memcpy(&p_page->titles[title_offset], p_titles[i].bytes, title_size);
        title_offset += title_size;
        budget -= (uint8_t)entry_size;
        ++p_page->count;
    }
    return (0U != p_page->count || offset == p_page->total) ? 1U : 0U;
}

/* end of file ----------------------------------------------------------------------------------*/
