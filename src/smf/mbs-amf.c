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

#include "mbs-amf.h"
#include "mbs-n3mb.h"
#include "mbs-restore.h"
#include "mbs-sbi.h"
#include "sbi-path.h"

/* The TAIs of an MBS service area */
typedef struct area_tais_s {
    ogs_5gs_tai_t *tai;
    bool *covered;          /* by an AMF of the session */
    int num;
} area_tais_t;

static void amfs_discovered(uint32_t key, ogs_sbi_message_t *message, const char *location);
static void select_amfs(smf_mbs_sess_t *mbs_sess);

int smf_mbs_sess_create_contexts(smf_mbs_sess_t *mbs_sess)
{
    ogs_sbi_discovery_option_t *option = NULL;

    ogs_assert(mbs_sess);

    if (mbs_sess->amf_discovery)
        return OGS_OK;

    option = ogs_sbi_discovery_option_new();
    ogs_assert(option);
    ogs_sbi_discovery_option_add_service_names(option, OpenAPI_service_name_namf_mbs_bc);
    if (smf_mbs_sbi_discover(OpenAPI_nf_type_AMF, option, amfs_discovered, mbs_sess->id)) {
        mbs_sess->amf_discovery = true;
        return OGS_OK;
    }
    return ogs_list_empty(&mbs_sess->amf_list) ? smf_sbi_send_mbs_broadcast_context_create(mbs_sess, NULL) : OGS_ERROR;
}

bool smf_mbs_sess_awaits_amf(const smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_amf_t *amf = NULL;

    ogs_assert(mbs_sess);

    if (mbs_sess->amf_discovery)
        return true;
    ogs_list_for_each(&mbs_sess->amf_list, amf)
        if (!amf->mbs_context_ref)
            return true;
    return false;
}

static void amfs_discovered(uint32_t key, ogs_sbi_message_t *message, const char *location)
{
    smf_mbs_sess_t *mbs_sess = smf_mbs_sess_find_by_id(key);

    if (!mbs_sess || !mbs_sess->amf_discovery)
        return;
    mbs_sess->amf_discovery = false;
    if (mbs_sess->release_triggered)
        return;
    /* without an answer the AMFs that are known already will do */
    if (!message || !message->SearchResult)
        ogs_warn("MBS session mbsSessionRef[%s]: the NRF gives no AMFs", mbs_sess->mbs_session_ref);
    select_amfs(mbs_sess);
}

/* === The TAIs and their AMFs === */

static void area_tais_add(area_tais_t *tais, const ogs_tai_t *tai)
{
    if (!tai->tac)
        return;
    tais->tai[tais->num].plmn_id = tai->plmn_id;
    tais->tai[tais->num++].tac = ogs_uint24_from_string_hexadecimal(tai->tac);
}

/* The TAIs of the MBS service area, and which of them the AMFs that the session has serve */
static void area_tais_get(smf_mbs_sess_t *mbs_sess, area_tais_t *tais)
{
    const ogs_mbs_service_area_t *area = mbs_sess->mbs_service_area;
    ogs_tai_t *tai = NULL;
    ogs_ncgi_tai_t *ncgi_tai = NULL;
    smf_mbs_amf_t *amf = NULL;
    int i, max = 1;

    if (area && area->tai_list)
        max += ogs_list_count(area->tai_list);
    if (area && area->ncgi_tai_list)
        max += ogs_list_count(area->ncgi_tai_list);
    tais->num = 0;
    tais->tai = ogs_calloc(max, sizeof(*tais->tai));
    tais->covered = ogs_calloc(max, sizeof(*tais->covered));
    ogs_assert(tais->tai);
    ogs_assert(tais->covered);
    if (area && area->tai_list)
        ogs_list_for_each(area->tai_list, tai)
            area_tais_add(tais, tai);
    if (area && area->ncgi_tai_list)
        ogs_list_for_each(area->ncgi_tai_list, ncgi_tai)
            area_tais_add(tais, &ncgi_tai->tai);

    ogs_list_for_each(&mbs_sess->amf_list, amf) {
        ogs_sbi_nf_instance_t *nf_instance =
            amf->nf_instance_id ? ogs_sbi_nf_instance_find(amf->nf_instance_id) : NULL;

        /* the AMF whose TAIs are not known was the only one to choose */
        for (i = 0; !amf->leaving && i < tais->num; i++)
            if (!nf_instance || ogs_sbi_amf_serves_tai(nf_instance, &tais->tai[i]))
                tais->covered[i] = true;
    }
}

static void area_tais_free(area_tais_t *tais)
{
    ogs_free(tais->tai);
    ogs_free(tais->covered);
}

static int num_of_uncovered(const area_tais_t *tais)
{
    int i, n = 0;

    for (i = 0; i < tais->num; i++)
        if (!tais->covered[i])
            n++;
    return n;
}

bool smf_mbs_sess_area_has_amfs(smf_mbs_sess_t *mbs_sess)
{
    area_tais_t tais;
    int uncovered = 0;

    ogs_assert(mbs_sess);

    area_tais_get(mbs_sess, &tais);
    uncovered = num_of_uncovered(&tais);
    area_tais_free(&tais);
    return uncovered == 0;
}

bool smf_mbs_sess_has_amf(const smf_mbs_sess_t *mbs_sess, const char *nf_instance_id)
{
    smf_mbs_amf_t *amf = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(nf_instance_id);

    ogs_list_for_each(&mbs_sess->amf_list, amf)
        if (amf->nf_instance_id && strcmp(amf->nf_instance_id, nf_instance_id) == 0)
            return true;
    return false;
}

/* [Implementation-defined] Jaime (UPV): no clause gives the order in which the AMFs of an MBS service area are chosen. First the one that
 * serves the most of the TAIs without one, for the fewest contexts; among those that serve as many, by locality, and by the priority and the
 * capacity of their Namf_MBSBroadcast service. */
static ogs_sbi_nf_instance_t *best_amf(const smf_mbs_sess_t *mbs_sess, const area_tais_t *tais)
{
    ogs_sbi_discovery_option_t *option = NULL;
    ogs_sbi_candidate_t *candidates = NULL;
    ogs_sbi_nf_instance_t *nf_instance = NULL, *best = NULL;
    int i, num = 0, most = 1;

    candidates = ogs_calloc(ogs_list_count(&ogs_sbi_self()->nf_instance_list) + 1, sizeof(*candidates));
    ogs_assert(candidates);
    option = ogs_sbi_discovery_option_new();
    ogs_assert(option);
    ogs_sbi_discovery_option_add_service_names(option, OpenAPI_service_name_namf_mbs_bc);
    if (ogs_sbi_self()->nf_profile.locality)
        ogs_sbi_discovery_option_set_preferred_locality(option, ogs_sbi_self()->nf_profile.locality);

    ogs_list_for_each(&ogs_sbi_self()->nf_instance_list, nf_instance) {
        int n = 0;

        if (nf_instance->nf_type != OpenAPI_nf_type_AMF || !nf_instance->id ||
                nf_instance->nf_status != OpenAPI_nf_status_REGISTERED ||
                !ogs_sbi_nf_service_find_by_name(nf_instance, OpenAPI_service_name_namf_mbs_bc) ||
                smf_mbs_sess_has_amf(mbs_sess, nf_instance->id))
            continue;
        for (i = 0; i < tais->num; i++)
            if (!tais->covered[i] && ogs_sbi_amf_serves_tai(nf_instance, &tais->tai[i]))
                n++;
        if (n < most)
            continue;
        if (n > most)
            num = 0;
        most = n;
        ogs_sbi_candidate_from_nf_instance(&candidates[num++], nf_instance, option);
    }

    num = ogs_sbi_candidate_prefer(candidates, num, option, OGS_SBI_PREFERENCE_LOCALITY);
    best = ogs_sbi_candidate_select(candidates, num, ogs_random32());
    ogs_sbi_discovery_option_free(option);
    ogs_free(candidates);
    return best;
}

/* [Implementation-defined] Jaime (UPV): the fewest AMFs that serve the TAIs of the MBS service area. TS 23.247 V19.3.0 clause 7.3.1
 * has the MB-SMF "select the appropriate one(s)": two AMFs of the same TAI would start the MBS session twice in the NG-RAN nodes
 * that are connected to both. */
static void select_amfs(smf_mbs_sess_t *mbs_sess)
{
    area_tais_t tais;
    int i, sent = 0;

    area_tais_get(mbs_sess, &tais);
    while (num_of_uncovered(&tais)) {
        ogs_sbi_nf_instance_t *nf_instance = best_amf(mbs_sess, &tais);

        if (!nf_instance)
            break;
        for (i = 0; i < tais.num; i++)
            if (ogs_sbi_amf_serves_tai(nf_instance, &tais.tai[i]))
                tais.covered[i] = true;
        if (smf_sbi_send_mbs_broadcast_context_create(mbs_sess, nf_instance->id) == OGS_OK)
            sent++;
    }
    mbs_sess->area_without_amf = num_of_uncovered(&tais) > 0;
    area_tais_free(&tais);

    if (mbs_sess->area_without_amf)
        ogs_warn("MBS session mbsSessionRef[%s]: no AMF serves a part of its MBS service area", mbs_sess->mbs_session_ref);
    if (sent)
        return;
    if (!ogs_list_empty(&mbs_sess->amf_list)) {
        mbs_sess->broadcast_context_pending = false;
        smf_mbs_create_pending_contexts();
        return;
    }
    /* no AMF tells that it serves the area: any AMF, by indirect discovery */
    if (smf_sbi_send_mbs_broadcast_context_create(mbs_sess, NULL) != OGS_OK)
        smf_mbs_context_create_failed(mbs_sess);
}

void smf_mbs_amf_registered(void)
{
    smf_mbs_sess_t *mbs_sess = NULL;

    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, mbs_sess) {
        if (mbs_sess->area_without_amf && !mbs_sess->release_triggered) {
            mbs_sess->area_without_amf = false;
            mbs_sess->broadcast_context_pending = true;
        }
    }
    smf_mbs_create_pending_contexts();
}

/* === A new area === */

static bool amf_serves_area(const smf_mbs_amf_t *amf, const area_tais_t *tais)
{
    ogs_sbi_nf_instance_t *nf_instance = amf->nf_instance_id ? ogs_sbi_nf_instance_find(amf->nf_instance_id) : NULL;
    int i;

    if (!nf_instance)
        return true;
    for (i = 0; i < tais->num; i++)
        if (ogs_sbi_amf_serves_tai(nf_instance, &tais->tai[i]))
            return true;
    return false;
}

/* The NG-RAN nodes of an AMF leave the MBS session with it: their N3mb tunnels go too */
static void remove_tunnels_of(smf_mbs_sess_t *mbs_sess, const smf_mbs_amf_t *amf)
{
    smf_mbs_dl_tunnel_t *tunnel = NULL, *next = NULL;
    smf_mbs_tunnel_changes_t changes;

    memset(&changes, 0, sizeof(changes));
    ogs_list_for_each_safe(&mbs_sess->dl_tunnel_list, next, tunnel) {
        char *ran_id = NULL;

        if (tunnel->amf_id != amf->id)
            continue;
        if (changes.count == OGS_ARRAY_SIZE(changes.change)) {
            smf_mbs_sess_send_tunnel_changes(mbs_sess, &changes);
            memset(&changes, 0, sizeof(changes));
        }
        ran_id = ogs_strdup(tunnel->ran_id);
        ogs_assert(ran_id);
        smf_mbs_sess_take_shared_tunnel(mbs_sess, ran_id, NULL, 0, &changes);
        ogs_free(ran_id);
    }
    if (changes.count)
        smf_mbs_sess_send_tunnel_changes(mbs_sess, &changes);
}

/* Whether the AMF was told to release its context, as it serves nothing of the area */
static bool release_outside(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf, const area_tais_t *tais)
{
    if (amf_serves_area(amf, tais) || smf_sbi_send_mbs_broadcast_context_delete(mbs_sess, amf) != OGS_OK)
        return false;
    amf->leaving = true;
    remove_tunnels_of(mbs_sess, amf);
    return true;
}

void smf_mbs_sess_area_changed(smf_mbs_sess_t *mbs_sess, bool n2_info_changed)
{
    smf_mbs_amf_t *amf = NULL;
    area_tais_t tais;

    ogs_assert(mbs_sess);

    /* TS 23.247 V19.3.0 clause 7.3.3: “Depending on the change of the MBS service area, the MB-SMF may send
     * Namf_MBSBroadcast_ContextCreate to some AMFs in the new MBS service area, Namf_MBSBroadcast_ContextRelease to
     * some other AMFs in the old MBS service area.” (step 2) */
    area_tais_get(mbs_sess, &tais);
    ogs_list_for_each(&mbs_sess->amf_list, amf)
        if (amf->mbs_context_ref && !amf->leaving)
            release_outside(mbs_sess, amf, &tais);
    area_tais_free(&tais);

    smf_sbi_send_mbs_broadcast_context_update_all(mbs_sess, true, n2_info_changed);

    if (!smf_mbs_sess_area_has_amfs(mbs_sess) && !mbs_sess->broadcast_context_pending) {
        mbs_sess->broadcast_context_pending = true;
        smf_mbs_create_pending_contexts();
    }
}

/* [Implementation-defined] Jaime (UPV): TS 23.247 V19.3.0 clause 7.3.3 step 2 and clause 7.3.2 step 3 tell the AMFs, and say nothing of one
 * that has not answered its ContextCreate, whose context has no reference yet. The Update and the Release do not wait for it: it is
 * told when it answers. */
bool smf_mbs_sess_keeps_context(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf)
{
    area_tais_t tais;
    bool released = false;

    ogs_assert(mbs_sess);
    ogs_assert(amf);

    if (mbs_sess->release_triggered) {
        amf->leaving = smf_sbi_send_mbs_broadcast_context_delete(mbs_sess, amf) == OGS_OK;
        return false;
    }
    if (!amf->area_changed)
        return true;
    area_tais_get(mbs_sess, &tais);
    released = release_outside(mbs_sess, amf, &tais);
    area_tais_free(&tais);
    return !released;
}

void smf_mbs_release_context_without_session(const ogs_sbi_message_t *message)
{
    const OpenAPI_context_create_rsp_data_t *rsp = NULL;
    const char *ref = NULL;
    smf_mbs_sess_t *mbs_sess = NULL;
    smf_mbs_amf_t *amf = NULL;
    ogs_sbi_message_t release;
    ogs_sbi_request_t *request = NULL;
    ogs_tmgi_t tmgi;

    ogs_assert(message);

    rsp = message->ContextCreateRspData;
    ref = message->http.location ? strrchr(message->http.location, '/') : NULL;
    if (message->res_status != OGS_SBI_HTTP_STATUS_CREATED || !ref || !rsp || !rsp->mbs_session_id || !rsp->mbs_session_id->tmgi)
        return;
    memset(&tmgi, 0, sizeof(tmgi));
    ogs_sbi_parse_tmgi(&tmgi, rsp->mbs_session_id->tmgi);
    if (!tmgi.mbs_service_id)
        return;

    /* the request may have been given up while its MBS session goes on: another ContextCreate can have got this context */
    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, mbs_sess) {
        if (!smf_mbs_sess_same_tmgi(mbs_sess, &tmgi))
            continue;
        if (smf_mbs_sess_awaits_amf(mbs_sess))
            return;
        ogs_list_for_each(&mbs_sess->amf_list, amf)
            if (strcmp(amf->mbs_context_ref, ref + 1) == 0)
                return;
    }

    memset(&release, 0, sizeof(release));
    release.h.method = (char *)OGS_SBI_HTTP_METHOD_DELETE;
    release.h.uri = message->http.location;
    request = ogs_sbi_build_request(&release);
    ogs_assert(request);
    ogs_warn("The MBS session of the broadcast context [%s] is gone: it is released", message->http.location);
    if (!smf_mbs_sbi_send(ogs_sbi_client_from_uri(message->http.location), request, false, NULL, 0))
        ogs_error("Failed to send MBS Broadcast ContextRelease [%s]", message->http.location);
}

void smf_mbs_sess_amf_left(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf)
{
    ogs_assert(mbs_sess);
    ogs_assert(amf);

    smf_mbs_sess_amf_remove(mbs_sess, amf);
    if (mbs_sess->release_triggered || smf_mbs_sess_area_has_amfs(mbs_sess))
        return;
    mbs_sess->broadcast_context_pending = true;
    smf_mbs_create_pending_contexts();
}
