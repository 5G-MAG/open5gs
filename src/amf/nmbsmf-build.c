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

ogs_sbi_request_t *amf_nmbsmf_mbs_session_build_context_update(void *context, void *data)
{
    amf_mbs_multicast_gnb_context_t *mc_ctx = (amf_mbs_multicast_gnb_context_t *)context;

    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;

    OpenAPI_nmbsmf_context_update_req_data_t ContextUpdateReqData;
    OpenAPI_mbs_session_id_t *MbsSessionId = NULL;
    OpenAPI_tmgi_t *Tmgi = NULL;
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

    MbsSessionId = OpenAPI_mbs_session_id_create(Tmgi, NULL /* ssm */, NULL /* nid */);
    ogs_assert(MbsSessionId);

    memset(&ContextUpdateReqData, 0, sizeof(ContextUpdateReqData));
    ContextUpdateReqData.nfc_instance_id = ogs_sbi_self()->nf_instance->id;
    ContextUpdateReqData.mbs_session_id = MbsSessionId;
    ContextUpdateReqData.is_area_session_id = mc_ctx->has_area_session_id;
    ContextUpdateReqData.area_session_id = mc_ctx->area_session_id;
    if (mc_ctx->releasing) {
        /*
         * TS 29.532 V19.3.0 cl.5.3.2.5.1: "if the NF Service Consumer is the AMF: - RAN Node ID; - N2 MBS Session
         * Management Container (see MBS Distribution Setup Request Transfer IE and MBS Distribution Release Request
         * Transfer IE specified in clauses 9.3.5.7 and 9.3.5.10 of 3GPP TS 38.413 [20]), if an N2 MBS Session
         * Management Container has been received from the NG-RAN; - a Leave Indication, if it is the last NG-RAN
         * controlled by the AMF serving the multicast MBS session." The requested action is the SMF's.
         */
        ogs_assert(mc_ctx->n2_transfer);
        ContextUpdateReqData.requested_action = OpenAPI_context_update_action_NULL;
        n2_ngap_data = OpenAPI_ref_to_binary_data_create(ogs_strdup(OGS_SBI_CONTENT_NGAP_SM_ID));
        ogs_assert(n2_ngap_data);
        N2MbsSmInfo = OpenAPI_nmbsmf_n2_mbs_sm_info_create(OpenAPI_ngap_ie_type_MBS_DIS_REL_REQ, n2_ngap_data);
        ogs_assert(N2MbsSmInfo);
        ContextUpdateReqData.n2_mbs_sm_info = N2MbsSmInfo;
        if (mc_ctx->leave_ind) {
            ContextUpdateReqData.is_leave_ind = true;
            ContextUpdateReqData.leave_ind = 1;
        }
        message.part[message.num_of_part].pkbuf = ogs_pkbuf_copy(mc_ctx->n2_transfer);
        ogs_assert(message.part[message.num_of_part].pkbuf);
        message.part[message.num_of_part].content_id = (char *)OGS_SBI_CONTENT_NGAP_SM_ID;
        message.part[message.num_of_part].content_type = (char *)OGS_SBI_CONTENT_NGAP_TYPE;
        message.num_of_part++;
    } else {
        ContextUpdateReqData.requested_action = OpenAPI_context_update_action_START;
    }
    /*
     * dl_tunnel_info, ran_node_id, and for a setup n2_mbs_sm_info: not yet populated, all optional per
     * TS 29.532's own schema. A release relays its N2 container and the Leave Indication, above.
     *
     * ran_node_id in particular is a genuine follow-up, not an oversight: building a correct
     * GlobalRanNodeId needs the requesting gNB's own gNB-ID *bit length*, which amf_gnb_t does not
     * currently retain (only the already-decoded uint32_t value, ogs_ngap_GNB_ID_to_uint32()'s own
     * result) -- the identical gap 384da394e's own "Not in this change" section already named for the
     * closely related ContextStatusNotify randId field ("needs new per-gNB GlobalRanNodeId tracking
     * this AMF doesn't have yet, tracked separately"). Guessing a bit length (e.g. assuming 32) would
     * be a bound resting on nothing (rule 12); left absent here for the same stated reason instead.
     */

    message.NmbsmfContextUpdateReqData = &ContextUpdateReqData;

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

    // OpenAPI_mbs_session_id_free() already cascades into freeing its own owned Tmgi -- a second,
    // separate OpenAPI_tmgi_free(Tmgi) here would double-free it.
    OpenAPI_mbs_session_id_free(MbsSessionId);
    if (N2MbsSmInfo)
        OpenAPI_nmbsmf_n2_mbs_sm_info_free(N2MbsSmInfo);
    for (i = 0; i < message.num_of_part; i++)
        ogs_pkbuf_free(message.part[i].pkbuf);

    return request;
}
