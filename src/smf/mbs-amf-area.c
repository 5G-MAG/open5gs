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

#include "context.h"
#include "mbs-restore.h"

/*
 * The AMFs of a broadcast MBS session by the TAIs of its MBS service area: the MB-SMF discovers the AMF(s) from the MBS service
 * area and sends the ContextCreate to each of them. A Create is for the first TAI of the area; once its AMF has answered,
 * the TAIs that its profile at the NRF does not list are asked of another AMF, one Create at a time, until every TAI has an AMF
 * or none could be found for it.
 * Basis: 3GPP TS 23.247 V19.3.0, clauses 7.3.1 and 7.3.3.
 */

/* The TAI of a TAI list item of the area */
static bool tai_of_item(const ogs_tai_t *item, ogs_5gs_tai_t *tai)
{
    if (!item->tac)
        return false;
    tai->plmn_id = item->plmn_id;
    tai->tac = ogs_uint24_from_string_hexadecimal(item->tac);
    return true;
}

/* Calls \p callback with each TAI of \p area (the TAI list, then the TAIs of the NCGI TAI list) until it returns true, which
 * is returned */
static bool area_each_tai(const ogs_mbs_service_area_t *area, bool (*callback)(const ogs_5gs_tai_t *, void *), void *data)
{
    ogs_tai_t *item = NULL;
    ogs_ncgi_tai_t *ncgi_tai = NULL;
    ogs_5gs_tai_t tai;

    if (!area)
        return false;
    if (area->tai_list)
        ogs_list_for_each(area->tai_list, item)
            if (tai_of_item(item, &tai) && callback(&tai, data))
                return true;
    if (area->ncgi_tai_list)
        ogs_list_for_each(area->ncgi_tai_list, ncgi_tai)
            if (tai_of_item(&ncgi_tai->tai, &tai) && callback(&tai, data))
                return true;
    return false;
}

/* Whether the AMF of the entry serves \p tai: its profile at the NRF says so, and a profile that lists no TAI is that of an AMF
 * that serves any. An entry that is not bound to an AMF instance, or whose instance is not known, is taken to serve any TAI:
 * nothing says it does not. */
static bool amf_entry_serves_tai(const smf_mbs_amf_t *amf, const ogs_5gs_tai_t *tai)
{
    ogs_sbi_nf_instance_t *nf_instance = amf->nf_instance_id ? ogs_sbi_nf_instance_find(amf->nf_instance_id) : NULL;
    ogs_sbi_nf_info_t *nf_info = NULL;
    bool has_info = false;

    if (!nf_instance)
        return true;
    ogs_list_for_each(&nf_instance->nf_info_list, nf_info) {
        if (nf_info->nf_type != OpenAPI_nf_type_AMF)
            continue;
        has_info = true;
        if (ogs_sbi_check_amf_info_tai(&nf_info->amf, (ogs_5gs_tai_t *)tai))
            return true;
    }
    return !has_info;
}

static bool tai_equal(const ogs_5gs_tai_t *a, const ogs_5gs_tai_t *b)
{
    return memcmp(&a->plmn_id, &b->plmn_id, OGS_PLMN_ID_LEN) == 0 && a->tac.v == b->tac.v;
}

static bool tai_is_unserved(const smf_mbs_sess_t *mbs_sess, const ogs_5gs_tai_t *tai)
{
    int i;

    for (i = 0; i < mbs_sess->num_unserved_tais; i++)
        if (tai_equal(&mbs_sess->unserved_tai[i], tai))
            return true;
    return false;
}

static bool first_tai_callback(const ogs_5gs_tai_t *tai, void *data)
{
    *(ogs_5gs_tai_t *)data = *tai;
    return true;
}

bool smf_mbs_sess_first_area_tai(const smf_mbs_sess_t *mbs_sess, ogs_5gs_tai_t *tai)
{
    ogs_assert(mbs_sess);
    ogs_assert(tai);

    return area_each_tai(mbs_sess->mbs_service_area, first_tai_callback, tai);
}

typedef struct uncovered_s {
    const smf_mbs_sess_t *mbs_sess;
    ogs_5gs_tai_t tai;
} uncovered_t;

static bool uncovered_callback(const ogs_5gs_tai_t *tai, void *data)
{
    uncovered_t *uncovered = data;
    smf_mbs_amf_t *amf = NULL;

    if (tai_is_unserved(uncovered->mbs_sess, tai))
        return false;
    ogs_list_for_each(&uncovered->mbs_sess->amf_list, amf)
        if (!amf->releasing && amf_entry_serves_tai(amf, tai))
            return false;
    uncovered->tai = *tai;
    return true;
}

bool smf_mbs_sess_uncovered_tai(smf_mbs_sess_t *mbs_sess, ogs_5gs_tai_t *tai)
{
    smf_mbs_amf_t *amf = NULL;
    uncovered_t uncovered;

    ogs_assert(mbs_sess);
    ogs_assert(tai);

    /* the first Create is the one of the session that waits for its context; one Create at a time, as the next one needs the
     * profile of the AMF that answers the one before */
    if (ogs_list_empty(&mbs_sess->amf_list) || mbs_sess->num_unserved_tais >= SMF_MBS_MAX_UNSERVED_TAIS)
        return false;
    ogs_list_for_each(&mbs_sess->amf_list, amf)
        if (!amf->mbs_context_ref)
            return false;

    memset(&uncovered, 0, sizeof(uncovered));
    uncovered.mbs_sess = mbs_sess;
    if (!area_each_tai(mbs_sess->mbs_service_area, uncovered_callback, &uncovered))
        return false;
    *tai = uncovered.tai;
    return true;
}

void smf_mbs_sess_note_unserved_tai(smf_mbs_sess_t *mbs_sess, const ogs_5gs_tai_t *tai)
{
    ogs_assert(mbs_sess);
    ogs_assert(tai);

    if (tai_is_unserved(mbs_sess, tai) || mbs_sess->num_unserved_tais >= SMF_MBS_MAX_UNSERVED_TAIS)
        return;
    mbs_sess->unserved_tai[mbs_sess->num_unserved_tais++] = *tai;
}

int smf_mbs_sess_create_more_contexts(smf_mbs_sess_t *mbs_sess)
{
    ogs_5gs_tai_t tai;

    ogs_assert(mbs_sess);

    while (smf_mbs_sess_uncovered_tai(mbs_sess, &tai)) {
        int r;

        ogs_info("MBS session mbsSessionRef[%s]: the TAI [PLMN:%06x,TAC:%d] of its MBS service area has no AMF of the session; "
                "creating its broadcast context in the AMF that serves it", mbs_sess->mbs_session_ref ? mbs_sess->mbs_session_ref : "",
                ogs_plmn_id_hexdump(&tai.plmn_id), tai.tac.v);
        mbs_sess->has_create_tai = true;
        mbs_sess->create_tai = tai;
        r = smf_mbs_context_create_send(mbs_sess);
        mbs_sess->has_create_tai = false;
        if (r == OGS_OK)
            return 1;
        ogs_error("Failed to send MBS Broadcast ContextCreate for the TAI [PLMN:%06x,TAC:%d]",
                ogs_plmn_id_hexdump(&tai.plmn_id), tai.tac.v);
        smf_mbs_sess_note_unserved_tai(mbs_sess, &tai);
    }
    return 0;
}

typedef struct serves_area_s {
    const smf_mbs_amf_t *amf;
    bool area_has_tai;
} serves_area_t;

static bool serves_area_callback(const ogs_5gs_tai_t *tai, void *data)
{
    serves_area_t *serves = data;

    serves->area_has_tai = true;
    return amf_entry_serves_tai(serves->amf, tai);
}

int smf_mbs_sess_release_amfs_outside_area(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_amf_t *amf = NULL;
    int released = 0;

    ogs_assert(mbs_sess);

    ogs_list_for_each(&mbs_sess->amf_list, amf) {
        serves_area_t serves;

        if (!amf->mbs_context_ref || amf->releasing)
            continue;
        memset(&serves, 0, sizeof(serves));
        serves.amf = amf;
        /* the callback stops at the first TAI the AMF serves; an area that has no TAI says nothing of the AMFs */
        if (area_each_tai(mbs_sess->mbs_service_area, serves_area_callback, &serves) || !serves.area_has_tai)
            continue;

        /* The AMF has no TAI of the new area to serve for the session, so its context is released instead of updated.
         * Basis: 3GPP TS 23.247 V19.3.0, clause 7.3.3. */
        ogs_info("MBS session mbsSessionRef[%s]: the AMF of mbsContextRef[%s] serves no TAI of the new MBS service area; releasing its context",
                mbs_sess->mbs_session_ref ? mbs_sess->mbs_session_ref : "", amf->mbs_context_ref);
        amf->releasing = true;
        if (smf_mbs_context_release_send(mbs_sess, amf) != OGS_OK) {
            /* no release is in flight: the entry stays as it was, and is updated with the others */
            ogs_error("Failed to send MBS Broadcast ContextRelease for mbsContextRef[%s]", amf->mbs_context_ref);
            amf->releasing = false;
            continue;
        }
        released++;
    }
    return released;
}

void smf_mbs_sess_area_changed(smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    mbs_sess->num_unserved_tais = 0;
    smf_mbs_sess_create_more_contexts(mbs_sess);
}

void smf_mbs_amf_create_answered(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf)
{
    ogs_assert(mbs_sess);
    ogs_assert(amf);

    /* the AMF that answered does not serve the TAI it was discovered for: no AMF of the NRF does, and it is not asked for again */
    if (amf->has_tai && !amf_entry_serves_tai(amf, &amf->tai))
        smf_mbs_sess_note_unserved_tai(mbs_sess, &amf->tai);
    smf_mbs_sess_create_more_contexts(mbs_sess);
}

bool smf_mbs_amf_create_is_additional(const smf_mbs_sess_t *mbs_sess, const smf_mbs_amf_t *amf)
{
    smf_mbs_amf_t *other = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(amf);

    if (!amf->has_tai)
        return false;
    ogs_list_for_each(&mbs_sess->amf_list, other)
        if (other != amf && other->mbs_context_ref)
            return true;
    return false;
}

void smf_mbs_amf_create_failed(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf)
{
    ogs_5gs_tai_t tai;
    bool additional;

    ogs_assert(mbs_sess);
    ogs_assert(amf);

    additional = smf_mbs_amf_create_is_additional(mbs_sess, amf);
    tai = amf->tai;
    smf_mbs_sess_amf_remove(mbs_sess, amf);
    if (!additional) {
        smf_mbs_context_create_failed(mbs_sess);
        return;
    }
    /* the session has a context in another AMF: it goes on without one for the TAI, which is not asked for again */
    smf_mbs_sess_note_unserved_tai(mbs_sess, &tai);
    smf_mbs_sess_create_more_contexts(mbs_sess);
}
