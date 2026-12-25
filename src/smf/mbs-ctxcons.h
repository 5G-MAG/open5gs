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

#ifndef SMF_MBS_CTXCONS_H
#define SMF_MBS_CTXCONS_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The SMF as the NF Service Consumer of Nmbsmf_MBSSession_ContextStatusSubscribe, ContextStatusUnsubscribe and ContextStatusNotify
 * (the SMF role of a multicast MBS session whose MB-SMF is another instance than this process). A UE that joins a multicast MBS
 * session this process holds no context of makes the SMF discover the MB-SMF at the NRF, subscribe to the events of the context of
 * the session, and keep what the MB-SMF reports of it in an smf_mbs_ctx_cons_t.
 * Basis: 3GPP TS 23.247 V19.3.0, clauses 7.2.1.3 and 7.2.2.2; 3GPP TS 29.532 V19.3.0, clauses 5.3.2.9 to 5.3.2.11.
 */
typedef enum {
    SMF_MBS_CONS_PENDING = 1,   /* the MB-SMF is being discovered, or the subscription is on its way */
    SMF_MBS_CONS_READY,         /* subscribed: the context is what the MB-SMF reported */
    SMF_MBS_CONS_FAILED,        /* no MB-SMF to subscribe at (kept for a while, so that nothing tries again at once) */
} smf_mbs_cons_state_e;

typedef struct smf_mbs_cons_flow_s {
    ogs_lnode_t lnode;
    uint8_t qfi;
    int five_qi;
    bool has_arp;
    int arp_priority_level;
    bool arp_may_preempt;
    bool arp_preemptable;
    /* a GBR flow: the GFBR and the MFBR in the downlink in bit/s (gbrQosFlowInfo of the qosFlowProfile) */
    bool gbr;
    uint64_t gfbr;
    uint64_t mfbr;
    /* the Maximum Packet Loss Rate in the downlink of the GbrQosFlowInformation (tenth of percent) */
    bool has_max_packet_loss_rate_dl;
    uint16_t max_packet_loss_rate_dl;
} smf_mbs_cons_flow_t;

/* a PDU session that waits for the context before its PDU SESSION ESTABLISHMENT ACCEPT can be sent */
typedef struct smf_mbs_cons_waiter_s {
    ogs_lnode_t lnode;
    ogs_pool_id_t sess_id;
} smf_mbs_cons_waiter_t;

/* a PDU SESSION MODIFICATION REQUEST of a PDU session that waits for the context, to be handled again when it is there */
typedef struct smf_mbs_cons_parked_s {
    ogs_lnode_t lnode;
    ogs_pool_id_t sess_id;
    ogs_pool_id_t stream_id;
    ogs_pkbuf_t *pkbuf;
} smf_mbs_cons_parked_t;

typedef struct smf_mbs_cons_join_s {
    ogs_lnode_t lnode;
    ogs_pool_id_t sess_id;
} smf_mbs_cons_join_t;

typedef struct smf_mbs_ctx_cons_s {
    ogs_lnode_t lnode;
    ogs_sbi_object_t sbi;
    ogs_pool_id_t id;

    /* The context of one MBS service area of a location dependent session of another MB-SMF (an Area Session ID): it has the transport
     * address that the MB-SMF gives for the area, the stand-in session of the area (the UPF's N19mb tunnel of the area, which the
     * ContextUpdate of the area asks the MB-SMF to send the data to) and the PDU sessions that are in the area. The subscription, what the
     * MB-SMF reported of the session and the list of all PDU sessions that joined are those of the context it belongs to (parent_id), which
     * is the one that smf_mbs_ctx_cons_find_by_tmgi() finds. Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.4.2.1. */
    ogs_pool_id_t parent_id;        /* 0 for the context that holds the subscription */
    bool has_area_session_id;
    uint16_t area_session_id;

    char *key;                      /* last segment of the notification URI: tells which context a notification is of (NULL for an area) */
    ogs_tmgi_t tmgi;                /* the multicast MBS session */
    bool has_tai;
    ogs_5gs_tai_t tai;              /* the TAI where the UE was that made the SMF discover the MB-SMF, when the SMF held one */
    smf_mbs_cons_state_e state;
    ogs_timer_t *timer;
    uint32_t serial;                /* of the timer: tells a stale expiry */

    ogs_sbi_client_t *client;       /* of the MB-SMF that holds the subscription */
    char *subscription_uri;         /* the Location of the subscription (NULL until it is created) */
    char *expiry_time;              /* of the subscription, NULL for none */
    bool renewing;                  /* a new subscription is being created because the one held has expired */

    /* what the MB-SMF reported of the context */
    OpenAPI_mbs_session_activity_status_e activity_status;
    char *start_time;
    bool has_any_ue_ind;
    bool any_ue_ind;
    ogs_list_t flow_list;           /* of smf_mbs_cons_flow_t */
    char *service_area_json;        /* the MBS service area (or the list of area sessions) as reported, NULL for none */
    bool has_ll_ssm;
    ogs_ssm_t ll_ssm;               /* the multicast transport address of the MB-UPF over N19mb */
    bool has_c_teid;
    uint32_t c_teid;
    OpenAPI_mbs_security_context_t *security_context;

    bool released;                  /* the MB-SMF said that the session is released: nothing is told to it any more */
    smf_mbs_sess_t *stand_in;       /* the session as the 5GC Individual MBS traffic delivery works on it (mbs-indiv.h), NULL until a PDU session joins */
    bool transport_asked;           /* the MB-SMF was asked for the multicast transport address, which it had not reported */

    ogs_list_t join_list;           /* of smf_mbs_cons_join_t: the PDU sessions that joined */
    ogs_list_t waiter_list;         /* of smf_mbs_cons_waiter_t */
    ogs_list_t parked_list;         /* of smf_mbs_cons_parked_t */
} smf_mbs_ctx_cons_t;

void smf_mbs_ctx_cons_init(void);
void smf_mbs_ctx_cons_final(void);

smf_mbs_ctx_cons_t *smf_mbs_ctx_cons_find_by_id(ogs_pool_id_t id);
smf_mbs_ctx_cons_t *smf_mbs_ctx_cons_find_by_key(const char *key);
smf_mbs_ctx_cons_t *smf_mbs_ctx_cons_find_by_tmgi(const ogs_tmgi_t *tmgi);

/* The context of the multicast MBS session \p tmgi: the one there is, or a new one, for which the MB-SMF is discovered (with \p tai,
 * the TAI where the UE is, when it is not NULL) and the subscription made. NULL if it cannot be made at all. */
smf_mbs_ctx_cons_t *smf_mbs_ctx_cons_get(const ogs_tmgi_t *tmgi, const ogs_5gs_tai_t *tai);

/* A context, as it is when it is created and before anything is sent (what smf_mbs_ctx_cons_get() starts with) */
smf_mbs_ctx_cons_t *smf_mbs_ctx_cons_add(const ogs_tmgi_t *tmgi);
void smf_mbs_ctx_cons_remove(smf_mbs_ctx_cons_t *cons);

/* The context is the subscribed one of a session that is not released */
bool smf_mbs_ctx_cons_is_ready(const smf_mbs_ctx_cons_t *cons);

/* The ContextStatusSubscribe request: the SMF names itself, the MBS session, the events with the Continuous reporting mode and
 * the notification URI. The immediate report is asked for with the events that have one. NULL if it cannot be built. */
ogs_sbi_request_t *smf_mbs_ctx_cons_build_subscribe(smf_mbs_ctx_cons_t *cons);
/* The ContextStatusUnsubscribe request, a DELETE of the subscription (NULL without one) */
ogs_sbi_request_t *smf_mbs_ctx_cons_build_unsubscribe(smf_mbs_ctx_cons_t *cons);

/* The ContextUpdate request of the SMF to the MB-SMF of the context, to start (\p start) or terminate the MBS data reception of the
 * multicast MBS session: the SMF names itself and the MBS session, the action, and the DL F-TEID of the UPF (\p dl_addr, \p dl_teid,
 * with the Interface Type N19mb) when the data comes over N19mb by unicast transport; without \p dl_addr the multicast transport is
 * asked for. NULL if it cannot be built. The request goes to the client of the context. Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.5.1. */
ogs_sbi_request_t *smf_mbs_ctx_cons_build_context_update(smf_mbs_ctx_cons_t *cons, bool start, const ogs_ip_t *dl_addr, uint32_t dl_teid);
/* The answer of the MB-SMF to that request: false when it did not accept it; the multicast source address and the C-TEID of the MB-UPF
 * that a 200 gives are kept in the context (ll_ssm, c_teid). */
bool smf_mbs_ctx_cons_handle_context_update_response(smf_mbs_ctx_cons_t *cons, const ogs_sbi_message_t *message);

/* The ContextUpdate request of this SMF, to start or terminate the MBS data reception of a UPF (\p addr, \p teid: the DL F-TEID of its
 * N19mb tunnel) or, with \p addr NULL, to get the multicast transport address; the sender, or the client of the context when none is
 * set. A test replaces it; the answer is given to smf_mbs_ctx_cons_context_update_answered(). */
typedef bool (*smf_mbs_ctx_cons_update_sender_f)(smf_mbs_ctx_cons_t *cons, ogs_sbi_request_t *request, bool start);
void smf_mbs_ctx_cons_set_update_sender(smf_mbs_ctx_cons_update_sender_f sender);
bool smf_mbs_ctx_cons_send_context_update(smf_mbs_ctx_cons_t *cons, bool start, const ogs_ip_t *addr, uint32_t teid);
/* The answer of the MB-SMF to such a request (\p message: the status and the body); the context is the one that was asked, if it is there */
void smf_mbs_ctx_cons_context_update_answered(ogs_pool_id_t cons_id, ogs_sbi_message_t *message);

/* The stand-in session of the context that the individual delivery works on (NULL while no PDU session has joined), and the contexts */
smf_mbs_sess_t *smf_mbs_ctx_cons_stand_in(const smf_mbs_ctx_cons_t *cons);
/* The contexts of sessions (the ones that hold a subscription), and the same with the contexts of the MBS service areas among them */
smf_mbs_ctx_cons_t *smf_mbs_ctx_cons_first(void);
smf_mbs_ctx_cons_t *smf_mbs_ctx_cons_next(const smf_mbs_ctx_cons_t *cons);
smf_mbs_ctx_cons_t *smf_mbs_ctx_cons_first_any(void);
smf_mbs_ctx_cons_t *smf_mbs_ctx_cons_next_any(const smf_mbs_ctx_cons_t *cons);

/* The context of the MBS service area \p area_session_id of the location dependent session of \p cons (the one that holds the subscription):
 * the one there is (find), or a new one (get); NULL if it cannot be made. */
smf_mbs_ctx_cons_t *smf_mbs_ctx_cons_area_find(const smf_mbs_ctx_cons_t *cons, uint16_t area_session_id);
smf_mbs_ctx_cons_t *smf_mbs_ctx_cons_area_get(smf_mbs_ctx_cons_t *cons, uint16_t area_session_id);
/* The Area Session ID of the area of the session (the service areas \p cons reported, listed by Area Session ID) that the location \p tai
 * and \p cgi (NULL for none) is in; false when the session is not location dependent, the location is none or in no area. */
bool smf_mbs_ctx_cons_area_of_location(const smf_mbs_ctx_cons_t *cons, const ogs_5gs_tai_t *tai, const ogs_nr_cgi_t *cgi,
        uint16_t *area_session_id);
/* The stand-in session that the PDU session \p sess_id joined for the session of \p cons: the one of its area, or the one of the context
 * when the session is not location dependent or the area of the UE was not known; NULL if it has not joined */
smf_mbs_sess_t *smf_mbs_ctx_cons_joined_stand_in(const smf_mbs_ctx_cons_t *cons, ogs_pool_id_t sess_id);
/* The Area Session ID of the area that the PDU session joined; false when it joined no area */
bool smf_mbs_ctx_cons_joined_area(const ogs_tmgi_t *tmgi, ogs_pool_id_t sess_id, uint16_t *area_session_id);
/* The join of the PDU session moves to the area \p area_session_id (the UE moved to it): it leaves the stand-in session that it was in and
 * joins that of the new area, which are given in \p from and \p to. False when it has not joined, or is in that area already. */
bool smf_mbs_ctx_cons_move_joined_ue(smf_mbs_ctx_cons_t *cons, ogs_pool_id_t sess_id, uint16_t area_session_id,
        smf_mbs_sess_t **from, smf_mbs_sess_t **to);
/* The multicast transport address of the context is known, or the MB-SMF is asked for it (once); false while it is not known */
bool smf_mbs_ctx_cons_transport_known(smf_mbs_ctx_cons_t *cons);

/* The answer of the MB-SMF to the ContextStatusSubscribe request: the context becomes the one it reported. */
bool smf_mbs_ctx_cons_handle_subscribe_response(smf_mbs_ctx_cons_t *cons, ogs_sbi_message_t *message);
/* The report of an event of the context (an entry of a ContextStatusNotify request or an immediate report) */
void smf_mbs_ctx_cons_apply_report(smf_mbs_ctx_cons_t *cons, const OpenAPI_context_status_event_report_t *report);
/* A ContextStatusNotify request of the MB-SMF; it is answered on \p stream */
void smf_mbs_ctx_cons_handle_notify(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message);

/* What sends the ContextStatusUnsubscribe request of the SMF (a request with the Location of the subscription as its URI); the
 * client sender of the SBI library when none is set. A test replaces it. */
typedef bool (*smf_mbs_ctx_cons_unsubscribe_sender_f)(ogs_sbi_client_t *client, ogs_sbi_request_t *request);
void smf_mbs_ctx_cons_set_unsubscribe_sender(smf_mbs_ctx_cons_unsubscribe_sender_f sender);

/* How a subscription for the context is put on its way (the discovery of the MB-SMF and the request): replaceable for tests, NULL for the
 * SMF's own. Returns false when no subscription could be started. */
typedef bool (*smf_mbs_ctx_cons_start_f)(smf_mbs_ctx_cons_t *cons);
void smf_mbs_ctx_cons_set_starter(smf_mbs_ctx_cons_start_f starter);
/* The discovery of the MB-SMF of the context at the NRF, to be freed by the caller; NULL if it cannot be built */
ogs_sbi_discovery_option_t *smf_mbs_ctx_cons_discovery_option(smf_mbs_ctx_cons_t *cons);

/* The PDU session \p sess_id joined the session (the UE is authorized by the caller); false if it had joined already */
bool smf_mbs_ctx_cons_add_joined_ue(smf_mbs_ctx_cons_t *cons, ogs_pool_id_t sess_id);
bool smf_mbs_ctx_cons_has_joined_ue(const smf_mbs_ctx_cons_t *cons, ogs_pool_id_t sess_id);
/* The PDU session left. The SMF unsubscribes with its last UE, and the context is forgotten then. */
bool smf_mbs_ctx_cons_remove_joined_ue(smf_mbs_ctx_cons_t *cons, ogs_pool_id_t sess_id);
/* The PDU session goes: it leaves every session it joined */
void smf_mbs_ctx_cons_remove_joined_ue_everywhere(ogs_pool_id_t sess_id);
/* The next context of a multicast MBS session of another MB-SMF that the PDU session joined, after \p prev (NULL: the first); the
 * contexts of the areas of a session are not given. A context that the PDU session leaves may go with it: start again from NULL. */
smf_mbs_ctx_cons_t *smf_mbs_ctx_cons_next_joined_by(ogs_pool_id_t sess_id, const smf_mbs_ctx_cons_t *prev);
/* The number of sessions of other MB-SMFs that the PDU session joined */
unsigned int smf_mbs_ctx_cons_num_joined_by(ogs_pool_id_t sess_id);

/* The PDU session that is being established asks to join the sessions of its join requests: their contexts are got, and the
 * session waits for them (its ACCEPT is not sent before). */
void smf_mbs_ctx_cons_start_for_establishment(smf_sess_t *sess);
/* The PDU session is waiting for a context. The ACCEPT is put off then, and the event SMF_EVT_MBS_CONS_READY comes when none
 * is pending any more. */
bool smf_mbs_ctx_cons_establishment_waits(smf_sess_t *sess);

/* A PDU SESSION MODIFICATION REQUEST (\p nas_message, decoded from the \p len bytes at \p data) that joins a session of which the
 * context is being got is kept: the bytes are copied, and given to the PDU session again, with the stream, when the context is
 * decided. Returns true when it was kept. */
bool smf_mbs_ctx_cons_park_modification(smf_sess_t *sess, const ogs_nas_5gs_message_t *nas_message,
        ogs_pool_id_t stream_id, const uint8_t *data, size_t len);

/* The discovery at the NRF of the xact is over: the NF instance found is this process (it holds no context of the session), or
 * nothing was found. Both return true when the xact belongs to a context, which is then failed and the xact removed. */
bool smf_mbs_ctx_cons_nf_found(ogs_sbi_xact_t *xact, const ogs_sbi_nf_instance_t *nf_instance);
bool smf_mbs_ctx_cons_xact_failed(ogs_sbi_xact_t *xact);

/* The answer of the MB-SMF to a request of the xact of a context (\p xact is NULL when it was removed before the answer came) */
void smf_mbs_ctx_cons_xact_answered(ogs_sbi_xact_t *xact, ogs_sbi_message_t *message);

/* The expiry of the timer of a context (SMF_EVT_MBS_CONS_TIMEOUT) */
void smf_mbs_ctx_cons_timeout(ogs_pool_id_t id, uint32_t serial);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_CTXCONS_H */
