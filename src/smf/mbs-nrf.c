/*
 * Copyright (C) 2026 by 5G-MAG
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
 * GNU Affero General Public License for more details.
 *
 * You should have received a copy of the GNU Affero General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include "mbs-nrf.h"
#include "sbi-path.h"

/* the key of a map of the profile is a string of at most 32 characters, TS 29.510 V19.8.0 clause 6.1.6.2.85 */
#define KEY_MAX 32

static uint64_t fnv1a(uint64_t hash, const void *data, size_t len)
{
    const uint8_t *p = data;
    size_t i;

    for (i = 0; i < len; i++) {
        hash ^= p[i];
        hash *= 1099511628211ULL;
    }
    return hash;
}

/* An IP address of the SSM in a hash: its family and its address */
static uint64_t hash_ip(uint64_t hash, const ogs_ip_t *ip)
{
    uint8_t family = ip->ipv4 ? 4 : 6;

    hash = fnv1a(hash, &family, sizeof(family));
    if (ip->ipv4)
        return fnv1a(hash, &ip->addr, sizeof(ip->addr));
    return fnv1a(hash, ip->addr6, sizeof(ip->addr6));
}

/*
 * The key under which the MBS session is in the mbsSessionList: the MBS Session ID written out as far as it fits the 32
 * characters ("tmgi-" with the MBS Service ID and the PLMN ID, with the NID when there is one; "ssm4-" with the two IPv4
 * addresses), else a hash of it.
 */
static bool session_key(const smf_mbs_sess_t *mbs_sess, char *key, size_t size)
{
    if (mbs_sess->mbs_session_id.is_tmgi && mbs_sess->mbs_session_id.tmgi) {
        const ogs_tmgi_t *tmgi = mbs_sess->mbs_session_id.tmgi;
        char *mcc = ogs_plmn_id_mcc_string(&tmgi->plmn_id);
        char *mnc = ogs_plmn_id_mnc_string(&tmgi->plmn_id);
        char text[128];
        int n;

        n = snprintf(text, sizeof(text), "tmgi-%s-%s%s%s%s", tmgi->mbs_service_id, mcc, mnc,
                mbs_sess->mbs_session_id.nid ? "-" : "", mbs_sess->mbs_session_id.nid ? mbs_sess->mbs_session_id.nid : "");
        ogs_free(mcc);
        ogs_free(mnc);
        if (n < 0 || n >= (int)sizeof(text))
            return false;
        if (n <= KEY_MAX)
            snprintf(key, size, "%s", text);
        else
            snprintf(key, size, "tmgi-h%016llx", (unsigned long long)fnv1a(14695981039346656037ULL, text, n));
        return true;
    }

    if (mbs_sess->mbs_session_id.is_ssm && mbs_sess->mbs_session_id.ssm) {
        const ogs_ssm_t *ssm = mbs_sess->mbs_session_id.ssm;

        if (ssm->src_ip_addr.ipv4 && ssm->dest_ip_addr.ipv4) {
            snprintf(key, size, "ssm4-%08x-%08x", (unsigned)ntohl(ssm->src_ip_addr.addr),
                    (unsigned)ntohl(ssm->dest_ip_addr.addr));
        } else {
            uint64_t hash = hash_ip(14695981039346656037ULL, &ssm->src_ip_addr);

            hash = hash_ip(hash, &ssm->dest_ip_addr);
            snprintf(key, size, "ssm6-%016llx", (unsigned long long)hash);
        }
        return true;
    }

    return false;
}

/* The MbSmfInfo that holds the MBS sessions: the first one of the MB-SMF (the one with the TMGI range, see build_mbs_nf_info()) */
static ogs_sbi_nf_info_t *mb_smf_info(ogs_sbi_nf_instance_t *mbs)
{
    return mbs ? ogs_sbi_nf_info_find(&mbs->nf_info_list, OpenAPI_nf_type_MB_SMF) : NULL;
}

/* A TMGI of a TMGI range of the profile is in the profile already, with no entry of its own */
static bool tmgi_in_range_of_profile(ogs_sbi_nf_instance_t *mbs, const smf_mbs_sess_t *mbs_sess)
{
    ogs_sbi_nf_info_t *nf_info = NULL;
    const ogs_tmgi_t *tmgi = mbs_sess->mbs_session_id.tmgi;
    uint32_t id;
    int i;

    /* the TMGI ranges of the profile have no NID: the TMGI of an SNPN is no TMGI of the ranges */
    if (!mbs_sess->mbs_session_id.is_tmgi || !tmgi || mbs_sess->mbs_session_id.nid ||
            !tmgi->mbs_service_id || strlen(tmgi->mbs_service_id) != 6)
        return false;
    id = ogs_uint24_from_string_hexadecimal(tmgi->mbs_service_id).v;

    ogs_list_for_each(&mbs->nf_info_list, nf_info) {
        if (nf_info->nf_type != OpenAPI_nf_type_MB_SMF)
            continue;
        for (i = 0; i < nf_info->mb_smf.num_of_tmgi_range; i++) {
            if (memcmp(&tmgi->plmn_id, &nf_info->mb_smf.tmgi_range[i].plmn_id, OGS_PLMN_ID_LEN) == 0 &&
                    id >= nf_info->mb_smf.tmgi_range[i].start.v && id <= nf_info->mb_smf.tmgi_range[i].end.v)
                return true;
        }
    }
    return false;
}

/* The MbsSession of the session as JSON text, from the parts that are in the list (one for a session without areas); to be released with cJSON_free() */
static char *build_mbs_session(smf_mbs_sess_t **parts, int num)
{
    smf_mbs_sess_t *first = parts[0];
    OpenAPI_mbs_session_id_t *mbs_session_id = NULL;
    OpenAPI_list_t *area_sessions = NULL;
    OpenAPI_mbs_session_t *session = NULL;
    cJSON *json = NULL;
    char *text = NULL;
    int i;

    if (first->mbs_session_id.is_tmgi) {
        mbs_session_id = OpenAPI_mbs_session_id_create(ogs_sbi_build_tmgi(first->mbs_session_id.tmgi), NULL,
                first->mbs_session_id.nid ? ogs_strdup(first->mbs_session_id.nid) : NULL);
    } else {
        mbs_session_id = OpenAPI_mbs_session_id_create(NULL, ogs_sbi_build_ssm(first->mbs_session_id.ssm), NULL);
    }
    ogs_assert(mbs_session_id);

    /* one entry for each MBS service area, under its Area Session ID: TS 29.510 V19.8.0 clause 6.1.6.2.87 */
    for (i = 0; i < num; i++) {
        OpenAPI_mbs_service_area_info_t *info;
        OpenAPI_map_t *entry;

        if (!parts[i]->location_dependent)
            continue;
        if (!area_sessions) {
            area_sessions = OpenAPI_list_create();
            ogs_assert(area_sessions);
        }
        info = OpenAPI_mbs_service_area_info_create(parts[i]->area_session_id,
                parts[i]->mbs_service_area ? ogs_sbi_build_mbs_service_area(parts[i]->mbs_service_area) :
                    OpenAPI_mbs_service_area_create(NULL, NULL, NULL));
        ogs_assert(info);
        entry = OpenAPI_map_create(ogs_msprintf("%d", parts[i]->area_session_id), info);
        ogs_assert(entry && entry->key);
        OpenAPI_list_add(area_sessions, entry);
    }

    session = OpenAPI_mbs_session_create(mbs_session_id, area_sessions);
    ogs_assert(session);
    json = OpenAPI_mbs_session_convertToJSON(session);
    if (json) {
        text = cJSON_PrintUnformatted(json);
        cJSON_Delete(json);
    }
    OpenAPI_mbs_session_free(session);
    return text;
}

/* The map of the whole list with the one entry, as JSON text, to be released with cJSON_free() */
static char *build_list(const char *key, const char *session)
{
    cJSON *list = cJSON_CreateObject(), *entry = cJSON_Parse(session);
    char *text = NULL;

    if (!list || !entry) {
        if (list)
            cJSON_Delete(list);
        if (entry)
            cJSON_Delete(entry);
        return NULL;
    }
    cJSON_AddItemToObject(list, key, entry);
    text = cJSON_PrintUnformatted(list);
    cJSON_Delete(list);
    return text;
}

static int compare_area(const void *a, const void *b)
{
    const smf_mbs_sess_t *x = *(smf_mbs_sess_t *const *)a, *y = *(smf_mbs_sess_t *const *)b;

    return (int)x->area_session_id - (int)y->area_session_id;
}

/*
 * Brings the entry of the MBS session of \p mbs_sess in the mbsSessionList of the profile in step with the parts that are in the
 * list (not \p mbs_sess when \p released): one NFUpdate of the entry when it differs from what is kept, none when it does not.
 */
static void sync_session(smf_mbs_sess_t *mbs_sess, bool released)
{
    ogs_sbi_nf_instance_t *mbs = smf_sbi_mbs_nf_instance(), *nrf = NULL;
    ogs_sbi_nf_info_t *nf_info = mb_smf_info(mbs);
    smf_mbs_sess_t *other = NULL, **parts = NULL;
    const ogs_sbi_mbs_session_entry_t *kept = NULL;
    OpenAPI_patch_operation_e op;
    char key[KEY_MAX + 1], other_key[KEY_MAX + 1];
    char *session = NULL, *list = NULL, *info_key = NULL;
    const char *value, *entry_key;
    int num = 0;
    bool kept_ok;

    if (!nf_info) {
        ogs_debug("The MB-SMF has no MbSmfInfo for the MBS sessions");
        return;
    }
    if (!session_key(mbs_sess, key, sizeof(key))) {
        ogs_error("No MBS Session ID to list the MBS session by");
        return;
    }

    parts = ogs_calloc(ogs_list_count(&smf_self()->smf_mbs_sess_list) + 1, sizeof(*parts));
    ogs_assert(parts);
    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, other) {
        if (!other->nrf_listed || (released && other == mbs_sess))
            continue;
        if (session_key(other, other_key, sizeof(other_key)) && strcmp(key, other_key) == 0)
            parts[num++] = other;
    }
    qsort(parts, num, sizeof(*parts), compare_area);
    if (num)
        session = build_mbs_session(parts, num);
    ogs_free(parts);
    if (num && !session) {
        ogs_error("The MbsSession of the MBS session [%s] cannot be built", key);
        return;
    }

    kept = ogs_nnrf_mb_smf_find_mbs_session(&nf_info->mb_smf, key);
    if (!session) {
        if (!kept)
            return;
        ogs_nnrf_mb_smf_drop_mbs_session(&nf_info->mb_smf, key);
        op = OpenAPI_patch_operation__remove;
        /* the list has 1..N entries: with the last entry the list goes */
        entry_key = nf_info->mb_smf.num_of_mbs_session ? key : NULL;
        value = NULL;
    } else if (!kept) {
        op = OpenAPI_patch_operation_add;
        if (nf_info->mb_smf.num_of_mbs_session == 0) {
            list = build_list(key, session);
            ogs_assert(list);
            entry_key = NULL;
            value = list;
        } else {
            entry_key = key;
            value = session;
        }
        kept_ok = ogs_nnrf_mb_smf_keep_mbs_session(&nf_info->mb_smf, key, session);
        ogs_assert(kept_ok);
    } else if (strcmp(kept->json, session) != 0) {
        op = OpenAPI_patch_operation_replace;
        entry_key = key;
        value = session;
        kept_ok = ogs_nnrf_mb_smf_keep_mbs_session(&nf_info->mb_smf, key, session);
        ogs_assert(kept_ok);
    } else {
        cJSON_free(session);
        return;
    }

    /* an NF that is not registered registers with the list as it is kept; one that is, is told the change */
    nrf = ogs_sbi_nrf_instance_find_for(mbs);
    if (nrf && OGS_FSM_CHECK(&nrf->sm, ogs_sbi_nf_state_registered)) {
        info_key = ogs_nnrf_mb_smf_info_key(mbs, nf_info);
        ogs_assert(info_key);
        if (!ogs_nnrf_nfm_send_mb_smf_session_update(nrf, op, info_key, entry_key, value))
            ogs_error("NFUpdate of the MBS session [%s] failed", key);
        ogs_free(info_key);
    } else {
        ogs_debug("The MB-SMF is not registered: the MBS session [%s] is in the list for the registration", key);
    }

    if (session)
        cJSON_free(session);
    if (list)
        cJSON_free(list);
}

/* Whether the MBS session needs an entry of its own: not when it is a multicast session the profile has by its TMGI range already */
static bool needs_entry(const smf_mbs_sess_t *mbs_sess, ogs_sbi_nf_instance_t *mbs)
{
    if (!mbs_sess->service_type || ogs_strcasecmp(mbs_sess->service_type, "MULTICAST") != 0)
        return false;
    return mbs_sess->location_dependent || !tmgi_in_range_of_profile(mbs, mbs_sess);
}

void smf_mbs_nrf_session_created(smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    if (!needs_entry(mbs_sess, smf_sbi_mbs_nf_instance()))
        return;
    mbs_sess->nrf_listed = true;
    sync_session(mbs_sess, false);
}

void smf_mbs_nrf_session_changed(smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    if (!mbs_sess->nrf_listed)
        return;
    sync_session(mbs_sess, false);
}

void smf_mbs_nrf_session_released(smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    if (!mbs_sess->nrf_listed)
        return;
    sync_session(mbs_sess, true);
    mbs_sess->nrf_listed = false;
}
