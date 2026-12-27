/*
 * The CN-TL of the UPF (the TSN Talker and Listener function at the transport network): the SMF/CUC asks for the End Station parameters of the
 * CN-TL with a Get Request in the PFCP Session Establishment Request, and configures a TN stream with a Set Request in the PFCP Session
 * Modification Request; the requests are in the TL-Container IE, the answers too (TS 29.244 V19.6.0 clause 5.26A.1, TS 29.585 V19.0.0).
 * upf.tsn of the configuration gives the interfaces of the CN-TL; without it the UPF is no CN-TL and sets no CN-TL feature.
 */

#ifndef UPF_TSN_TL_H
#define UPF_TSN_TL_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

int upf_tsn_parse_config(ogs_yaml_iter_t *iter);
void upf_tsn_final(void);
bool upf_tsn_enabled(void);

/*
 * The TL-Container of a PFCP request of \p sess: the CN-TL does what it asks, and the TL-Container of the response is in sess->tl_response
 * (empty when the request had none or was not a message of the protocol).
 */
void upf_tsn_handle_container(upf_sess_t *sess, const ogs_pfcp_tlv_tl_container_t *container);

#ifdef __cplusplus
}
#endif

#endif /* UPF_TSN_TL_H */
