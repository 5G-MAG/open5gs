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

#include "mbs-aoi.h"
#include "sbi-path.h"
#include "mbs-join.h"
#include "mbs-update.h"
#include "event.h"

bool smf_mbs_sess_is_local(const smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    return !mbs_sess->location_dependent && mbs_sess->mbs_service_area &&
        !smf_mbs_service_area_is_empty(mbs_sess->mbs_service_area);
}

bool smf_mbs_sess_covers_location(const smf_mbs_sess_t *mbs_sess, const ogs_5gs_tai_t *tai, const ogs_nr_cgi_t *cgi)
{
    ogs_assert(mbs_sess);
    ogs_assert(tai);
    ogs_assert(cgi);

    return smf_mbs_service_area_covers(mbs_sess->mbs_service_area, tai, cgi);
}

static bool aoi_tmgi_is(const smf_mbs_aoi_t *aoi, const ogs_tmgi_t *tmgi)
{
    return tmgi && tmgi->mbs_service_id && aoi->service_id && strcasecmp(aoi->service_id, tmgi->mbs_service_id) == 0 &&
        ogs_plmn_id_mcc(&aoi->plmn_id) == ogs_plmn_id_mcc(&tmgi->plmn_id) &&
        ogs_plmn_id_mnc(&aoi->plmn_id) == ogs_plmn_id_mnc(&tmgi->plmn_id) &&
        ogs_plmn_id_mnc_len(&aoi->plmn_id) == ogs_plmn_id_mnc_len(&tmgi->plmn_id);
}

static bool part_has_tmgi(const smf_mbs_sess_t *mbs_sess, const smf_mbs_aoi_t *aoi)
{
    return mbs_sess->tmgi && aoi_tmgi_is(aoi, mbs_sess->tmgi);
}

smf_mbs_aoi_t *smf_mbs_aoi_find(smf_sess_t *sess, const ogs_tmgi_t *tmgi)
{
    smf_mbs_aoi_t *aoi = NULL;

    ogs_assert(sess);

    ogs_list_for_each(&sess->mbs_aoi_list, aoi) {
        if (aoi_tmgi_is(aoi, tmgi))
            return aoi;
    }

    return NULL;
}

static smf_mbs_aoi_t *aoi_find_by_serial(smf_sess_t *sess, uint32_t serial)
{
    smf_mbs_aoi_t *aoi = NULL;

    ogs_list_for_each(&sess->mbs_aoi_list, aoi) {
        if (aoi->serial == serial)
            return aoi;
    }

    return NULL;
}

/* The MBS session that holds the MBS service area number \p index of the Area Of Interest */
static smf_mbs_sess_t *aoi_part(const smf_mbs_aoi_t *aoi, int index)
{
    smf_mbs_sess_t *mbs_sess = NULL;

    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, mbs_sess) {
        if (!part_has_tmgi(mbs_sess, aoi))
            continue;
        if (aoi->location_dependent ? (mbs_sess->location_dependent && mbs_sess->area_session_id == aoi->area[index].area_session_id) :
                !mbs_sess->location_dependent)
            return mbs_sess;
    }

    return NULL;
}

/* The MBS service area number \p index of the Area Of Interest: the one that the MB-SMF reported, for a session of another MB-SMF, or that of
 * the part of the session of this SMF; NULL for none */
static const ogs_mbs_service_area_t *aoi_area_of(const smf_mbs_aoi_t *aoi, int index)
{
    smf_mbs_sess_t *part = NULL;

    if (aoi->context)
        return aoi->area[index].service_area;
    part = aoi_part(aoi, index);
    return part ? part->mbs_service_area : NULL;
}

static bool part_has_area(const smf_mbs_sess_t *mbs_sess)
{
    return mbs_sess->mbs_service_area && !smf_mbs_service_area_is_empty(mbs_sess->mbs_service_area);
}

/* The areas of the MBS session of the TMGI: the one of a local MBS session, or those of all parts of a location dependent one */
static int aoi_areas_collect(smf_mbs_aoi_t *aoi)
{
    smf_mbs_sess_t *mbs_sess = NULL;
    int count = 0;

    if (!aoi->location_dependent) {
        aoi->area = ogs_calloc(1, sizeof(*aoi->area));
        ogs_assert(aoi->area);
        aoi->num_area = 1;
        return 1;
    }

    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, mbs_sess) {
        if (mbs_sess->location_dependent && part_has_tmgi(mbs_sess, aoi) && part_has_area(mbs_sess))
            count++;
    }
    if (!count)
        return 0;

    aoi->area = ogs_calloc(count, sizeof(*aoi->area));
    ogs_assert(aoi->area);
    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, mbs_sess) {
        if (mbs_sess->location_dependent && part_has_tmgi(mbs_sess, aoi) && part_has_area(mbs_sess)) {
            aoi->area[aoi->num_area].area_session_id = mbs_sess->area_session_id;
            aoi->num_area++;
        }
    }
    return aoi->num_area;
}

static const smf_mbs_aoi_ops_t *aoi_ops;

void smf_mbs_aoi_set_ops(const smf_mbs_aoi_ops_t *ops)
{
    aoi_ops = ops;
}

static void aoi_free(smf_mbs_aoi_t *aoi)
{
    if (aoi->grace_timer)
        ogs_timer_delete(aoi->grace_timer);
    if (aoi->service_id)
        ogs_free(aoi->service_id);
    if (aoi->resource_uri)
        ogs_free(aoi->resource_uri);
    if (aoi->area) {
        int i;

        for (i = 0; i < aoi->num_area; i++)
            if (aoi->area[i].service_area)
                ogs_mbs_service_area_free(aoi->area[i].service_area);
        ogs_free(aoi->area);
    }
    ogs_free(aoi);
}

/* The Area Of Interest of an MBS service area: its TAIs and its NR cells; NULL for an area that has neither */
static OpenAPI_presence_info_t *presence_info_of_area(const ogs_mbs_service_area_t *area, uint16_t area_session_id)
{
    OpenAPI_presence_info_t *info = NULL;
    ogs_tai_t *tai = NULL;
    ogs_ncgi_tai_t *ncgi_tai = NULL;
    ogs_ncgi_t *ncgi = NULL;

    info = ogs_calloc(1, sizeof(*info));
    ogs_assert(info);
    /* the Area Session ID names the area in the report of the AMF */
    info->pra_id = ogs_msprintf("%u", (unsigned)area_session_id);
    ogs_assert(info->pra_id);

    if (area->tai_list) {
        ogs_list_for_each(area->tai_list, tai) {
            if (!tai->tac)
                continue;
            if (!info->tracking_area_list)
                info->tracking_area_list = OpenAPI_list_create();
            OpenAPI_list_add(info->tracking_area_list,
                    OpenAPI_tai_create(OpenAPI_plmn_id_create(ogs_plmn_id_mcc_string(&tai->plmn_id),
                            ogs_plmn_id_mnc_string(&tai->plmn_id)), ogs_strdup(tai->tac), tai->nid ? ogs_strdup(tai->nid) : NULL));
        }
    }
    if (area->ncgi_tai_list) {
        ogs_list_for_each(area->ncgi_tai_list, ncgi_tai) {
            ogs_list_for_each(&ncgi_tai->cell_list, ncgi) {
                if (!ncgi->nr_cell_id)
                    continue;
                if (!info->ncgi_list)
                    info->ncgi_list = OpenAPI_list_create();
                OpenAPI_list_add(info->ncgi_list,
                        OpenAPI_ncgi_create(OpenAPI_plmn_id_create(ogs_plmn_id_mcc_string(&ncgi->plmn_id),
                                ogs_plmn_id_mnc_string(&ncgi->plmn_id)), ogs_strdup(ncgi->nr_cell_id),
                                ncgi->nid ? ogs_strdup(ncgi->nid) : NULL));
            }
        }
    }

    if (!info->tracking_area_list && !info->ncgi_list) {
        OpenAPI_presence_info_free(info);
        return NULL;
    }

    return info;
}

OpenAPI_list_t *smf_mbs_aoi_event_area_list(const smf_mbs_aoi_t *aoi)
{
    OpenAPI_list_t *list = NULL;
    int i;

    ogs_assert(aoi);

    list = OpenAPI_list_create();
    ogs_assert(list);

    for (i = 0; i < aoi->num_area; i++) {
        const ogs_mbs_service_area_t *area = aoi_area_of(aoi, i);
        OpenAPI_presence_info_t *info = NULL;
        OpenAPI_amf_event_area_t *event_area = NULL;

        if (!area)
            continue;
        info = presence_info_of_area(area, aoi->area[i].area_session_id);
        if (!info)
            continue;
        event_area = ogs_calloc(1, sizeof(*event_area));
        ogs_assert(event_area);
        event_area->presence_info = info;
        OpenAPI_list_add(list, event_area);
    }

    if (!list->count) {
        OpenAPI_list_free(list);
        return NULL;
    }

    return list;
}

/* The client of the AMF that holds the subscription at \p uri */
static ogs_sbi_client_t *client_of_uri(const char *uri)
{
    OpenAPI_uri_scheme_e scheme = OpenAPI_uri_scheme_NULL;
    char *fqdn = NULL;
    uint16_t fqdn_port = 0;
    ogs_sockaddr_t *addr = NULL, *addr6 = NULL;
    ogs_sbi_client_t *client = NULL;

    if (!uri || !*uri)
        return NULL;
    if (ogs_sbi_getaddr_from_uri(&scheme, &fqdn, &fqdn_port, &addr, &addr6, (char *)uri) == true &&
            scheme != OpenAPI_uri_scheme_NULL && (addr || addr6 || fqdn)) {
        client = ogs_sbi_client_find(scheme, fqdn, fqdn_port, addr, addr6);
        if (!client)
            client = ogs_sbi_client_add(scheme, fqdn, fqdn_port, addr, addr6);
    }
    ogs_free(fqdn);
    ogs_freeaddrinfo(addr);
    ogs_freeaddrinfo(addr6);

    return client;
}

/* The subscription at \p uri ends */
static void aoi_unsubscribe_uri(const char *uri)
{
    ogs_sbi_client_t *client = client_of_uri(uri);

    if (!client) {
        ogs_error("Area Of Interest subscription [%s]: no client of the AMF, not removed", uri ? uri : "");
        return;
    }
    if (!smf_sbi_send_amf_event_unsubscribe(client, uri))
        ogs_error("Area Of Interest subscription [%s]: the removal could not be sent", uri);
}

static void aoi_update_from_location(smf_sess_t *sess, smf_mbs_aoi_t *aoi);

static void aoi_remove(smf_sess_t *sess, smf_mbs_aoi_t *aoi)
{
    ogs_list_remove(&sess->mbs_aoi_list, &aoi->lnode);

    /* A subscription whose Create is still out is ended when the answer comes: nothing is left to hold it. */
    if (aoi->resource_uri) {
        if (aoi->client)
            smf_sbi_send_amf_event_unsubscribe(aoi->client, aoi->resource_uri);
        else
            aoi_unsubscribe_uri(aoi->resource_uri);
    }

    aoi_free(aoi);
}

/* The Area Of Interest is held by the PDU session, the presence of the UE in its areas follows the location the SMF holds, and the
 * subscription at the AMF is asked for; \p mbs_index names the session in the log */
static void aoi_start(smf_sess_t *sess, smf_mbs_aoi_t *aoi, int mbs_index)
{
    smf_ue_t *smf_ue = smf_ue_find_by_id(sess->smf_ue_id);

    ogs_assert(smf_ue);

    ogs_list_add(&sess->mbs_aoi_list, &aoi->lnode);
    aoi_update_from_location(sess, aoi);

    aoi->pending = true;
    if (!smf_sbi_send_amf_event_subscribe(sess, aoi)) {
        aoi->pending = false;
        ogs_warn("[%s:%d] MBS Session[%d]: the Area Of Interest could not be subscribed at the AMF", smf_ue->supi ? smf_ue->supi : "",
                sess->psi, mbs_index);
    }
}

void smf_mbs_aoi_joined(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_aoi_t *aoi = NULL;

    ogs_assert(sess);
    ogs_assert(mbs_sess);

    /* a session available everywhere has no Area Of Interest */
    if (!mbs_sess->tmgi || (!mbs_sess->location_dependent && !smf_mbs_sess_is_local(mbs_sess)))
        return;
    if (smf_mbs_aoi_find(sess, mbs_sess->tmgi))
        return;

    aoi = ogs_calloc(1, sizeof(*aoi));
    ogs_assert(aoi);
    aoi->serial = ++sess->mbs_aoi_serial;
    aoi->plmn_id = mbs_sess->tmgi->plmn_id;
    aoi->service_id = ogs_strdup(mbs_sess->tmgi->mbs_service_id);
    ogs_assert(aoi->service_id);
    aoi->location_dependent = mbs_sess->location_dependent;
    if (!aoi_areas_collect(aoi)) {
        aoi_free(aoi);
        return;
    }
    aoi_start(sess, aoi, mbs_sess->index);
}

/* The MBS service area as the MB-SMF reported it (an item of the list of areas of a location dependent session, or the area of a local one)
 * is added to the areas of \p aoi, when it names a part of the network */
static bool aoi_context_area_add(smf_mbs_aoi_t *aoi, int area_session_id, OpenAPI_mbs_service_area_t *api_area)
{
    ogs_mbs_service_area_t *area = NULL;

    if (!api_area || !smf_mbs_service_area_from_openapi(api_area, &area) || !area)
        return false;
    if (smf_mbs_service_area_is_empty(area)) {
        ogs_mbs_service_area_free(area);
        return false;
    }
    aoi->area[aoi->num_area].area_session_id = (uint16_t)area_session_id;
    aoi->area[aoi->num_area].service_area = area;
    aoi->num_area++;
    return true;
}

smf_mbs_cons_place_e smf_mbs_cons_locate_ue(const smf_mbs_ctx_cons_t *cons, const ogs_5gs_tai_t *tai, const ogs_nr_cgi_t *cgi,
        bool *has_area_session_id, uint16_t *area_session_id, ogs_mbs_service_area_t **local_area)
{
    smf_mbs_cons_place_e place = SMF_MBS_CONS_PLACE_ANYWHERE;
    cJSON *json = NULL, *item = NULL;

    ogs_assert(cons);
    ogs_assert(tai);
    ogs_assert(cgi);
    ogs_assert(has_area_session_id);
    ogs_assert(area_session_id);
    ogs_assert(local_area);

    *local_area = NULL;
    if (!cons->service_area_json)
        return place;
    json = cJSON_Parse(cons->service_area_json);
    if (!json)
        return place;

    if (cJSON_IsArray(json)) {
        /* a location dependent session: the UE is inside when it is in one of the areas of the list */
        cJSON_ArrayForEach(item, json) {
            OpenAPI_mbs_service_area_info_t *info = OpenAPI_mbs_service_area_info_parseFromJSON(item);
            ogs_mbs_service_area_t *area = NULL;

            if (info && info->mbs_service_area && smf_mbs_service_area_from_openapi(info->mbs_service_area, &area) && area &&
                    !smf_mbs_service_area_is_empty(area)) {
                if (place == SMF_MBS_CONS_PLACE_ANYWHERE)
                    place = SMF_MBS_CONS_PLACE_OUTSIDE;
                if (place != SMF_MBS_CONS_PLACE_INSIDE && smf_mbs_service_area_covers(area, tai, cgi)) {
                    place = SMF_MBS_CONS_PLACE_INSIDE;
                    *has_area_session_id = true;
                    *area_session_id = (uint16_t)info->area_session_id;
                }
            }
            if (area)
                ogs_mbs_service_area_free(area);
            if (info)
                OpenAPI_mbs_service_area_info_free(info);
        }
    } else {
        OpenAPI_mbs_service_area_t *api_area = OpenAPI_mbs_service_area_parseFromJSON(json);
        ogs_mbs_service_area_t *area = NULL;

        if (api_area && smf_mbs_service_area_from_openapi(api_area, &area) && area && !smf_mbs_service_area_is_empty(area)) {
            place = smf_mbs_service_area_covers(area, tai, cgi) ? SMF_MBS_CONS_PLACE_INSIDE : SMF_MBS_CONS_PLACE_OUTSIDE;
            *local_area = area;
            area = NULL;
        }
        if (area)
            ogs_mbs_service_area_free(area);
        if (api_area)
            OpenAPI_mbs_service_area_free(api_area);
    }
    cJSON_Delete(json);

    return place;
}

void smf_mbs_aoi_joined_context(smf_sess_t *sess, smf_mbs_ctx_cons_t *cons)
{
    smf_mbs_aoi_t *aoi = NULL;
    cJSON *json = NULL, *item = NULL;

    ogs_assert(sess);
    ogs_assert(cons);

    /* a session available everywhere has no Area Of Interest */
    if (!cons->tmgi.mbs_service_id || !cons->service_area_json || smf_mbs_aoi_find(sess, &cons->tmgi))
        return;
    json = cJSON_Parse(cons->service_area_json);
    if (!json)
        return;

    aoi = ogs_calloc(1, sizeof(*aoi));
    ogs_assert(aoi);
    aoi->serial = ++sess->mbs_aoi_serial;
    aoi->plmn_id = cons->tmgi.plmn_id;
    aoi->service_id = ogs_strdup(cons->tmgi.mbs_service_id);
    ogs_assert(aoi->service_id);
    aoi->context = true;

    if (cJSON_IsArray(json)) {
        /* a location dependent session: the areas are listed by their Area Session ID */
        aoi->location_dependent = true;
        aoi->area = ogs_calloc(cJSON_GetArraySize(json) + 1, sizeof(*aoi->area));
        ogs_assert(aoi->area);
        cJSON_ArrayForEach(item, json) {
            OpenAPI_mbs_service_area_info_t *info = OpenAPI_mbs_service_area_info_parseFromJSON(item);

            if (info) {
                aoi_context_area_add(aoi, info->area_session_id, info->mbs_service_area);
                OpenAPI_mbs_service_area_info_free(info);
            }
        }
    } else {
        OpenAPI_mbs_service_area_t *api_area = OpenAPI_mbs_service_area_parseFromJSON(json);

        aoi->area = ogs_calloc(1, sizeof(*aoi->area));
        ogs_assert(aoi->area);
        aoi_context_area_add(aoi, 0, api_area);
        if (api_area)
            OpenAPI_mbs_service_area_free(api_area);
    }
    cJSON_Delete(json);

    if (!aoi->num_area) {
        aoi_free(aoi);
        return;
    }
    aoi_start(sess, aoi, 0);
}

void smf_mbs_aoi_left(smf_sess_t *sess, const ogs_tmgi_t *tmgi)
{
    smf_mbs_aoi_t *aoi = NULL;

    ogs_assert(sess);
    ogs_assert(tmgi);

    aoi = smf_mbs_aoi_find(sess, tmgi);
    if (aoi)
        aoi_remove(sess, aoi);
}

void smf_mbs_aoi_sess_removed(smf_sess_t *sess)
{
    smf_mbs_aoi_t *aoi = NULL, *next = NULL;

    ogs_assert(sess);

    ogs_list_for_each_safe(&sess->mbs_aoi_list, next, aoi)
        aoi_remove(sess, aoi);
}

/*
 * The location of the UE against the MBS service areas
 */

static void aoi_tmgi(const smf_mbs_aoi_t *aoi, ogs_tmgi_t *tmgi)
{
    memset(tmgi, 0, sizeof(*tmgi));
    tmgi->plmn_id = aoi->plmn_id;
    tmgi->mbs_service_id = aoi->service_id;
}

/* The session that the PDU session joined, for the TMGI of the Area Of Interest: the part of the session of this SMF, or the stand-in session
 * of the context of a session of another MB-SMF (what the delivery of mbs-indiv.c works on); NULL when it has not joined */
static smf_mbs_sess_t *aoi_joined_session(const smf_sess_t *sess, const smf_mbs_aoi_t *aoi)
{
    ogs_tmgi_t tmgi;

    aoi_tmgi(aoi, &tmgi);
    if (aoi->context) {
        smf_mbs_ctx_cons_t *cons = smf_mbs_ctx_cons_find_by_tmgi(&tmgi);

        return cons ? smf_mbs_ctx_cons_joined_stand_in(cons, sess->id) : NULL;
    }
    return smf_mbs_sess_find_joined_by_tmgi(&tmgi, sess->id);
}

/* The grace period of the Area Of Interest of the PDU session is over: the event goes to the SMF's own loop */
static void aoi_grace_event(ogs_pool_id_t sess_id, uint32_t serial)
{
    smf_event_t *e = smf_event_new(SMF_EVT_MBS_AOI_GRACE);

    ogs_assert(e);
    e->sess_id = sess_id;
    e->h.sbi.state = (int)serial;
    if (ogs_queue_push(ogs_app()->queue, e) != OGS_OK) {
        ogs_error("ogs_queue_push() failed for the grace period of an Area Of Interest");
        ogs_event_free(e);
    }
}

static void aoi_grace_cb(void *data)
{
    aoi_grace_event((ogs_pool_id_t)((uintptr_t)data & 0xffffffffu), (uint32_t)((uintptr_t)data >> 32));
}

static void aoi_grace_start(smf_sess_t *sess, smf_mbs_aoi_t *aoi)
{
    /* Without the policy of the operator the UE is not removed: the removal is a decision of the operator's policy. */
    if (!smf_self()->has_mbs_outside_area_grace)
        return;

    if (smf_self()->mbs_outside_area_grace == 0) {
        aoi_grace_event(sess->id, aoi->serial);
        return;
    }

    if (!aoi->grace_timer) {
        aoi->grace_timer = ogs_timer_add(ogs_app()->timer_mgr, aoi_grace_cb, NULL);
        ogs_assert(aoi->grace_timer);
    }
    aoi->grace_timer->data = (void *)(((uintptr_t)aoi->serial << 32) | sess->id);
    ogs_timer_start(aoi->grace_timer, ogs_time_from_sec(smf_self()->mbs_outside_area_grace));
}

static void aoi_grace_stop(smf_mbs_aoi_t *aoi)
{
    if (aoi->grace_timer)
        ogs_timer_stop(aoi->grace_timer);
}

/* The UE of a location dependent session is in the area of the part \p in_area, not in that of the part it joined: it joins that part */
static void aoi_area_switch(smf_sess_t *sess, smf_mbs_aoi_t *aoi, int in_area)
{
    smf_mbs_sess_t *from, *to;

    if (aoi->context) {
        /* The context of a session of another MB-SMF has a context of its own for each area (a stand-in session each, which the UPF's
         * ingress termination of the area is asked of the MB-SMF for with the Area Session ID); the join moves to that of the new area.
         * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.4.2.3. */
        ogs_tmgi_t tmgi;
        smf_mbs_ctx_cons_t *cons = NULL;

        aoi_tmgi(aoi, &tmgi);
        cons = smf_mbs_ctx_cons_find_by_tmgi(&tmgi);
        from = to = NULL;
        if (!cons || !smf_mbs_ctx_cons_move_joined_ue(cons, sess->id, aoi->area[in_area].area_session_id, &from, &to) || !to)
            return;
        ogs_info("[%d] MBS context of the TMGI [%s]: the UE moved to the area %d", (int)sess->psi, tmgi.mbs_service_id,
                (int)aoi->area[in_area].area_session_id);
        if (from && aoi_ops && aoi_ops->area_changed)
            aoi_ops->area_changed(sess, from, to);
        return;
    }

    from = aoi_joined_session(sess, aoi);
    to = aoi_part(aoi, in_area);
    if (!from || !to || from == to)
        return;

    /* The SMF updates the Area Session ID of the UE MBS Session Context.
     * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.4.2.3. */
    smf_mbs_sess_remove_joined_ue(from, sess->id);
    smf_mbs_sess_add_joined_ue(to, sess->id);
    ogs_info("[%d] MBS Session[%d]: the UE moved to the area of MBS Session[%d]", (int)sess->psi, from->index, to->index);

    if (aoi_ops && aoi_ops->area_changed)
        aoi_ops->area_changed(sess, from, to);
}

/* What the presence of the UE in the areas of the Area Of Interest comes to: the area it is in, or all of them left, or back. The
 * delivery is told, and the grace period of a UE that is outside runs.
 * Basis: 3GPP TS 23.247 V19.3.0, clauses 7.2.4.2.6 and 7.2.4.3.5. */
static void aoi_evaluate(smf_sess_t *sess, smf_mbs_aoi_t *aoi)
{
    int i, in_area = -1;
    bool all_out = aoi->num_area > 0;

    for (i = 0; i < aoi->num_area; i++) {
        if (aoi->area[i].presence == SMF_MBS_AOI_PRESENCE_IN_AREA && in_area < 0)
            in_area = i;
        if (aoi->area[i].presence != SMF_MBS_AOI_PRESENCE_OUT_OF_AREA)
            all_out = false;
    }

    if (aoi->location_dependent && in_area >= 0)
        aoi_area_switch(sess, aoi, in_area);

    if (all_out == aoi->outside)
        return;
    aoi->outside = all_out;

    {
        smf_mbs_sess_t *mbs_sess = aoi_joined_session(sess, aoi);

        ogs_info("[%d] MBS Session[%d]: the UE is %s the MBS service area(s)", (int)sess->psi, mbs_sess ? (int)mbs_sess->index : 0,
                all_out ? "outside" : "back in");
        if (mbs_sess && aoi_ops && aoi_ops->outside_changed)
            aoi_ops->outside_changed(sess, mbs_sess, all_out);
    }

    if (all_out)
        aoi_grace_start(sess, aoi);
    else
        aoi_grace_stop(aoi);
}

/* The presence of the UE in each area from the User Location Information that the SMF holds; unchanged when the SMF holds none */
static void aoi_update_from_location(smf_sess_t *sess, smf_mbs_aoi_t *aoi)
{
    int i;

    /* TAC 0 is no TAC of a tracking area (TS 38.413, clause 9.3.3.10): the AMF gave no location */
    if (sess->nr_tai.tac.v == 0)
        return;

    for (i = 0; i < aoi->num_area; i++) {
        const ogs_mbs_service_area_t *area = aoi_area_of(aoi, i);

        if (!area)
            continue;
        aoi->area[i].presence = smf_mbs_service_area_covers(area, &sess->nr_tai, &sess->nr_cgi) ?
            SMF_MBS_AOI_PRESENCE_IN_AREA : SMF_MBS_AOI_PRESENCE_OUT_OF_AREA;
    }
}

void smf_mbs_aoi_location_changed(smf_sess_t *sess)
{
    smf_mbs_aoi_t *aoi = NULL, *next = NULL;

    ogs_assert(sess);

    ogs_list_for_each_safe(&sess->mbs_aoi_list, next, aoi) {
        aoi_update_from_location(sess, aoi);
        aoi_evaluate(sess, aoi);
    }
}

/*
 * The areas of the MBS session were updated: the Area Of Interest of the PDU session is made again from them (its subscription at the AMF
 * too), and the presence of the UE comes from the location that the SMF holds. The UE that was outside the areas and is not any more is back in;
 * the UE that is outside them now, and was not, is one that left them, which the policy of the operator removes after its grace period; one that
 * stays outside has the grace period run again from the update. \p remake makes the Area Of Interest again.
 * Why: a UE previously inside the MBS service area and now outside the updated one may be removed from the multicast MBS session, based on
 * the policy of the operator.
 * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.6.
 */
static void aoi_restart(smf_sess_t *sess, const ogs_tmgi_t *tmgi, smf_mbs_sess_t *mbs_sess, smf_mbs_ctx_cons_t *cons)
{
    smf_mbs_aoi_t *aoi = smf_mbs_aoi_find(sess, tmgi);
    bool was_outside = aoi && aoi->outside;
    smf_mbs_sess_t *joined = mbs_sess;

    if (!aoi)
        return;
    if (cons)
        joined = smf_mbs_ctx_cons_joined_stand_in(cons, sess->id);
    aoi_remove(sess, aoi);
    if (cons)
        smf_mbs_aoi_joined_context(sess, cons);
    else
        smf_mbs_aoi_joined(sess, mbs_sess);

    aoi = smf_mbs_aoi_find(sess, tmgi);
    if (!aoi) {
        /* the session is not bound to an area any more (or the area has no part of the network): the UE is not outside it */
        if (was_outside && joined && aoi_ops && aoi_ops->outside_changed)
            aoi_ops->outside_changed(sess, joined, false);
        return;
    }

    /* no location, no presence: the notifications of the AMF tell it */
    if (sess->nr_tai.tac.v == 0)
        return;
    aoi->outside = was_outside;
    smf_mbs_aoi_location_changed(sess);
    if (was_outside && aoi->outside)
        aoi_grace_start(sess, aoi);
}

void smf_mbs_aoi_area_updated(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_sess_t *part = NULL;

    ogs_assert(mbs_sess);

    if (!mbs_sess->tmgi)
        return;
    /* every PDU session joined one part of the session (one of a local session), whose Area Of Interest has all the parts' areas */
    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, part) {
        smf_mbs_join_t *join = NULL, *next = NULL;

        if (!part->tmgi || strcasecmp(part->tmgi->mbs_service_id, mbs_sess->tmgi->mbs_service_id) != 0 ||
                ogs_plmn_id_mcc(&part->tmgi->plmn_id) != ogs_plmn_id_mcc(&mbs_sess->tmgi->plmn_id) ||
                ogs_plmn_id_mnc(&part->tmgi->plmn_id) != ogs_plmn_id_mnc(&mbs_sess->tmgi->plmn_id))
            continue;
        ogs_list_for_each_safe(&part->joined_sess_list, next, join) {
            smf_sess_t *sess = smf_sess_find_by_id(join->sess_id);

            if (sess)
                aoi_restart(sess, part->tmgi, part, NULL);
        }
    }
}

void smf_mbs_aoi_area_updated_context(smf_mbs_ctx_cons_t *cons)
{
    smf_mbs_cons_join_t *join = NULL, *next = NULL;

    ogs_assert(cons);

    ogs_list_for_each_safe(&cons->join_list, next, join) {
        smf_sess_t *sess = smf_sess_find_by_id(join->sess_id);

        if (sess)
            aoi_restart(sess, &cons->tmgi, NULL, cons);
    }
}

void smf_mbs_aoi_grace_expired(ogs_pool_id_t sess_id, uint32_t serial)
{
    smf_sess_t *sess = smf_sess_find_by_id(sess_id);
    smf_mbs_aoi_t *aoi = sess ? aoi_find_by_serial(sess, serial) : NULL;
    smf_mbs_sess_t *mbs_sess;

    /* the UE came back, or left, or the PDU session is gone */
    if (!aoi || !aoi->outside)
        return;

    mbs_sess = aoi_joined_session(sess, aoi);
    if (!mbs_sess)
        return;

    /* Per the policy of the operator the SMF removes the UE from the multicast MBS session, and ends the subscription.
     * Basis: 3GPP TS 23.247 V19.3.0, clauses 7.2.4.2.6 and 7.2.4.3.5. */
    if (!aoi_ops || !aoi_ops->remove_ue || !aoi_ops->remove_ue(sess, mbs_sess)) {
        ogs_warn("[%d] MBS Session[%d]: the UE is outside the MBS service area(s) and is not removed", (int)sess->psi, mbs_sess->index);
        return;
    }

    if (aoi->context) {
        ogs_tmgi_t tmgi;

        /* the context goes with its last UE, and the stand-in session with it: nothing of it is used after this */
        aoi_tmgi(aoi, &tmgi);
        smf_mbs_ctx_cons_remove_joined_ue(smf_mbs_ctx_cons_find_by_tmgi(&tmgi), sess->id);
    } else {
        smf_mbs_sess_remove_joined_ue(mbs_sess, sess->id);
    }
    aoi_remove(sess, aoi);
}

static smf_mbs_aoi_presence_e presence_from_state(OpenAPI_presence_state_e state)
{
    switch (state) {
    case OpenAPI_presence_state_IN_AREA:
        return SMF_MBS_AOI_PRESENCE_IN_AREA;
    case OpenAPI_presence_state_OUT_OF_AREA:
        return SMF_MBS_AOI_PRESENCE_OUT_OF_AREA;
    default:
        return SMF_MBS_AOI_PRESENCE_UNKNOWN;
    }
}

/* The Presence-In-AOI-Report events of \p report_list: the presence of the UE in each of the areas of \p aoi they name */
static void aoi_reports_apply(smf_sess_t *sess, smf_mbs_aoi_t *aoi, OpenAPI_list_t *report_list)
{
    OpenAPI_lnode_t *node = NULL, *area_node = NULL;

    if (!report_list)
        return;

    OpenAPI_list_for_each(report_list, node) {
        OpenAPI_amf_event_report_t *report = node->data;

        if (!report || report->type != OpenAPI_amf_event_type_PRESENCE_IN_AOI_REPORT || !report->area_list)
            continue;
        OpenAPI_list_for_each(report->area_list, area_node) {
            OpenAPI_amf_event_area_t *event_area = area_node->data;
            int i;

            if (!event_area || !event_area->presence_info || !event_area->presence_info->pra_id)
                continue;
            for (i = 0; i < aoi->num_area; i++) {
                if ((uint64_t)atoll(event_area->presence_info->pra_id) == aoi->area[i].area_session_id)
                    aoi->area[i].presence = presence_from_state(event_area->presence_info->presence_state);
            }
        }
    }

    aoi_evaluate(sess, aoi);
}

/* The areas of \p aoi are those that the MBS session has now: the presence the UE had in an area that stays is kept; false when the session has no
 * area any more (the areas of \p aoi are then as they were) */
static bool aoi_areas_follow(smf_mbs_aoi_t *aoi, const smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_aoi_area_t *old = aoi->area;
    int old_num = aoi->num_area, i, j;

    aoi->area = NULL;
    aoi->num_area = 0;
    if ((!aoi->location_dependent && !part_has_area(mbs_sess)) || !aoi_areas_collect(aoi)) {
        if (aoi->area)
            ogs_free(aoi->area);
        aoi->area = old;
        aoi->num_area = old_num;
        return false;
    }

    for (i = 0; i < aoi->num_area; i++) {
        for (j = 0; j < old_num; j++) {
            if (aoi->area[i].area_session_id == old[j].area_session_id)
                aoi->area[i].presence = old[j].presence;
        }
    }
    ogs_free(old);
    return true;
}

/* The areas of \p aoi changed: the presence of the UE is taken from its location again, the subscription at the AMF is updated with the
 * new areas, and the UE is judged against them */
static void aoi_areas_changed(smf_sess_t *sess, smf_mbs_aoi_t *aoi)
{
    aoi_update_from_location(sess, aoi);
    if (aoi->resource_uri && aoi->client) {
        if (!smf_sbi_send_amf_event_update(sess, aoi))
            ogs_warn("[%d] the Area Of Interest could not be updated at the AMF", (int)sess->psi);
    } else if (aoi->pending) {
        aoi->update_due = true;
    }
    aoi_evaluate(sess, aoi);
}

void smf_mbs_aoi_service_area_updated(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_sess_t *part = NULL;
    ogs_pool_id_t *ids = NULL;
    int count = 0, num = 0, i;

    ogs_assert(mbs_sess);

    if (!mbs_sess->tmgi)
        return;

    /* the PDU sessions that joined any part of the TMGI are named first: what follows can change the joins */
    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, part) {
        if (part->tmgi && smf_mbs_sess_has_tmgi(part, mbs_sess->tmgi))
            count += ogs_list_count(&part->joined_sess_list);
    }
    if (!count)
        return;
    ids = ogs_calloc(count, sizeof(*ids));
    ogs_assert(ids);
    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, part) {
        smf_mbs_join_t *join = NULL;

        if (!part->tmgi || !smf_mbs_sess_has_tmgi(part, mbs_sess->tmgi))
            continue;
        ogs_list_for_each(&part->joined_sess_list, join)
            ids[num++] = join->sess_id;
    }

    for (i = 0; i < num; i++) {
        smf_sess_t *sess = smf_sess_find_by_id(ids[i]);
        smf_mbs_aoi_t *aoi = sess ? smf_mbs_aoi_find(sess, mbs_sess->tmgi) : NULL;

        if (!sess)
            continue;

        if (!aoi) {
            /* the session had no area when the UE joined it */
            smf_mbs_sess_t *joined = smf_mbs_sess_find_joined_by_tmgi(mbs_sess->tmgi, sess->id);

            if (joined)
                smf_mbs_aoi_joined(sess, joined);
            continue;
        }

        if (!aoi_areas_follow(aoi, mbs_sess)) {
            /* a session of no area is available everywhere: the UE is not outside it */
            if (aoi->outside && aoi_ops && aoi_ops->outside_changed) {
                smf_mbs_sess_t *joined = aoi_joined_session(sess, aoi);

                if (joined)
                    aoi_ops->outside_changed(sess, joined, false);
            }
            aoi_remove(sess, aoi);
            continue;
        }

        aoi_areas_changed(sess, aoi);
    }
    ogs_free(ids);
}

void smf_mbs_aoi_update_answered(ogs_pool_id_t sess_id, uint32_t serial, ogs_sbi_message_t *recvmsg)
{
    smf_sess_t *sess = smf_sess_find_by_id(sess_id);
    smf_mbs_aoi_t *aoi = sess ? aoi_find_by_serial(sess, serial) : NULL;

    ogs_assert(recvmsg);

    /* the PDU session left the MBS session, or is gone, while the update was out */
    if (!aoi)
        return;

    if (recvmsg->res_status == OGS_SBI_HTTP_STATUS_NOT_FOUND) {
        /* the AMF has no such subscription (SUBSCRIPTION_NOT_FOUND): it is created again with the areas the SMF has */
        ogs_warn("[%d] the AMF has not the subscription of the Area Of Interest, it is created again", (int)sess->psi);
        if (aoi->resource_uri) {
            ogs_free(aoi->resource_uri);
            aoi->resource_uri = NULL;
        }
        aoi->client = NULL;
        aoi->pending = true;
        if (!smf_sbi_send_amf_event_subscribe(sess, aoi)) {
            aoi->pending = false;
            ogs_warn("[%d] the Area Of Interest could not be subscribed at the AMF", (int)sess->psi);
        }
        return;
    }
    if (recvmsg->res_status != OGS_SBI_HTTP_STATUS_OK) {
        ogs_warn("Namf_EventExposure_Subscribe of the Area Of Interest: the update of the subscription failed [%d]", recvmsg->res_status);
        return;
    }

    if (recvmsg->AmfUpdatedEventSubscription)
        aoi_reports_apply(sess, aoi, recvmsg->AmfUpdatedEventSubscription->report_list);
}

void smf_mbs_aoi_handle_response(smf_sess_t *sess, int state, ogs_sbi_message_t *recvmsg)
{
    smf_mbs_aoi_t *aoi = NULL;
    OpenAPI_amf_created_event_subscription_t *created = NULL;
    const char *uri = NULL;

    ogs_assert(recvmsg);

    aoi = sess ? aoi_find_by_serial(sess, (uint32_t)state >> 4) : NULL;

    if (recvmsg->res_status != OGS_SBI_HTTP_STATUS_CREATED) {
        ogs_warn("Namf_EventExposure_Subscribe of the Area Of Interest failed [%d]", recvmsg->res_status);
        if (aoi)
            aoi->pending = false;
        return;
    }

    created = recvmsg->AmfCreatedEventSubscription;
    uri = recvmsg->http.location ? recvmsg->http.location : (created ? created->subscription_id : NULL);
    if (!uri) {
        ogs_error("Namf_EventExposure_Subscribe: the AMF gave no URI of the subscription");
        if (aoi)
            aoi->pending = false;
        return;
    }

    if (!aoi) {
        /* the PDU session left the MBS session, or is gone, while the Create was out */
        aoi_unsubscribe_uri(uri);
        return;
    }

    aoi->pending = false;
    if (aoi->resource_uri)
        ogs_free(aoi->resource_uri);
    aoi->resource_uri = ogs_strdup(uri);
    ogs_assert(aoi->resource_uri);
    aoi->client = client_of_uri(uri);
    if (aoi->update_due) {
        /* the areas changed while the Create was out: what the AMF reports is of the areas of the Create */
        aoi->update_due = false;
        if (!smf_sbi_send_amf_event_update(sess, aoi))
            ogs_warn("[%d] the Area Of Interest could not be updated at the AMF", (int)sess->psi);
    } else if (created) {
        aoi_reports_apply(sess, aoi, created->report_list);
    }
}

void smf_mbs_aoi_handle_notify(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    smf_sess_t *sess = NULL;
    smf_mbs_aoi_t *aoi = NULL;
    OpenAPI_amf_event_notification_t *notification = NULL;
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;

    ogs_assert(stream);
    ogs_assert(recvmsg);

    notification = recvmsg->AmfEventNotification;
    if (!notification) {
        ogs_error("No AmfEventNotification");
        ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg,
                    "No AmfEventNotification", NULL, NULL));
        return;
    }

    if (recvmsg->h.resource.component[1])
        sess = smf_sess_find_by_id((ogs_pool_id_t)atoll(recvmsg->h.resource.component[1]));
    if (sess && notification->notify_correlation_id)
        aoi = aoi_find_by_serial(sess, (uint32_t)atoll(notification->notify_correlation_id));
    if (!aoi) {
        /* the AMF ends the subscription of a consumer that does not know it
         * Basis: 3GPP TS 29.518 V19.8.0, clause 5.3.2.4.1. */
        ogs_warn("Area Of Interest notification [%s] of an unknown subscription",
                notification->notify_correlation_id ? notification->notify_correlation_id : "");
        ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, recvmsg,
                    "Subscription not found", NULL, NULL));
        return;
    }

    aoi_reports_apply(sess, aoi, notification->report_list);

    /* a successful notification is answered with 204.
     * Basis: 3GPP TS 29.518 V19.8.0, clause 5.3.2.4.1. */
    memset(&sendmsg, 0, sizeof(sendmsg));
    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_NO_CONTENT);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));
}
