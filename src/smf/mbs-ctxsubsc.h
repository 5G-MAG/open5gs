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

#ifndef SMF_MBS_CTXSUBSC_H
#define SMF_MBS_CTXSUBSC_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The events (ContextStatusEventType) a subscription is accepted for. SECURITY_INFO is accepted but never reported:
 * this MB-SMF holds no MBS Service Key or MBS Traffic Key, so no security protection is applied.
 * Basis: 3GPP TS 29.532 V19.3.0, clause 6.2.6.3.4. */
#define SMF_MBS_CTX_SUPPORTED_EVENTS \
    (SMF_MBS_CTX_EVENT(OpenAPI_context_status_event_type_QOS_INFO) | \
     SMF_MBS_CTX_EVENT(OpenAPI_context_status_event_type_STATUS_INFO) | \
     SMF_MBS_CTX_EVENT(OpenAPI_context_status_event_type_SERVICE_AREA_INFO) | \
     SMF_MBS_CTX_EVENT(OpenAPI_context_status_event_type_SESSION_RELEASE) | \
     SMF_MBS_CTX_EVENT(OpenAPI_context_status_event_type_MULT_TRANS_ADD_CHANGE) | \
     SMF_MBS_CTX_EVENT(OpenAPI_context_status_event_type_SECURITY_INFO))

/* The events of an eventList as a mask. *one_time gets the events of the mask asked for with the ONE_TIME reporting mode,
 * *immediate those asked for with an immediate report, *unsupported tells whether other events were listed. */
uint32_t smf_mbs_ctx_subsc_events_from_list(OpenAPI_list_t *event_list, uint32_t *one_time, uint32_t *immediate,
        bool *unsupported);

/* The ContextStatusSubscription as the MB-SMF answers with it (TS 29.532 V19.3.0 table 6.2.6.2.13-1) */
OpenAPI_context_status_subscription_t *smf_mbs_ctx_subsc_build(const smf_mbs_ctx_subsc_t *subsc);

/* The URI of the individual subscription resource, as seen from the server of stream (NULL for the first server) */
char *smf_mbs_ctx_subsc_uri(ogs_sbi_server_t *server, const smf_mbs_ctx_subsc_t *subsc);

/* The MbsContextInfo of the multicast MBS session of \p mbs_sess (table 6.2.6.2.16-1) */
OpenAPI_mbs_context_info_t *smf_mbs_ctx_info_build(smf_mbs_sess_t *mbs_sess);

/* The same for a consumer: the multicast transport in it (the low layer SSM and the common TEID) is that of the MB-UPF that serves the
 * tracking areas of the NF whose NF instance ID is \p nf_instance_id, and the session's own when no leg does (smf_mbs_sess_leg_of_consumer()). */
OpenAPI_mbs_context_info_t *smf_mbs_ctx_info_build_for(smf_mbs_sess_t *mbs_sess, const char *nf_instance_id);

/* What the MBS QoS flows of a session were, to tell what an Update changed */
#define SMF_MBS_CTX_MAX_QOS_FLOWS 64
typedef struct smf_mbs_ctx_qos_snapshot_s {
    int num;
    struct {
        uint8_t qfi;
        uint8_t five_qi;
        bool arp_present;
        uint8_t arp_priority_level;
        bool arp_may_preempt;
        bool arp_preemptable;
        bool gbr;
        uint64_t mfbr;
        uint64_t gfbr;
        bool has_priority_level;
        uint8_t priority_level;
        bool has_aver_window;
        uint16_t aver_window;
        bool has_max_data_burst_vol;
        uint32_t max_data_burst_vol;
        bool dynamic_5qi;
        bool delay_critical;
        uint16_t packet_delay_budget;
        uint8_t per_scalar;
        uint8_t per_exponent;
    } flow[SMF_MBS_CTX_MAX_QOS_FLOWS];
} smf_mbs_ctx_qos_snapshot_t;

void smf_mbs_ctx_qos_snapshot(smf_mbs_sess_t *mbs_sess, smf_mbs_ctx_qos_snapshot_t *snapshot);

/* The report of an event of the multicast MBS session of \p mbs_sess (table 6.2.6.2.17-1); \p before is what the QoS
 * flows were before the change (NULL: all the flows are reported as to add). NULL when there is nothing to report. */
OpenAPI_context_status_event_report_t *smf_mbs_ctx_event_report_build(smf_mbs_sess_t *mbs_sess,
        OpenAPI_context_status_event_type_e event_type, const smf_mbs_ctx_qos_snapshot_t *before);

/* The same for a consumer: a change of the multicast transport reports that of the MB-UPF that serves the tracking areas of the NF whose
 * NF instance ID is \p nf_instance_id (smf_mbs_sess_leg_of_consumer()). */
OpenAPI_context_status_event_report_t *smf_mbs_ctx_event_report_build_for(smf_mbs_sess_t *mbs_sess,
        OpenAPI_context_status_event_type_e event_type, const smf_mbs_ctx_qos_snapshot_t *before, const char *nf_instance_id);

/* The request of a ContextStatusNotify to the subscriber of subsc, with the report taken (NULL, with the report freed,
 * if the event is not subscribed or the subscription expired) */
ogs_sbi_request_t *smf_mbs_ctx_subsc_build_notify(smf_mbs_ctx_subsc_t *subsc,
        OpenAPI_context_status_event_report_t *report);

/* Nmbsmf_MBSSession ContextStatusSubscribe, ContextStatusUnsubscribe */
bool smf_nmbsmf_handle_context_status_subscribe(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message);
bool smf_nmbsmf_handle_context_status_subscribe_patch(
        smf_mbs_ctx_subsc_t *subsc, ogs_sbi_stream_t *stream, ogs_sbi_message_t *message);
bool smf_nmbsmf_handle_context_status_unsubscribe(
        smf_mbs_ctx_subsc_t *subsc, ogs_sbi_stream_t *stream, ogs_sbi_message_t *message);

/* ContextStatusNotify of an event of the multicast MBS session of \p mbs_sess to the subscribers (TS 29.532 V19.3.0 cl.
 * 5.3.2.11.1). QOS_INFO is told from what the flows were before (smf_mbs_ctx_qos_snapshot()). */
void smf_mbs_ctx_report_event(smf_mbs_sess_t *mbs_sess, OpenAPI_context_status_event_type_e event_type,
        const smf_mbs_ctx_qos_snapshot_t *before);
/* SESSION_RELEASE, once for the MBS session when the last part of it goes; the subscriptions end with it */
void smf_mbs_ctx_report_release(smf_mbs_sess_t *mbs_sess);

/* Whether no other part of the MBS session (the sessions of the same TMGI, one for each Area Session ID of a location dependent
 * session) is left that is not being released: the MBS session is released with its last part. */
bool smf_mbs_sess_is_last_part(smf_mbs_sess_t *mbs_sess);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_CTXSUBSC_H */
