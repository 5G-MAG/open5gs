/*
 * The NW-TT of the UPF, for the user plane node management of the TSN AF or TSCTSF (TS 23.501 clause 5.28.3 and Annex K, TS 24.539 clause
 * 6.3): the TSN AF configures the NW-TT with a MANAGE USER PLANE NODE COMMAND message, which the SMF relays in the User Plane Node
 * Management Information Container (UMIC) of the TSC Management Information IE of a PFCP Session Modification Request (TS 29.244
 * clause 5.26.3.1), and the NW-TT answers with a MANAGE USER PLANE NODE COMPLETE message in the UMIC of the response.
 *
 * The parameters that the NW-TT holds: the PTP instances with the transport protocol of each (TS 23.501 clause K.2.2.6), and the
 * transport types it supports. upf.nw_tt of the configuration makes the UPF an NW-TT; without it the UPF takes no UMIC and sets no TSCU feature.
 */

#ifndef UPF_NW_TT_H
#define UPF_NW_TT_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

int upf_nwtt_parse_config(ogs_yaml_iter_t *iter);
void upf_nwtt_final(void);
bool upf_nwtt_enabled(void);

/*
 * The UMIC of a PFCP Session Modification Request: the answer to the MANAGE USER PLANE NODE COMMAND is written to \p out. Returns the
 * length of the answer, 0 when there is none (the UPF is no NW-TT, or the container is not a command).
 */
int upf_nwtt_handle_umic(const uint8_t *in, size_t len, uint8_t *out, size_t out_size);

/* The UMIC of the Session Modification Request of \p sess, if any: the answer is kept for the response (sess->umic_response) */
void upf_nwtt_handle_container(upf_sess_t *sess, const ogs_pfcp_tlv_tsc_management_information_ie_within_pfcp_session_modification_request_t *tsc);

#ifdef __cplusplus
}
#endif

#endif /* UPF_NW_TT_H */
