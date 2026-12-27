/*
 * The SMF/CUC of the interworking with TSN in the transport network: see tsn-cuc.h.
 */

#include "context.h"
#include "pfcp-path.h"
#include "tsn-cuc.h"

bool smf_tsn_cuc_prepare_establishment(smf_sess_t *sess)
{
    ogs_pfcp_tl_message_t get;
    int len;

    ogs_assert(sess);

    memset(&sess->tsn, 0, sizeof(sess->tsn));

    /* the SMF/CUC asks a UPF that has the CN-TL function, and only a PDU session of the 5GC.
     * Basis: 3GPP TS 29.244 V19.6.0, clause 5.26A.1. */
    if (!smf_self()->tsn_cuc || sess->epc || !sess->pfcp_node || !sess->pfcp_node->up_function_features.cn_tl)
        return false;

    memset(&get, 0, sizeof(get));
    get.type = OGS_PFCP_TL_GET_REQUEST;
    get.sequence = ++sess->tsn.sequence;
    get.requested = OGS_PFCP_TL_REQUEST_ITF_ID | OGS_PFCP_TL_REQUEST_ITF_CAP;
    len = ogs_pfcp_tl_encode(&get, sess->tsn.request, sizeof(sess->tsn.request));
    if (len <= 0)
        return false;
    sess->tsn.request_len = len;
    sess->tsn.get_requested = true;
    return true;
}

void smf_tsn_cuc_handle_get_response(smf_sess_t *sess, const ogs_pfcp_tlv_tl_container_t *container)
{
    ogs_assert(sess);
    ogs_assert(container);

    if (!sess->tsn.get_requested)
        return;
    sess->tsn.get_requested = false;
    sess->tsn.request_len = 0;

    /* no Get Response: the UPF does not have the CN-TL function after all, which is logged and the procedure ends.
     * Basis: 3GPP TS 29.585 V19.0.0, clause 5.2.1.4. */
    if (!container->presence || !container->data ||
            ogs_pfcp_tl_decode(&sess->tsn.es, container->data, container->len) != OGS_OK ||
            sess->tsn.es.type != OGS_PFCP_TL_GET_RESPONSE || sess->tsn.es.cause != OGS_PFCP_TL_CAUSE_ACCEPTED) {
        ogs_warn("[%s] The UPF gave no Get Response of the CN-TL: it is taken for no CN-TL", sess->session.name);
        sess->tsn.has_es = false;
        return;
    }
    sess->tsn.has_es = true;
}

void smf_tsn_cuc_handle_set_response(smf_sess_t *sess, const ogs_pfcp_tlv_tl_container_t *container)
{
    ogs_pfcp_tl_message_t rsp;

    ogs_assert(sess);
    ogs_assert(container);

    if (!container->presence || !container->data || ogs_pfcp_tl_decode(&rsp, container->data, container->len) != OGS_OK ||
            rsp.type != OGS_PFCP_TL_SET_RESPONSE) {
        ogs_warn("[%s] The PFCP Session Modification Response has no Set Response of the CN-TL", sess->session.name);
        sess->tsn.last_set_cause = 0;
        return;
    }
    sess->tsn.last_set_cause = rsp.cause;
    if (rsp.cause != OGS_PFCP_TL_CAUSE_ACCEPTED)
        ogs_warn("[%s] The CN-TL did not accept the Set Request: cause %d", sess->session.name, rsp.cause);
}

static bool es_has_interface(const smf_tsn_sess_t *tsn, const uint8_t *mac)
{
    int i;

    for (i = 0; i < tsn->es.num_of_interface; i++)
        if (memcmp(tsn->es.interface[i].mac, mac, 6) == 0)
            return true;
    return false;
}

static int send_request(smf_sess_t *sess, const ogs_pfcp_tl_message_t *message)
{
    int len;

    len = ogs_pfcp_tl_encode(message, sess->tsn.request, sizeof(sess->tsn.request));
    if (len <= 0) {
        ogs_error("[%s] The Set Request for the CN-TL does not fit", sess->session.name);
        return OGS_ERROR;
    }
    sess->tsn.request_len = len;
    return smf_5gc_pfcp_send_tl_container_request(sess);
}

int smf_tsn_cuc_configure_stream(smf_sess_t *sess, const ogs_pfcp_tl_stream_t *stream, const smf_tsn_status_group_t *status)
{
    ogs_pfcp_tl_message_t set;

    ogs_assert(sess);
    ogs_assert(stream);

    if (!smf_self()->tsn_cuc || sess->epc || !sess->pfcp_node || !sess->pfcp_node->up_function_features.cn_tl || !sess->upf_n4_seid)
        return OGS_ERROR;

    /* the interface that transfers the stream has to be one that the CN-TL gave */
    if (sess->tsn.has_es && !es_has_interface(&sess->tsn, stream->interface_mac)) {
        ogs_error("[%s] The interface of the TN stream is no interface of the CN-TL", sess->session.name);
        return OGS_ERROR;
    }

    memset(&set, 0, sizeof(set));
    set.type = OGS_PFCP_TL_SET_REQUEST;
    set.sequence = ++sess->tsn.sequence;
    set.has_add = true;
    set.add = *stream;

    /*
     * The InterfaceConfiguration of the Status group is given to the CN-TL when the TN CNC provided it, the VLAN of it only if the End Station is
     * VLAN tag capable, and the TimeAwareOffset only when the Status group has it.
     * Basis: 3GPP TS 23.501 V19.9.0, Annex M.2.
     */
    set.add.has_config = false;
    memset(&set.add.config, 0, sizeof(set.add.config));
    if (status && status->has_interface_configuration) {
        set.add.has_config = true;
        set.add.config = status->interface_configuration;
        if (set.add.config.vlan.present && sess->tsn.has_es && !sess->tsn.es.vlan_tag_capable)
            set.add.config.vlan.present = false;
    }
    if (!set.add.config.has_time_aware_offset)
        set.add.has_other = false;

    return send_request(sess, &set);
}

int smf_tsn_cuc_delete_stream(smf_sess_t *sess, const uint8_t *stream_mac, uint16_t unique_id)
{
    ogs_pfcp_tl_message_t set;

    ogs_assert(sess);
    ogs_assert(stream_mac);

    if (!smf_self()->tsn_cuc || sess->epc || !sess->pfcp_node || !sess->pfcp_node->up_function_features.cn_tl || !sess->upf_n4_seid)
        return OGS_ERROR;

    memset(&set, 0, sizeof(set));
    set.type = OGS_PFCP_TL_SET_REQUEST;
    set.sequence = ++sess->tsn.sequence;
    set.has_delete = true;
    memcpy(set.delete_stream_mac, stream_mac, 6);
    set.delete_unique_id = unique_id;
    return send_request(sess, &set);
}
