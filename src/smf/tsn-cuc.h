/*
 * The SMF/CUC of the interworking with TSN deployed in the transport network (TS 23.501 V19.9.0 clause 5.28a and Annex M, TS 29.585 V19.0.0):
 * the SMF/CUC asks the CN-TL of the UPF for its End Station parameters (a Get Request in the PFCP Session Establishment Request), and gives it the
 * configuration that the TN CNC provided for a TN stream, the InterfaceConfiguration and the TimeAwareOffset of the Status group (a Set Request in a
 * PFCP Session Modification Request), both in the TL-Container IE (TS 29.244 V19.6.0 clause 5.26A.1). smf.tsnCuc of the configuration says that the
 * SMF is a CUC; its interface towards the TN CNC is the Status group of smf_tsn_cuc_configure_stream().
 */

#ifndef SMF_TSN_CUC_H
#define SMF_TSN_CUC_H

#include "ogs-app.h"
#include "ogs-pfcp.h"

#ifdef __cplusplus
extern "C" {
#endif

struct smf_sess_s;

/* What the SMF/CUC knows of the CN-TL of a PDU session and what it has pending for it */
typedef struct smf_tsn_sess_s {
    bool        get_requested;          /* the Establishment Request has a Get Request */
    uint8_t     request[512];           /* the TL-Container of the request that goes out next */
    int         request_len;
    bool        has_es;                 /* the Get Response of the CN-TL: its interfaces and capabilities */
    ogs_pfcp_tl_message_t es;
    uint8_t     last_set_cause;         /* the cause of the last Set Response, 0 before any */
    uint32_t    sequence;
} smf_tsn_sess_t;

/* The Status group that the TN CNC gave for a stream (Annex M.1, step c): the InterfaceConfiguration, with the TimeAwareOffset if there is one */
typedef struct smf_tsn_status_group_s {
    bool        has_interface_configuration;
    ogs_pfcp_tl_interface_config_t interface_configuration;
} smf_tsn_status_group_t;

/*
 * The PFCP session of \p sess goes to a UPF with the CN-TL function: the Establishment Request gets a Get Request for the Interface IDs and the
 * Interface Capabilities. Returns true when there is one.
 */
bool smf_tsn_cuc_prepare_establishment(struct smf_sess_s *sess);

/* The TL-Container of the PFCP Session Establishment Response: the Get Response of the CN-TL */
void smf_tsn_cuc_handle_get_response(struct smf_sess_s *sess, const ogs_pfcp_tlv_tl_container_t *container);

/* The TL-Container of a PFCP Session Modification Response: the Set Response of the CN-TL */
void smf_tsn_cuc_handle_set_response(struct smf_sess_s *sess, const ogs_pfcp_tlv_tl_container_t *container);

/*
 * The SMF/CUC configures the TN stream \p stream (its identification and interface; its InterfaceConfiguration and the parameters of the gate
 * control calculation are what \p status and \p stream give) at the CN-TL of the PFCP session. The InterfaceConfiguration of the Status group is
 * given when the TN CNC provided one, the VLAN of it only if the interface is VLAN tag capable, and the TimeAwareOffset only when the Status group
 * has it. Returns OGS_OK when the Set Request went out.
 */
int smf_tsn_cuc_configure_stream(struct smf_sess_s *sess, const ogs_pfcp_tl_stream_t *stream, const smf_tsn_status_group_t *status);

/* The SMF/CUC deletes the configuration of the TN stream at the CN-TL */
int smf_tsn_cuc_delete_stream(struct smf_sess_s *sess, const uint8_t *stream_mac, uint16_t unique_id);

#ifdef __cplusplus
}
#endif

#endif /* SMF_TSN_CUC_H */
