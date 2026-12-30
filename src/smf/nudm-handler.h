/*
 * Copyright (C) 2019 by Sukchan Lee <acetcom@gmail.com>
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

#ifndef SMF_NUDM_HANDLER_H
#define SMF_NUDM_HANDLER_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

bool smf_nudm_sdm_handle_get(smf_sess_t *sess, ogs_sbi_stream_t *stream,
        ogs_sbi_message_t *recvmsg);
/* The IPv4 address and IPv6 prefix of the PDU session are allocated (the address of an external DHCPv4 server is in
 * sess->session.ue_ip), then the subscription to the changes of the SM data goes to the UDM; false if the PDU session was rejected. */
bool smf_nudm_sdm_set_ue_ip(smf_sess_t *sess, ogs_sbi_stream_t *stream);
bool smf_nudm_sdm_handle_subscription(smf_sess_t *sess, ogs_sbi_stream_t *stream,
        ogs_sbi_message_t *recvmsg);
/* TS 23.247 V18.8.0 cl.6.4.2's own proactive fetch -- caches the result on
 * smf_ue_t (context.h), does not drive the PDU session establishment's own
 * accept/reject decision or reply on any stream; see this SMF's own FSM
 * (gsm-sm.c) for every call site, and their shared comment on why none of
 * them pass a stream to it. */
bool smf_nudm_sdm_handle_mbs_data(smf_sess_t *sess, ogs_sbi_message_t *recvmsg);

/* TS 23.247 V18.8.0 clause 7.2.1.2 step 4: the Nudm_SDM_Subscribe for a change of the MBS subscription data of the UE of
 * \p sess, once the data is cached; a no-op while the UE has a subscription or a request for one. The answer is
 * smf_nudm_sdm_handle_mbs_data_subscription(), which needs no PDU session. The removal of the subscription,
 * smf_nudm_sdm_unsubscribe_mbs_data(), is declared with the UE in context.h. */
void smf_nudm_sdm_subscribe_mbs_data(smf_sess_t *sess);
bool smf_nudm_sdm_handle_mbs_data_subscription(ogs_sbi_message_t *recvmsg);

/* The notification of a change of the MBS subscription data of \p smf_ue (TS 29.503 V19.7.0 clause 5.2.2.5.2): applies the
 * changes of \p item to the cached data. Returns the HTTP status of the answer: 204, or 404 if the UE has no such
 * subscription. A change that cannot be applied empties the cache and fetches the data again. */
int smf_nudm_sdm_handle_mbs_data_change(smf_ue_t *smf_ue,
        const char *subscription_id, OpenAPI_notify_item_t *item);

#ifdef __cplusplus
}
#endif

#endif /* SMF_NUDM_HANDLER_H */
