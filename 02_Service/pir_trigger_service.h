/**
 **************************************************************************************************
 *@file               :   pir_trigger_service.h
 *@brief              :   Decide whether new PIR edges should trigger playback.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* define to prevent recursive inclusion --------------------------------------------------------*/
#ifndef PIR_TRIGGER_SERVICE_H
#define PIR_TRIGGER_SERVICE_H

/* includes -------------------------------------------------------------------------------------*/
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif // end of __cplusplus
/* define ---------------------------------------------------------------------------------------*/

/* typedef --------------------------------------------------------------------------------------*/
typedef struct PIR_TRIGGER_SNAPSHOT_T {
    uint32_t enable_epoch; /* Advances on each disabled-to-enabled transition. */
    uint32_t enable_edge;  /* Edge counter captured at that transition. */
    uint8_t  enabled;
} pir_trigger_snapshot_t;

/* variables ------------------------------------------------------------------------------------*/

/* function  ------------------------------------------------------------------------------------*/
/* Initialize with the published enable epoch before starting polling. */
void pir_trigger_service_init(uint32_t enable_epoch);

/* The polling task calls once per batch of new edges, with its latest counter and time.
 * An accepted edge starts the window regardless of the subsequent playback result. */
bool pir_trigger_service_accept_edge(const pir_trigger_snapshot_t *p_snapshot,
                                     uint32_t                      edge_count,
                                     uint32_t                      now_ms);

#ifdef __cplusplus
}
#endif // end of __cplusplus

#endif /* PIR_TRIGGER_SERVICE_H */
/* end of file ----------------------------------------------------------------------------------*/
