/*
 * The PTP instance of the NW-TT of the UPF (IEEE Std 1588-2019, as a slave-only ordinary clock with the end-to-end delay mechanism): see ptp.c.
 */

#ifndef UPF_PTP_H
#define UPF_PTP_H

#include "ogs-core.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The transport protocols of a PTP instance, as clauses 9.5B and 9.15 of TS 24.539 encode them */
#define UPF_PTP_UDP_IPV4        0
#define UPF_PTP_UDP_IPV6        1
#define UPF_PTP_ETHERNET        2

/* upf.nw_tt.ptp: the device of the PTP port of the NW-TT, the domain number and the interval of the Delay_Req messages */
void upf_ptp_config(const char *interface, int domain, int delay_req_interval_ms);
void upf_ptp_config_reset(void);

/* The PTP instance \p id is configured to use \p transport: the instance runs on the device with that transport protocol */
void upf_ptp_instance(uint16_t id, uint8_t transport);

void upf_ptp_close(void);

#ifdef __cplusplus
}
#endif

#endif /* UPF_PTP_H */
