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
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include "nudm-pp.h"

#define PP_DATA             "pp-data"
#define PP_DATA_STORE       "pp-data-store"
#define SOR_INFO            "sorInfo"
#define CAG_INFO            "cagProvisionInfo"
#define STATIC_IP_PARAMS    "staticUeIpAddressParams"
#define COMM_CHARS          "communicationCharacteristics"

/* what the UDM holds: the PpData of a UE under its ueId, and the entry of an AF under "ueId/afInstanceId" */
typedef struct pp_item_s {
    char *key;      /* the key of the hash too */
    char *text;     /* the JSON document */
} pp_item_t;

static ogs_hash_t *store;

static char *key_of(const char *ue_id, const char *af_instance_id)
{
    return af_instance_id ? ogs_msprintf("%s/%s", ue_id, af_instance_id) : ogs_strdup(ue_id);
}

static const char *stored(const char *key)
{
    pp_item_t *item = store ? ogs_hash_get(store, key, OGS_HASH_KEY_STRING) : NULL;

    return item ? item->text : NULL;
}

static void drop(pp_item_t *item)
{
    ogs_hash_set(store, item->key, OGS_HASH_KEY_STRING, NULL);
    ogs_free(item->key);
    ogs_free(item->text);
    ogs_free(item);
}

/* Keeps \p text (NULL: removes) under \p key; the former document goes */
static void keep(const char *key, const char *text)
{
    pp_item_t *item = store ? ogs_hash_get(store, key, OGS_HASH_KEY_STRING) : NULL;

    if (!text) {
        if (item)
            drop(item);
        return;
    }
    if (!item) {
        if (!store)
            store = ogs_hash_make();
        ogs_assert(store);
        item = ogs_calloc(1, sizeof(*item));
        ogs_assert(item);
        item->key = ogs_strdup(key);
        ogs_assert(item->key);
        ogs_hash_set(store, item->key, OGS_HASH_KEY_STRING, item);
    } else {
        ogs_free(item->text);
    }
    item->text = ogs_strdup(text);
    ogs_assert(item->text);
}

/* ---- the authorization of the AFs and of the MTC providers ---------------------------------------------------------------- */

#define PP_MAX_AUTHORIZED   64

static struct {
    bool af_check, mtc_check;
    char *af[PP_MAX_AUTHORIZED];
    int num_of_af;
    char *mtc[PP_MAX_AUTHORIZED];
    int num_of_mtc;
} authorized;

static bool authorize_add(char **list, int *num, const char *value)
{
    int i;

    if (!value || !*value || *num >= PP_MAX_AUTHORIZED)
        return false;
    for (i = 0; i < *num; i++)
        if (!strcmp(list[i], value))
            return false;
    list[(*num)++] = ogs_strdup(value);
    return true;
}

bool udm_pp_authorize_af_configure(const char *af_instance_id)
{
    authorized.af_check = true;
    return authorize_add(authorized.af, &authorized.num_of_af, af_instance_id);
}

bool udm_pp_authorize_mtc_provider_configure(const char *mtc_provider)
{
    authorized.mtc_check = true;
    return authorize_add(authorized.mtc, &authorized.num_of_mtc, mtc_provider);
}

void udm_pp_authorization_reset(void)
{
    int i;

    for (i = 0; i < authorized.num_of_af; i++)
        ogs_free(authorized.af[i]);
    for (i = 0; i < authorized.num_of_mtc; i++)
        ogs_free(authorized.mtc[i]);
    memset(&authorized, 0, sizeof(authorized));
}

/*
 * If configured to perform AF authorization check and if AF Instance ID is received in the request, the UDM checks whether the AF is
 * allowed to perform the operation; otherwise it skips the check; the same for the MTC Provider. An AF or an MTC provider that is not
 * allowed gets 403 with the application error AF_NOT_ALLOWED or MTC_PROVIDER_NOT_ALLOWED.
 * Basis: 3GPP TS 29.503 V19.7.0, clause 5.6.2.2.2.
 */
int udm_pp_authorize(const char *af_instance_id, const char *mtc_provider, const char **cause)
{
    int i;
    bool allowed;

    if (authorized.af_check && af_instance_id) {
        for (allowed = false, i = 0; i < authorized.num_of_af; i++)
            if (!strcmp(authorized.af[i], af_instance_id))
                allowed = true;
        if (!allowed) {
            *cause = "AF_NOT_ALLOWED";
            return OGS_SBI_HTTP_STATUS_FORBIDDEN;
        }
    }
    if (authorized.mtc_check && mtc_provider) {
        for (allowed = false, i = 0; i < authorized.num_of_mtc; i++)
            if (!strcmp(authorized.mtc[i], mtc_provider))
                allowed = true;
        if (!allowed) {
            *cause = "MTC_PROVIDER_NOT_ALLOWED";
            return OGS_SBI_HTTP_STATUS_FORBIDDEN;
        }
    }
    return 0;
}

static const char *query(const ogs_sbi_request_t *request, const char *name)
{
    return request->http.params ? ogs_hash_get(request->http.params, name, OGS_HASH_KEY_STRING) : NULL;
}

/* The MTC provider that a PpDataEntry names: its mtcProviderInformation */
static const char *entry_mtc_provider(const cJSON *doc)
{
    const cJSON *mtc = cJSON_GetObjectItemCaseSensitive(doc, "mtcProviderInformation");

    return cJSON_IsString(mtc) ? mtc->valuestring : NULL;
}

void udm_nudm_pp_final(void)
{
    udm_pp_authorization_reset();

    ogs_hash_index_t *hi = NULL;

    if (!store)
        return;
    while ((hi = ogs_hash_first(store)) != NULL)
        drop(ogs_hash_this_val(hi));
    ogs_hash_destroy(store);
    store = NULL;
}

/* ---- the notes of the PpData ---------------------------------------------------------------------------------------------- */

/* The key of a static IP address assignment: the DNN and the S-NSSAI */
static char *static_ip_key(const cJSON *entry)
{
    const cJSON *dnn = cJSON_GetObjectItemCaseSensitive(entry, "dnn");
    const cJSON *snssai = cJSON_GetObjectItemCaseSensitive(entry, "snssai");
    const cJSON *sst = cJSON_GetObjectItemCaseSensitive(snssai, "sst");
    const cJSON *sd = cJSON_GetObjectItemCaseSensitive(snssai, "sd");

    if (!cJSON_IsString(dnn) || !cJSON_IsObject(snssai) || !cJSON_IsNumber(sst))
        return NULL;

    return ogs_msprintf("%s|%d|%s", dnn->valuestring, (int)sst->valuedouble, cJSON_IsString(sd) ? sd->valuestring : "");
}

int udm_pp_check_patch(const cJSON *patch, const char **detail, const char **cause)
{
    const cJSON *params = NULL, *entry = NULL, *other = NULL;
    int index = 0;

    if (!cJSON_IsObject(patch)) {
        *detail = "PpData";
        *cause = "MANDATORY_IE_INCORRECT";
        return OGS_SBI_HTTP_STATUS_BAD_REQUEST;
    }

    /*
     * In the staticUeIpAddressParams array, there is at most one entry for a given DNN and S-NSSAI pair.
     * Basis: 3GPP TS 29.503 V19.7.0, clause 6.5.6.2.2.
     */
    params = cJSON_GetObjectItemCaseSensitive(patch, STATIC_IP_PARAMS);
    if (!params || cJSON_IsNull(params))
        return 0;
    if (!cJSON_IsArray(params)) {
        *detail = STATIC_IP_PARAMS;
        *cause = "MANDATORY_IE_INCORRECT";
        return OGS_SBI_HTTP_STATUS_BAD_REQUEST;
    }
    cJSON_ArrayForEach(entry, params) {
        char *key = static_ip_key(entry);
        int next = 0;

        if (!key) {
            *detail = STATIC_IP_PARAMS;
            *cause = "MANDATORY_IE_INCORRECT";
            return OGS_SBI_HTTP_STATUS_BAD_REQUEST;
        }
        cJSON_ArrayForEach(other, params) {
            char *other_key = NULL;

            if (next++ <= index)
                continue;
            other_key = static_ip_key(other);
            if (other_key && !strcmp(key, other_key)) {
                ogs_free(other_key);
                ogs_free(key);
                *detail = STATIC_IP_PARAMS;
                *cause = "OPTIONAL_IE_INCORRECT";
                return OGS_SBI_HTTP_STATUS_BAD_REQUEST;
            }
            if (other_key)
                ogs_free(other_key);
        }
        ogs_free(key);
        index++;
    }

    return 0;
}

/*
 * If the UDM is not able to immediately (after conducting integrity protection with the AUSF) convey the received Steering of Roaming
 * information to the concerned UE for any reason, it discards it. This UDM has no Nausf_SORProtection client and so conveys none.
 * Basis: 3GPP TS 29.503 V19.7.0, clause 6.5.6.2.2.
 */
bool udm_pp_discard_sor(cJSON *patch)
{
    if (!cJSON_IsObject(patch) || !cJSON_HasObjectItem(patch, SOR_INFO))
        return false;
    cJSON_DeleteItemFromObjectCaseSensitive(patch, SOR_INFO);

    return true;
}

/*
 * The provision of CAG information is only applicable to the non-roaming scenario, i.e. the CAG provision information is only applied
 * to the HPLMN.
 * Basis: 3GPP TS 29.503 V19.7.0, clause 6.5.6.2.2.
 */
bool udm_pp_cag_applies(const ogs_plmn_id_t *serving)
{
    /* a UE that no AMF serves (yet) is in no VPLMN */
    if (!serving || ogs_plmn_id_mcc(serving) == 0 || ogs_plmn_id_mnc(serving) == 0)
        return true;

    return !ogs_sbi_plmn_id_in_vplmn((ogs_plmn_id_t *)serving);
}

/*
 * If multiple AFs from different MTC providers are expected to provision this information for a given UE, PpDataEntry shall be used for
 * such provisioning: the UDM keeps the communication characteristics of the PpData and those of the entries apart, and refuses the
 * information that conflicts with what the other way of provisioning holds.
 * Basis: 3GPP TS 29.503 V19.7.0, clause 6.5.6.2.2.
 */
static bool has_comm_chars(const char *text)
{
    cJSON *doc = text ? cJSON_Parse(text) : NULL;
    bool has = cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(doc, COMM_CHARS));

    cJSON_Delete(doc);
    return has;
}

/* Whether an entry of an AF for \p ue_id holds communication characteristics */
static bool entries_have_comm_chars(const char *ue_id)
{
    ogs_hash_index_t *hi = NULL;
    size_t len = strlen(ue_id);

    if (!store)
        return false;
    for (hi = ogs_hash_first(store); hi; hi = ogs_hash_next(hi)) {
        const pp_item_t *item = ogs_hash_this_val(hi);

        if (!strncmp(item->key, ue_id, len) && item->key[len] == '/' && has_comm_chars(item->text))
            return true;
    }

    return false;
}

bool udm_nudm_pp_is_request(const char *uri)
{
    const char *p = uri;
    const char *name = OpenAPI_service_name_ToString(OpenAPI_service_name_nudm_pp);
    size_t len = name ? strlen(name) : 0;

    if (!p || !len)
        return false;
    if (*p != '/') {
        /* scheme://authority/path */
        p = strstr(p, "://");
        p = p ? strchr(p + 3, '/') : NULL;
        if (!p)
            return false;
    }
    p++;

    return !strncmp(p, name, len) && (p[len] == '/' || p[len] == '\0' || p[len] == '?');
}

/* ---- the resources -------------------------------------------------------------------------------------------------------- */

static void send_json(ogs_sbi_stream_t *stream, int status, const char *location, const char *body)
{
    ogs_sbi_response_t *response = ogs_sbi_response_new();

    ogs_assert(response);
    response->status = status;
    if (body) {
        response->http.content = ogs_strdup(body);
        ogs_assert(response->http.content);
        response->http.content_length = strlen(body);
        ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
    }
    if (location)
        ogs_sbi_header_set(response->http.headers, OGS_SBI_LOCATION, location);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));
}

static void send_error(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, int status, const char *title, const char *detail,
        const char *cause)
{
    ogs_error("%s [%d]: %s", title, status, detail ? detail : "");
    ogs_assert(true == ogs_sbi_server_send_error(stream, status, message, title, detail, cause));
}

/* The JSON Merge Patch of RFC 7396: \p patch applied to \p target */
static void merge_patch(cJSON *target, const cJSON *patch)
{
    const cJSON *item = NULL;

    cJSON_ArrayForEach(item, patch) {
        cJSON *current = cJSON_GetObjectItemCaseSensitive(target, item->string);

        if (cJSON_IsNull(item)) {
            cJSON_DeleteItemFromObjectCaseSensitive(target, item->string);
        } else if (cJSON_IsObject(item) && cJSON_IsObject(current)) {
            merge_patch(current, item);
        } else if (cJSON_IsObject(item)) {
            cJSON *fresh = cJSON_CreateObject();

            ogs_assert(fresh);
            merge_patch(fresh, item);
            if (current)
                cJSON_ReplaceItemInObjectCaseSensitive(target, item->string, fresh);
            else
                cJSON_AddItemToObject(target, item->string, fresh);
        } else {
            cJSON *copy = cJSON_Duplicate(item, 1);

            ogs_assert(copy);
            if (current)
                cJSON_ReplaceItemInObjectCaseSensitive(target, item->string, copy);
            else
                cJSON_AddItemToObject(target, item->string, copy);
        }
    }
}

char *udm_pp_data_get(const char *ue_id)
{
    const char *text = ue_id ? stored(ue_id) : NULL;

    return text ? ogs_strdup(text) : NULL;
}

/*
 * The UE's modifiable subscription data is modified with the instructions of the consumer. The Steering of Roaming information that the
 * UDM cannot convey is discarded, and so is the CAG provision information of a UE that is served in a VPLMN; a request that has nothing
 * else is refused: nothing of it is applied.
 * Basis: 3GPP TS 29.503 V19.7.0, clause 5.6.2.2.4.
 */
static void handle_patch(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, const ogs_sbi_request_t *request, const char *ue_id)
{
    const char *detail = NULL, *cause = NULL;
    cJSON *patch = request->http.content ? cJSON_Parse(request->http.content) : NULL, *data = NULL;
    const char *text = NULL;
    char *out = NULL, *supi = NULL;
    udm_ue_t *udm_ue = NULL;
    int status;
    bool sor, cag = false;

    status = udm_pp_check_patch(patch, &detail, &cause);
    if (status) {
        send_error(stream, message, status, "Invalid PpData", detail, cause);
        cJSON_Delete(patch);
        return;
    }

    /* the AF and the MTC provider that the request names are the query parameters af-instance-id and mtc-provider-information */
    status = udm_pp_authorize(query(request, "af-instance-id"), query(request, "mtc-provider-information"), &cause);
    if (status) {
        send_error(stream, message, status, "The AF or the MTC provider is not allowed", ue_id, cause);
        cJSON_Delete(patch);
        return;
    }

    supi = ogs_supi_from_supi_or_suci((char *)ue_id);
    udm_ue = supi ? udm_ue_find_by_supi(supi) : NULL;
    ogs_free(supi);

    if (cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(patch, COMM_CHARS)) && entries_have_comm_chars(ue_id)) {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_FORBIDDEN, "The communication characteristics conflict with those of an AF",
                ue_id, "CONFLICTING_INFORMATION");
        cJSON_Delete(patch);
        return;
    }

    sor = udm_pp_discard_sor(patch);
    if (cJSON_HasObjectItem(patch, CAG_INFO) && !udm_pp_cag_applies(udm_ue ? &udm_ue->guami.plmn_id : NULL)) {
        cJSON_DeleteItemFromObjectCaseSensitive(patch, CAG_INFO);
        cag = true;
    }
    if ((sor || cag) && !patch->child) {
        /* a UE that no AMF serves is detached from the point of view of the information that goes to it */
        bool detached = !udm_ue || ogs_plmn_id_mcc(&udm_ue->guami.plmn_id) == 0;

        send_error(stream, message, OGS_SBI_HTTP_STATUS_FORBIDDEN, sor ?
                "The Steering of Roaming information cannot be conveyed to the UE" : "CAG information is for the HPLMN only", ue_id,
                detached && sor ? "DETACHED_USER" : "MODIFICATION_NOT_ALLOWED");
        cJSON_Delete(patch);
        return;
    }
    if (sor)
        ogs_warn("[%s] The Steering of Roaming information cannot be conveyed to the UE: discarded", ue_id);
    if (cag)
        ogs_warn("[%s] The UE is served in a VPLMN: the CAG provision information is not applied", ue_id);

    text = stored(ue_id);
    data = text ? cJSON_Parse(text) : cJSON_CreateObject();
    if (!cJSON_IsObject(data)) {
        cJSON_Delete(data);
        data = cJSON_CreateObject();
    }
    ogs_assert(data);
    merge_patch(data, patch);
    out = cJSON_PrintUnformatted(data);
    ogs_assert(out);
    keep(ue_id, out);
    cJSON_free(out);
    cJSON_Delete(data);
    cJSON_Delete(patch);
    send_json(stream, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);
}

/* The Parameter Provisioning Data Entry of the AF: PUT creates (201) or updates (204), GET reads and DELETE removes it */
static void handle_entry(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, const ogs_sbi_request_t *request, const char *ue_id,
        const char *af_instance_id)
{
    const char *method = message->h.method;
    char *key = key_of(ue_id, af_instance_id);
    const char *text = stored(key);
    const char *cause = NULL;
    cJSON *body = request->http.content ? cJSON_Parse(request->http.content) : NULL;
    int status = udm_pp_authorize(af_instance_id, entry_mtc_provider(body), &cause);

    cJSON_Delete(body);
    if (status) {
        send_error(stream, message, status, "The AF or the MTC provider is not allowed", af_instance_id, cause);
        ogs_free(key);
        return;
    }

    if (!strcmp(method, OGS_SBI_HTTP_METHOD_PUT)) {
        cJSON *doc = request->http.content ? cJSON_Parse(request->http.content) : NULL;

        if (!cJSON_IsObject(doc)) {
            send_error(stream, message, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "Invalid PpDataEntry", af_instance_id, "MANDATORY_IE_INCORRECT");
        } else if (has_comm_chars(request->http.content) && has_comm_chars(stored(ue_id))) {
            send_error(stream, message, OGS_SBI_HTTP_STATUS_FORBIDDEN, "The communication characteristics conflict with those of the PpData",
                    af_instance_id, "CONFLICTING_INFORMATION");
        } else if (text) {
            keep(key, request->http.content);
            send_json(stream, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);
        } else {
            ogs_sbi_server_t *server = ogs_sbi_server_from_stream(stream);
            ogs_sbi_header_t h;
            char *location = NULL;

            keep(key, request->http.content);
            memset(&h, 0, sizeof(h));
            h.service.name = message->h.service.name;
            h.api.version = message->h.api.version;
            h.resource.component[0] = (char *)ue_id;
            h.resource.component[1] = (char *)PP_DATA_STORE;
            h.resource.component[2] = (char *)af_instance_id;
            location = server ? ogs_sbi_server_uri(server, &h) : NULL;
            send_json(stream, OGS_SBI_HTTP_STATUS_CREATED, location, request->http.content);
            if (location)
                ogs_free(location);
        }
        cJSON_Delete(doc);
    } else if (!text) {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_NOT_FOUND, "Not found", af_instance_id, "DATA_NOT_FOUND");
    } else if (!strcmp(method, OGS_SBI_HTTP_METHOD_GET)) {
        send_json(stream, OGS_SBI_HTTP_STATUS_OK, NULL, text);
    } else if (!strcmp(method, OGS_SBI_HTTP_METHOD_DELETE)) {
        keep(key, NULL);
        send_json(stream, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);
    } else {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, "Method not allowed", method, NULL);
    }
    ogs_free(key);
}

void udm_nudm_pp_handle_request(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, const ogs_sbi_request_t *request)
{
    const char *ue_id = message->h.resource.component[0], *resource = message->h.resource.component[1];
    const char *af_instance_id = message->h.resource.component[2], *method = message->h.method;

    if (!ue_id || !resource) {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_NOT_FOUND, "Not found", method, NULL);
        return;
    }

    if (!strcmp(resource, PP_DATA) && !af_instance_id) {
        if (!strcmp(method, OGS_SBI_HTTP_METHOD_PATCH)) {
            handle_patch(stream, message, request, ue_id);
        } else if (!strcmp(method, OGS_SBI_HTTP_METHOD_GET)) {
            const char *text = stored(ue_id);

            send_json(stream, OGS_SBI_HTTP_STATUS_OK, NULL, text ? text : "{}");
        } else {
            send_error(stream, message, OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, "Method not allowed", method, NULL);
        }
    } else if (!strcmp(resource, PP_DATA_STORE) && af_instance_id) {
        handle_entry(stream, message, request, ue_id, af_instance_id);
    } else {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_NOT_FOUND, "Invalid resource name", resource, NULL);
    }
}
