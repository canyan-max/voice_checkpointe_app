/**
 **************************************************************************************************
 *@file               :   audio_catalog_service.h
 *@brief              :   A bounded catalog of numbered audio tracks.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef AUDIO_CATALOG_SERVICE_H
#define AUDIO_CATALOG_SERVICE_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ---------------------------------------------------------------------------------------*/

#define AUDIO_LIBRARY_DIRECTORY "/audio"
#define AUDIO_LIBRARY_LOCAL_TEMP_PATH AUDIO_LIBRARY_DIRECTORY "/import.tmp"
#define AUDIO_LIBRARY_REMOTE_TEMP_PATH AUDIO_LIBRARY_DIRECTORY "/remote.tmp"
#define AUDIO_LIBRARY_LEGACY_TEMP_PATH "/remote-mp3.tmp" /* Removed by delete all. */
#define AUDIO_LIBRARY_TRACK_PATH_FORMAT AUDIO_LIBRARY_DIRECTORY "/%lu.mp3"
#define AUDIO_LIBRARY_TRACK_PATH_CAPACITY (sizeof(AUDIO_LIBRARY_DIRECTORY "/4294967295.mp3"))
#define AUDIO_CATALOG_MAX_TRACKS (128U)
#define AUDIO_CATALOG_TITLE_MAX_BYTES (32U)
#define AUDIO_CATALOG_PAGE_MAX_TRACKS (7U)

/* typedef --------------------------------------------------------------------------------------*/

typedef struct AUDIO_CATALOG_T {
    uint32_t ids[AUDIO_CATALOG_MAX_TRACKS];
    size_t   count;
} audio_catalog_t;

typedef struct AUDIO_CATALOG_TITLE_T {
    uint8_t size;
    uint8_t bytes[AUDIO_CATALOG_TITLE_MAX_BYTES];
} audio_catalog_title_t;

/* Titles are packed back to back in track order. */
typedef struct AUDIO_CATALOG_PAGE_T {
    uint32_t ids[AUDIO_CATALOG_PAGE_MAX_TRACKS];
    uint8_t  title_sizes[AUDIO_CATALOG_PAGE_MAX_TRACKS];
    uint8_t  titles[AUDIO_CATALOG_TITLE_MAX_BYTES];
    uint8_t  total;
    uint8_t  count;
} audio_catalog_page_t;

/* variables ------------------------------------------------------------------------------------*/

/* function  ------------------------------------------------------------------------------------*/

/* Parse a canonical stored basename such as "12.mp3"; return zero if invalid. */
uint32_t audio_catalog_stored_id_get(const char *p_name);
/* Start with a zero count. Insert in numeric order; an ID already present is a no-op. */
uint8_t audio_catalog_add(audio_catalog_t *p_catalog, uint32_t id);
/* Cache up to 32 bytes, stopping before a partial or invalid UTF-8 character. */
void audio_catalog_title_set(audio_catalog_title_t *p_title, const uint8_t *p_text, size_t size);
/* Fit whole entries into a byte budget. Each costs entry_overhead plus its title size. */
uint8_t audio_catalog_page_get(const audio_catalog_t       *p_catalog,
                               const audio_catalog_title_t *p_titles,
                               uint8_t                      offset,
                               uint8_t                      budget,
                               uint8_t                      entry_overhead,
                               audio_catalog_page_t        *p_page);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* AUDIO_CATALOG_SERVICE_H */
/* end of file ----------------------------------------------------------------------------------*/
