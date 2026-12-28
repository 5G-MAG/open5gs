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
#include "mbs-config.h"
#include "mbs-nrf.h"
#include "mbs-redirect.h"

/* Another MB-SMF of the MB-SMF set, and its range of TMGIs */
typedef struct other_mb_smf_s {
    ogs_lnode_t lnode;
    char *uri;                  /* apiRoot */
    char *nf_instance_id;
    uint32_t tmgi_first, tmgi_last;
} other_mb_smf_t;

static OGS_LIST(other_list);

/* === Configuration ================================================================================================ */

static bool parse_other(ogs_yaml_iter_t *iter);
static void other_free(other_mb_smf_t *other);

bool smf_mbs_redirect_parse_config(ogs_yaml_iter_t *iter)
{
    ogs_assert(iter);

    if (ogs_yaml_iter_type(iter) != YAML_SEQUENCE_NODE) {
        ogs_error("`smf.mbsRedirect` is not a list");
        return false;
    }
    while (ogs_yaml_iter_next(iter)) {
        ogs_yaml_iter_t item;

        ogs_yaml_iter_recurse(iter, &item);
        if (ogs_yaml_iter_type(&item) != YAML_MAPPING_NODE || !parse_other(&item)) {
            ogs_error("`smf.mbsRedirect` has an entry that is not valid");
            return false;
        }
    }
    return true;
}

static bool parse_other(ogs_yaml_iter_t *iter)
{
    other_mb_smf_t *other = ogs_calloc(1, sizeof(*other));
    const char *uri = NULL, *nf_instance_id = NULL;
    bool has_tmgi_range = false;
    ogs_uuid_t uuid;

    ogs_assert(other);
    while (ogs_yaml_iter_next(iter)) {
        const char *key = ogs_yaml_iter_key(iter);

        ogs_assert(key);
        if (!strcmp(key, "uri")) {
            uri = ogs_yaml_iter_value(iter);
        } else if (!strcmp(key, "nfInstanceId")) {
            nf_instance_id = ogs_yaml_iter_value(iter);
        } else if (!strcmp(key, "tmgiRange")) {
            ogs_yaml_iter_t range_iter;

            ogs_yaml_iter_recurse(iter, &range_iter);
            if (!smf_mbs_nrf_parse_tmgi_range(&range_iter, "smf.mbsRedirect.tmgiRange",
                        &other->tmgi_first, &other->tmgi_last)) {
                ogs_free(other);
                return false;
            }
            has_tmgi_range = true;
        } else {
            ogs_error("unknown key `smf.mbsRedirect.%s`", key);
            ogs_free(other);
            return false;
        }
    }
    if (!smf_mbs_config_is_api_root(uri) || !nf_instance_id || ogs_uuid_parse(&uuid, nf_instance_id) != OGS_OK ||
            !has_tmgi_range) {
        ogs_error("`smf.mbsRedirect` [uri: %s, nfInstanceId: %s] is not acceptable: uri is http(s)://authority, "
                "nfInstanceId is a UUID, and it has a tmgiRange", uri ? uri : "", nf_instance_id ? nf_instance_id : "");
        ogs_free(other);
        return false;
    }
    other->uri = ogs_strdup(uri);
    ogs_assert(other->uri);
    other->nf_instance_id = ogs_strdup(nf_instance_id);
    ogs_assert(other->nf_instance_id);
    ogs_list_add(&other_list, other);
    return true;
}

bool smf_mbs_redirect_config_is_valid(void)
{
    other_mb_smf_t *other = NULL, *next = NULL;
    uint32_t first, last;

    smf_mbs_nrf_tmgi_range(&first, &last);
    ogs_list_for_each(&other_list, other) {
        if (other->tmgi_first <= last && other->tmgi_last >= first) {
            ogs_error("The tmgiRange of `smf.mbsRedirect` [%s] is not apart from `smf.mbsInfo.tmgiRange`", other->uri);
            return false;
        }
        for (next = ogs_list_next(other); next; next = ogs_list_next(next)) {
            if (other->tmgi_first <= next->tmgi_last && other->tmgi_last >= next->tmgi_first) {
                ogs_error("The tmgiRange of two `smf.mbsRedirect` [%s, %s] overlap", other->uri, next->uri);
                return false;
            }
        }
    }
    return true;
}

void smf_mbs_redirect_final(void)
{
    other_mb_smf_t *other = NULL, *next = NULL;

    ogs_list_for_each_safe(&other_list, next, other) {
        ogs_list_remove(&other_list, other);
        other_free(other);
    }
}

static void other_free(other_mb_smf_t *other)
{
    ogs_free(other->uri);
    ogs_free(other->nf_instance_id);
    ogs_free(other);
}

/* === Requests ===================================================================================================== */

static const other_mb_smf_t *find_of_tmgi(const OpenAPI_tmgi_t *Tmgi);
static bool redirect(ogs_sbi_stream_t *stream, const ogs_sbi_message_t *message, const other_mb_smf_t *other);
static char *build_tmgi_list_query(OpenAPI_list_t *tmgi_list);

/*
 * [Implementation-defined] Jaime (UPV): TS 29.532 V19.3.0 allows 307 and 308 in each operation and says no more of when.
 * It is a 307: the request is for another MB-SMF by the TMGI in its content, and the next one to that URI may not be.
 */
bool smf_mbs_redirect_tmgis(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, OpenAPI_list_t *tmgi_list)
{
    const other_mb_smf_t *other = NULL;
    OpenAPI_lnode_t *node = NULL;

    ogs_assert(stream);
    ogs_assert(message);

    /* only one MB-SMF can answer the request: that of all its TMGIs */
    OpenAPI_list_for_each(tmgi_list, node) {
        const other_mb_smf_t *of_this = node->data ? find_of_tmgi(node->data) : NULL;

        if (!of_this || (other && of_this != other))
            return false;
        other = of_this;
    }
    return redirect(stream, message, other);
}

bool smf_mbs_redirect_session_id(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message,
        const OpenAPI_mbs_session_id_t *mbs_session_id)
{
    ogs_assert(stream);
    ogs_assert(message);
    ogs_assert(mbs_session_id);

    /* an MBS session in release is still known */
    if (smf_mbs_sess_find_by_mbs_session_id((OpenAPI_mbs_session_id_t *)mbs_session_id, false, 0))
        return false;
    return redirect(stream, message, mbs_session_id->tmgi ? find_of_tmgi(mbs_session_id->tmgi) : NULL);
}

/* The MB-SMF of a TMGI; NULL if it is this one, or none */
static const other_mb_smf_t *find_of_tmgi(const OpenAPI_tmgi_t *Tmgi)
{
    other_mb_smf_t *other = NULL;
    ogs_tmgi_t tmgi, *found = NULL;

    memset(&tmgi, 0, sizeof(tmgi));
    ogs_sbi_parse_tmgi(&tmgi, (OpenAPI_tmgi_t *)Tmgi);
    found = smf_tmgi_find_by_tmgi(&tmgi);
    if (found && !smf_tmgi_is_expired(found))
        return NULL;
    ogs_list_for_each(&other_list, other)
        if (smf_mbs_nrf_tmgi_is_of_range(&tmgi, other->tmgi_first, other->tmgi_last))
            return other;
    return NULL;
}

/*
 * TS 29.532 V19.3.0 clause 6.2.10: “If an MB-SMF within an MB-SMF set redirects a service request to a different MB-SMF of the set using an 307 Temporary Redirect or 308 Permanent Redirect status code, the identity of the new MB-SMF towards which the service request is redirected shall be indicated in the 3gpp-Sbi-Target-Nf-Id header of the 307 Temporary Redirect or 308 Permanent Redirect response”
 */
static bool redirect(ogs_sbi_stream_t *stream, const ogs_sbi_message_t *message, const other_mb_smf_t *other)
{
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;
    char *location = NULL, *target = NULL, *query = NULL;

    if (!other)
        return false;

    query = build_tmgi_list_query(message->param.tmgi_list);
    location = ogs_msprintf("%s%s%s", other->uri, message->h.uri, query ? query : "");
    ogs_assert(location);
    /* TS 29.500 V19.7.1 clause 5.2.3.2.13 */
    target = ogs_msprintf("nfinst=%s", other->nf_instance_id);
    ogs_assert(target);
    ogs_info("[%s] %s: redirected to the MB-SMF [%s]", message->h.method, message->h.uri, other->uri);

    memset(&sendmsg, 0, sizeof(sendmsg));
    sendmsg.http.location = location;
    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_TEMPORARY_REDIRECT);
    ogs_assert(response);
    ogs_sbi_header_set(response->http.headers, OGS_SBI_CUSTOM_TARGET_NF_ID, target);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));

    ogs_free(target);
    ogs_free(location);
    if (query)
        ogs_free(query);
    return true;
}

/* The only query parameter of these requests, that of the TMGI Deallocate. NULL without it. */
static char *build_tmgi_list_query(OpenAPI_list_t *tmgi_list)
{
    cJSON *array = NULL;
    OpenAPI_lnode_t *node = NULL;
    char *value = NULL, *encoded = NULL, *query = NULL;

    if (!tmgi_list)
        return NULL;
    array = cJSON_CreateArray();
    ogs_assert(array);
    OpenAPI_list_for_each(tmgi_list, node)
        cJSON_AddItemToArray(array, OpenAPI_tmgi_convertToJSON(node->data));
    value = cJSON_PrintUnformatted(array);
    ogs_assert(value);
    cJSON_Delete(array);
    encoded = ogs_sbi_url_encode(value);
    ogs_assert(encoded);
    cJSON_free(value);
    query = ogs_msprintf("?%s=%s", OGS_SBI_PARAM_TMGI_LIST, encoded);
    ogs_assert(query);
    ogs_free(encoded);
    return query;
}
