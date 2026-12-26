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

#include "sbi-path.h"
#include "namf-handler.h"
#include "mbs-join.h"
#include "mbs-assoc.h"
#include "mbs-individual.h"
#include "mbs-location.h"

/* An MBS service area that the AMF is asked to watch: that of the MBS session, or of one part of a location dependent one */
typedef struct watched_area_s {
    ogs_pool_id_t mbs_sess_id;
    OpenAPI_presence_state_e presence;
} watched_area_t;

/* The location of the UE for one MBS session of the PDU session */
typedef struct smf_mbs_location_s {
    ogs_lnode_t lnode;

    ogs_pool_id_t sess_id;
    ogs_tmgi_t tmgi;

    uint32_t correlation_id;        /* the Notification Correlation ID of the subscription */
    char *resource_uri;             /* NULL without a subscription at the AMF */
    ogs_sbi_client_t *client;
    ogs_timer_t *t_expiry;
    bool expired;

    int num_of_area;
    watched_area_t *area;           /* the reference ID of the event of area[i] is i + 1 */

    ogs_timer_t *t_grace;           /* runs while the UE is out of every area */
    bool grace_over;
} smf_mbs_location_t;

static uint32_t last_correlation_id;

static bool has_area(const smf_mbs_sess_t *mbs_sess)
{
    const ogs_mbs_service_area_t *area = mbs_sess->mbs_service_area;

    return area && ((area->tai_list && !ogs_list_empty(area->tai_list)) ||
            (area->ncgi_tai_list && !ogs_list_empty(area->ncgi_tai_list)));
}

/* The MBS session of the TMGI that the PDU session joined: the part, when it is location dependent */
static smf_mbs_sess_t *joined_session(smf_mbs_location_t *location)
{
    return smf_mbs_sess_find_joined_by_tmgi(&location->tmgi, location->sess_id);
}

/* === The subscription at the AMF ====================================== */

static void watch_areas(smf_mbs_location_t *location, smf_mbs_sess_t *joined)
{
    smf_mbs_sess_t *mbs_sess = NULL;
    int num = 0;

    if (location->area)
        ogs_free(location->area);
    location->area = ogs_calloc(ogs_list_count(&smf_self()->smf_mbs_sess_list), sizeof(*location->area));
    ogs_assert(location->area);

    /* TS 23.247 V19.3.0 clause 7.2.4.2.1: “The SMF supplies all MBS service areas of the location dependent MBS session as Area Of Interest.” */
    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, mbs_sess) {
        if (mbs_sess != joined && (!joined->location_dependent || !mbs_sess->location_dependent || !mbs_sess->tmgi ||
                    mbs_sess->release_triggered || !smf_mbs_sess_same_tmgi(mbs_sess, &location->tmgi)))
            continue;
        if (!has_area(mbs_sess))
            continue;
        location->area[num].mbs_sess_id = mbs_sess->id;
        location->area[num].presence = OpenAPI_presence_state_NULL;
        num++;
    }
    location->num_of_area = num;
}

static void subscribe(smf_sess_t *sess, smf_mbs_location_t *location)
{
    ogs_sbi_discovery_option_t *discovery_option = NULL;

    /* of the AMF that serves the UE, not of the one that an earlier request went to */
    if (sess->sbi.service_name_array[OpenAPI_service_name_namf_evts].nf_instance_id)
        ogs_free(sess->sbi.service_name_array[OpenAPI_service_name_namf_evts].nf_instance_id);
    sess->sbi.service_name_array[OpenAPI_service_name_namf_evts].nf_instance_id = NULL;
    if (sess->amf_nf_id) {
        discovery_option = ogs_sbi_discovery_option_new();
        ogs_assert(discovery_option);
        ogs_sbi_discovery_option_set_target_nf_instance_id(discovery_option, sess->amf_nf_id);
    }

    if (++last_correlation_id == 0 || last_correlation_id > INT32_MAX)
        last_correlation_id = 1;
    location->correlation_id = last_correlation_id;
    if (smf_sbi_discover_and_send(OpenAPI_service_name_namf_evts, discovery_option, smf_mbs_location_build_subscribe, sess, NULL,
                location->correlation_id, location) != OGS_OK) {
        ogs_warn("[%d] Namf_EventExposure_Subscribe not sent: the SMF has the location of the UE that comes with its PDU session",
                sess->psi);
        location->correlation_id = 0;
    }
}

static int unsubscribe_cb(int status, ogs_sbi_response_t *response, void *data)
{
    if (status != OGS_OK) {
        ogs_log_message(status == OGS_DONE ? OGS_LOG_DEBUG : OGS_LOG_WARN, 0,
                "Namf_EventExposure_Unsubscribe without answer [%d]", status);
        return OGS_ERROR;
    }
    ogs_assert(response);
    /* the AMF ends by itself the subscriptions of a UE that it serves no more */
    if (response->status != OGS_SBI_HTTP_STATUS_NO_CONTENT && response->status != OGS_SBI_HTTP_STATUS_NOT_FOUND)
        ogs_warn("Namf_EventExposure_Unsubscribe failed [%d]", response->status);
    ogs_sbi_response_free(response);
    return OGS_OK;
}

/* TS 29.518 V19.8.0 clause 5.3.2.3.1: “The NF Service Consumer shall unsubscribe to the subscription by using HTTP method DELETE with the URI of the individual subscription resource (see clauses 6.2.3.3 and 6.2.3.4) to be deleted.” */
static void send_unsubscribe(ogs_sbi_client_t *client, char *resource_uri)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_DELETE;
    message.h.uri = resource_uri;
    request = ogs_sbi_build_request(&message);
    ogs_assert(request);
    ogs_expect(true == ogs_sbi_send_request_to_client(client, unsubscribe_cb, request, NULL));
    ogs_sbi_request_free(request);
}

static void forget_subscription(smf_mbs_location_t *location)
{
    if (location->resource_uri)
        ogs_free(location->resource_uri);
    location->resource_uri = NULL;
    if (location->client)
        ogs_sbi_client_remove(location->client);
    location->client = NULL;
    if (location->t_expiry)
        ogs_timer_delete(location->t_expiry);
    location->t_expiry = NULL;
    location->expired = false;
    /* a request on its way is of no subscription any more */
    location->correlation_id = 0;
}

static void unsubscribe(smf_mbs_location_t *location)
{
    if (location->resource_uri && location->client)
        send_unsubscribe(location->client, location->resource_uri);
    forget_subscription(location);
}

/* === The MBS sessions of the PDU session ============================== */

static smf_mbs_location_t *location_find(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_location_t *location = NULL;

    ogs_list_for_each(&sess->mbs_location_list, location)
        if (smf_mbs_sess_same_tmgi(mbs_sess, &location->tmgi))
            return location;
    return NULL;
}

static void location_remove(smf_sess_t *sess, smf_mbs_location_t *location)
{
    forget_subscription(location);
    if (location->t_grace)
        ogs_timer_delete(location->t_grace);
    if (location->area)
        ogs_free(location->area);
    ogs_list_remove(&sess->mbs_location_list, &location->lnode);
    ogs_free(location->tmgi.mbs_service_id);
    ogs_free(location);
}

void smf_mbs_location_update(smf_sess_t *sess)
{
    smf_mbs_location_t *location = NULL, *next = NULL;
    smf_mbs_sess_t *mbs_sess = NULL;

    ogs_assert(sess);

    ogs_list_for_each_safe(&sess->mbs_location_list, next, location) {
        mbs_sess = joined_session(location);
        if (!mbs_sess || !has_area(mbs_sess)) {
            unsubscribe(location);
            location_remove(sess, location);
        }
    }

    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, mbs_sess) {
        if (!mbs_sess->tmgi || !has_area(mbs_sess) || !smf_mbs_sess_has_joined_ue(mbs_sess, sess->id) ||
                location_find(sess, mbs_sess))
            continue;

        location = ogs_calloc(1, sizeof(*location));
        ogs_assert(location);
        location->sess_id = sess->id;
        location->tmgi.plmn_id = mbs_sess->tmgi->plmn_id;
        location->tmgi.mbs_service_id = ogs_strdup(mbs_sess->tmgi->mbs_service_id);
        ogs_assert(location->tmgi.mbs_service_id);
        ogs_list_add(&sess->mbs_location_list, &location->lnode);

        /* TS 23.247 V19.3.0 clause 7.2.4.3.2: “If the Join Request from the UE is accepted, the SMF subscribes to the UE mobility event notification from the AMF (e.g. UE moving into or out of Area Of Interest, which is set by MBS service area), by invoking Namf_EventExposure_Subscribe service operation as specified in clause 5.2.2.3.2 of TS 23.502 [6].” */
        watch_areas(location, mbs_sess);
        subscribe(sess, location);
    }
}

void smf_mbs_location_unsubscribe_all(smf_sess_t *sess)
{
    smf_mbs_location_t *location = NULL;

    ogs_assert(sess);

    ogs_list_for_each(&sess->mbs_location_list, location)
        unsubscribe(location);
}

void smf_mbs_location_remove_all(smf_sess_t *sess)
{
    smf_mbs_location_t *location = NULL, *next = NULL;

    ogs_assert(sess);

    ogs_list_for_each_safe(&sess->mbs_location_list, next, location)
        location_remove(sess, location);
}

/* === The timers ======================================================= */

/* A timer is not deleted in its own callback: the event loop does the work */
static void send_timer_event(smf_mbs_location_t *location)
{
    smf_event_t *e = smf_event_new(SMF_EVT_MBS_LOCATION_TIMER);

    e->sess_id = location->sess_id;
    if (ogs_queue_push(ogs_app()->queue, e) != OGS_OK) {
        ogs_error("ogs_queue_push() failed");
        ogs_event_free(e);
    }
}

void smf_mbs_location_timer_expired(ogs_pool_id_t sess_id)
{
    smf_sess_t *sess = smf_sess_find_by_id(sess_id);
    smf_mbs_location_t *location = NULL, *next = NULL;

    /* the PDU session may have ended meanwhile */
    if (!sess)
        return;

    ogs_list_for_each_safe(&sess->mbs_location_list, next, location) {
        if (location->expired) {
            forget_subscription(location);
            subscribe(sess, location);
        }
        if (location->grace_over) {
            smf_mbs_sess_t *mbs_sess = joined_session(location);

            location->grace_over = false;
            /* TS 23.247 V19.3.0 clause 7.2.4.3.3: “Per operator's policy (e.g. when a local configured timer expires since the UE left the whole MBS service area of the MBS session) the SMF may remove the UE from the MBS session as defined in clause 7.2.2.3.” */
            if (mbs_sess)
                smf_mbs_remove_ue_out_of_area(mbs_sess, sess);
        }
    }
}

/* === In or out ======================================================== */

static void grace_period_over(void *data)
{
    smf_mbs_location_t *location = data;

    location->grace_over = true;
    send_timer_event(location);
}

/* The UE is in the area of \p area, NULL for none. Returns whether that is a change. */
static bool ue_is_in(smf_sess_t *sess, smf_mbs_sess_t *joined, smf_mbs_sess_t *area)
{
    smf_mbs_assoc_t *assoc = smf_mbs_assoc_find(sess, joined);
    smf_mbs_location_t *location = location_find(sess, joined);
    bool was_outside;

    if (!assoc)
        assoc = smf_mbs_assoc_set(sess, joined);
    was_outside = assoc->outside;
    assoc->outside = !area;

    if (area && area != joined) {
        /* TS 23.247 V19.3.0 clause 7.2.4.2.3: “The SMF updates the Area Session ID in the locally stored the UE MBS Session Context with the corresponding Area Session ID if the Area Session ID is changed.” */
        ogs_info("[%d] MBS Session[%d]: the UE is in the area of the Area Session ID [%d], no longer in that of [%d]",
                sess->psi, joined->index, area->area_session_id, joined->area_session_id);
        smf_mbs_sess_remove_joined_ue(joined, sess->id);
        smf_mbs_sess_add_joined_ue(area, sess->id);
        smf_mbs_assoc_move(sess, joined, area);
    } else if (was_outside == assoc->outside) {
        return false;
    } else {
        ogs_info("[%d] MBS Session[%d]: the UE is %s its MBS service area", sess->psi, joined->index,
                assoc->outside ? "out of" : "in");
    }

    if (location) {
        location->grace_over = false;
        if (location->t_grace)
            ogs_timer_stop(location->t_grace);
    }
    if (!area && location && smf_self()->mbs_out_of_area_grace_period) {
        if (!location->t_grace)
            location->t_grace = ogs_timer_add(ogs_app()->timer_mgr, grace_period_over, location);
        if (location->t_grace)
            ogs_timer_start(location->t_grace, smf_self()->mbs_out_of_area_grace_period);
        else
            ogs_error("[%d] MBS Session[%d]: no timer for the UE that is out of its MBS service area", sess->psi, joined->index);
    }
    return true;
}

static bool follow_location(smf_sess_t *sess, smf_mbs_sess_t *joined)
{
    smf_mbs_sess_t *area = smf_mbs_sess_serves_location(joined, &sess->nr_tai, &sess->nr_cgi) ? joined : NULL;

    if (!area && joined->location_dependent)
        area = smf_mbs_sess_find_by_tmgi_and_location(joined->tmgi, &sess->nr_tai, &sess->nr_cgi);
    if (area && area->release_triggered)
        area = NULL;
    return ue_is_in(sess, joined, area);
}

bool smf_mbs_location_follow(smf_sess_t *sess)
{
    smf_mbs_sess_t *mbs_sess = NULL;
    bool moved = false, changed = false;

    ogs_assert(sess);

    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, mbs_sess) {
        if (!mbs_sess->tmgi || !has_area(mbs_sess) || !smf_mbs_sess_has_joined_ue(mbs_sess, sess->id))
            continue;
        if (follow_location(sess, mbs_sess)) {
            changed = true;
            moved |= !smf_mbs_sess_has_joined_ue(mbs_sess, sess->id);
        }
    }
    if (moved && sess->up_cnx_state == OpenAPI_up_cnx_state_ACTIVATED)
        sess->mbs_area_session_changed = true;
    return changed;
}

/* The UE went in or out, or to another part, without a procedure of the PDU session that tells the NG-RAN and the UPF */
static void tell_change(smf_sess_t *sess, smf_mbs_location_t *location)
{
    smf_mbs_sess_t *mbs_sess = joined_session(location);
    smf_mbs_assoc_t *assoc = mbs_sess ? smf_mbs_assoc_find(sess, mbs_sess) : NULL;

    /* the end of the handover sends it */
    if (sess->handover.prepared)
        return;
    smf_mbs_send_area_session_changes(sess);
    smf_mbs_individual_update(sess);

    /* [Implementation-defined] Jaime (UPV): a UE without user plane that comes back to the area of an active MBS session gets it,
     * as after a join */
    if (assoc && !assoc->outside && assoc->active && sess->up_cnx_state == OpenAPI_up_cnx_state_DEACTIVATED)
        smf_namf_comm_activate_user_plane(sess);
}

/* What the AMF says of each area. One that it does not know leaves the UE where it was. */
static void apply_presence(smf_sess_t *sess, smf_mbs_location_t *location)
{
    smf_mbs_sess_t *joined = joined_session(location), *area = NULL;
    int i, num_of_out = 0;

    if (!joined)
        return;
    for (i = 0; i < location->num_of_area; i++) {
        smf_mbs_sess_t *mbs_sess = smf_mbs_sess_find_by_id(location->area[i].mbs_sess_id);

        if (location->area[i].presence == OpenAPI_presence_state_OUT_OF_AREA || !mbs_sess || mbs_sess->release_triggered)
            num_of_out++;
        else if (location->area[i].presence == OpenAPI_presence_state_IN_AREA && (!area || mbs_sess == joined))
            area = mbs_sess;
    }
    if (!area && num_of_out < location->num_of_area)
        return;
    if (ue_is_in(sess, joined, area)) {
        if (area && area != joined && sess->up_cnx_state == OpenAPI_up_cnx_state_ACTIVATED)
            sess->mbs_area_session_changed = true;
        tell_change(sess, location);
    }
}

/* Without the AMF, the last location of the UE that the SMF has */
static void apply_last_location(smf_sess_t *sess, smf_mbs_location_t *location)
{
    smf_mbs_sess_t *joined = joined_session(location);

    if (!joined || !follow_location(sess, joined))
        return;
    if (joined_session(location) != joined && sess->up_cnx_state == OpenAPI_up_cnx_state_ACTIVATED)
        sess->mbs_area_session_changed = true;
    tell_change(sess, location);
}

static void area_changed(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_sess_t *joined = smf_mbs_sess_find_joined_by_tmgi(mbs_sess->tmgi, sess->id);
    smf_mbs_location_t *location = NULL;

    if (!joined)
        return;
    location = location_find(sess, joined);
    if (!has_area(joined)) {
        /* the MBS session is everywhere now */
        bool changed = ue_is_in(sess, joined, joined);

        smf_mbs_location_update(sess);
        if (changed && !sess->handover.prepared)
            smf_mbs_individual_update(sess);
    } else if (!location) {
        smf_mbs_location_update(sess);
    } else {
        /* TS 23.247 V19.3.0 clause 7.2.6: “For an MBS Service Area update, if the SMF previously subscribed at the AMF to notifications about the UE moving in or out of a subscribed "Area Of Interest", the SMF updates the subscription with the new MBS Service Area as area of interest.” The immediate report of the new subscription says where the UE is now. */
        unsubscribe(location);
        watch_areas(location, joined);
        subscribe(sess, location);
    }
}

void smf_mbs_location_area_changed(smf_mbs_sess_t *mbs_sess)
{
    smf_ue_t *smf_ue = NULL;
    smf_sess_t *sess = NULL;

    ogs_assert(mbs_sess);

    if (!mbs_sess->tmgi)
        return;
    ogs_list_for_each(&smf_self()->smf_ue_list, smf_ue)
        ogs_list_for_each(&smf_ue->sess_list, sess)
            area_changed(sess, mbs_sess);
}

/* === Namf_EventExposure =============================================== */

static OpenAPI_list_t *tai_list_of(const ogs_mbs_service_area_t *area)
{
    OpenAPI_list_t *list = NULL;
    ogs_tai_t *tai = NULL;

    if (!area->tai_list || ogs_list_empty(area->tai_list))
        return NULL;
    list = OpenAPI_list_create();
    ogs_assert(list);
    ogs_list_for_each(area->tai_list, tai)
        OpenAPI_list_add(list, OpenAPI_tai_create(
                    OpenAPI_plmn_id_create(ogs_plmn_id_mcc_string(&tai->plmn_id), ogs_plmn_id_mnc_string(&tai->plmn_id)),
                    tai->tac ? ogs_strdup(tai->tac) : NULL, tai->nid ? ogs_strdup(tai->nid) : NULL));
    return list;
}

static OpenAPI_list_t *ncgi_list_of(const ogs_mbs_service_area_t *area)
{
    OpenAPI_list_t *list = NULL;
    ogs_ncgi_tai_t *ncgi_tai = NULL;

    if (!area->ncgi_tai_list || ogs_list_empty(area->ncgi_tai_list))
        return NULL;
    list = OpenAPI_list_create();
    ogs_assert(list);
    ogs_list_for_each(area->ncgi_tai_list, ncgi_tai) {
        ogs_ncgi_t *ncgi = NULL;

        ogs_list_for_each(&ncgi_tai->cell_list, ncgi)
            OpenAPI_list_add(list, OpenAPI_ncgi_create(
                        OpenAPI_plmn_id_create(ogs_plmn_id_mcc_string(&ncgi->plmn_id), ogs_plmn_id_mnc_string(&ncgi->plmn_id)),
                        ncgi->nr_cell_id ? ogs_strdup(ncgi->nr_cell_id) : NULL, ncgi->nid ? ogs_strdup(ncgi->nid) : NULL));
    }
    return list;
}

/* TS 29.518 V19.8.0 clause 5.3.2.2.2: “The NF Service Consumer shall request to create a new subscription by using HTTP method POST with the URI of the subscriptions collection or the URI of the AMF Set level bulk subscription collection, see clauses 6.2.3.2 and 6.2.3.4.” */
ogs_sbi_request_t *smf_mbs_location_build_subscribe(smf_sess_t *sess, void *data)
{
    smf_mbs_location_t *location = data;
    smf_ue_t *smf_ue = NULL;
    ogs_sbi_message_t message;
    ogs_sbi_header_t header;
    ogs_sbi_request_t *request = NULL;
    OpenAPI_amf_create_event_subscription_t *AmfCreateEventSubscription = NULL;
    OpenAPI_amf_event_subscription_t *subscription = NULL;
    int i;

    ogs_assert(sess);
    ogs_assert(location);
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);
    ogs_assert(smf_ue->supi);

    AmfCreateEventSubscription = ogs_calloc(1, sizeof(*AmfCreateEventSubscription));
    ogs_assert(AmfCreateEventSubscription);
    subscription = ogs_calloc(1, sizeof(*subscription));
    ogs_assert(subscription);
    AmfCreateEventSubscription->subscription = subscription;

    subscription->event_list = OpenAPI_list_create();
    ogs_assert(subscription->event_list);
    /* one event for each area, as table 6.2.6.2.3-1 has it: “More than one instance of AmfEventArea IE shall be used only when the AmfEventArea is provided during event subscription for Presence Reporting Area subscription.” */
    for (i = 0; i < location->num_of_area; i++) {
        smf_mbs_sess_t *mbs_sess = smf_mbs_sess_find_by_id(location->area[i].mbs_sess_id);
        OpenAPI_amf_event_t *event = NULL;

        ogs_assert(mbs_sess);
        event = ogs_calloc(1, sizeof(*event));
        ogs_assert(event);
        event->type = OpenAPI_amf_event_type_PRESENCE_IN_AOI_REPORT;
        event->is_immediate_flag = true;
        event->immediate_flag = true;
        event->is_ref_id = true;
        event->ref_id = i + 1;
        event->area_list = OpenAPI_list_create();
        ogs_assert(event->area_list);
        OpenAPI_list_add(event->area_list, OpenAPI_amf_event_area_create(
                    OpenAPI_presence_info_create(NULL, NULL, OpenAPI_presence_state_NULL,
                        tai_list_of(mbs_sess->mbs_service_area), NULL, ncgi_list_of(mbs_sess->mbs_service_area), NULL, NULL),
                    NULL, NULL, NULL, NULL));
        OpenAPI_list_add(subscription->event_list, event);
    }

    memset(&header, 0, sizeof(header));
    header.service.name = OpenAPI_service_name_ToString(OpenAPI_service_name_namf_evts);
    header.api.version = (char *)OGS_SBI_API_V1;
    header.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_AMF_EVENT_NOTIFY;
    ogs_assert(ogs_sbi_server_first());
    subscription->event_notify_uri = ogs_sbi_server_uri(ogs_sbi_server_first(), &header);
    ogs_assert(subscription->event_notify_uri);
    subscription->notify_correlation_id = ogs_msprintf("%u", location->correlation_id);
    ogs_assert(subscription->notify_correlation_id);
    ogs_assert(NF_INSTANCE_ID(ogs_sbi_self()->nf_instance));
    subscription->nf_id = ogs_strdup(NF_INSTANCE_ID(ogs_sbi_self()->nf_instance));
    ogs_assert(subscription->nf_id);
    subscription->supi = ogs_strdup(smf_ue->supi);
    ogs_assert(subscription->supi);
    subscription->options = ogs_calloc(1, sizeof(*subscription->options));
    ogs_assert(subscription->options);
    subscription->options->trigger = OpenAPI_amf_event_trigger_CONTINUOUS;
    /* TS 29.518 V19.8.0 table 6.2.6.2.6-1: “This IE shall be present if the trigger is set to "CONTINUOUS" while "expiry" attribute is not present.”
     * [Implementation-defined] Jaime (UPV): so many that the subscription ends with the unsubscription, or at the expiry time that
     * the AMF gives */
    subscription->options->is_max_reports = true;
    subscription->options->max_reports = INT32_MAX;

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.h.service.name = OpenAPI_service_name_ToString(OpenAPI_service_name_namf_evts);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_SUBSCRIPTIONS;
    message.AmfCreateEventSubscription = AmfCreateEventSubscription;
    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

    OpenAPI_amf_create_event_subscription_free(AmfCreateEventSubscription);
    return request;
}

static ogs_sbi_client_t *client_of(char *uri)
{
    OpenAPI_uri_scheme_e scheme = OpenAPI_uri_scheme_NULL;
    char *fqdn = NULL;
    uint16_t fqdn_port = 0;
    ogs_sockaddr_t *addr = NULL, *addr6 = NULL;
    ogs_sbi_client_t *client = NULL;

    if (!ogs_sbi_getaddr_from_uri(&scheme, &fqdn, &fqdn_port, &addr, &addr6, uri))
        return NULL;
    if (scheme != OpenAPI_uri_scheme_NULL) {
        client = ogs_sbi_client_find(scheme, fqdn, fqdn_port, addr, addr6);
        if (!client)
            client = ogs_sbi_client_add(scheme, fqdn, fqdn_port, addr, addr6);
    }
    ogs_free(fqdn);
    ogs_freeaddrinfo(addr);
    ogs_freeaddrinfo(addr6);
    return client;
}

static bool take_resource(smf_mbs_location_t *location, char *uri)
{
    ogs_sbi_client_t *client = client_of(uri);

    if (!client) {
        ogs_error("Namf_EventExposure: the subscription has an unusable URI [%s]", uri);
        return false;
    }
    if (location->resource_uri)
        ogs_free(location->resource_uri);
    location->resource_uri = ogs_strdup(uri);
    ogs_assert(location->resource_uri);
    OGS_SBI_SETUP_CLIENT(location, client);
    return true;
}

/* Returns whether the report says something of the areas */
static bool take_report(smf_mbs_location_t *location, OpenAPI_amf_event_report_t *report)
{
    int i = report->is_ref_id ? report->ref_id - 1 : 0;
    OpenAPI_lnode_t *node = NULL;
    bool found = false;

    if (report->type == OpenAPI_amf_event_type_SUBSCRIPTION_ID_CHANGE) {
        if (report->subscription_id)
            take_resource(location, report->subscription_id);
        return false;
    }
    if (report->type != OpenAPI_amf_event_type_PRESENCE_IN_AOI_REPORT)
        return false;
    if ((!report->is_ref_id && location->num_of_area != 1) || i < 0 || i >= location->num_of_area) {
        ogs_error("Namf_EventExposure: a report of no area of the subscription [%d]", report->is_ref_id ? report->ref_id : 0);
        return false;
    }
    OpenAPI_list_for_each(report->area_list, node) {
        OpenAPI_amf_event_area_t *area = node->data;

        if (area && area->presence_info && area->presence_info->presence_state != OpenAPI_presence_state_NULL) {
            location->area[i].presence = area->presence_info->presence_state;
            found = true;
        }
    }
    return found;
}

static void subscription_expired(void *data)
{
    smf_mbs_location_t *location = data;

    location->expired = true;
    send_timer_event(location);
}

/* TS 29.518 V19.8.0 clause 5.3.2.2.2: the expiry time that the AMF sets, after which the subscription is not valid */
static void watch_expiry(smf_mbs_location_t *location, OpenAPI_amf_created_event_subscription_t *created)
{
    OpenAPI_amf_event_mode_t *options = created->subscription ? created->subscription->options : NULL;
    ogs_time_t expiry = 0;

    if (!options || !options->expiry || !ogs_sbi_time_from_string(&expiry, options->expiry))
        return;
    /* one that is over leaves the SMF without subscription, and is not asked for again */
    if (expiry <= ogs_time_now()) {
        ogs_warn("Namf_EventExposure: the AMF gave a subscription that is over");
        forget_subscription(location);
        return;
    }
    location->t_expiry = ogs_timer_add(ogs_app()->timer_mgr, subscription_expired, location);
    if (location->t_expiry)
        ogs_timer_start(location->t_expiry, expiry - ogs_time_now());
    else
        ogs_error("Namf_EventExposure: no timer for the expiry of the subscription");
}

static smf_mbs_location_t *location_find_by_correlation_id(smf_sess_t *sess, uint32_t correlation_id)
{
    smf_mbs_location_t *location = NULL;

    if (correlation_id)
        ogs_list_for_each(&sess->mbs_location_list, location)
            if (location->correlation_id == correlation_id)
                return location;
    return NULL;
}

void smf_mbs_location_subscribe_answered(smf_sess_t *sess, uint32_t correlation_id, ogs_sbi_message_t *recvmsg)
{
    smf_mbs_location_t *location = sess ? location_find_by_correlation_id(sess, correlation_id) : NULL;
    OpenAPI_amf_created_event_subscription_t *created = recvmsg ? recvmsg->AmfCreatedEventSubscription : NULL;
    OpenAPI_lnode_t *node = NULL;
    bool reported = false;

    if (!recvmsg || recvmsg->res_status != OGS_SBI_HTTP_STATUS_CREATED || !recvmsg->http.location) {
        /* [Implementation-defined] Jaime (UPV): without the subscription the UE stays joined, and the SMF follows the location that
         * comes with the handover, the user plane activation and the return of the UE */
        ogs_warn("Namf_EventExposure_Subscribe failed [%d]", recvmsg ? recvmsg->res_status : 0);
        if (location) {
            location->correlation_id = 0;
            apply_last_location(sess, location);
        }
        return;
    }
    if (!location) {
        /* the PDU session left the MBS session, or its area changed, while the request was on its way */
        ogs_sbi_client_t *client = client_of(recvmsg->http.location);

        if (client)
            send_unsubscribe(client, recvmsg->http.location);
        return;
    }
    if (!take_resource(location, recvmsg->http.location) || !created)
        return;
    watch_expiry(location, created);
    OpenAPI_list_for_each(created->report_list, node)
        if (node->data)
            reported |= take_report(location, node->data);
    if (reported)
        apply_presence(sess, location);
}

static smf_mbs_location_t *notified_location(const char *correlation_id, smf_sess_t **sess)
{
    smf_ue_t *smf_ue = NULL;
    char *end = NULL;
    unsigned long id = 0;

    if (correlation_id)
        id = strtoul(correlation_id, &end, 10);
    if (!id || *end || id > INT32_MAX)
        return NULL;
    ogs_list_for_each(&smf_self()->smf_ue_list, smf_ue)
        ogs_list_for_each(&smf_ue->sess_list, *sess) {
            smf_mbs_location_t *location = location_find_by_correlation_id(*sess, id);

            if (location)
                return location;
        }
    return NULL;
}

void smf_mbs_location_handle_notify(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    OpenAPI_amf_event_notification_t *AmfEventNotification = NULL;
    OpenAPI_lnode_t *node = NULL;
    smf_mbs_location_t *location = NULL;
    smf_sess_t *sess = NULL;
    bool reported = false;

    ogs_assert(stream);
    ogs_assert(recvmsg);

    AmfEventNotification = recvmsg->AmfEventNotification;
    if (!AmfEventNotification) {
        ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg,
                    "No AmfEventNotification", NULL, NULL));
        return;
    }
    location = notified_location(AmfEventNotification->notify_correlation_id, &sess);
    if (!location) {
        /* TS 29.518 V19.8.0 clause 5.3.2.4.1: with “404 Not Found” the AMF ends the subscription */
        ogs_warn("Namf_EventExposure_Notify of no subscription [%s]", AmfEventNotification->notify_correlation_id ?
                AmfEventNotification->notify_correlation_id : "");
        ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, recvmsg,
                    "No subscription", AmfEventNotification->notify_correlation_id, NULL));
        return;
    }

    OpenAPI_list_for_each(AmfEventNotification->report_list, node)
        if (node->data)
            reported |= take_report(location, node->data);
    ogs_assert(true == ogs_sbi_send_http_status_no_content(stream));
    if (reported)
        apply_presence(sess, location);
}
