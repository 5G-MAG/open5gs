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

#ifndef SMF_MBS_AOI_H
#define SMF_MBS_AOI_H

#include "context.h"
#include "mbs-ctxcons.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The presence of the UE in one MBS service area, as the AMF reports it for an Area Of Interest (PresenceState, TS 29.571
 * V19.8.0 clause 5.4.3.20) or as the SMF derives it from the User Location Information of the UE */
typedef enum smf_mbs_aoi_presence_e {
    SMF_MBS_AOI_PRESENCE_UNKNOWN = 0,
    SMF_MBS_AOI_PRESENCE_IN_AREA,
    SMF_MBS_AOI_PRESENCE_OUT_OF_AREA,
} smf_mbs_aoi_presence_e;

typedef struct smf_mbs_aoi_area_s {
    uint16_t area_session_id;   /* of the part of the location dependent MBS session; 0 for the area of a local one */
    smf_mbs_aoi_presence_e presence;
    ogs_mbs_service_area_t *service_area;   /* of a session of another MB-SMF, as it reported it (owned here); NULL for a session of this SMF,
                                             * whose parts hold their areas */
} smf_mbs_aoi_area_t;

/* The Area Of Interest of one PDU session for one multicast MBS session (a TMGI): the MBS service areas of the MBS session
 * (the single one of a local MBS session, those of all parts of a location dependent one) with the presence of the UE in each,
 * and the Namf_EventExposure subscription at the AMF that reports it. Held by smf_sess_t.mbs_aoi_list. */
struct smf_mbs_aoi_s {
    ogs_lnode_t lnode;
    uint32_t serial;            /* within the PDU session; the notification correlation ID of the subscription */
    ogs_plmn_id_t plmn_id;      /* the TMGI */
    char *service_id;
    bool location_dependent;    /* the areas are the parts of a location dependent MBS session */
    bool context;               /* the session is one of another MB-SMF, of which the SMF holds the context (mbs-ctxcons.h) */
    char *resource_uri;         /* the subscription at the AMF; NULL until the AMF created it */
    ogs_sbi_client_t *client;   /* of the AMF that holds it */
    bool pending;               /* the Create of the subscription is out */
    bool update_due;            /* the areas changed while the Create was out: the subscription is updated when the AMF has created it */
    bool outside;               /* the UE is outside all the MBS service areas of the MBS session */
    ogs_timer_t *grace_timer;   /* the time since the UE left them, when the SMF removes the UE after a grace period */
    int num_area;
    smf_mbs_aoi_area_t *area;
};

/* What the multicast delivery does about the location of the UE; each function is optional. The SMF itself keeps the presence of the
 * UE in the areas of the MBS session, the join of the UE in the part of the area it is in, and the grace period; the delivery
 * (individual delivery, the removal of the UE with its N1 and N2 messages) is of the procedures that have it. */
typedef struct smf_mbs_aoi_ops_s {
    /* The UE left all MBS service areas of the MBS session (\p outside), or came back to one of them */
    void (*outside_changed)(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess, bool outside);
    /* The UE of a location dependent MBS session moved from the area of the part \p from to that of the part \p to; its join is
     * already moved */
    void (*area_changed)(smf_sess_t *sess, smf_mbs_sess_t *from, smf_mbs_sess_t *to);
    /* The grace period of the UE outside the MBS service areas is over: remove it from the MBS session (clause 7.2.2.3); returns
     * whether the UE is removed, and then the SMF takes it off its context and ends the subscription */
    bool (*remove_ue)(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess);
} smf_mbs_aoi_ops_t;

/* The SMF has the delivery of the UEs do \p ops; NULL for none */
void smf_mbs_aoi_set_ops(const smf_mbs_aoi_ops_t *ops);

/* The state of the SBI transaction of the Create of the subscription of \p aoi, which the answer carries back */
#define SMF_MBS_AOI_STATE_SUBSCRIBE(aoi)    ((int)(((aoi)->serial << 4) | 0x1))

/*
 * Local MBS and location dependent MBS in the SMF: where a UE is, compared with the MBS service area(s) of the multicast MBS
 * session it joins or has joined.
 * Basis: 3GPP TS 23.247 V19.3.0, clauses 6.2.2, 6.2.3, 7.2.4.2 and 7.2.4.3.
 */

/* Whether the MBS session is a local one: it is not location dependent and it has an MBS service area, so it is available within
 * a limited area only. Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.4.3.2. */
bool smf_mbs_sess_is_local(const smf_mbs_sess_t *mbs_sess);

/* Whether the TAI \p tai or the NR cell \p cgi of the UE is in the MBS service area of the MBS session */
bool smf_mbs_sess_covers_location(const smf_mbs_sess_t *mbs_sess, const ogs_5gs_tai_t *tai, const ogs_nr_cgi_t *cgi);

/* Where the UE is against the MBS service area(s) that the MB-SMF reported for a session of which this SMF holds the context */
typedef enum {
    SMF_MBS_CONS_PLACE_ANYWHERE = 0,    /* no area was reported: the session is available everywhere */
    SMF_MBS_CONS_PLACE_INSIDE,          /* the UE is in the area (of a local session) or in one of the areas (of a location dependent one) */
    SMF_MBS_CONS_PLACE_OUTSIDE,         /* the UE is outside the area, or outside all areas */
} smf_mbs_cons_place_e;

/* The place of the UE at \p tai and \p cgi against the area(s) of the context \p cons, by comparing the User Location Information with what the
 * MB-SMF reported. For a UE inside an area of a location dependent session *\p has_area_session_id is set and *\p area_session_id is the Area
 * Session ID of that area; for a local session *\p local_area is a copy of its area (the caller frees it), whatever the place, NULL for any
 * other. Basis: 3GPP TS 23.247 V19.3.0, clauses 7.2.4.2.1 and 7.2.4.3.2. */
smf_mbs_cons_place_e smf_mbs_cons_locate_ue(const smf_mbs_ctx_cons_t *cons, const ogs_5gs_tai_t *tai, const ogs_nr_cgi_t *cgi,
        bool *has_area_session_id, uint16_t *area_session_id, ogs_mbs_service_area_t **local_area);

/* The MBS service area of the multicast MBS session \p mbs_sess changed: the Area Of Interest of each PDU session that joined the session
 * (any part of its TMGI) takes the areas that the session has now, the presence of the UE in them is taken from its location, and the
 * subscription at the AMF is updated with them; a session that has no area any more has no Area Of Interest, one that gets an area has it for
 * the PDU sessions that joined it. Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.6. */
void smf_mbs_aoi_service_area_updated(smf_mbs_sess_t *mbs_sess);

/* The answer of the AMF to the update of the subscription of the Area Of Interest \p serial of the PDU session \p sess_id: the current presence
 * of the UE that it reports is applied, a subscription that it does not have any more is made again.
 * Basis: 3GPP TS 29.518 V19.8.0, clause 5.3.2.2.3. */
void smf_mbs_aoi_update_answered(ogs_pool_id_t sess_id, uint32_t serial, ogs_sbi_message_t *recvmsg);

/* The PDU session \p sess has joined the multicast MBS session \p mbs_sess (an accepted join): the Area Of Interest of the TMGI is
 * recorded, and the SMF subscribes at the AMF to the UE moving in or out of it. A session that is neither local nor location
 * dependent has no Area Of Interest. Basis: 3GPP TS 23.247 V19.3.0, clauses 7.2.4.2.1 and 7.2.4.3.2. */
void smf_mbs_aoi_joined(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess);

/* The same for a PDU session that has joined a multicast MBS session of another MB-SMF, of which the SMF holds the context \p cons: the
 * areas are those that the MB-SMF reported (the MBS service area of a local session, the list of areas of a location dependent one).
 * Basis: 3GPP TS 23.247 V19.3.0, clauses 7.2.4.2.1 and 7.2.4.3.2. */
void smf_mbs_aoi_joined_context(smf_sess_t *sess, smf_mbs_ctx_cons_t *cons);

/* The MBS service area of the multicast MBS session \p mbs_sess (a part of a location dependent one) was updated: the Area Of Interest of each
 * PDU session that joined it is made again from the areas the session has now, and the location of the UE that the SMF holds (sess->nr_tai, the
 * last that the AMF gave, which may be stale) is compared with them. A UE that was inside and is outside now is one that left the areas (the
 * policy smf.mbsOutsideAreaGraceTimer removes it, 0 at once); one that was outside and is inside is back in. Basis: 3GPP TS 23.247 V19.3.0,
 * clause 7.2.6. */
void smf_mbs_aoi_area_updated(smf_mbs_sess_t *mbs_sess);

/* The same for the context of a session of another MB-SMF, whose MBS service area(s) it reported (cons->service_area_json is the new one) */
void smf_mbs_aoi_area_updated_context(smf_mbs_ctx_cons_t *cons);

/* The PDU session has left the multicast MBS session of the TMGI (or is removed from it): the subscription at the AMF ends */
void smf_mbs_aoi_left(smf_sess_t *sess, const ogs_tmgi_t *tmgi);

/* The PDU session is removed: all its subscriptions end */
void smf_mbs_aoi_sess_removed(smf_sess_t *sess);

smf_mbs_aoi_t *smf_mbs_aoi_find(smf_sess_t *sess, const ogs_tmgi_t *tmgi);

/* The EventList of the subscription for the Area Of Interest \p aoi: one AmfEventArea per MBS service area, whose praId is the
 * Area Session ID; NULL when no part of the MBS session has an area to subscribe */
OpenAPI_list_t *smf_mbs_aoi_event_area_list(const smf_mbs_aoi_t *aoi);

/* The SMF is aware of a new location of the UE of \p sess (its User Location Information in an N11 message): the presence of the UE
 * in the areas of every Area Of Interest of the PDU session is derived from it, and acted on as a notification of the AMF is.
 * Basis: 3GPP TS 23.247 V19.3.0, clauses 7.2.4.2.6 and 7.2.4.3.5. */
void smf_mbs_aoi_location_changed(smf_sess_t *sess);

/* The grace period of the Area Of Interest with the serial \p serial of the PDU session \p sess_id has expired (SMF_EVT_MBS_AOI_GRACE) */
void smf_mbs_aoi_grace_expired(ogs_pool_id_t sess_id, uint32_t serial);

/* The answer of the AMF to the Create of the subscription with the state \p state of the transaction; \p sess is NULL when the
 * PDU session is gone, and the subscription the AMF created is then ended */
void smf_mbs_aoi_handle_response(smf_sess_t *sess, int state, ogs_sbi_message_t *recvmsg);

/* An AmfEventNotification POSTed by the AMF to the eventNotifyUri of this SMF */
void smf_mbs_aoi_handle_notify(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_AOI_H */
