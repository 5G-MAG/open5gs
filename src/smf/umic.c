/*
 * The relay of the UMIC between the PCF and the UPF with the NW-TT: see umic.h.
 */

#include "context.h"
#include "pfcp-path.h"
#include "sbi-path.h"
#include "umic.h"

void smf_umic_apply_decision(smf_sess_t *sess, const OpenAPI_sm_policy_decision_t *decision)
{
    const char *encoded;
    int size, len;
    uint8_t *umic;

    ogs_assert(sess);
    ogs_assert(decision);

    if (!decision->tsn_bridge_man_cont || !decision->tsn_bridge_man_cont->bridge_man_cont)
        return;
    encoded = decision->tsn_bridge_man_cont->bridge_man_cont;

    /* the UMIC goes to the UPF of the PDU session that the PFCP session is with */
    if (!sess->pfcp_node || !sess->upf_n4_seid) {
        ogs_warn("[%s] The UMIC of the PCF has no PFCP session to go to", sess->session.name);
        return;
    }

    size = ogs_base64_decoded_size(encoded);
    if (size <= 0) {
        ogs_error("[%s] The UMIC of the PCF is no Bytes (base64) value", sess->session.name);
        return;
    }
    umic = ogs_malloc(size);
    ogs_assert(umic);
    len = ogs_base64_decode_to_buffer(umic, size, encoded);
    if (len <= 0) {
        ogs_error("[%s] The UMIC of the PCF is no Bytes (base64) value", sess->session.name);
        ogs_free(umic);
        return;
    }

    /* The SMF always forwards the UMIC to the TSC user plane node functionality of the UPF/NW-TT: it is not read.
     * Basis: 3GPP TS 29.512 V19.7.0, clause 4.2.3.23. */
    sess->umic.request = umic;
    sess->umic.request_len = len;
    ogs_expect(smf_5gc_pfcp_send_umic_request(sess) == OGS_OK);
    ogs_free(sess->umic.request);
    sess->umic.request = NULL;
    sess->umic.request_len = 0;
}

void smf_umic_handle_response(smf_sess_t *sess,
        const ogs_pfcp_tlv_tsc_management_information_ie_within_pfcp_session_modification_response_t *tsc)
{
    const ogs_pfcp_tlv_user_plane_node_management_information_container_t *umic;
    char *encoded;
    int size;

    ogs_assert(sess);
    ogs_assert(tsc);

    umic = &tsc->user_plane_node_management_information_container;
    if (!tsc->presence || !umic->presence || !umic->data || !umic->len)
        return;

    /* the trigger TSN_BRIDGE_INFO that the PCF armed: the UMIC of the UPF goes to it, transparently.
     * Basis: 3GPP TS 29.512 V19.7.0, clause 4.2.4.23. */
    if (!sess->policy.tsn_bridge_trigger)
        return;

    size = ogs_base64_encoded_size(umic->len);
    if (size <= 0)
        return;
    encoded = ogs_malloc(size);
    ogs_assert(encoded);
    if (ogs_base64_encode_from_buffer(encoded, size, umic->data, umic->len) > 0)
        smf_sbi_send_smpolicycontrol_umic_report(sess, encoded);
    ogs_free(encoded);
}
