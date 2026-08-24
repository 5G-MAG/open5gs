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
    ContextUpdateReqData.requested_action = OpenAPI_context_update_action_START;
    /*
     * dl_tunnel_info, n2_mbs_sm_info, ran_node_id, leave_ind: not yet populated, all optional per
     * TS 29.532's own schema.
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

    return request;
}
