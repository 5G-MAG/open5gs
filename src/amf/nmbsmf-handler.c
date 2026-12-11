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

void amf_nmbsmf_mbs_session_handle_context_update(
        amf_mbs_multicast_gnb_context_t *mc_ctx, ogs_sbi_message_t *message)
{
    amf_gnb_t *gnb = NULL;

    ogs_assert(mc_ctx);
    ogs_assert(message);

    gnb = amf_gnb_find_by_id(mc_ctx->gnb_id);
    if (mc_ctx->releasing) {
        /* TS 38.413 V19.4.0 clause 8.18.2.2: "Upon receipt of the DISTRIBUTION RELEASE REQUEST message, the AMF shall
         * send the DISTRIBUTION RELEASE RESPONSE message after successfully removing the corresponding NG-U resource for
         * the MBS session." The procedure has no failure message, so a failure at the MB-SMF is only logged. */
        if (message->res_status != OGS_SBI_HTTP_STATUS_NO_CONTENT &&
                message->res_status != OGS_SBI_HTTP_STATUS_OK)
            ogs_error("MBS Multicast gNB Context[%s]: release ContextUpdate failed [%d]",
                    mc_ctx->tmgi.mbs_service_id, message->res_status);
        else
            ogs_info("MBS Multicast gNB Context[%s]: shared delivery released%s", mc_ctx->tmgi.mbs_service_id,
                    mc_ctx->leave_ind ? " (Leave Indication)" : "");
        if (gnb)
            ngap_send_distribution_release_response(gnb, &mc_ctx->tmgi);
        amf_mbs_multicast_gnb_context_remove(mc_ctx);
        return;
    }
    if (!gnb) {
        ogs_warn("MBS Multicast gNB Context[%s]: gNB already gone, "
                "no Distribution Setup Response/Failure sent",
                mc_ctx->tmgi.mbs_service_id);
        amf_mbs_multicast_gnb_context_remove(mc_ctx);
        return;
    }

    if (message->res_status == OGS_SBI_HTTP_STATUS_OK &&
            message->NmbsmfContextUpdateRspData) {
        /*
         * TS 23.247 cl.7.2.1.4 step 7: real shared delivery is now established for this
         * (session, gNB) -- mc_ctx itself is kept, not removed here, for exactly the reason it
         * exists (context.h's own comment): tracking this entry for as long as shared delivery
         * stays up, across whatever Release/Update calls follow later.
         *
         * MBS Distribution Setup Response Transfer is "transparent to the AMF" (TS 38.413
         * cl.9.3.5.8): MB-SMF built and ASN.1-encoded it already (smf's own
         * ngap_build_distribution_setup_response_transfer()); this AMF only locates the bytes in
         * the received multipart body and relays them verbatim, same lookup already used for
         * Broadcast's own N2 MBS SM info (namf-handler.c).
         */
        OpenAPI_nmbsmf_n2_mbs_sm_info_t *n2_mbs_sm_info =
                message->NmbsmfContextUpdateRspData->n2_mbs_sm_info;
        ogs_pkbuf_t *transfer_pkbuf = NULL;

        if (!n2_mbs_sm_info || !n2_mbs_sm_info->ngap_data ||
                !n2_mbs_sm_info->ngap_data->content_id) {
            ogs_error("MBS Multicast gNB Context[%s]: ContextUpdate response has no n2MbsSmInfo, "
                    "cannot send a conformant DISTRIBUTION SETUP RESPONSE (transfer IE is "
                    "mandatory, TS 38.413 V18.10.0 table 9.2.17.2)", mc_ctx->tmgi.mbs_service_id);
            ngap_send_distribution_setup_failure(
                    gnb, &mc_ctx->tmgi, NGAP_Cause_PR_misc, NGAP_CauseMisc_unspecified);
            amf_mbs_multicast_gnb_context_remove(mc_ctx);
            return;
        }

        transfer_pkbuf = ogs_sbi_find_part_by_content_id(
                message, n2_mbs_sm_info->ngap_data->content_id);
        if (!transfer_pkbuf) {
            ogs_error("MBS Multicast gNB Context[%s]: n2MbsSmInfo present but its content-id[%s] "
                    "was not found in the multipart response", mc_ctx->tmgi.mbs_service_id,
                    n2_mbs_sm_info->ngap_data->content_id);
            ngap_send_distribution_setup_failure(
                    gnb, &mc_ctx->tmgi, NGAP_Cause_PR_misc, NGAP_CauseMisc_unspecified);
            amf_mbs_multicast_gnb_context_remove(mc_ctx);
            return;
        }

        ogs_info("MBS Multicast gNB Context[%s]: ContextUpdate succeeded",
                mc_ctx->tmgi.mbs_service_id);
        mc_ctx->established = true;
        ngap_send_distribution_setup_response(
                gnb, &mc_ctx->tmgi,
                mc_ctx->has_area_session_id, mc_ctx->area_session_id, transfer_pkbuf);
    } else {
        ogs_error("MBS Multicast gNB Context[%s]: ContextUpdate failed [%d]",
                mc_ctx->tmgi.mbs_service_id, message->res_status);
        ngap_send_distribution_setup_failure(
                gnb, &mc_ctx->tmgi, NGAP_Cause_PR_misc, NGAP_CauseMisc_unspecified);
        amf_mbs_multicast_gnb_context_remove(mc_ctx);
    }
}
