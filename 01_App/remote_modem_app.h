/** Task-owned remote communication and asynchronous configuration requests. */
#ifndef REMOTE_MODEM_APP_H
#define REMOTE_MODEM_APP_H
#include "remote_modem_service.h"
#include "proto_file_transfer.h"
#include "comm_protocol_service.h"
#define REMOTE_MODEM_APP_SEND_MAX_SIZE 256U
/* The read callback supplies a snapshot. It must not block or poll hardware. */
typedef struct REMOTE_MODEM_APP_IO_T {
    proto_modbus_read_fn_t pf_modbus_read;
    void                  *p_context;
    void (*pf_file_receive)(const proto_file_frame_t *p_frame);
    uint8_t (*pf_file_active)(void);
    comm_checkpoint_handle_fn_t pf_checkpoint;
    uint8_t (*pf_checkpoint_id)(void);
} remote_modem_app_io_t;
typedef void (*remote_modem_tx_done_t)(platform_err_t result);
typedef struct {
    remote_modem_status_t modem;
    uint32_t              received_bytes;
    uint32_t              stack_free_words;
    platform_err_t last_request_error; /* Dispatch/TX result; config flow result
                                          is above. */
    uint8_t busy;
} remote_modem_app_status_t;
/* Init from the system assembly after logging and LED initialization.
 * NULL io disables remote register queries. */
platform_err_t remote_modem_app_init(const remote_modem_app_io_t *p_io);
/* Task-context only, nonblocking. OK means accepted, not configuration
 * complete. ID is copied into a fixed command slot; owner copies it into
 * Service state. Busy startup/config/recovery rejects new requests; a latched
 * fault permits an explicit configuration attempt, but never normal data
 * transmission. */
platform_err_t remote_modem_app_config_request(const uint8_t *p_id,
                                               uint16_t       size);
/* OK means accepted for owner transmission. No business TX queue during config.
 * The 256-byte API limit is a memory limit, not a business protocol frame size.
 */
platform_err_t remote_modem_app_send_request(const uint8_t *p_data,
                                             uint16_t       size);
/* Optional completion runs in the modem owner task after the UART send returns. */
platform_err_t remote_modem_app_send_notify(const uint8_t *p_data, uint16_t size,
                                            remote_modem_tx_done_t pf_done);
platform_err_t remote_modem_app_status_get(remote_modem_app_status_t *p_status);
platform_err_t
remote_modem_app_identity_get(remote_modem_identity_t *p_identity);
#endif
