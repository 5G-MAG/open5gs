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
         * ContextUpdateRspData's own llSsm/cTeid (the MB-SMF-assigned multicast transport address
         * this AMF would relay onward as the MBS Distribution Setup Response Transfer IE) are not
         * yet consumed -- ngap_build_distribution_setup_response()'s own comment already names this
         * as a genuine follow-up, not an oversight.
         */
        ogs_info("MBS Multicast gNB Context[%s]: ContextUpdate succeeded",
                mc_ctx->tmgi.mbs_service_id);
        ngap_send_distribution_setup_response(
                gnb, &mc_ctx->tmgi,
                mc_ctx->has_area_session_id, mc_ctx->area_session_id);
    } else {
        ogs_error("MBS Multicast gNB Context[%s]: ContextUpdate failed [%d]",
                mc_ctx->tmgi.mbs_service_id, message->res_status);
        ngap_send_distribution_setup_failure(
                gnb, &mc_ctx->tmgi, NGAP_Cause_PR_misc, NGAP_CauseMisc_unspecified);
        amf_mbs_multicast_gnb_context_remove(mc_ctx);
    }
}
