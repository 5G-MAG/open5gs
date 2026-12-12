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
    if (mc_ctx->leaving) {
        /* leaveInd and requestedAction, TS 29.532 V19.3.0 table 6.2.6.2.5-1: "true: the AMF does not control any more
         * NG-RAN node for the multicast MBS session." and "This IE shall be set by an SMF." */
        ContextUpdateReqData.is_leave_ind = true;
        ContextUpdateReqData.leave_ind = 1;
    } else {
        ContextUpdateReqData.requested_action = OpenAPI_context_update_action_START;
    }
    /*
     * TS 29.532 V19.3.0 table 6.2.6.2.5-1, ranNodeId: "This IE shall be included by the AMF. When present, it shall
     * indicate the RAN Node ID of the RAN having sent the N2 information." The node is the one of this entry.
     *
     * dl_tunnel_info, n2_mbs_sm_info: not populated here, both optional per TS 29.532's own schema.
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

    return request;
}
