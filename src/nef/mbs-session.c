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
 * The MBS sessions of the AFs (TS 29.522 clause 5.20), over Nmbsmf_MBSSession (TS 29.532); before it,
 * Npcf_MBSPolicyAuthorization (TS 29.537) if the operator wants the PCF to authorize them.
 */

#include "mbs-session.h"
#include "area.h"
#include "mb-smf.h"
#include "mbs-pp.h"
#include "mbs-tmgi.h"

const nef_cause_t nef_mbs_session_causes[] = {
    { "INVALID_MBS_SERVICE_INFO", "INVALID_MBS_SERVICE_INFO", 400 },
    { "FILTER_RESTRICTIONS_NOT_RESPECTED",
        "FILTER_RESTRICTIONS_NOT_OBSERVED", 400 },
    { "MBS_SERVICE_INFO_NOT_AUTHORIZED",
        "MBS_SERVICE_INFO_NOT_AUTHORIZED", 403 },
    { "MBS_SESSION_ALREADY_CREATED", "MBS_SESSION_ALREADY_CREATED", 403 },
    { "OVERLAPPING_MBS_SERVICE_AREA", "OVERLAPPING_MBS_SERVICE_AREA", 403 },
    { "UNKNOWN_TMGI", "UNKNOWN_TMGI", 404 },
    { "UNKNOWN_MBS_SESSION", "MBS_SESSION_CONTEXT_NOT_FOUND", 404 },
    { "UNKNOWN_MBS_SERVICE_AREA", "UNKNOWN_MBS_SERVICE_AREA", 404 },
    { NULL },
};

/* The ones that MbsSession has only in responses: TS 29.571 clause 5.9.4.6 */
static const char *const read_only[] = {
    "tmgi", "expirationTime", "areaSessionId", "ingressTunAddr",
    "redMbsServArea", "extRedMbsServArea", NULL
};
/* The ones that it has only in requests */
static const char *const write_only[] = {
    "tmgiAllocReq", "serviceType", "ingressTunAddrReq", "ssm",
    "mbsServiceArea", "extMbsServiceArea", "dnn", "snssai", "anyUeInd", NULL
};
/* The ones that TS 29.532 adds for the other consumers of the MB-SMF */
static const char *const not_for_the_af[] = {
    "mbsSecurityContext", "contactPcfInd", "areaSessionPolicyId", NULL
};

static const nef_route_t routes[] = {
    { OGS_SBI_HTTP_METHOD_POST, "mbs-sessions", nef_handle_mbs_session_create,
        .content_type = OGS_SBI_CONTENT_JSON_TYPE,
        .schema = &nef_schema_mbs_session_create_req },
    { OGS_SBI_HTTP_METHOD_GET, "mbs-sessions/subscriptions",
        nef_handle_mbs_subsc_list,
        .type = NEF_RESOURCE_NONE },
    { OGS_SBI_HTTP_METHOD_POST, "mbs-sessions/subscriptions",
        nef_handle_mbs_subsc_create,
        .content_type = OGS_SBI_CONTENT_JSON_TYPE,
        .schema = &nef_schema_mbs_session_subsc },
    { OGS_SBI_HTTP_METHOD_GET, "mbs-sessions/subscriptions/{}",
        nef_handle_get, .type = NEF_RESOURCE_MBS_SESSION_SUBSCRIPTION },
    { OGS_SBI_HTTP_METHOD_DELETE, "mbs-sessions/subscriptions/{}",
        nef_handle_mbs_subsc_delete,
        .type = NEF_RESOURCE_MBS_SESSION_SUBSCRIPTION },
    /* the URI that the AF makes with the one of the session: clause 4.4.29.3.2 */
    { OGS_SBI_HTTP_METHOD_GET, "mbs-sessions/{}/subscriptions/{}",
        nef_handle_get, .type = NEF_RESOURCE_MBS_SESSION_SUBSCRIPTION },
    { OGS_SBI_HTTP_METHOD_DELETE, "mbs-sessions/{}/subscriptions/{}",
        nef_handle_mbs_subsc_delete,
        .type = NEF_RESOURCE_MBS_SESSION_SUBSCRIPTION },
    { OGS_SBI_HTTP_METHOD_PATCH, "mbs-sessions/{}",
        nef_handle_mbs_session_update, .type = NEF_RESOURCE_MBS_SESSION,
        .content_type = OGS_SBI_CONTENT_PATCH_TYPE,
        .schema = &nef_schema_patch_items },
    { OGS_SBI_HTTP_METHOD_DELETE, "mbs-sessions/{}",
        nef_handle_mbs_session_delete, .type = NEF_RESOURCE_MBS_SESSION },
    { OGS_SBI_HTTP_METHOD_GET, "mbs-pp", nef_handle_mbs_pp_list,
        .type = NEF_RESOURCE_NONE },
    { OGS_SBI_HTTP_METHOD_POST, "mbs-pp", nef_handle_mbs_pp_create,
        .content_type = OGS_SBI_CONTENT_JSON_TYPE,
        .schema = &nef_schema_mbs_pp_data },
    { OGS_SBI_HTTP_METHOD_GET, "mbs-pp/{}",
        nef_handle_get, .type = NEF_RESOURCE_MBS_PP },
    { OGS_SBI_HTTP_METHOD_PUT, "mbs-pp/{}",
        nef_handle_mbs_pp_replace, .type = NEF_RESOURCE_MBS_PP,
        .content_type = OGS_SBI_CONTENT_JSON_TYPE,
        .schema = &nef_schema_mbs_pp_data },
    { OGS_SBI_HTTP_METHOD_PATCH, "mbs-pp/{}",
        nef_handle_mbs_pp_modify, .type = NEF_RESOURCE_MBS_PP,
        .content_type = OGS_SBI_CONTENT_MERGE_PATCH_TYPE,
        .schema = &nef_schema_mbs_pp_data_patch },
    { OGS_SBI_HTTP_METHOD_DELETE, "mbs-pp/{}",
        nef_handle_mbs_pp_delete, .type = NEF_RESOURCE_MBS_PP },
    { NULL },
};

const nef_api_t nef_api_mbs_session = {
    .name = "3gpp-mbs-session",
    .service_name = OpenAPI_service_name__3gpp_mbs_session,
    .version = "1.3.0",
    .features = 1 << (NEF_MBS_SESSION_5MBS2 - 1) |
        1 << (NEF_MBS_SESSION_REDUCED_AREA - 1) |
        1 << (NEF_MBS_SESSION_ENNB1 - 1),
    .routes = routes,
};

static void remove_attributes(cJSON *json, const char *const *names)
{
    for (; *names; names++)
        cJSON_DeleteItemFromObjectCaseSensitive(json, *names);
}

static const cJSON *get(const cJSON *json, const char *name)
{
    return cJSON_GetObjectItemCaseSensitive(json, name);
}

/* TS 23.247 clause 6.21, NOTE 3: a location dependent session is not over NR NTN */
static cJSON *area_from_external(const cJSON *session)
{
    const cJSON *external = get(session, "extMbsServiceArea");
    const char *service_type = nef_json_string(session, "serviceType");

    return service_type && !strcmp(service_type, "BROADCAST") &&
        !nef_json_is_true(session, "locationDependent") ?
            nef_area_for_broadcast(external) : nef_area_from_external(external);
}

/*
 * What the MB-SMF and the PCF receive: the area in tracking areas and cells. False, with the end of the transaction, if
 * the operator has none there.
 */
static bool translate_area(nef_txn_t *txn, cJSON *session)
{
    cJSON *area = NULL;

    if (!get(session, "extMbsServiceArea")) return true;

    area = area_from_external(session);
    if (!area) {
        nef_txn_fail(txn, OGS_SBI_HTTP_STATUS_FORBIDDEN,
                "MBS_SERVICE_AREA_NOT_SUPPORTED", NULL);
        return false;
    }
    cJSON_DeleteItemFromObjectCaseSensitive(session, "extMbsServiceArea");
    nef_json_set(session, "mbsServiceArea", area);

    return true;
}

/* === Creation ============================================================= */

/*
 * The state has "session", the one for the MB-SMF; "tmgi" and "expirationTime", if the NEF asked for the TMGI before the
 * session; "pcf", the URI of the context in the PCF; "pcfBinding", the Routing Binding Indication for it; and "subscriptionRef".
 */

static void session_mb_smf_selected(nef_txn_t *txn);
static void session_tmgi_allocated(nef_txn_t *txn, nef_answer_t *answer);
static void find_pcf(nef_txn_t *txn);
static void pcf_binding_found(nef_txn_t *txn, nef_answer_t *answer);
static void authorize_session(
        nef_txn_t *txn, const char *pcf_uri, const char *pcf_id);
static void session_authorized(nef_txn_t *txn, nef_answer_t *answer);
static void create_session(nef_txn_t *txn);
static void session_created(nef_txn_t *txn, nef_answer_t *answer);
static void undo_creation(nef_txn_t *txn, const char *session_uri);
static cJSON *session_for_the_af(
        const nef_txn_t *txn, const cJSON *requested, const cJSON *created);

void nef_handle_mbs_session_create(nef_txn_t *txn)
{
    cJSON *requested = cJSON_GetObjectItemCaseSensitive(
            txn->body, "mbsSession");
    cJSON *session = NULL;
    const cJSON *id = NULL;
    const nef_tmgi_t *tmgi = NULL;
    nef_mb_smf_criteria_t criteria;

    remove_attributes(requested, read_only);
    remove_attributes(requested, not_for_the_af);
    if (!OGS_SBI_FEATURES_IS_SET(txn->features, NEF_MBS_SESSION_5MBS2)) {
        cJSON_DeleteItemFromObjectCaseSensitive(
                requested, "associatedSessionId");
        cJSON_DeleteItemFromObjectCaseSensitive(requested, "nrRedCapUeInfo");
    }

    /*
     * TS 29.571 V19.8.0 table 5.9.4.6-1: “At least one of the mbsSessionId IE and tmgiAllocReq IE shall be present. Both may be present if the mbsSessionId IE does not contain a TMGI (i.e. if it only contains a SSM).”
     */
    id = get(requested, "mbsSessionId");
    if (!id && !nef_json_is_true(requested, "tmgiAllocReq")) {
        nef_txn_fail_param(txn, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "MANDATORY_IE_MISSING", "/mbsSession/mbsSessionId",
                "or a request to allocate a TMGI is missing");
        return;
    }
    if (get(id, "tmgi") && nef_json_is_true(requested, "tmgiAllocReq")) {
        nef_txn_fail_param(txn, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "OPTIONAL_IE_INCORRECT", "/mbsSession/tmgiAllocReq",
                "excludes a TMGI in mbsSessionId");
        return;
    }
    tmgi = nef_tmgi_find(get(id, "tmgi"));
    if (tmgi && strcmp(tmgi->af_id, nef_json_string(txn->body, "afId")) != 0) {
        nef_txn_fail(txn, OGS_SBI_HTTP_STATUS_FORBIDDEN, NULL,
                "The TMGI was allocated to another AF");
        return;
    }

    session = cJSON_Duplicate(requested, true);
    ogs_assert(session);
    cJSON_AddItemToObject(txn->state, "session", session);
    if (!translate_area(txn, session))
        return;

    if (get(requested, "mbsSessionSubsc")) {
        char ref[OGS_UUID_FORMATTED_LENGTH + 1];

        nef_resource_new_ref(ref);
        cJSON_AddStringToObject(txn->state, "subscriptionRef", ref);
        nef_json_set(session, "mbsSessionSubsc", nef_mbs_subsc_to_upstream(
                    get(requested, "mbsSessionSubsc"), ref));
    }

    memset(&criteria, 0, sizeof(criteria));
    criteria.mbs_session_id = id;
    criteria.area = get(session, "mbsServiceArea");
    criteria.external_area = get(requested, "extMbsServiceArea");
    criteria.s_nssai = get(session, "snssai");
    criteria.dnn = nef_json_string(session, "dnn");
    if (get(session, "associatedSessionId"))
        OGS_SBI_FEATURES_SET(criteria.features, NMBSMF_MBSSESSION_MOCNS);
    if (get(session, "nrRedCapUeInfo"))
        OGS_SBI_FEATURES_SET(criteria.features, NMBSMF_MBSSESSION_REDCAP);
    nef_mb_smf_select(txn, &criteria, session_mb_smf_selected);
}

/*
 * [Implementation-defined] Jaime (UPV): the PCF authorizes the sessions if policy_authorization is set in the
 * configuration, and only the ones that have MBS Service Information, that is what it authorizes.
 *
 * TS 29.522 V19.8.0 clause 4.4.29.3.2: “if the NEF did not receive an MBS Session Identifier or received a TMGI allocation request within the "tmgiAllocReq" attribute, the NEF shall request TMGI allocation to the MB-SMF using the Nmbsmf_TMGI service API, as specified in 3GPP TS 29.532 [52];”
 */
static void session_mb_smf_selected(nef_txn_t *txn)
{
    const cJSON *session = get(txn->state, "session");
    nef_request_t request;

    if (!nef_self()->policy_authorization || !get(session, "mbsServInfo")) {
        create_session(txn);
        return;
    }
    if (!nef_json_is_true(session, "tmgiAllocReq")) {
        find_pcf(txn);
        return;
    }

    memset(&request, 0, sizeof(request));
    request.service_name = OpenAPI_service_name_nmbsmf_tmgi;
    request.method = OGS_SBI_HTTP_METHOD_POST;
    request.component[0] = "tmgi";
    request.nf_instance_id = nef_mb_smf_id(txn);
    request.body = cJSON_CreateObject();
    cJSON_AddNumberToObject(request.body, "tmgiNumber", 1);
    nef_txn_send(txn, &request, session_tmgi_allocated);
}

static void session_tmgi_allocated(nef_txn_t *txn, nef_answer_t *answer)
{
    cJSON *session = cJSON_GetObjectItemCaseSensitive(txn->state, "session");
    const cJSON *tmgi = cJSON_GetArrayItem(get(answer->json, "tmgiList"), 0);
    const char *nid = nef_json_string(answer->json, "nid");
    cJSON *id = NULL;

    if (!NEF_IS_SUCCESS(answer->status) ||
        !nef_json_string(tmgi, "mbsServiceId")) {
        nef_txn_relay_failure(txn, answer, nef_mbs_session_causes);
        return;
    }

    cJSON_AddItemToObject(txn->state, "tmgi", cJSON_Duplicate(tmgi, true));
    if (nef_json_string(answer->json, "expirationTime"))
        cJSON_AddStringToObject(txn->state, "expirationTime",
                nef_json_string(answer->json, "expirationTime"));
    /* the session is created where its TMGI was allocated */
    if (answer->nf_instance_id)
        nef_json_set_string(txn->state, "mbSmfId", answer->nf_instance_id);

    cJSON_DeleteItemFromObjectCaseSensitive(session, "tmgiAllocReq");
    id = cJSON_GetObjectItemCaseSensitive(session, "mbsSessionId");
    if (!id)
        id = cJSON_AddObjectToObject(session, "mbsSessionId");
    nef_json_set(id, "tmgi", cJSON_Duplicate(tmgi, true));
    if (nid)
        nef_json_set_string(id, "nid", nid);

    find_pcf(txn);
}

/*
 * TS 29.522 V19.8.0 clause 4.4.29.3.2: “if there is a PCF already serving the MBS Sessions of the location dependent MBS, the NEF shall use this PCF for MBS policy authorization of the received MBS Service Information;”
 */
static void find_pcf(nef_txn_t *txn)
{
    const cJSON *session = get(txn->state, "session");
    nef_request_t request;
    char *id = NULL;

    if (!nef_json_is_true(session, "locationDependent")) {
        authorize_session(txn, NULL, NULL);
        return;
    }

    id = cJSON_PrintUnformatted(get(session, "mbsSessionId"));
    ogs_assert(id);

    memset(&request, 0, sizeof(request));
    request.service_name = OpenAPI_service_name_nbsf_management;
    request.method = OGS_SBI_HTTP_METHOD_GET;
    request.component[0] = "pcf-mbs-bindings";
    request.param[0].name = "mbs-session-id";
    request.param[0].value = id;
    nef_txn_send(txn, &request, pcf_binding_found);
    ogs_free(id);
}

/* What an NF Instance ID and an NF Set ID can have */
#define NF_ID_CHARS "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.-_"

/*
 * TS 29.513 V19.7.0 clause 8.6.2.2: “If the NF received a PCF set ID or a PCF instance ID with a level of SBA binding as result of the Nbsf management service registration or discovery service operations, it should use that information as NF set level or NF instance level SBA Binding Indication to route requests to the PCF.”
 */
static char *routing_binding_to_pcf(const cJSON *binding)
{
    const char *level = nef_json_string(binding, "bindLevel");
    const char *id = nef_json_string(binding, "pcfId");
    const char *set = nef_json_string(binding, "pcfSetId");

    /* they are tokens of a header */
    if (id && (!*id || id[strspn(id, NF_ID_CHARS)]))
        id = NULL;
    if (set && (!*set || set[strspn(set, NF_ID_CHARS)]))
        set = NULL;
    if (level && !strcmp(level, "NF_SET") && set)
        return ogs_msprintf("bl=nf-set; nfset=%s%s%s", set, id ? "; nfinst=" : "", id ? id : "");
    if (level && !strcmp(level, "NF_INSTANCE") && id)
        return ogs_msprintf("bl=nf-instance; nfinst=%s%s%s", id, set ? "; nfset=" : "", set ? set : "");
    return NULL;
}

/* Without a binding, the NRF gives the PCF. */
static void pcf_binding_found(nef_txn_t *txn, nef_answer_t *answer)
{
    const cJSON *binding = cJSON_IsArray(answer->json) ?
        cJSON_GetArrayItem(answer->json, 0) : NULL;
    const char *fqdn = nef_json_string(binding, "pcfFqdn");
    const cJSON *end_point =
        cJSON_GetArrayItem(get(binding, "pcfIpEndPoints"), 0);
    const char *ipv4 = nef_json_string(end_point, "ipv4Address");
    const char *ipv6 = nef_json_string(end_point, "ipv6Address");
    const cJSON *port = get(end_point, "port");
    const char *id = nef_json_string(binding, "pcfId");
    char *uri = NULL, *routing_binding = NULL;

    if (!NEF_IS_SUCCESS(answer->status)) {
        ogs_warn("The BSF gives no PCF [%d]", answer->status);
        authorize_session(txn, NULL, NULL);
        return;
    }

    /*
     * [Implementation-defined] Jaime (UPV): the binding has no scheme, so the NEF uses the one of its own server.
     */
    if (!(id && ogs_sbi_nf_instance_find((char *)id)) &&
        (fqdn || ipv4 || ipv6)) {
        char port_buf[8] = "";

        if (cJSON_IsNumber(port))
            ogs_snprintf(port_buf, sizeof(port_buf), ":%d", port->valueint);
        uri = ogs_msprintf("%s://%s%s%s%s/npcf-mbspolicyauth/v1/contexts",
                OpenAPI_uri_scheme_ToString(ogs_sbi_server_first()->scheme),
                !fqdn && !ipv4 ? "[" : "", fqdn ? fqdn : ipv4 ? ipv4 : ipv6,
                !fqdn && !ipv4 ? "]" : "", port_buf);
    }

    routing_binding = routing_binding_to_pcf(binding);
    if (routing_binding)
        nef_json_set_string(txn->state, "pcfBinding", routing_binding);
    authorize_session(txn, uri, id);
    ogs_free(uri);
    ogs_free(routing_binding);
}

static void authorize_session(
        nef_txn_t *txn, const char *pcf_uri, const char *pcf_id)
{
    const cJSON *session = get(txn->state, "session");
    nef_request_t request;

    memset(&request, 0, sizeof(request));
    request.service_name = OpenAPI_service_name_npcf_mbspolicyauth;
    request.method = OGS_SBI_HTTP_METHOD_POST;
    request.uri = pcf_uri;
    request.component[0] = "contexts";
    request.nf_instance_id = pcf_id;
    request.routing_binding = nef_json_string(txn->state, "pcfBinding");

    request.body = cJSON_CreateObject();
    cJSON_AddItemToObject(request.body, "mbsSessionId",
            cJSON_Duplicate(get(session, "mbsSessionId"), true));
    cJSON_AddItemToObject(request.body, "mbsServInfo",
            cJSON_Duplicate(get(session, "mbsServInfo"), true));
    if (get(session, "dnn"))
        cJSON_AddItemToObject(request.body, "dnn",
                cJSON_Duplicate(get(session, "dnn"), true));
    if (get(session, "snssai"))
        cJSON_AddItemToObject(request.body, "snssai",
                cJSON_Duplicate(get(session, "snssai"), true));
    if (nef_json_is_true(session, "locationDependent")) {
        cJSON_AddTrueToObject(request.body, "reqForLocDepMbs");
        /* AreaSessPolicy */
        cJSON_AddStringToObject(request.body, "suppFeat", "1");
    }
    nef_txn_send(txn, &request, session_authorized);
}

static void session_authorized(nef_txn_t *txn, nef_answer_t *answer)
{
    cJSON *session = cJSON_GetObjectItemCaseSensitive(txn->state, "session");
    const cJSON *policy_id = get(answer->json, "areaSessPolId");

    if (!NEF_IS_SUCCESS(answer->status) || !answer->location) {
        undo_creation(txn, NULL);
        nef_txn_relay_failure(txn, answer, nef_mbs_session_causes);
        return;
    }

    cJSON_AddStringToObject(txn->state, "pcf", answer->location);
    /*
     * TS 29.513 V19.7.0 clause 8.6.2.2: “This SBA Binding Indication shall then be used instead of any PCF information received from the BSF.”
     */
    if (answer->binding)
        nef_json_set_string(txn->state, "pcfBinding", answer->binding);
    /* the MB-SMF gets it from the PCF */
    cJSON_DeleteItemFromObjectCaseSensitive(session, "mbsServInfo");
    if (policy_id)
        cJSON_AddItemToObject(session, "areaSessionPolicyId",
                cJSON_Duplicate(policy_id, true));

    create_session(txn);
}

static void create_session(nef_txn_t *txn)
{
    nef_request_t request;

    memset(&request, 0, sizeof(request));
    request.service_name = OpenAPI_service_name_nmbsmf_mbssession;
    request.method = OGS_SBI_HTTP_METHOD_POST;
    request.component[0] = "mbs-sessions";
    request.nf_instance_id = nef_mb_smf_id(txn);
    request.body = cJSON_CreateObject();
    cJSON_AddItemToObject(request.body, "mbsSession",
            cJSON_Duplicate(get(txn->state, "session"), true));
    nef_txn_send(txn, &request, session_created);
}

static void session_created(nef_txn_t *txn, nef_answer_t *answer)
{
    const cJSON *requested = get(txn->body, "mbsSession");
    const cJSON *created = get(answer->json, "mbsSession");
    const char *af_id = nef_json_string(txn->body, "afId");
    const char *subscription_ref =
        nef_json_string(txn->state, "subscriptionRef");
    const char *mb_smf_id = answer->nf_instance_id ?
        answer->nf_instance_id : nef_mb_smf_id(txn);
    nef_resource_t *resource = NULL, *subscription = NULL;
    cJSON *response = NULL, *session = NULL;
    char *location = NULL;

    if (!NEF_IS_SUCCESS(answer->status) || !created || !answer->location) {
        undo_creation(txn, NULL);
        nef_txn_relay_failure(txn, answer, nef_mbs_session_causes);
        return;
    }

    resource = nef_resource_add(txn, NEF_RESOURCE_MBS_SESSION);
    if (!resource) {
        undo_creation(txn, answer->location);
        nef_txn_fail(txn, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR,
                "INSUFFICIENT_RESOURCES", NULL);
        return;
    }

    resource->af_id = ogs_strdup(af_id);
    resource->body = cJSON_Duplicate(requested, true);
    cJSON_AddStringToObject(resource->upstream, "session", answer->location);
    if (mb_smf_id)
        cJSON_AddStringToObject(resource->upstream, "mbSmfId", mb_smf_id);
    if (nef_json_string(txn->state, "pcf"))
        cJSON_AddStringToObject(resource->upstream, "pcf",
                nef_json_string(txn->state, "pcf"));
    if (nef_json_string(txn->state, "pcfBinding"))
        cJSON_AddStringToObject(resource->upstream, "pcfBinding",
                nef_json_string(txn->state, "pcfBinding"));

    session = session_for_the_af(txn, requested, created);
    if (subscription_ref)
        subscription = nef_mbs_subsc_add(subscription_ref, af_id,
                get(requested, "mbsSessionSubsc"),
                get(created, "mbsSessionSubsc"),
                nef_json_string(get(created, "mbsSessionSubsc"),
                    "mbsSessionSubscUri"), resource);
    if (subscription) {
        cJSON *json = cJSON_Duplicate(
                get(subscription->body, "subscription"), true);
        char *uri = nef_resource_uri(txn->stream_id, txn->api->name,
                "mbs-sessions/subscriptions", subscription->ref);

        cJSON_AddStringToObject(json, "mbsSessionSubscUri", uri);
        cJSON_AddStringToObject(json, "subscriptionId", subscription->ref);
        nef_json_set(session, "mbsSessionSubsc", json);
        cJSON_AddStringToObject(
                resource->upstream, "subscriptionRef", subscription->ref);
        ogs_free(uri);
    }

    /* the identity that the session has at the end, also if the AF did not give it */
    if (get(session, "mbsSessionId"))
        nef_json_set(resource->body, "mbsSessionId",
                cJSON_Duplicate(get(session, "mbsSessionId"), true));
    if (get(session, "tmgi")) {
        cJSON *id = cJSON_GetObjectItemCaseSensitive(
                resource->body, "mbsSessionId");

        if (!id)
            id = cJSON_AddObjectToObject(resource->body, "mbsSessionId");
        nef_json_set(id, "tmgi",
                cJSON_Duplicate(get(session, "tmgi"), true));
        cJSON_DeleteItemFromObjectCaseSensitive(
                resource->body, "tmgiAllocReq");
        nef_tmgi_store(get(session, "tmgi"), af_id, mb_smf_id, NULL,
                nef_json_string(session, "expirationTime"));
    }
    if (get(session, "areaSessionId"))
        cJSON_AddItemToObject(resource->body, "areaSessionId",
                cJSON_Duplicate(get(session, "areaSessionId"), true));

    response = cJSON_CreateObject();
    cJSON_AddItemToObject(response, "mbsSession", session);
    if (get(answer->json, "eventList")) {
        cJSON *events = cJSON_Duplicate(get(answer->json, "eventList"), true);
        const cJSON *correlation_id = get(
                get(requested, "mbsSessionSubsc"), "notifyCorrelationId");

        cJSON_DeleteItemFromObjectCaseSensitive(events, "notifyCorrelationId");
        if (correlation_id)
            cJSON_AddItemToObject(events, "notifyCorrelationId",
                    cJSON_Duplicate(correlation_id, true));
        cJSON_AddItemToObject(response, "eventList", events);
    }
    nef_add_features(txn, response);

    location = nef_resource_uri(txn->stream_id,
            txn->api->name, "mbs-sessions", resource->ref);
    if (!nef_txn_respond(txn, OGS_SBI_HTTP_STATUS_CREATED, response, location)) {
        /* nobody knows its URI */
        ogs_warn("The AF left before its MBS session was created");
        undo_creation(txn, answer->location);
        if (subscription)
            nef_resource_remove(subscription);
        nef_resource_remove(resource);
    }
    ogs_free(location);
    nef_txn_remove(txn);
}

/* What was done before the step that failed */
static void undo_creation(nef_txn_t *txn, const char *session_uri)
{
    const cJSON *tmgi = get(txn->state, "tmgi");
    const char *pcf = nef_json_string(txn->state, "pcf");
    nef_request_t request;

    if (session_uri) {
        memset(&request, 0, sizeof(request));
        request.service_name = OpenAPI_service_name_nmbsmf_mbssession;
        request.method = OGS_SBI_HTTP_METHOD_DELETE;
        request.uri = session_uri;
        nef_send_and_forget(&request);
    }
    if (pcf) {
        memset(&request, 0, sizeof(request));
        request.service_name = OpenAPI_service_name_npcf_mbspolicyauth;
        request.method = OGS_SBI_HTTP_METHOD_DELETE;
        request.uri = pcf;
        request.routing_binding = nef_json_string(txn->state, "pcfBinding");
        nef_send_and_forget(&request);
    }
    if (tmgi) {
        cJSON *list = cJSON_CreateArray();
        char *value = NULL;

        cJSON_AddItemToArray(list, cJSON_Duplicate(tmgi, true));
        value = cJSON_PrintUnformatted(list);
        ogs_assert(value);
        memset(&request, 0, sizeof(request));
        request.service_name = OpenAPI_service_name_nmbsmf_tmgi;
        request.method = OGS_SBI_HTTP_METHOD_DELETE;
        request.component[0] = "tmgi";
        request.param[0].name = "tmgi-list";
        request.param[0].value = value;
        request.nf_instance_id = nef_mb_smf_id(txn);
        nef_send_and_forget(&request);
        nef_tmgi_forget(tmgi);
        ogs_free(value);
        cJSON_Delete(list);
    }
}

/* The representation of the response: what the AF asked for, as the MB-SMF took it */
static cJSON *session_for_the_af(
        const nef_txn_t *txn, const cJSON *requested, const cJSON *created)
{
    cJSON *session = cJSON_Duplicate(requested, true);
    const cJSON *external = get(requested, "extMbsServiceArea");
    const cJSON *item = NULL;
    cJSON *reduced = NULL;

    ogs_assert(session);
    cJSON_ArrayForEach(item, created)
        nef_json_set(session, item->string, cJSON_Duplicate(item, true));
    remove_attributes(session, write_only);
    remove_attributes(session, not_for_the_af);
    cJSON_DeleteItemFromObjectCaseSensitive(session, "mbsSessionSubsc");

    /* the NEF asked for the TMGI before the session */
    if (get(txn->state, "tmgi")) {
        nef_json_set(session, "tmgi",
                cJSON_Duplicate(get(txn->state, "tmgi"), true));
        if (get(txn->state, "expirationTime"))
            nef_json_set(session, "expirationTime", cJSON_Duplicate(
                        get(txn->state, "expirationTime"), true));
    }

    reduced = cJSON_DetachItemFromObjectCaseSensitive(
            session, "redMbsServArea");
    if (reduced && !OGS_SBI_FEATURES_IS_SET(
                txn->features, NEF_MBS_SESSION_REDUCED_AREA)) {
        ogs_warn("The MB-SMF reduced the area, that the AF cannot be told");
        cJSON_Delete(reduced);
    } else if (reduced && external) {
        cJSON *places = nef_area_to_external(external, reduced);

        cJSON_Delete(reduced);
        if (places)
            cJSON_AddItemToObject(session, "extRedMbsServArea", places);
    } else if (reduced) {
        cJSON_AddItemToObject(session, "redMbsServArea", reduced);
    }

    return session;
}

/* === Update =============================================================== */

/*
 * The state has "body", the session of the AF with the modifications; "session", the one for the MB-SMF; "patch", the
 * items for the MB-SMF; and "undo", the MBS Service Information that the PCF had, once it has the new one.
 */

static const char *not_modifiable(const nef_txn_t *txn, const char *path);
static void update_policy(nef_txn_t *txn);
static void policy_updated(nef_txn_t *txn, nef_answer_t *answer);
static void update_session(nef_txn_t *txn);
static void session_updated(nef_txn_t *txn, nef_answer_t *answer);
static void add_patch_item(cJSON *patch, const char *name,
        const cJSON *old, const cJSON *new);

void nef_handle_mbs_session_update(nef_txn_t *txn)
{
    static const char *const names[] = {
        "mbsServiceArea", "mbsServInfo", "activityStatus", "mbsFsaIdList"
    };
    const nef_resource_t *resource = txn->resource;
    cJSON *body = cJSON_Duplicate(resource->body, true);
    cJSON *session = NULL, *old = NULL, *patch = NULL;
    const cJSON *item = NULL;
    nef_schema_error_t error;
    char param[32];
    int i = 0;

    ogs_assert(body);
    if (cJSON_GetArraySize(txn->body) > OGS_SBI_MAX_NUM_OF_PATCH_ITEM) {
        cJSON_Delete(body);
        nef_txn_fail(txn, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "INVALID_MSG_FORMAT", "There are too many operations");
        return;
    }
    cJSON_ArrayForEach(item, txn->body) {
        const char *path = nef_json_string(item, "path");
        const char *from = nef_json_string(item, "from");
        const char *op = nef_json_string(item, "op");
        const char *reason =
            !strcmp(op, "test") ? NULL : not_modifiable(txn, path);

        if (!reason && from && !strcmp(op, "move"))
            reason = not_modifiable(txn, from);
        ogs_snprintf(param, sizeof(param), "/%d", i++);

        if (reason && *reason) {
            cJSON_Delete(body);
            nef_txn_fail_param(txn, OGS_SBI_HTTP_STATUS_FORBIDDEN,
                    "MODIFICATION_NOT_ALLOWED", param, reason);
            return;
        }
        /* an attribute that the NEF does not know: TS 29.500 clause 5.2.7.2 */
        if (reason)
            continue;
        if (ogs_sbi_json_patch(body, item)) {
            cJSON_Delete(body);
            nef_txn_fail_param(txn, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                    "MANDATORY_IE_INCORRECT", param,
                    "cannot be done in the MBS session");
            return;
        }
    }
    cJSON_AddItemToObject(txn->state, "body", body);

    /* the area may change from places to tracking areas, or the opposite */
    if (get(body, "extMbsServiceArea") && get(body, "mbsServiceArea"))
        cJSON_DeleteItemFromObjectCaseSensitive(body,
                get(resource->body, "extMbsServiceArea") ?
                    "extMbsServiceArea" : "mbsServiceArea");
    if (!nef_schema_check(&nef_schema_mbs_session, body, &error)) {
        nef_txn_fail_schema(txn, &error);
        return;
    }

    session = cJSON_Duplicate(body, true);
    cJSON_AddItemToObject(txn->state, "session", session);
    if (!translate_area(txn, session))
        return;

    old = cJSON_Duplicate(resource->body, true);
    if (get(old, "extMbsServiceArea")) {
        cJSON *area = area_from_external(old);

        if (area)
            nef_json_set(old, "mbsServiceArea", area);
    }
    patch = cJSON_AddArrayToObject(txn->state, "patch");
    for (i = 0; i < OGS_ARRAY_SIZE(names); i++)
        if (strcmp(names[i], "mbsServInfo") != 0 ||
            !nef_resource_upstream(resource, "pcf"))
            add_patch_item(patch, names[i],
                    get(old, names[i]), get(session, names[i]));
    cJSON_Delete(old);

    if (nef_resource_upstream(resource, "pcf") &&
        !ogs_sbi_json_is_equal(get(resource->body, "mbsServInfo"),
            get(body, "mbsServInfo")))
        update_policy(txn);
    else
        update_session(txn);
}

/*
 * NULL if it can be modified, an empty string if it is not an attribute of MbsSession, or else the reason.
 *
 * TS 29.522 V19.8.0 clause 4.4.29.3.3: “For a multicast or a broadcast MBS session, only the "mbsServiceArea" attribute, and/or the "mbsServInfo" attribute may be modified. For a multicast MBS session, the "activityStatus" attribute may also be modified. For a broadcast MBS session, the "mbsFsaIdList" attribute may also be modified.”
 */
static const char *not_modifiable(const nef_txn_t *txn, const char *path)
{
    const nef_attribute_t *attribute = NULL;
    const char *type = nef_json_string(txn->resource->body, "serviceType");
    size_t len;
    int i;

    if (*path != '/')
        return "The path is not of an attribute";
    path++;
    len = strcspn(path, "/");

#define IS(name) (strlen(name) == len && !strncmp(path, name, len))
    if (IS("mbsServiceArea") || IS("extMbsServiceArea") || IS("mbsServInfo"))
        return NULL;
    if (IS("activityStatus"))
        return !strcmp(type, "MULTICAST") ? NULL :
            "Only a multicast MBS session has it";
    if (IS("mbsFsaIdList"))
        return !strcmp(type, "BROADCAST") ? NULL :
            "Only a broadcast MBS session has it";

    for (attribute = nef_schema_mbs_session.attributes;
            attribute->name; attribute++)
        if (IS(attribute->name))
            return "It is given only when the MBS session is created";
    for (i = 0; read_only[i]; i++)
        if (IS(read_only[i]))
            return "It is read only";
#undef IS

    return "";
}

static void add_patch_item(cJSON *patch, const char *name,
        const cJSON *old, const cJSON *new)
{
    cJSON *item = NULL;
    char path[64];

    if ((!old && !new) || (old && new && ogs_sbi_json_is_equal(old, new)))
        return;

    item = cJSON_CreateObject();
    ogs_snprintf(path, sizeof(path), "/%s", name);
    cJSON_AddStringToObject(item, "op",
            !new ? "remove" : old ? "replace" : "add");
    cJSON_AddStringToObject(item, "path", path);
    if (new)
        cJSON_AddItemToObject(item, "value", cJSON_Duplicate(new, true));
    cJSON_AddItemToArray(patch, item);
}

/* The PCF has "from", and must have "to" */
static cJSON *policy_patch(const cJSON *from, const cJSON *to)
{
    cJSON *patch = cJSON_CreateObject();

    ogs_assert(patch);
    cJSON_AddItemToObject(patch, "mbsServInfo",
            to ? nef_json_merge_diff(from, to) : cJSON_CreateNull());

    return patch;
}

static void update_policy(nef_txn_t *txn)
{
    const nef_resource_t *resource = txn->resource;
    const cJSON *new = get(get(txn->state, "body"), "mbsServInfo");
    nef_request_t request;

    if (!new) {
        nef_txn_fail(txn, OGS_SBI_HTTP_STATUS_FORBIDDEN,
                "MODIFICATION_NOT_ALLOWED",
                "The PCF authorized the MBS Service Information");
        return;
    }

    memset(&request, 0, sizeof(request));
    request.service_name = OpenAPI_service_name_npcf_mbspolicyauth;
    request.method = OGS_SBI_HTTP_METHOD_PATCH;
    request.uri = nef_resource_upstream(resource, "pcf");
    request.routing_binding = nef_resource_upstream(resource, "pcfBinding");
    request.content_type = OGS_SBI_CONTENT_MERGE_PATCH_TYPE;
    request.body = policy_patch(get(resource->body, "mbsServInfo"), new);
    nef_txn_send(txn, &request, policy_updated);
}

/*
 * TS 29.522 V19.8.0 clause 4.4.29.3.3: “if the NEF receives an "indication that the PCF shall be contacted" within the "contactPcfInd" attribute from the PCF as specified in 3GPP TS 29.537 [63], the NEF shall relay this indication to the MB-SMF;”
 */
static void policy_updated(nef_txn_t *txn, nef_answer_t *answer)
{
    cJSON *flag = NULL;

    if (!NEF_IS_SUCCESS(answer->status)) {
        nef_txn_relay_failure(txn, answer, nef_mbs_session_causes);
        return;
    }

    if (answer->binding)
        nef_json_set_string(
                txn->resource->upstream, "pcfBinding", answer->binding);
    cJSON_AddItemToObject(txn->state, "undo", cJSON_Duplicate(
                get(txn->resource->body, "mbsServInfo"), true));
    if (nef_json_is_true(answer->json, "contactPcfInd")) {
        flag = cJSON_CreateTrue();
        add_patch_item(cJSON_GetObjectItemCaseSensitive(txn->state, "patch"),
                "contactPcfInd", NULL, flag);
        cJSON_Delete(flag);
    }

    update_session(txn);
}

static void update_session(nef_txn_t *txn)
{
    const cJSON *patch = get(txn->state, "patch");
    nef_request_t request;

    if (!cJSON_GetArraySize(patch)) {
        nef_answer_t done = { .status = OGS_SBI_HTTP_STATUS_NO_CONTENT };

        session_updated(txn, &done);
        return;
    }

    memset(&request, 0, sizeof(request));
    request.service_name = OpenAPI_service_name_nmbsmf_mbssession;
    request.method = OGS_SBI_HTTP_METHOD_PATCH;
    request.uri = nef_resource_upstream(txn->resource, "session");
    request.content_type = OGS_SBI_CONTENT_PATCH_TYPE;
    request.body = cJSON_Duplicate(patch, true);
    nef_txn_send(txn, &request, session_updated);
}

static void session_updated(nef_txn_t *txn, nef_answer_t *answer)
{
    nef_resource_t *resource = txn->resource;
    const cJSON *undo = get(txn->state, "undo");
    const cJSON *reduced = NULL, *external = NULL;
    cJSON *response = NULL, *body = NULL, *places = NULL;
    nef_request_t request;

    if (!NEF_IS_SUCCESS(answer->status)) {
        if (undo) {
            memset(&request, 0, sizeof(request));
            request.service_name = OpenAPI_service_name_npcf_mbspolicyauth;
            request.method = OGS_SBI_HTTP_METHOD_PATCH;
            request.uri = nef_resource_upstream(resource, "pcf");
            request.routing_binding =
                nef_resource_upstream(resource, "pcfBinding");
            request.content_type = OGS_SBI_CONTENT_MERGE_PATCH_TYPE;
            request.body = policy_patch(
                    get(get(txn->state, "body"), "mbsServInfo"), undo);
            nef_send_and_forget(&request);
        }
        nef_txn_relay_failure(txn, answer, nef_mbs_session_causes);
        return;
    }

    body = cJSON_DetachItemFromObjectCaseSensitive(txn->state, "body");
    cJSON_Delete(resource->body);
    resource->body = body;

    reduced = get(get(answer->json, "mbsSession"), "redMbsServArea");
    if (reduced && OGS_SBI_FEATURES_IS_SET(
                txn->features, NEF_MBS_SESSION_REDUCED_AREA)) {
        external = get(body, "extMbsServiceArea");
        places = external ? nef_area_to_external(external, reduced) : NULL;
        response = cJSON_CreateObject();
        if (places)
            cJSON_AddItemToObject(response, "reducedExtMbsServArea", places);
        else if (!external)
            cJSON_AddItemToObject(response, "reducedMbsServArea",
                    cJSON_Duplicate(reduced, true));
        nef_txn_finish(txn, OGS_SBI_HTTP_STATUS_OK, response);
        return;
    }

    nef_txn_finish(txn, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL);
}

/* === Deletion ============================================================= */

static void delete_session(nef_txn_t *txn);
static void policy_deleted(nef_txn_t *txn, nef_answer_t *answer);
static void session_deleted(nef_txn_t *txn, nef_answer_t *answer);
static void remove_session(nef_resource_t *resource);

void nef_handle_mbs_session_delete(nef_txn_t *txn)
{
    const char *pcf = nef_resource_upstream(txn->resource, "pcf");
    nef_request_t request;

    if (!pcf) {
        delete_session(txn);
        return;
    }

    memset(&request, 0, sizeof(request));
    request.service_name = OpenAPI_service_name_npcf_mbspolicyauth;
    request.method = OGS_SBI_HTTP_METHOD_DELETE;
    request.uri = pcf;
    request.routing_binding =
        nef_resource_upstream(txn->resource, "pcfBinding");
    nef_txn_send(txn, &request, policy_deleted);
}

static void policy_deleted(nef_txn_t *txn, nef_answer_t *answer)
{
    /* what is not there is deleted */
    if (!NEF_IS_SUCCESS(answer->status) &&
        answer->status != OGS_SBI_HTTP_STATUS_NOT_FOUND) {
        nef_txn_relay_failure(txn, answer, nef_mbs_session_causes);
        return;
    }

    cJSON_DeleteItemFromObjectCaseSensitive(txn->resource->upstream, "pcf");
    delete_session(txn);
}

static void delete_session(nef_txn_t *txn)
{
    nef_request_t request;

    memset(&request, 0, sizeof(request));
    request.service_name = OpenAPI_service_name_nmbsmf_mbssession;
    request.method = OGS_SBI_HTTP_METHOD_DELETE;
    request.uri = nef_resource_upstream(txn->resource, "session");
    nef_txn_send(txn, &request, session_deleted);
}

static void session_deleted(nef_txn_t *txn, nef_answer_t *answer)
{
    if (!NEF_IS_SUCCESS(answer->status) &&
        answer->status != OGS_SBI_HTTP_STATUS_NOT_FOUND) {
        nef_txn_relay_failure(txn, answer, nef_mbs_session_causes);
        return;
    }

    remove_session(txn->resource);
    nef_txn_finish(txn, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL);
}

/* With the subscription that was created with it */
static void remove_session(nef_resource_t *resource)
{
    const char *ref = nef_resource_upstream(resource, "subscriptionRef");
    nef_resource_t *subscription = ref ? nef_resource_find(
            NEF_RESOURCE_MBS_SESSION_SUBSCRIPTION, ref) : NULL;

    if (subscription)
        nef_mbs_subsc_end(subscription);
    nef_resource_remove(resource);
}

/* === Release by the MB-SMF ================================================ */

nef_resource_t *nef_mbs_session_find(
        const cJSON *mbs_session_id, const cJSON *area_session_id)
{
    const cJSON *tmgi = get(mbs_session_id, "tmgi");
    nef_resource_t *resource = NULL;

    for (resource = nef_resource_first(NEF_RESOURCE_MBS_SESSION); resource;
            resource = nef_resource_next(resource)) {
        const cJSON *id = get(resource->body, "mbsSessionId");

        if (area_session_id && !ogs_sbi_json_is_equal(area_session_id,
                    get(resource->body, "areaSessionId")))
            continue;
        if (tmgi ? nef_tmgi_is_equal(tmgi, get(id, "tmgi")) :
                ogs_sbi_json_is_equal(get(mbs_session_id, "ssm"),
                    get(id, "ssm")))
            return resource;
    }

    return NULL;
}

static void release_session(nef_txn_t *txn)
{
    const char *pcf = nef_resource_upstream(txn->resource, "pcf");
    nef_request_t request;

    if (pcf) {
        memset(&request, 0, sizeof(request));
        request.service_name = OpenAPI_service_name_npcf_mbspolicyauth;
        request.method = OGS_SBI_HTTP_METHOD_DELETE;
        request.uri = pcf;
        request.routing_binding =
            nef_resource_upstream(txn->resource, "pcfBinding");
        nef_send_and_forget(&request);
    }

    remove_session(txn->resource);
    nef_txn_remove(txn);
}

void nef_mbs_session_released(nef_resource_t *resource)
{
    nef_resource_start(resource, release_session);
}
