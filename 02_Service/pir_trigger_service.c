/**
 **************************************************************************************************
 *@file               :   pir_trigger_service.c
 *@brief              :   Filter PIR triggers by enable state and minimum interval.
 *@version            :   V1.0
 *@note               :   1 tab == 4 spaces!
 **************************************************************************************************
 */

/* includes -------------------------------------------------------------------------------------*/
#include "pir_trigger_service.h"
/* define   -------------------------------------------------------------------------------------*/
#define PIR_TRIGGER_MIN_INTERVAL_MS (2000U)

/* typedef --------------------------------------------------------------------------------------*/

/* variables ------------------------------------------------------------------------------------*/
static uint32_t s_enable_epoch;
static uint32_t s_last_accepted_ms;
static bool     s_edge_accepted;

/* private functions  --------------------------------------------------------------------------*/

/* exported functions ---------------------------------------------------------------------------*/
void pir_trigger_service_init(uint32_t enable_epoch) {
    s_enable_epoch     = enable_epoch;
    s_last_accepted_ms = 0U;
    s_edge_accepted    = false;
}

bool pir_trigger_service_accept_edge(const pir_trigger_snapshot_t *p_snapshot,
                                     uint32_t                      edge_count,
                                     uint32_t                      now_ms) {
    if (NULL == p_snapshot) {
        return false;
    }

    if (s_enable_epoch != p_snapshot->enable_epoch) {
        s_enable_epoch  = p_snapshot->enable_epoch;
        s_edge_accepted = false;
        if (edge_count == p_snapshot->enable_edge) {
            return false; /* No edge since re-enabling PIR. */
        }
    }

    if (0U == p_snapshot->enabled ||
        (s_edge_accepted && (now_ms - s_last_accepted_ms) < PIR_TRIGGER_MIN_INTERVAL_MS)) {
        return false;
    }

    s_last_accepted_ms = now_ms;
    s_edge_accepted    = true;
    return true;
}

/* end of file ----------------------------------------------------------------------------------*/
