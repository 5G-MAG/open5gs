/*
 * 5G-MAG Reference Tools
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

#ifndef SMF_MBS_SUBSC_CONTEXT_H
#define SMF_MBS_SUBSC_CONTEXT_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The subscriptions to the events of the multicast MBS session contexts of this MB-SMF: Nmbsmf_MBSSession
 * ContextStatusSubscribe, ContextStatusUnsubscribe and ContextStatusNotify (TS 29.532 V19.3.0 clauses 5.3.2.9 to
 * 5.3.2.11). A subscription is to an MBS session: for a location dependent one, to all its parts. */

#define SMF_MBS_CONTEXT_EVENT(type) SMF_MBS_EVENT(OpenAPI_context_status_event_type_##type)

/* Subscriptions collection: POST, and Individual subscription \p id: PATCH and DELETE */
void smf_nmbsmf_handle_context_status_subscriptions(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message);

/* Whether an SMF is subscribed to the MBS session, or to a part of it */
bool smf_mbs_context_is_subscribed(const smf_mbs_sess_t *mbs_sess);

/* Notifies the subscribers of \p events (a mask of SMF_MBS_CONTEXT_EVENT()) of the MBS session, in one notification each.
 * \p flows gives the QoS flows of QOS_INFO: with NULL, all those of the session. */
void smf_mbs_context_report(smf_mbs_sess_t *mbs_sess, uint32_t events, const smf_mbs_flow_change_t *flows);

/* The MBS session, or the part \p mbs_sess of a location dependent one, ends: SESSION_RELEASE, or for a session with other
 * parts SERVICE_AREA_INFO with those that are left. */
void smf_mbs_context_report_release(smf_mbs_sess_t *mbs_sess);

/* \p mbs_sess is freed: the subscriptions of its MBS session end, unless it has other parts */
void smf_mbs_context_subsc_session_removed(smf_mbs_sess_t *mbs_sess);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_SUBSC_CONTEXT_H */
