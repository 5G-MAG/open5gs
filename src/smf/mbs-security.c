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

#include "mbs-security.h"
#include "mbs-subsc-context.h"
#include "namf-handler.h"

/* TS 29.571 V19.8.0 clause 5.9.4.12: "The key of the map shall be a (unique) valid JSON string per clause 7 of IETF RFC 8259
 * [78], with a maximum of 32 characters" */
#define MAX_MAP_KEY_LEN 32

/* Whether \p text is the base64 of \p size octets */
static bool is_base64_of(const char *text, int size)
{
    static const char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t len = strlen(text), used = strspn(text, digits);

    return len == (size_t)(size + 2) / 3 * 4 && used == (size_t)(size * 8 + 5) / 6 && strspn(text + used, "=") == len - used;
}

static const char *key_info_fault(const OpenAPI_mbs_key_info_t *info)
{
    if (!info->key_domain_id || !is_base64_of(info->key_domain_id, 3))
        return "a [keyDomainId] of [mbsSecurityContext] is not the base64 of 3 octets";
    if (!info->msk_id || !is_base64_of(info->msk_id, 4))
        return "an [mskId] of [mbsSecurityContext] is not the base64 of 4 octets";
    /* TS 29.571 V19.8.0 clause 5.9.4.13: "The IE shall not be present when MBSTF requests updated MSK from MBSF after, e.g.
     * lifetime expiry. Shall be present otherwise." */
    if (!info->msk || !is_base64_of(info->msk, 16))
        return "an [msk] of [mbsSecurityContext] is not the base64 of 16 octets";
    if (info->msk_lifetime && !smf_is_date_time(info->msk_lifetime))
        return "an [mskLifetime] of [mbsSecurityContext] is not a date-time";
    if (info->mtk_id && !is_base64_of(info->mtk_id, 2))
        return "an [mtkId] of [mbsSecurityContext] is not the base64 of 2 octets";
    if (info->mtk && !is_base64_of(info->mtk, 16))
        return "an [mtk] of [mbsSecurityContext] is not the base64 of 16 octets";
    if (!info->mtk != !info->mtk_id)
        return "[mtk] and [mtkId] of [mbsSecurityContext] go together";
    return NULL;
}

bool smf_mbs_security_context_is_valid(const OpenAPI_mbs_security_context_t *context, const char **fault)
{
    OpenAPI_lnode_t *node = NULL;

    ogs_assert(context);
    ogs_assert(fault);

    *fault = NULL;
    if (!context->key_list || context->key_list->count == 0) {
        *fault = "[mbsSecurityContext] has no entry in [keyList]";
        return false;
    }
    OpenAPI_list_for_each(context->key_list, node) {
        const OpenAPI_map_t *map = node->data;

        if (!map || !map->key || strlen(map->key) > MAX_MAP_KEY_LEN)
            *fault = "a key of the [keyList] of [mbsSecurityContext] has more than 32 characters";
        else if (!map->value)
            *fault = "an entry of the [keyList] of [mbsSecurityContext] has no key information";
        else
            *fault = key_info_fault(map->value);
        if (*fault)
            return false;
    }
    return true;
}

static bool are_equal(OpenAPI_mbs_security_context_t *a, OpenAPI_mbs_security_context_t *b)
{
    cJSON *json_a = NULL, *json_b = NULL;
    bool equal = false;

    if (!a || !b)
        return a == b;
    json_a = OpenAPI_mbs_security_context_convertToJSON(a);
    json_b = OpenAPI_mbs_security_context_convertToJSON(b);
    equal = json_a && json_b && cJSON_Compare(json_a, json_b, true);
    cJSON_Delete(json_a);
    cJSON_Delete(json_b);
    return equal;
}

static bool is_same_mbs_session(const smf_mbs_sess_t *a, const smf_mbs_sess_t *b)
{
    return a == b || (a->location_dependent && b->location_dependent && a->tmgi && a->tmgi == b->tmgi);
}

bool smf_mbs_sess_set_security_context(smf_mbs_sess_t *mbs_sess, OpenAPI_mbs_security_context_t *context)
{
    smf_mbs_sess_t *part = NULL;
    bool changed = false;

    ogs_assert(mbs_sess);

    /* [Implementation-defined] Jaime (UPV): the parts of a location dependent MBS session have one security context, that of
     * the last request. TS 23.247 V19.3.0 clause 6.13 has one for the MBS session: "The multicast session security context,
     * as defined in TS 33.501 [20], is used to protect MBS traffic of an MBS session." */
    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, part) {
        if (!is_same_mbs_session(part, mbs_sess) || are_equal(part->mbs_security_context, context))
            continue;
        if (part->mbs_security_context)
            OpenAPI_mbs_security_context_free(part->mbs_security_context);
        part->mbs_security_context = context ? OpenAPI_mbs_security_context_copy(NULL, context) : NULL;
        changed = true;
        if (context)
            smf_mbs_send_security_context_update(part);
    }
    /* TS 23.247 V19.3.0 clause 6.13: "When the MSK needs to be updated, MBSF shall send the updated multicast session security
     * context to the MB-SMF, and then the MB-SMF shall trigger the session update as specified in clause 7.2.6 to provide the
     * updated multicast session security context to the UEs in the related MBS session." */
    if (changed && !mbs_sess->context_copy_id)
        smf_mbs_context_report(mbs_sess, SMF_MBS_CONTEXT_EVENT(SECURITY_INFO), NULL);
    return changed;
}

void smf_mbs_sess_share_security_context(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_sess_t *part = NULL;

    ogs_assert(mbs_sess);

    if (mbs_sess->mbs_security_context)
        return;
    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, part) {
        if (part != mbs_sess && is_same_mbs_session(part, mbs_sess) && part->mbs_security_context) {
            mbs_sess->mbs_security_context = OpenAPI_mbs_security_context_copy(NULL, part->mbs_security_context);
            return;
        }
    }
}
