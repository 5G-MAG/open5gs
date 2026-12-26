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

#include "ngap-path.h"
#include "nmbsmf-handler.h"

static ogs_pkbuf_t *n2_transfer_of_answer(ogs_sbi_message_t *message, OpenAPI_ngap_ie_type_e *type);
static void failure_of_answer(const ogs_sbi_message_t *message, amf_mbs_distribution_failure_t *failure);

/* The answer to a Nmbsmf_MBSSession_ContextUpdate request, steps 6 and 7 of TS 23.247 V19.3.0 clause 7.2.1.4 */
void amf_nmbsmf_mbs_session_handle_context_update(
        amf_mbs_multicast_gnb_context_t *mc_ctx, ogs_sbi_message_t *message)
{
    amf_gnb_t *gnb = NULL;
    amf_mbs_distribution_failure_t failure;
    ogs_pkbuf_t *transfer = NULL;
    OpenAPI_ngap_ie_type_e type = OpenAPI_ngap_ie_type_NULL;

    ogs_assert(mc_ctx);
    ogs_assert(message);

    mc_ctx->updating = false;

    if (mc_ctx->leaving) {
        /* TS 23.247 V19.3.0 clause 7.2.2.4 steps 5 to 7; the release has no failure message to the node */
        if (message->res_status != OGS_SBI_HTTP_STATUS_NO_CONTENT &&
                message->res_status != OGS_SBI_HTTP_STATUS_OK)
            ogs_error("MBS Multicast gNB Context[%s]: ContextUpdate with the leave indication failed [%d]",
                    mc_ctx->tmgi.mbs_service_id, message->res_status);
        amf_mbs_multicast_gnb_context_end_release(mc_ctx);
        return;
    }

    memset(&failure, 0, sizeof(failure));
    failure.group = NGAP_Cause_PR_misc;
    failure.cause = NGAP_CauseMisc_unspecified;

    if (message->res_status != OGS_SBI_HTTP_STATUS_OK && message->res_status != OGS_SBI_HTTP_STATUS_NO_CONTENT) {
        ogs_error("MBS Multicast gNB Context[%s]: ContextUpdate failed [%d]",
                mc_ctx->tmgi.mbs_service_id, message->res_status);
        failure_of_answer(message, &failure);
        amf_mbs_multicast_gnb_context_fail_update(mc_ctx, &failure);
        return;
    }

    transfer = n2_transfer_of_answer(message, &type);
    if (transfer && type == OpenAPI_ngap_ie_type_MBS_DIS_SETUP_FAIL) {
        /* TS 38.413 V19.4.0 clause 9.3.5.9: "This IE is transparent to the AMF.", with the cause that it has
         * [Implementation-defined] Jaime (UPV): the Cause of the message itself only tells that the MB-SMF failed. */
        ogs_error("MBS Multicast gNB Context[%s]: the MB-SMF could not set the shared delivery up",
                mc_ctx->tmgi.mbs_service_id);
        failure.group = NGAP_Cause_PR_transport;
        failure.cause = NGAP_CauseTransport_unspecified;
        failure.transfer = transfer;
        amf_mbs_multicast_gnb_context_fail_update(mc_ctx, &failure);
        return;
    }

    gnb = amf_gnb_find_by_id(mc_ctx->gnb_id);
    if (!gnb) {
        ogs_warn("MBS Multicast gNB Context[%s]: the gNB was lost during the setup", mc_ctx->tmgi.mbs_service_id);
    } else if (transfer) {
        /* TS 38.413 V19.4.0 clause 9.3.5.8: "This IE is transparent to the AMF." */
        ogs_info("MBS Multicast gNB Context[%s]: ContextUpdate succeeded", mc_ctx->tmgi.mbs_service_id);
        mc_ctx->established = true;
        ngap_send_distribution_setup_response(
                gnb, &mc_ctx->tmgi, mc_ctx->has_area_session_id, mc_ctx->area_session_id, transfer);
        if (mc_ctx->release_requested) {
            mc_ctx->release_requested = false;
            amf_mbs_multicast_gnb_context_leave(mc_ctx);
        }
        return;
    } else {
        ogs_error("MBS Multicast gNB Context[%s]: the ContextUpdate response has no MBS Distribution Setup Response Transfer",
                mc_ctx->tmgi.mbs_service_id);
        ngap_send_distribution_setup_failure(
                gnb, &mc_ctx->tmgi, mc_ctx->has_area_session_id, mc_ctx->area_session_id, &failure);
        if (!mc_ctx->release_requested)
            mc_ctx->gnb_id = OGS_INVALID_POOL_ID;       /* the node waits for no other answer */
    }

    /* the MB-SMF accepted the setup and has stored the AMF, and the node has none */
    mc_ctx->release_requested = false;
    amf_mbs_multicast_gnb_context_leave(mc_ctx);
}

static ogs_pkbuf_t *n2_transfer_of_answer(ogs_sbi_message_t *message, OpenAPI_ngap_ie_type_e *type)
{
    OpenAPI_nmbsmf_n2_mbs_sm_info_t *info =
        message->NmbsmfContextUpdateRspData ? message->NmbsmfContextUpdateRspData->n2_mbs_sm_info : NULL;

    if (!info || !info->ngap_data || !info->ngap_data->content_id)
        return NULL;
    *type = info->ngap_ie_type;
    return ogs_sbi_find_part_by_content_id(message, info->ngap_data->content_id);
}

/* TS 29.532 V19.3.0 table 6.2.3.2.4.2.2-2: "UNKNOWN_TMGI, if the TMGI provided in the request does not exist in the MB-SMF."
 * and "UNKNOWN_MBS_SESSION, if the indicated MBS session is not found in the MB-SMF.", and the NGAP cause for them */
static void failure_of_answer(const ogs_sbi_message_t *message, amf_mbs_distribution_failure_t *failure)
{
    const char *cause = message->ProblemDetails ? message->ProblemDetails->cause : NULL;

    if (message->res_status == OGS_SBI_HTTP_STATUS_NOT_FOUND && cause &&
            (!strcmp(cause, "UNKNOWN_TMGI") || !strcmp(cause, "UNKNOWN_MBS_SESSION"))) {
        failure->group = NGAP_Cause_PR_radioNetwork;
        failure->cause = NGAP_CauseRadioNetwork_unknown_MBS_Session_ID;
    }
}
