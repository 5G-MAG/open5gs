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
#include <ctype.h>
#include <strings.h>
#include "mbs-binding.h"

/* A copy of a model object through its JSON form, which every generated model supports */
#define DUP(name, src) ({ \
    cJSON *json_ = (src) ? OpenAPI_##name##_convertToJSON((OpenAPI_##name##_t *)(src)) : NULL; \
    OpenAPI_##name##_t *copy_ = json_ ? OpenAPI_##name##_parseFromJSON(json_) : NULL; \
    if (json_) cJSON_Delete(json_); \
    copy_; })

static OGS_LIST(binding_list);

/* the alternative BSF instance of bsf.mbsBinding.alternative */
static struct {
    char *api_root;         /* without the slash that ends it; NULL = none */
    char *nf_id;            /* NULL = none */
    bool permanent;
} alternative;

/* The windows of bsf.mbsBinding.rateLimit and bsf.mbsBinding.overload, and what bsf.mbsBinding.unavailable puts out of service */
typedef struct {
    int requests;           /* 0: off */
    int seconds;
    int64_t window_start;
    int count;
} window_t;

static window_t rate_limit = { 0, 1, 0, 0 };
static window_t overload = { 0, 1, 0, 0 };
static struct {
    bool nf;
    bool service;
} unavailable;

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

    bsf_mbs_binding_set_alternative(NULL, NULL, false);
    bsf_mbs_binding_load_reset();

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

/* TS 23.527 V19.5.0 clause 6.4.2: a newer recovery timestamp of the same PCF tells that it restarted and lost what it had */
static void remove_lost(const char *pcf_id, ogs_time_t recovery_time)
{
    bsf_mbs_binding_t *entry = NULL, *next = NULL;

    ogs_list_for_each_safe(&binding_list, next, entry) {
        const OpenAPI_pcf_mbs_binding_t *held = entry->binding;
        ogs_time_t held_time = 0;

        if (held->pcf_id && !strcmp(held->pcf_id, pcf_id) && held->recovery_time &&
                ogs_sbi_time_from_string(&held_time, held->recovery_time) && held_time < recovery_time) {
            ogs_warn("The PCF [%s] restarted: its MBS session binding [%s] is removed", pcf_id, entry->id);
            ogs_list_remove(&binding_list, entry);
            binding_free(entry);
        }
    }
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

    if (request->pcf_id && request->recovery_time) {
        ogs_time_t recovery_time = 0;

        if (ogs_sbi_time_from_string(&recovery_time, request->recovery_time))
            remove_lost(request->pcf_id, recovery_time);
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

/* An NF instance ID is a UUID in its text form (TS 29.571 clause 5.3.2, NfInstanceId) */
static bool is_nf_instance_id(const char *text)
{
    size_t i;

    if (!text || strlen(text) != 36) return false;
    for (i = 0; i < 36; i++) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (text[i] != '-') return false;
        } else if (!isxdigit((unsigned char)text[i])) {
            return false;
        }
    }
    return true;
}

bool bsf_mbs_binding_set_alternative(const char *api_root, const char *nf_instance_id, bool permanent)
{
    char *root = NULL, *id = NULL;
    const char *host;
    size_t len;

    if (api_root) {
        if (!strncmp(api_root, "https://", 8)) host = api_root + 8;
        else if (!strncmp(api_root, "http://", 7)) host = api_root + 7;
        else return false;
        if (!*host || *host == '/' || strpbrk(api_root, " \t\r\n")) return false;
        if (nf_instance_id && !is_nf_instance_id(nf_instance_id)) return false;
        root = ogs_strdup(api_root);
        ogs_assert(root);
        for (len = strlen(root); len > 0 && root[len - 1] == '/'; len--)
            root[len - 1] = '\0';
        if (nf_instance_id) {
            id = ogs_strdup(nf_instance_id);
            ogs_assert(id);
        }
    }
    if (alternative.api_root) ogs_free(alternative.api_root);
    if (alternative.nf_id) ogs_free(alternative.nf_id);
    alternative.api_root = root;
    alternative.nf_id = id;
    alternative.permanent = root ? permanent : false;
    return true;
}

/* Why: the BSF that does not hold the resource redirects the request to the alternative BSF instance that the operator named,
 * with the URI of the request there and, when known, the instance ID of that BSF.
 * Basis: 3GPP TS 29.521 V19.7.0, clauses 5.3.9.3.2 and 5.3.10.3.2. */
static bool redirect_to_alternative(const char *path_and_query, bsf_mbs_answer_t *answer)
{
    if (!alternative.api_root) return false;
    answer->status = alternative.permanent ? OGS_SBI_HTTP_STATUS_PERMANENT_REDIRECT :
        OGS_SBI_HTTP_STATUS_TEMPORARY_REDIRECT;
    answer->location = ogs_msprintf("%s%s", alternative.api_root, path_and_query);
    ogs_assert(answer->location);
    if (alternative.nf_id) {
        answer->target_nf_id = ogs_msprintf("nfinst=%s", alternative.nf_id);
        ogs_assert(answer->target_nf_id);
    }
    return true;
}

static char *bindings_path(const char *id)
{
    return id ? ogs_msprintf("/%s/%s/%s/%s", OpenAPI_service_name_ToString(OpenAPI_service_name_nbsf_management),
                OGS_SBI_API_V1, OGS_SBI_RESOURCE_NAME_PCF_MBS_BINDINGS, id) :
        ogs_msprintf("/%s/%s/%s", OpenAPI_service_name_ToString(OpenAPI_service_name_nbsf_management),
                OGS_SBI_API_V1, OGS_SBI_RESOURCE_NAME_PCF_MBS_BINDINGS);
}

void bsf_mbs_binding_deregister(const char *id, bsf_mbs_answer_t *answer)
{
    bsf_mbs_binding_t *entry = bsf_mbs_binding_find(id);

    ogs_assert(answer);
    memset(answer, 0, sizeof(*answer));

    if (!entry) {
        if (alternative.api_root && id) {
            char *path = bindings_path(id);

            redirect_to_alternative(path, answer);
            ogs_free(path);
            return;
        }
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

    if (!found && alternative.api_root) {
        char *base = bindings_path(NULL), *encoded = ogs_sbi_url_encode(mbs_session_id), *path;

        ogs_assert(encoded);
        if (supp_feat) {
            char *supp = ogs_sbi_url_encode(supp_feat);

            ogs_assert(supp);
            path = ogs_msprintf("%s?mbs-session-id=%s&supp-feat=%s", base, encoded, supp);
            ogs_free(supp);
        } else {
            path = ogs_msprintf("%s?mbs-session-id=%s", base, encoded);
        }
        redirect_to_alternative(path, answer);
        ogs_free(path);
        ogs_free(encoded);
        ogs_free(base);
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
        /* the recovery timestamp was that of the PCF of the registration */
        if (binding->recovery_time) {
            ogs_free(binding->recovery_time);
            binding->recovery_time = NULL;
        }
    }

    answer->status = OGS_SBI_HTTP_STATUS_OK;
    answer->binding = entry;
    answer->data = representation(entry, NULL);
}

static bool configure_window(window_t *window, int requests, int seconds)
{
    if (requests < 1 || seconds < 1) return false;
    window->requests = requests;
    window->seconds = seconds;
    window->window_start = 0;
    window->count = 0;
    return true;
}

bool bsf_mbs_binding_configure_rate_limit(int requests, int seconds)
{
    return configure_window(&rate_limit, requests, seconds);
}

bool bsf_mbs_binding_configure_overload(int requests, int seconds)
{
    return configure_window(&overload, requests, seconds);
}

bool bsf_mbs_binding_configure_unavailable(const char *value)
{
    typeof(unavailable) parsed = { false, false };
    const char *p = value;
    const char *service = OpenAPI_service_name_ToString(OpenAPI_service_name_nbsf_management);

    if (!value) return false;
    while (*p) {
        size_t len;

        while (*p == ',' || isspace((unsigned char)*p)) p++;
        if (!*p) break;
        len = strcspn(p, ", \t\n\r\v\f");
        if (len == 2 && !strncmp(p, "nf", len)) parsed.nf = true;
        else if (len == strlen(service) && !strncmp(p, service, len)) parsed.service = true;
        else return false;
        p += len;
    }
    unavailable = parsed;
    return true;
}

void bsf_mbs_binding_load_reset(void)
{
    rate_limit = (window_t){ 0, 1, 0, 0 };
    overload = (window_t){ 0, 1, 0, 0 };
    memset(&unavailable, 0, sizeof(unavailable));
}

static void set_retry_after(bsf_mbs_answer_t *answer, const window_t *window, int64_t now)
{
    int64_t left = window->window_start + window->seconds - now;

    snprintf(answer->retry_after, sizeof(answer->retry_after), "%d", (int)(left > 0 ? left : 1));
}

/* A request of the window: a new window starts when the last one is over */
static bool window_exceeded(window_t *window, int64_t now)
{
    if (window->requests <= 0) return false;
    if (!window->window_start || now < window->window_start || now - window->window_start >= window->seconds) {
        window->window_start = now;
        window->count = 0;
    }
    return ++window->count > window->requests;
}

/* Why: a BSF, or its service, that the operator has put out of service answers 500 and tells the consumer to select another; one that
 * is overloaded answers 503, and one that gets excessive traffic answers 429, both with the time to come back. The mandatory codes
 * apply to the DELETE of an Individual PCF for an MBS Session Binding (and to every other method of the resources).
 * Basis: 3GPP TS 29.521 V19.7.0, clause 5.3.10.3.2; 3GPP TS 29.500 V19.7.1, clause 5.2.7.2. */
bool bsf_mbs_binding_check_load(int64_t now, bsf_mbs_answer_t *answer)
{
    ogs_assert(answer);
    memset(answer, 0, sizeof(*answer));

    if (unavailable.nf || unavailable.service) {
        ogs_warn("The %s is not available", unavailable.nf ? "BSF" : "Nbsf_Management service");
        fail(answer, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, unavailable.nf ? "NF_FAILOVER" : "NF_SERVICE_FAILOVER",
                "Internal Server Error");
        return true;
    }
    if (window_exceeded(&overload, now)) {
        ogs_warn("The Nbsf_Management service is overloaded [more than %d requests in %d s]", overload.requests, overload.seconds);
        fail(answer, OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE, "NF_SERVICE_CONGESTION", "Service Unavailable");
        set_retry_after(answer, &overload, now);
        return true;
    }
    if (window_exceeded(&rate_limit, now)) {
        ogs_warn("Too many requests of the Nbsf_Management service [%d in %d s]", rate_limit.requests, rate_limit.seconds);
        fail(answer, OGS_SBI_HTTP_STATUS_TOO_MANY_REQUESTS, "NF_SERVICE_CONGESTION_RISK", "Too Many Requests");
        set_retry_after(answer, &rate_limit, now);
        return true;
    }
    return false;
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
    if (answer->location) ogs_free(answer->location);
    if (answer->target_nf_id) ogs_free(answer->target_nf_id);
    memset(answer, 0, sizeof(*answer));
}

int bsf_mbs_binding_parse_config(ogs_yaml_iter_t *parent)
{
    ogs_yaml_iter_t iter;

    ogs_yaml_iter_recurse(parent, &iter);
    while (ogs_yaml_iter_next(&iter)) {
        const char *key = ogs_yaml_iter_key(&iter);

        if (!strcmp(key, "alternative")) {
            ogs_yaml_iter_t alt_iter;
            const char *api_root = NULL, *nf_id = NULL, *value;
            bool permanent = false;

            ogs_yaml_iter_recurse(&iter, &alt_iter);
            while (ogs_yaml_iter_next(&alt_iter)) {
                const char *alt_key = ogs_yaml_iter_key(&alt_iter);

                value = ogs_yaml_iter_value(&alt_iter);
                if (!strcmp(alt_key, "apiRoot")) {
                    api_root = value;
                } else if (!strcmp(alt_key, "nfInstanceId")) {
                    nf_id = value;
                } else if (!strcmp(alt_key, "redirect")) {
                    if (value && !strcmp(value, "permanent")) permanent = true;
                    else if (value && !strcmp(value, "temporary")) permanent = false;
                    else {
                        ogs_error("`bsf.mbsBinding.alternative.redirect` [%s] is temporary or permanent", value ? value : "");
                        return OGS_ERROR;
                    }
                } else {
                    ogs_error("unknown key `bsf.mbsBinding.alternative.%s`", alt_key);
                    return OGS_ERROR;
                }
            }
            if (!api_root || !bsf_mbs_binding_set_alternative(api_root, nf_id, permanent)) {
                ogs_error("`bsf.mbsBinding.alternative` needs an apiRoot that is an HTTP or HTTPS URI, and its nfInstanceId, when given, "
                        "is a UUID");
                return OGS_ERROR;
            }
        } else if (!strcmp(key, "rateLimit") || !strcmp(key, "overload")) {
            /* Off unless given: more requests than this in a window and the BSF answers 429 (rateLimit) or 503 (overload).
             * No clause says when a BSF has excessive traffic or is overloaded, so the thresholds are the operator's.
             * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.7.2. */
            ogs_yaml_iter_t limit_iter;
            const char *requests = NULL, *seconds = NULL;
            bool is_rate = !strcmp(key, "rateLimit");

            ogs_yaml_iter_recurse(&iter, &limit_iter);
            while (ogs_yaml_iter_next(&limit_iter)) {
                const char *limit_key = ogs_yaml_iter_key(&limit_iter);

                if (!strcmp(limit_key, "requests")) {
                    requests = ogs_yaml_iter_value(&limit_iter);
                } else if (!strcmp(limit_key, "seconds")) {
                    seconds = ogs_yaml_iter_value(&limit_iter);
                } else {
                    ogs_error("unknown key `bsf.mbsBinding.%s.%s`", key, limit_key);
                    return OGS_ERROR;
                }
            }
            if (!requests || !(is_rate ? bsf_mbs_binding_configure_rate_limit(atoi(requests), seconds ? atoi(seconds) : 1) :
                        bsf_mbs_binding_configure_overload(atoi(requests), seconds ? atoi(seconds) : 1))) {
                ogs_error("`bsf.mbsBinding.%s` [requests: %s, seconds: %s] is not acceptable: requests is a positive number and "
                        "seconds, 1 if absent, is a positive number", key, requests ? requests : "", seconds ? seconds : "");
                return OGS_ERROR;
            }
        } else if (!strcmp(key, "unavailable")) {
            /* Nothing is out of service unless given: "nf", or the service nbsf-management, separated by commas or blanks. No clause
             * says when a BSF that still answers is unavailable, so it is the operator's call.
             * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.7.2. */
            const char *value = ogs_yaml_iter_value(&iter);

            if (!bsf_mbs_binding_configure_unavailable(value)) {
                ogs_error("`bsf.mbsBinding.unavailable` [%s] is not acceptable: it names nf, or nbsf-management, separated by commas "
                        "or blanks", value ? value : "");
                return OGS_ERROR;
            }
        } else {
            ogs_error("unknown key `bsf.mbsBinding.%s`", key);
            return OGS_ERROR;
        }
    }
    return OGS_OK;
}
