/*
 * Copyright (C) 2019,2020 by Sukchan Lee <acetcom@gmail.com>
 *
 * This file is part of Open5GS.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include "nmbsmf-build.h"
#include "namf-build.h"

ogs_sbi_request_t *amf_nmbsmf_mbs_session_build_context_update(void *context, void *data)
{
    amf_mbs_multicast_gnb_context_t *mc_ctx = (amf_mbs_multicast_gnb_context_t *)context;

    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;

    OpenAPI_nmbsmf_context_update_req_data_t ContextUpdateReqData;
    OpenAPI_mbs_session_id_t *MbsSessionId = NULL;
    OpenAPI_tmgi_t *Tmgi = NULL;
    OpenAPI_global_ran_node_id_t *ran_node_id = NULL;
    OpenAPI_nmbsmf_n2_mbs_sm_info_t *N2MbsSmInfo = NULL;
    OpenAPI_ref_to_binary_data_t *n2_ngap_data = NULL;
    int i;

    ogs_assert(mc_ctx);
    ogs_assert(mc_ctx->tmgi.mbs_service_id);
    ogs_assert(ogs_sbi_self()->nf_instance);
    ogs_assert(ogs_sbi_self()->nf_instance->id);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.h.service.name = (char *)OGS_SBI_SERVICE_NAME_NMBSMF_MBS_SESSION;
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_MBS_SESSIONS;
    message.h.resource.component[1] = (char *)OGS_SBI_RESOURCE_NAME_CONTEXTS;
    message.h.resource.component[2] = (char *)OGS_SBI_RESOURCE_NAME_UPDATE;

    Tmgi = ogs_sbi_build_tmgi(&mc_ctx->tmgi);
    ogs_assert(Tmgi);

    /* the NID goes with the TMGI to identify an MBS session in an SNPN
     * Basis: 3GPP TS 29.571 V19.8.0, clause 5.9.4.1. */
    MbsSessionId = OpenAPI_mbs_session_id_create(Tmgi, NULL /* ssm */, mc_ctx->nid ? ogs_strdup(mc_ctx->nid) : NULL);
    ogs_assert(MbsSessionId);

    memset(&ContextUpdateReqData, 0, sizeof(ContextUpdateReqData));
    ContextUpdateReqData.nfc_instance_id = ogs_sbi_self()->nf_instance->id;
    ContextUpdateReqData.mbs_session_id = MbsSessionId;
    ContextUpdateReqData.is_area_session_id = mc_ctx->has_area_session_id;
    ContextUpdateReqData.area_session_id = mc_ctx->area_session_id;
    /*
     * TS 29.532 V19.3.0 clause 5.3.2.5.1: "if the NF Service Consumer is the AMF: - RAN Node ID; - N2 MBS Session
     * Management Container (see MBS Distribution Setup Request Transfer IE and MBS Distribution Release Request Transfer
     * IE specified in clauses 9.3.5.7 and 9.3.5.10 of 3GPP TS 38.413 [20]), if an N2 MBS Session Management Container has
     * been received from the NG-RAN; - a Leave Indication, if it is the last NG-RAN controlled by the AMF serving the
     * multicast MBS session."
     *
     * leaveInd, table 6.2.6.2.5-1: "true: the AMF does not control any more NG-RAN node for the multicast MBS session."
     * requestedAction is set by the SMF ("This IE shall be set by an SMF."), so the release has none.
     */
    if (mc_ctx->leaving) {
        if (mc_ctx->leave_ind) {
            ContextUpdateReqData.is_leave_ind = true;
            ContextUpdateReqData.leave_ind = 1;
        }
    }
    if (mc_ctx->n2_transfer) {
        /* The container of the node, relayed as received: its MBS Distribution Release Request Transfer for a release,
         * its MBS Distribution Setup Request Transfer for a setup. */
        n2_ngap_data = OpenAPI_ref_to_binary_data_create(ogs_strdup(OGS_SBI_CONTENT_NGAP_SM_ID));
        ogs_assert(n2_ngap_data);
        N2MbsSmInfo = OpenAPI_nmbsmf_n2_mbs_sm_info_create(
                mc_ctx->leaving ? OpenAPI_ngap_ie_type_MBS_DIS_REL_REQ : OpenAPI_ngap_ie_type_MBS_DIS_SETUP_REQ,
                n2_ngap_data);
        ogs_assert(N2MbsSmInfo);
        ContextUpdateReqData.n2_mbs_sm_info = N2MbsSmInfo;
        message.part[message.num_of_part].pkbuf = ogs_pkbuf_copy(mc_ctx->n2_transfer);
        ogs_assert(message.part[message.num_of_part].pkbuf);
        message.part[message.num_of_part].content_id = (char *)OGS_SBI_CONTENT_NGAP_SM_ID;
        message.part[message.num_of_part].content_type = (char *)OGS_SBI_CONTENT_NGAP_TYPE;
        message.num_of_part++;
    }
    /*
     * TS 29.532 V19.3.0 table 6.2.6.2.5-1, ranNodeId: "This IE shall be included by the AMF. When present, it shall
     * indicate the RAN Node ID of the RAN having sent the N2 information." The node is the one of this entry.
     *
     * dl_tunnel_info: not populated here, optional per TS 29.532's own schema.
     */
    ran_node_id = amf_namf_build_ran_node_id(&mc_ctx->ran_plmn_id, mc_ctx->ran_gnb_id_buf,
            sizeof(mc_ctx->ran_gnb_id_buf), mc_ctx->ran_gnb_id_bit_length);
    if (!ran_node_id)
        ogs_warn("MBS Multicast gNB Context[%s]: the NG-RAN node has no valid gNB ID, ranNodeId left out",
                mc_ctx->tmgi.mbs_service_id);
    ContextUpdateReqData.ran_node_id = ran_node_id;

    message.NmbsmfContextUpdateReqData = &ContextUpdateReqData;

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

    // OpenAPI_mbs_session_id_free() already cascades into freeing its own owned Tmgi -- a second,
    // separate OpenAPI_tmgi_free(Tmgi) here would double-free it.
    OpenAPI_mbs_session_id_free(MbsSessionId);
    if (ran_node_id)
        OpenAPI_global_ran_node_id_free(ran_node_id);
    if (N2MbsSmInfo)
        OpenAPI_nmbsmf_n2_mbs_sm_info_free(N2MbsSmInfo);
    for (i = 0; i < message.num_of_part; i++)
        ogs_pkbuf_free(message.part[i].pkbuf);

    return request;
}
