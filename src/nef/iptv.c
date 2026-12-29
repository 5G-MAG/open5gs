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

/*
 * The IPTV configurations of the AFs (TS 29.522 V19.8.0 clauses 4.4.18 and 5.9): the channels that a UE or a group may watch. The UDM tells the
 * SUPI or the Internal Group ID, and the UDR keeps the configuration, that the PCF reads.
 */

#include "northbound.h"

#define CONFIGURATIONS "configurations"

static char *new_ref(const char *af_id);
static void user_known(nef_txn_t *txn, nef_answer_t *answer);
static void add_udm_group(nef_request_t *request, const char *name, const char *group);
static void created(nef_txn_t *txn, nef_answer_t *answer);
static void changed(nef_txn_t *txn, nef_answer_t *answer);
static void deleted(nef_txn_t *txn, nef_answer_t *answer);

static const cJSON *get(const cJSON *json, const char *name)
{
    return cJSON_GetObjectItemCaseSensitive(json, name);
}

/* === The configuration in the UDR ========================================= */

static void set_udr_request(const nef_txn_t *txn, const char *method, cJSON *body, nef_request_t *request)
{
    memset(request, 0, sizeof(*request));
    request->service_name = OpenAPI_service_name_nudr_dr;
    request->method = method;
    request->component[0] = OGS_SBI_RESOURCE_NAME_APPLICATION_DATA;
    request->component[1] = OGS_SBI_RESOURCE_NAME_IPTV_CONFIG_DATA;
    request->component[2] = txn->resource->ref;
    request->body = body;
}

/* IptvConfigData of TS 29.519 from that of the AF: the UE and the group have the identities that the core uses */
static cJSON *udr_data(const nef_resource_t *resource, const cJSON *body)
{
    static const char *const names[] = { "dnn", "snssai", "afAppId", "multiAccCtrls" };
    cJSON *data = cJSON_Duplicate(get(resource->upstream, "user"), true);
    int i;

    ogs_assert(data);
    for (i = 0; i < OGS_ARRAY_SIZE(names); i++)
        if (get(body, names[i]))
            cJSON_AddItemToObject(data, names[i], cJSON_Duplicate(get(body, names[i]), true));
    return data;
}

/* === Creation ============================================================= */

static void handle_create(nef_txn_t *txn)
{
    const char *gpsi = nef_json_string(txn->body, "gpsi"), *group = nef_json_string(txn->body, "exterGroupId");
    nef_request_t request;
    char *id = NULL, *ref = new_ref(txn->af_id);
    bool is_added = nef_resource_add_with_ref(txn, NEF_RESOURCE_IPTV_CONFIGURATION, ref) != NULL;

    ogs_free(ref);
    if (!is_added) {
        nef_txn_fail(txn, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, "INSUFFICIENT_RESOURCES", NULL);
        return;
    }
    txn->resource->af_id = ogs_strdup(txn->af_id);
    ogs_assert(txn->resource->af_id);

    memset(&request, 0, sizeof(request));
    request.service_name = OpenAPI_service_name_nudm_sdm;
    request.method = OGS_SBI_HTTP_METHOD_GET;
    request.param[0].name = "af-id";
    request.param[0].value = txn->af_id;
    if (gpsi) {
        request.component[0] = gpsi;
        request.component[1] = OGS_SBI_RESOURCE_NAME_ID_TRANSLATION_RESULT;
    } else {
        /* TS 29.122 has the identity without the prefix that TS 29.503 gives it */
        id = ogs_msprintf("extgroupid-%s", group);
        ogs_assert(id);
        add_udm_group(&request, "ext-group-id", id);
    }
    nef_txn_send(txn, &request, user_known);
    if (id)
        ogs_free(id);
}

static void add_udm_group(nef_request_t *request, const char *name, const char *group)
{
    request->component[0] = OGS_SBI_RESOURCE_NAME_GROUP_DATA;
    request->component[1] = OGS_SBI_RESOURCE_NAME_GROUP_IDENTIFIERS;
    request->param[1].name = name;
    request->param[1].value = group;
}

static void user_known(nef_txn_t *txn, nef_answer_t *answer)
{
    const char *supi = nef_json_string(answer->json, "supi"), *group = nef_json_string(answer->json, "intGroupId");
    bool is_group = get(txn->body, "exterGroupId") != NULL;
    nef_request_t request;
    cJSON *user = NULL;

    if (!NEF_IS_SUCCESS(answer->status) || (is_group ? !group : !supi)) {
        /* an answer without the identity is as a failure of the UDM */
        if (NEF_IS_SUCCESS(answer->status))
            answer->status = OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR;
        nef_resource_remove(txn->resource);
        nef_txn_relay_failure(txn, answer, NULL);
        return;
    }
    user = cJSON_AddObjectToObject(txn->resource->upstream, "user");
    ogs_assert(user);
    cJSON_AddStringToObject(user, is_group ? "interGroupId" : "supi", is_group ? group : supi);

    set_udr_request(txn, OGS_SBI_HTTP_METHOD_PUT, udr_data(txn->resource, txn->body), &request);
    nef_txn_send(txn, &request, created);
}

/*
 * [Implementation-defined] Jaime (UPV): the IptvConfigData of TS 29.519 does not have the AF, and the NEF can lose what it knows of the
 * configuration. So the configurationId, which the NEF chooses, tells whose it is: a UUID and a digest of the UUID and the AF.
 */
#define OWNER_LEN 8

static char *owned_ref(const char *uuid, const char *af_id)
{
    char *text = ogs_msprintf("%s %s", uuid, af_id), *ref = NULL;
    uint8_t digest[OGS_SHA256_DIGEST_SIZE];
    char owner[OWNER_LEN * 2 + 1];

    ogs_assert(text);
    ogs_sha256((const uint8_t *)text, strlen(text), digest);
    ogs_free(text);
    ogs_hex_to_ascii(digest, OWNER_LEN, owner, sizeof(owner));
    ref = ogs_msprintf("%s-%s", uuid, owner);
    ogs_assert(ref);
    return ref;
}

static char *new_ref(const char *af_id)
{
    char uuid[OGS_UUID_FORMATTED_LENGTH + 1];

    nef_resource_new_ref(uuid);
    return owned_ref(uuid, af_id);
}

static bool is_ref_of(const char *ref, const char *af_id)
{
    char uuid[OGS_UUID_FORMATTED_LENGTH + 1], *expected = NULL;
    bool rc;

    if (strlen(ref) <= OGS_UUID_FORMATTED_LENGTH)
        return false;
    ogs_cpystrn(uuid, ref, sizeof(uuid));
    expected = owned_ref(uuid, af_id);
    rc = !strcmp(ref, expected);
    ogs_free(expected);
    return rc;
}

/* The URI of the configuration for the AF */
static char *configuration_uri(const nef_txn_t *txn)
{
    char *af_id = ogs_sbi_url_encode(txn->af_id), *path = NULL, *uri = NULL;

    ogs_assert(af_id);
    path = ogs_msprintf("%s/" CONFIGURATIONS, af_id);
    ogs_assert(path);
    uri = nef_resource_uri(txn->stream_id, txn->api->name, path, txn->resource->ref);
    ogs_free(path);
    ogs_free(af_id);
    return uri;
}

static void created(nef_txn_t *txn, nef_answer_t *answer)
{
    nef_resource_t *resource = txn->resource;
    nef_request_t request;
    char *location = NULL;

    if (!NEF_IS_SUCCESS(answer->status)) {
        /* without an answer the UDR can have it */
        if (!answer->status) {
            set_udr_request(txn, OGS_SBI_HTTP_METHOD_DELETE, NULL, &request);
            nef_send_and_forget(&request);
        }
        nef_resource_remove(resource);
        nef_txn_relay_failure(txn, answer, NULL);
        return;
    }

    location = configuration_uri(txn);
    resource->body = cJSON_Duplicate(txn->body, true);
    ogs_assert(resource->body);
    nef_json_set(resource->body, "self", cJSON_CreateString(location));
    nef_add_features(txn, resource->body);
    if (!nef_txn_respond(txn, OGS_SBI_HTTP_STATUS_CREATED, cJSON_Duplicate(resource->body, true), location)) {
        ogs_warn("The AF left before its IPTV configuration was created");
        set_udr_request(txn, OGS_SBI_HTTP_METHOD_DELETE, NULL, &request);
        nef_send_and_forget(&request);
        nef_resource_remove(resource);
    }
    ogs_free(location);
    nef_txn_remove(txn);
}

/* === A configuration that the UDR has and the NEF does not ================ */

static void found_in_udr(nef_txn_t *txn, nef_answer_t *answer);
static void owner_known(nef_txn_t *txn, nef_answer_t *answer);

/* The NEF started again: what the AF created is still in the UDR, and in force */
static void recover(nef_txn_t *txn)
{
    nef_request_t request;

    if (!is_ref_of(txn->variable, txn->af_id)) {
        nef_resource_not_found(txn, NEF_RESOURCE_IPTV_CONFIGURATION);
        return;
    }
    memset(&request, 0, sizeof(request));
    request.service_name = OpenAPI_service_name_nudr_dr;
    request.method = OGS_SBI_HTTP_METHOD_GET;
    request.component[0] = OGS_SBI_RESOURCE_NAME_APPLICATION_DATA;
    request.component[1] = OGS_SBI_RESOURCE_NAME_IPTV_CONFIG_DATA;
    /* TS 29.519 V19.9.0 table 6.2.11.3.1-1 */
    request.param[0].name = "config-ids";
    request.param[0].value = txn->variable;
    nef_txn_send(txn, &request, found_in_udr);
}

static void found_in_udr(nef_txn_t *txn, nef_answer_t *answer)
{
    const cJSON *data = cJSON_GetArrayItem(answer->json, 0);
    const char *supi = nef_json_string(data, "supi"), *group = nef_json_string(data, "interGroupId");
    nef_request_t request;

    if (answer->status == OGS_SBI_HTTP_STATUS_NOT_FOUND || (NEF_IS_SUCCESS(answer->status) && !supi && !group)) {
        nef_resource_not_found(txn, NEF_RESOURCE_IPTV_CONFIGURATION);
        return;
    }
    if (!NEF_IS_SUCCESS(answer->status)) {
        nef_txn_relay_failure(txn, answer, NULL);
        return;
    }
    cJSON_AddItemToObject(txn->state, "data", cJSON_Duplicate(data, true));

    memset(&request, 0, sizeof(request));
    request.service_name = OpenAPI_service_name_nudm_sdm;
    request.method = OGS_SBI_HTTP_METHOD_GET;
    request.param[0].name = "af-id";
    request.param[0].value = txn->af_id;
    if (supi) {
        request.component[0] = supi;
        request.component[1] = OGS_SBI_RESOURCE_NAME_ID_TRANSLATION_RESULT;
    } else {
        add_udm_group(&request, "int-group-id", group);
    }
    nef_txn_send(txn, &request, owner_known);
}

/*
 * The representation for the AF, from the one of the UDR.
 * [Not implemented] Jaime (UPV): what the UDR does not keep, which is the mtcProviderId, and the list of the configurations of an AF, which only
 * has the ones that it used since the NEF started: no query of TS 29.519 V19.9.0 clause 6.2.11.3.1 is by the AF.
 */
static void owner_known(nef_txn_t *txn, nef_answer_t *answer)
{
    static const char *const names[] = { "dnn", "snssai", "afAppId", "multiAccCtrls" };
    static const char prefix[] = "extgroupid-";
    const cJSON *data = get(txn->state, "data");
    bool is_group = get(data, "interGroupId") != NULL;
    const char *name = is_group ? "interGroupId" : "supi";
    const char *id = nef_json_string(answer->json, is_group ? "extGroupId" : "gpsi");
    nef_resource_t *resource = NULL;
    cJSON *user = NULL;
    char *uri = NULL;
    int i;

    if (!NEF_IS_SUCCESS(answer->status) || !id) {
        if (NEF_IS_SUCCESS(answer->status))
            answer->status = OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR;
        nef_txn_relay_failure(txn, answer, NULL);
        return;
    }

    /* another request can have been faster */
    resource = nef_resource_find(NEF_RESOURCE_IPTV_CONFIGURATION, txn->variable);
    if (resource) {
        nef_resource_lock(resource, txn, txn->route->handler);
        return;
    }
    if (!nef_resource_add_with_ref(txn, NEF_RESOURCE_IPTV_CONFIGURATION, txn->variable)) {
        nef_txn_fail(txn, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, "INSUFFICIENT_RESOURCES", NULL);
        return;
    }
    resource = txn->resource;
    resource->af_id = ogs_strdup(txn->af_id);
    ogs_assert(resource->af_id);
    user = cJSON_AddObjectToObject(resource->upstream, "user");
    ogs_assert(user);
    cJSON_AddItemToObject(user, name, cJSON_Duplicate(get(data, name), true));

    if (is_group && !strncmp(id, prefix, strlen(prefix)))
        id += strlen(prefix);
    resource->body = cJSON_CreateObject();
    ogs_assert(resource->body);
    cJSON_AddStringToObject(resource->body, is_group ? "exterGroupId" : "gpsi", id);
    for (i = 0; i < OGS_ARRAY_SIZE(names); i++)
        if (get(data, names[i]))
            cJSON_AddItemToObject(resource->body, names[i], cJSON_Duplicate(get(data, names[i]), true));
    uri = configuration_uri(txn);
    cJSON_AddStringToObject(resource->body, "self", uri);
    ogs_free(uri);
    /* suppFeat is mandatory for the AF, and there are no features */
    resource->has_features = txn->has_features = true;
    resource->features = txn->features = 0;
    nef_add_features(txn, resource->body);

    ogs_info("The IPTV configuration [%s] is recovered from the UDR", resource->ref);
    txn->route->handler(txn);
}

/* === The configurations of an AF ========================================== */

static void handle_list(nef_txn_t *txn)
{
    cJSON *list = cJSON_CreateArray();
    nef_resource_t *resource = NULL;

    ogs_assert(list);
    for (resource = nef_resource_first(NEF_RESOURCE_IPTV_CONFIGURATION); resource; resource = nef_resource_next(resource))
        if (resource->body && !strcmp(resource->af_id, txn->af_id))
            cJSON_AddItemToArray(list, cJSON_Duplicate(resource->body, true));
    nef_txn_finish(txn, OGS_SBI_HTTP_STATUS_OK, list);
}

/* === Update and deletion ================================================== */

/* The new representation waits in txn->state for the answer of the UDR */
static void update(nef_txn_t *txn, cJSON *body, nef_request_t *request)
{
    cJSON_AddItemToObject(txn->state, "body", body);
    nef_txn_send(txn, request, changed);
}

/*
 * TS 29.522 V19.8.0 clause 4.4.18: “The External Group Identifier, GPSI, DNN, S-NSSAI and Application Identifier shall remain unchanged from previous values in the HTTP PUT message.”
 */
static void handle_replace(nef_txn_t *txn)
{
    static const char *const names[] = { "exterGroupId", "gpsi", "dnn", "snssai", "afAppId" };
    const cJSON *old = txn->resource->body;
    nef_request_t request;
    cJSON *body = NULL;
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(names); i++) {
        const cJSON *x = get(old, names[i]), *y = get(txn->body, names[i]);

        if ((x || y) && !ogs_sbi_json_is_equal(x, y)) {
            char pointer[32];

            ogs_snprintf(pointer, sizeof(pointer), "/%s", names[i]);
            nef_txn_fail_param(txn, OGS_SBI_HTTP_STATUS_FORBIDDEN, "MODIFICATION_NOT_ALLOWED", pointer, "cannot change");
            return;
        }
    }
    body = cJSON_Duplicate(txn->body, true);
    ogs_assert(body);
    nef_json_set(body, "self", cJSON_Duplicate(get(old, "self"), true));
    nef_add_features(txn, body);
    set_udr_request(txn, OGS_SBI_HTTP_METHOD_PUT, udr_data(txn->resource, body), &request);
    update(txn, body, &request);
}

static void handle_modify(nef_txn_t *txn)
{
    cJSON *patch = cJSON_CreateObject(), *body = NULL;
    nef_schema_error_t error;
    nef_request_t request;

    ogs_assert(patch);
    if (get(txn->body, "multiAccCtrls"))
        cJSON_AddItemToObject(patch, "multiAccCtrls", cJSON_Duplicate(get(txn->body, "multiAccCtrls"), true));
    body = nef_json_merge(cJSON_Duplicate(txn->resource->body, true), patch);
    if (!nef_schema_check(&nef_schema_iptv_configuration, body, &error)) {
        cJSON_Delete(patch);
        cJSON_Delete(body);
        nef_txn_fail_schema(txn, &error);
        return;
    }
    set_udr_request(txn, OGS_SBI_HTTP_METHOD_PATCH, patch, &request);
    request.content_type = OGS_SBI_CONTENT_MERGE_PATCH_TYPE;
    update(txn, body, &request);
}

static void changed(nef_txn_t *txn, nef_answer_t *answer)
{
    if (!NEF_IS_SUCCESS(answer->status)) {
        nef_txn_relay_failure(txn, answer, NULL);
        return;
    }
    cJSON_Delete(txn->resource->body);
    txn->resource->body = cJSON_DetachItemFromObjectCaseSensitive(txn->state, "body");
    nef_txn_finish(txn, OGS_SBI_HTTP_STATUS_OK, cJSON_Duplicate(txn->resource->body, true));
}

static void handle_delete(nef_txn_t *txn)
{
    nef_request_t request;

    set_udr_request(txn, OGS_SBI_HTTP_METHOD_DELETE, NULL, &request);
    nef_txn_send(txn, &request, deleted);
}

static void deleted(nef_txn_t *txn, nef_answer_t *answer)
{
    if (!NEF_IS_SUCCESS(answer->status) && answer->status != OGS_SBI_HTTP_STATUS_NOT_FOUND) {
        nef_txn_relay_failure(txn, answer, NULL);
        return;
    }
    nef_resource_remove(txn->resource);
    nef_txn_finish(txn, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL);
}

/* === The API ============================================================== */

static const nef_route_t routes[] = {
    { OGS_SBI_HTTP_METHOD_GET, NEF_AF_ID "/" CONFIGURATIONS, handle_list, .type = NEF_RESOURCE_NONE },
    { OGS_SBI_HTTP_METHOD_POST, NEF_AF_ID "/" CONFIGURATIONS, handle_create,
        .content_type = OGS_SBI_CONTENT_JSON_TYPE, .schema = &nef_schema_iptv_configuration },
    { OGS_SBI_HTTP_METHOD_GET, NEF_AF_ID "/" CONFIGURATIONS "/{}", nef_handle_get, .type = NEF_RESOURCE_IPTV_CONFIGURATION, .recover = recover },
    { OGS_SBI_HTTP_METHOD_PUT, NEF_AF_ID "/" CONFIGURATIONS "/{}", handle_replace, .type = NEF_RESOURCE_IPTV_CONFIGURATION, .recover = recover,
        .content_type = OGS_SBI_CONTENT_JSON_TYPE, .schema = &nef_schema_iptv_configuration },
    { OGS_SBI_HTTP_METHOD_PATCH, NEF_AF_ID "/" CONFIGURATIONS "/{}", handle_modify, .type = NEF_RESOURCE_IPTV_CONFIGURATION, .recover = recover,
        .content_type = OGS_SBI_CONTENT_MERGE_PATCH_TYPE, .schema = &nef_schema_iptv_configuration_patch },
    { OGS_SBI_HTTP_METHOD_DELETE, NEF_AF_ID "/" CONFIGURATIONS "/{}", handle_delete, .type = NEF_RESOURCE_IPTV_CONFIGURATION, .recover = recover },
    { NULL },
};

/* TS 29.522 V19.8.0 clause 5.9.3 has no features */
const nef_api_t nef_api_iptv = {
    .name = "3gpp-iptvconfiguration",
    .service_name = OpenAPI_service_name__3gpp_iptvconfiguration,
    .version = "1.2.0",
    .routes = routes,
};
