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

#include <arpa/inet.h>
#include <strings.h>
#include "mbs-binding.h"

/* A copy of a model object through its JSON form, which every generated model supports */
#define DUP(name, src) ({ \
    cJSON *json_ = (src) ? OpenAPI_##name##_convertToJSON((OpenAPI_##name##_t *)(src)) : NULL; \
    OpenAPI_##name##_t *copy_ = json_ ? OpenAPI_##name##_parseFromJSON(json_) : NULL; \
    if (json_) cJSON_Delete(json_); \
    copy_; })

static OGS_LIST(binding_list);

static void binding_free(bsf_mbs_binding_t *entry)
{
    if (entry->id) ogs_free(entry->id);
    if (entry->binding) OpenAPI_pcf_mbs_binding_free(entry->binding);
    ogs_free(entry);
}

void bsf_mbs_binding_init(void)
{
    ogs_list_init(&binding_list);
}

void bsf_mbs_binding_final(void)
{
    bsf_mbs_binding_t *entry, *next;

    ogs_list_for_each_safe(&binding_list, next, entry) {
        ogs_list_remove(&binding_list, entry);
        binding_free(entry);
    }
}

bsf_mbs_binding_t *bsf_mbs_binding_find(const char *id)
{
    bsf_mbs_binding_t *entry;

    if (!id) return NULL;
    ogs_list_for_each(&binding_list, entry)
        if (!strcmp(entry->id, id)) return entry;
    return NULL;
}

static void fail(bsf_mbs_answer_t *answer, int status, const char *cause, const char *title)
{
    answer->status = status;
    answer->cause = cause;
    answer->title = title;
}

/* An address in its textual forms is the same address when it parses to the same bytes */
static bool addr_equal(const char *a, const char *b)
{
    struct in_addr a4, b4;
    struct in6_addr a6, b6;

    if (!a || !b) return !a && !b;
    if (inet_pton(AF_INET, a, &a4) == 1 && inet_pton(AF_INET, b, &b4) == 1) return a4.s_addr == b4.s_addr;
    if (inet_pton(AF_INET6, a, &a6) == 1 && inet_pton(AF_INET6, b, &b6) == 1) return !memcmp(&a6, &b6, sizeof(a6));
    return !strcasecmp(a, b);
}

static bool ip_addr_equal(const OpenAPI_ip_addr_t *a, const OpenAPI_ip_addr_t *b)
{
    if (!a || !b) return !a && !b;
    return addr_equal(a->ipv4_addr, b->ipv4_addr) && addr_equal(a->ipv6_addr, b->ipv6_addr);
}

static bool str_equal(const char *a, const char *b)
{
    if (!a || !b) return !a && !b;
    return !strcasecmp(a, b);
}

/* The MBS Session ID names a session by its TMGI or by its source specific multicast address.
 * Basis: 3GPP TS 29.571 V19.7.0, clause 5.9.4.1. */
static bool session_ok(const OpenAPI_mbs_session_id_t *id)
{
    if (!id) return false;
    if (id->tmgi)
        return id->tmgi->mbs_service_id && id->tmgi->plmn_id && id->tmgi->plmn_id->mcc && id->tmgi->plmn_id->mnc;
    if (id->ssm)
        return id->ssm->dest_ip_addr && (id->ssm->dest_ip_addr->ipv4_addr || id->ssm->dest_ip_addr->ipv6_addr);
    return false;
}

static bool identity_same(const OpenAPI_mbs_session_id_t *a, const OpenAPI_mbs_session_id_t *b)
{
    if (a->tmgi && b->tmgi)
        return str_equal(a->tmgi->mbs_service_id, b->tmgi->mbs_service_id) &&
            str_equal(a->tmgi->plmn_id->mcc, b->tmgi->plmn_id->mcc) &&
            str_equal(a->tmgi->plmn_id->mnc, b->tmgi->plmn_id->mnc);
    if (a->ssm && b->ssm)
        return ip_addr_equal(a->ssm->source_ip_addr, b->ssm->source_ip_addr) &&
            ip_addr_equal(a->ssm->dest_ip_addr, b->ssm->dest_ip_addr);
    return false;
}

/* The same "mbsSessionId" attribute value: the NID is part of the value */
static bool session_equal(const OpenAPI_mbs_session_id_t *a, const OpenAPI_mbs_session_id_t *b)
{
    return identity_same(a, b) && str_equal(a->nid, b->nid);
}

/* A query without a NID matches the sessions of every NID; with one it matches only that NID */
static bool session_matches(const OpenAPI_mbs_session_id_t *query, const OpenAPI_mbs_session_id_t *stored)
{
    return identity_same(query, stored) && (!query->nid || str_equal(query->nid, stored->nid));
}

static bool has_address(const OpenAPI_pcf_mbs_binding_t *b)
{
    return b->pcf_fqdn || (b->pcf_ip_end_points && b->pcf_ip_end_points->count > 0);
}

static void free_end_points(OpenAPI_list_t *list)
{
    OpenAPI_lnode_t *node;

    if (!list) return;
    OpenAPI_list_for_each(list, node)
        OpenAPI_ip_end_point_free(node->data);
    OpenAPI_list_free(list);
}

static OpenAPI_list_t *dup_end_points(const OpenAPI_list_t *src)
{
    OpenAPI_list_t *list = OpenAPI_list_create();
    OpenAPI_lnode_t *node;

    ogs_assert(list);
    OpenAPI_list_for_each(src, node) {
        OpenAPI_ip_end_point_t *copy = DUP(ip_end_point, node->data);

        ogs_assert(copy);
        OpenAPI_list_add(list, copy);
    }
    return list;
}

/* What the BSF answers with: the binding without the recovery timestamp, which only the registration carries, and with
 * the features that both sides support when the consumer offered features.
 * Basis: 3GPP TS 29.521 V19.7.0, clause 5.6.2.15. */
static OpenAPI_pcf_mbs_binding_t *representation(const bsf_mbs_binding_t *entry, const char *offered)
{
    OpenAPI_pcf_mbs_binding_t *data = DUP(pcf_mbs_binding, entry->binding);

    ogs_assert(data);
    if (data->recovery_time) {
        ogs_free(data->recovery_time);
        data->recovery_time = NULL;
    }
    if (data->supp_feat) {
        ogs_free(data->supp_feat);
        data->supp_feat = NULL;
    }
    if (offered) {
        uint64_t negotiated = ogs_uint64_from_string_hexadecimal((char *)offered) & BSF_MBS_FEATURES_SUPPORTED;

        data->supp_feat = negotiated ? ogs_uint64_to_string(negotiated) : ogs_strdup("0");
        ogs_assert(data->supp_feat);
    }
    return data;
}

void bsf_mbs_binding_register(const OpenAPI_pcf_mbs_binding_t *request, bsf_mbs_answer_t *answer)
{
    bsf_mbs_binding_t *entry;
    OpenAPI_mbs_binding_resp_t resp;
    ogs_uuid_t uuid;
    char id[OGS_UUID_FORMATTED_LENGTH + 1];

    ogs_assert(request);
    ogs_assert(answer);
    memset(answer, 0, sizeof(*answer));

    if (!session_ok(request->mbs_session_id)) {
        fail(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "MANDATORY_IE_INCORRECT", "Invalid mbsSessionId");
        return;
    }
    if (!has_address(request)) {
        fail(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "MANDATORY_IE_MISSING", "No pcfFqdn and no pcfIpEndPoints");
        return;
    }

    ogs_list_for_each(&binding_list, entry) {
        if (!session_equal(entry->binding->mbs_session_id, request->mbs_session_id)) continue;

        /* The existing binding is answered with the PCF that holds it.
         * Basis: 3GPP TS 29.521 V19.7.0, clause 4.2.2.4. */
        fail(answer, OGS_SBI_HTTP_STATUS_FORBIDDEN, "EXISTING_BINDING_INFO_FOUND", "Existing binding information");
        answer->binding = entry;
        memset(&resp, 0, sizeof(resp));
        resp.pcf_fqdn = entry->binding->pcf_fqdn;
        resp.pcf_ip_end_points = entry->binding->pcf_ip_end_points;
        answer->existing = OpenAPI_mbs_binding_resp_convertToJSON(&resp);
        ogs_assert(answer->existing);
        return;
    }

    entry = ogs_calloc(1, sizeof(*entry));
    ogs_assert(entry);
    ogs_uuid_get(&uuid);
    ogs_uuid_format(id, &uuid);
    entry->id = ogs_strdup(id);
    entry->binding = DUP(pcf_mbs_binding, request);
    ogs_assert(entry->binding);
    if (entry->binding->supp_feat) {
        ogs_free(entry->binding->supp_feat);
        entry->binding->supp_feat = NULL;
    }
    ogs_list_add(&binding_list, entry);

    answer->status = OGS_SBI_HTTP_STATUS_CREATED;
    answer->binding = entry;
    answer->data = representation(entry, request->supp_feat);
}

void bsf_mbs_binding_deregister(const char *id, bsf_mbs_answer_t *answer)
{
    bsf_mbs_binding_t *entry = bsf_mbs_binding_find(id);

    ogs_assert(answer);
    memset(answer, 0, sizeof(*answer));

    if (!entry) {
        fail(answer, OGS_SBI_HTTP_STATUS_NOT_FOUND, NULL, "No such binding");
        return;
    }
    ogs_list_remove(&binding_list, entry);
    binding_free(entry);
    answer->status = OGS_SBI_HTTP_STATUS_NO_CONTENT;
}

void bsf_mbs_binding_discover(const char *mbs_session_id, const char *supp_feat, bsf_mbs_answer_t *answer)
{
    OpenAPI_mbs_session_id_t *query = NULL;
    bsf_mbs_binding_t *entry, *found = NULL;
    cJSON *json;
    int matches = 0;

    ogs_assert(answer);
    memset(answer, 0, sizeof(*answer));

    if (!mbs_session_id) {
        fail(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "MANDATORY_QUERY_PARAM_MISSING", "No mbs-session-id");
        return;
    }
    json = cJSON_Parse(mbs_session_id);
    if (json) {
        query = OpenAPI_mbs_session_id_parseFromJSON(json);
        cJSON_Delete(json);
    }
    if (!session_ok(query)) {
        if (query) OpenAPI_mbs_session_id_free(query);
        fail(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "MANDATORY_QUERY_PARAM_INCORRECT", "Invalid mbs-session-id");
        return;
    }

    ogs_list_for_each(&binding_list, entry) {
        if (session_matches(query, entry->binding->mbs_session_id)) {
            found = entry;
            matches++;
        }
    }
    OpenAPI_mbs_session_id_free(query);

    if (matches > 1) {
        fail(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "MULTIPLE_BINDING_INFO_FOUND", "More than one binding");
        return;
    }

    answer->status = OGS_SBI_HTTP_STATUS_OK;
    answer->list = OpenAPI_list_create();
    ogs_assert(answer->list);
    if (found) {
        answer->binding = found;
        OpenAPI_list_add(answer->list, representation(found, supp_feat));
    }
}

void bsf_mbs_binding_update(const char *id, const OpenAPI_pcf_mbs_binding_patch_t *request, bsf_mbs_answer_t *answer)
{
    bsf_mbs_binding_t *entry = bsf_mbs_binding_find(id);
    OpenAPI_pcf_mbs_binding_t *binding;
    bool fqdn, end_points;

    ogs_assert(request);
    ogs_assert(answer);
    memset(answer, 0, sizeof(*answer));

    if (!entry) {
        fail(answer, OGS_SBI_HTTP_STATUS_NOT_FOUND, NULL, "No such binding");
        return;
    }
    binding = entry->binding;

    if (!request->pcf_fqdn && !request->pcf_ip_end_points && !request->pcf_id) {
        answer->status = OGS_SBI_HTTP_STATUS_NO_CONTENT;
        answer->binding = entry;
        return;
    }

    /* A modification leaves the binding with an address of the PCF, as the registration requires */
    fqdn = request->pcf_fqdn ? true : binding->pcf_fqdn != NULL;
    end_points = request->pcf_ip_end_points ? request->pcf_ip_end_points->count > 0 :
        (binding->pcf_ip_end_points && binding->pcf_ip_end_points->count > 0);
    if (!fqdn && !end_points) {
        fail(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "MANDATORY_IE_INCORRECT", "No pcfFqdn and no pcfIpEndPoints");
        return;
    }

    if (request->pcf_fqdn) {
        if (binding->pcf_fqdn) ogs_free(binding->pcf_fqdn);
        binding->pcf_fqdn = ogs_strdup(request->pcf_fqdn);
        ogs_assert(binding->pcf_fqdn);
    }
    if (request->pcf_ip_end_points) {
        free_end_points(binding->pcf_ip_end_points);
        binding->pcf_ip_end_points = dup_end_points(request->pcf_ip_end_points);
    }
    if (request->pcf_id) {
        if (binding->pcf_id) ogs_free(binding->pcf_id);
        binding->pcf_id = ogs_strdup(request->pcf_id);
        ogs_assert(binding->pcf_id);
    }

    answer->status = OGS_SBI_HTTP_STATUS_OK;
    answer->binding = entry;
    answer->data = representation(entry, NULL);
}

void bsf_mbs_answer_clear(bsf_mbs_answer_t *answer)
{
    OpenAPI_lnode_t *node;

    if (answer->data) OpenAPI_pcf_mbs_binding_free(answer->data);
    if (answer->list) {
        OpenAPI_list_for_each(answer->list, node)
            OpenAPI_pcf_mbs_binding_free(node->data);
        OpenAPI_list_free(answer->list);
    }
    if (answer->existing) cJSON_Delete(answer->existing);
    memset(answer, 0, sizeof(*answer));
}
