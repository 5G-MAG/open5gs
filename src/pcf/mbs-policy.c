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

#include "mbs-policy.h"
#include "mbs-qos.h"

typedef struct mbs_session_s mbs_session_t;

/* A dialogue with the BSF or with the UDR, that ends when the answer comes, when there is no NF, or when the timer expires */
typedef struct mbs_client_s {
    ogs_sbi_object_t sbi;
    ogs_pool_id_t id;
    ogs_timer_t *timer;
} mbs_client_t;

/* An Individual MBS Application Session Context */
typedef struct mbs_app_s {
    ogs_lnode_t lnode;
    char *id;
    mbs_session_t *session;
    cJSON *doc;             /* MbsAppSessionCtxt */
    cJSON *decision;        /* MbsPolicyDecision; NULL without MBS service information */
    uint32_t revision;      /* of the last change of the decision */
} mbs_app_t;

/* An Individual MBS Policy: the MBS policy association */
typedef struct mbs_association_s {
    ogs_lnode_t lnode;
    char *id;
    mbs_session_t *session;
    cJSON *doc;             /* MbsPolicyCtxtData */
    uint64_t features;
    bool negotiated;        /* the MB-SMF sent suppFeat */
    cJSON *decision;        /* MbsPolicyDecision as the MB-SMF has it */
    cJSON *previous;        /* the decision before the last provisioning */
    cJSON *failed;          /* the rules that the MB-SMF reported: map of { rule, qos, reinstalled, modified }, with the version that failed */
    uint32_t revision;
} mbs_association_t;

typedef enum {
    BINDING_NONE = 0,
    BINDING_PENDING,        /* waiting for the answer to the registration */
    BINDING_REGISTERED,
    BINDING_OTHER_PCF,      /* waiting for the binding of the PCF that already serves the MBS session */
    BINDING_CLOSING,        /* waiting for the answer to the deregistration */
} binding_state_e;

/* What the PCF has for an MBS session: it exists while it has a resource, an operation or a request to the BSF */
struct mbs_session_s {
    ogs_lnode_t lnode;
    ogs_sbi_mbs_session_key_t key;
    cJSON *mbs_session_id;
    ogs_list_t association_list;
    ogs_list_t app_list;
    ogs_list_t operation_list;

    mbs_client_t bsf;
    binding_state_e binding;
    char *binding_uri;      /* Individual PCF for an MBS Session Binding */
    cJSON *other_pcf;       /* of BINDING_OTHER_PCF: the MbsExtProblemDetails with its address */
    int holds;              /* it is not released meanwhile */
};

typedef enum {
    CREATE_ASSOCIATION = 1,
    UPDATE_ASSOCIATION,
    CREATE_APP,
    UPDATE_APP,
} operation_type_e;

/* A request that waits for the BSF or for the UDR before it is executed */
typedef struct mbs_operation_s {
    ogs_lnode_t lnode;
    operation_type_e type;
    mbs_session_t *session;
    ogs_pool_id_t stream_id;
    cJSON *body;
    char *resource_id;      /* of an update */
    mbs_client_t udr;
    bool by_application;    /* the UDR is asked by the AF application identifier */
    cJSON *policy_data;     /* MbsSessPolCtrlData, NULL if the UDR has none or is not used */
    bool waits_bsf;
    bool resumes;           /* the BSF answered: it is about to continue */
} mbs_operation_t;

static OGS_LIST(mbs_session_list);
static uint32_t mbs_resource_seq;
static uint32_t mbs_revision;
static ogs_pool_id_t mbs_client_seq;
static char *mbs_recovery_time;

static void operation_ask_bsf(mbs_operation_t *op);
static void operation_run(mbs_operation_t *op);
static void operation_execute(mbs_operation_t *op);
static void session_release(mbs_session_t *session);

/* === Answers === */

static void send_error(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, int status, const char *cause, const char *detail)
{
    ogs_warn("Request on an MBS session is rejected [%d:%s] %s", status, cause ? cause : "", detail);
    ogs_assert(true == ogs_sbi_server_send_error(stream, status, recvmsg,
            status == OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT ? "Cannot discover" : "MBS policy request is not accepted", detail, cause));
}

/* MbsExtProblemDetails: ProblemDetails and AcceptableMbsServInfo */
static void send_reject(ogs_sbi_stream_t *stream, const pcf_mbs_reject_t *reject)
{
    cJSON *body;

    if (!reject->acc_max_mbs_bw) {
        send_error(stream, NULL, reject->status, reject->cause, reject->detail);
        return;
    }
    ogs_warn("Request on an MBS session is rejected [%d:%s] %s", reject->status, reject->cause, reject->detail);
    body = cJSON_CreateObject();
    ogs_assert(body);
    cJSON_AddStringToObject(body, "title", "MBS policy request is not accepted");
    cJSON_AddNumberToObject(body, "status", reject->status);
    cJSON_AddStringToObject(body, "detail", reject->detail);
    cJSON_AddStringToObject(body, "cause", reject->cause);
    cJSON_AddStringToObject(body, "accMaxMbsBw", reject->acc_max_mbs_bw);
    ogs_assert(true == ogs_sbi_server_send_json(stream, reject->status, OGS_SBI_CONTENT_PROBLEM_TYPE, NULL, body));
    cJSON_Delete(body);
}

static void send_resource(ogs_sbi_stream_t *stream, int status, OpenAPI_service_name_e service, const char *resource, const char *id,
        const cJSON *body)
{
    ogs_sbi_server_t *server = ogs_sbi_server_from_stream(stream);
    ogs_sbi_header_t header;
    char *location = NULL;

    ogs_assert(server);
    if (id) {
        memset(&header, 0, sizeof(header));
        header.service.name = (char *)OpenAPI_service_name_ToString(service);
        header.api.version = (char *)OGS_SBI_API_V1;
        header.resource.component[0] = (char *)resource;
        header.resource.component[1] = (char *)id;
        location = ogs_sbi_server_uri(server, &header);
        ogs_assert(location);
    }
    ogs_assert(true == ogs_sbi_server_send_json(stream, status, OGS_SBI_CONTENT_JSON_TYPE, location, body));
    if (location)
        ogs_free(location);
}

/* MbsPolicyData, with the complete decision or with what changes */
static void send_association(ogs_sbi_stream_t *stream, int status, const mbs_association_t *association, const cJSON *policies)
{
    cJSON *body = cJSON_CreateObject();

    ogs_assert(body);
    cJSON_AddItemToObject(body, "mbsPolicyCtxtData", cJSON_Duplicate(association->doc, 1));
    if (policies)
        cJSON_AddItemToObject(body, "mbsPolicies", cJSON_Duplicate(policies, 1));
    if (association->negotiated) {
        char *features = ogs_sbi_features_to_string(association->features, 0);

        ogs_assert(features);
        cJSON_AddStringToObject(body, "suppFeat", features);
        ogs_free(features);
    }
    send_resource(stream, status, OpenAPI_service_name_npcf_mbspolicycontrol, OGS_SBI_RESOURCE_NAME_MBS_POLICIES,
            status == OGS_SBI_HTTP_STATUS_CREATED ? association->id : NULL, body);
    cJSON_Delete(body);
}

/* === Dialogues with the BSF and the UDR === */

static void client_timer_expire(void *data)
{
    pcf_event_t *e = pcf_event_new(PCF_EVENT_MBS_CLIENT_TIMEOUT);

    ogs_assert(e);
    e->mbs_client_id = OGS_POINTER_TO_UINT(data);
    if (ogs_queue_push(ogs_app()->queue, e) != OGS_OK)
        ogs_event_free(e);
}

static void client_init(mbs_client_t *client)
{
    client->sbi.type = OGS_SBI_OBJ_MBS_POLICY_TYPE;
    if (++mbs_client_seq > OGS_MAX_POOL_ID)
        mbs_client_seq = OGS_MIN_POOL_ID;
    client->id = mbs_client_seq;
    client->timer = ogs_timer_add(ogs_app()->timer_mgr, client_timer_expire, OGS_UINT_TO_POINTER(client->id));
    ogs_assert(client->timer);
}

static void client_stop(mbs_client_t *client)
{
    ogs_timer_stop(client->timer);
    ogs_sbi_xact_remove_all(&client->sbi);
}

static void client_final(mbs_client_t *client)
{
    client_stop(client);
    ogs_timer_delete(client->timer);
    ogs_sbi_object_free(&client->sbi);
}

/* False if the request cannot be sent: there will be no answer. A transport failure gives no event, hence the timer. */
static bool client_send(mbs_client_t *client, OpenAPI_service_name_e service, ogs_sbi_build_f build, void *context)
{
    ogs_sbi_xact_t *xact = ogs_sbi_xact_add(client->id, &client->sbi, service, NULL, build, context, NULL);

    if (!xact) {
        ogs_error("ogs_sbi_xact_add() failed");
        return false;
    }
    if (ogs_sbi_discover_and_send(xact) != OGS_OK) {
        ogs_error("ogs_sbi_discover_and_send() failed");
        ogs_sbi_xact_remove(xact);
        return false;
    }
    ogs_timer_start(client->timer, ogs_local_conf()->time.message.sbi.client_wait_duration);
    return true;
}

/* === MBS sessions === */

static mbs_session_t *session_find(const ogs_sbi_mbs_session_key_t *key)
{
    mbs_session_t *session = NULL;

    ogs_list_for_each(&mbs_session_list, session)
        if (ogs_sbi_mbs_session_key_match(&session->key, key))
            return session;
    return NULL;
}

static mbs_session_t *session_find_or_add(const cJSON *mbs_session_id)
{
    ogs_sbi_mbs_session_key_t key;
    mbs_session_t *session;

    if (!ogs_sbi_mbs_session_key_parse(&key, mbs_session_id))
        return NULL;
    session = session_find(&key);
    if (session) {
        /* the other identity of the MBS session, if it was not known */
        if (!session->key.tmgi && key.tmgi) {
            session->key.tmgi = key.tmgi;
            key.tmgi = NULL;
            ogs_sbi_json_merge_patch(session->mbs_session_id, mbs_session_id);
        } else if (!session->key.ssm && key.ssm) {
            session->key.ssm = key.ssm;
            key.ssm = NULL;
            ogs_sbi_json_merge_patch(session->mbs_session_id, mbs_session_id);
        }
        ogs_sbi_mbs_session_key_free(&key);
        return session;
    }
    session = ogs_calloc(1, sizeof(*session));
    ogs_assert(session);
    session->key = key;
    session->mbs_session_id = cJSON_Duplicate(mbs_session_id, 1);
    ogs_assert(session->mbs_session_id);
    client_init(&session->bsf);
    ogs_list_add(&mbs_session_list, session);
    return session;
}

static void session_free(mbs_session_t *session)
{
    ogs_list_remove(&mbs_session_list, session);
    client_final(&session->bsf);
    ogs_sbi_mbs_session_key_free(&session->key);
    cJSON_Delete(session->mbs_session_id);
    cJSON_Delete(session->other_pcf);
    if (session->binding_uri)
        ogs_free(session->binding_uri);
    ogs_free(session);
}

static void app_free(mbs_app_t *app)
{
    ogs_list_remove(&app->session->app_list, app);
    cJSON_Delete(app->doc);
    cJSON_Delete(app->decision);
    ogs_free(app->id);
    ogs_free(app);
}

static void association_free(mbs_association_t *association)
{
    ogs_list_remove(&association->session->association_list, association);
    cJSON_Delete(association->doc);
    cJSON_Delete(association->decision);
    cJSON_Delete(association->previous);
    cJSON_Delete(association->failed);
    ogs_free(association->id);
    ogs_free(association);
}

static void operation_free(mbs_operation_t *op)
{
    ogs_list_remove(&op->session->operation_list, op);
    client_final(&op->udr);
    cJSON_Delete(op->body);
    cJSON_Delete(op->policy_data);
    if (op->resource_id)
        ogs_free(op->resource_id);
    ogs_free(op);
}

static mbs_association_t *association_find(const char *id)
{
    mbs_session_t *session = NULL;
    mbs_association_t *association = NULL;

    ogs_list_for_each(&mbs_session_list, session)
        ogs_list_for_each(&session->association_list, association)
            if (!strcmp(association->id, id))
                return association;
    return NULL;
}

static mbs_app_t *app_find(const char *id)
{
    mbs_session_t *session = NULL;
    mbs_app_t *app = NULL;

    ogs_list_for_each(&mbs_session_list, session)
        ogs_list_for_each(&session->app_list, app)
            if (!strcmp(app->id, id))
                return app;
    return NULL;
}

static bool same_area(const cJSON *a, const cJSON *b)
{
    const cJSON *x = ogs_sbi_json_get(a, "areaSessPolId"), *y = ogs_sbi_json_get(b, "areaSessPolId");

    return x && y ? x->valueint == y->valueint : !x && !y;
}

/*
 * The session binding of TS 29.513 V19.7.0 clause 6.5.1, by the MBS Session ID and the Area Session Policy ID.
 * [Implementation-defined] Jaime (UPV): if several MBS application session contexts match, the one whose policies changed last.
 */
static mbs_app_t *session_bound_app(const mbs_session_t *session, const cJSON *association_doc)
{
    mbs_app_t *app = NULL, *found = NULL;

    ogs_list_for_each(&session->app_list, app)
        if (app->decision && same_area(app->doc, association_doc) && (!found || (int32_t)(app->revision - found->revision) > 0))
            found = app;
    return found;
}

/* === PCF for an MBS Session Binding (TS 29.521 V19.7.0 clauses 4.2.2.4 and 4.2.3.4) === */

static void add_own_address(cJSON *binding)
{
    ogs_sbi_nf_service_t *service =
        ogs_sbi_nf_service_find_by_name(ogs_sbi_self()->nf_instance, OpenAPI_service_name_npcf_mbspolicycontrol);
    cJSON *end_points = cJSON_CreateArray();
    int i;

    ogs_assert(end_points);
    if (service && service->fqdn)
        cJSON_AddStringToObject(binding, "pcfFqdn", service->fqdn);
    for (i = 0; service && i < service->num_of_addr; i++) {
        ogs_sockaddr_t *ipv4 = service->addr[i].ipv4, *ipv6 = service->addr[i].ipv6;
        cJSON *end_point;

        if (!ipv4 && !ipv6)
            continue;
        end_point = cJSON_CreateObject();
        ogs_assert(end_point);
        /* an IpEndPoint has one address */
        if (ipv4) {
            char *addr = ogs_ipstrdup(ipv4);

            cJSON_AddStringToObject(end_point, "ipv4Address", addr);
            ogs_free(addr);
        } else {
            char *addr = ogs_ipstrdup(ipv6);

            cJSON_AddStringToObject(end_point, "ipv6Address", addr);
            ogs_free(addr);
        }
        if (service->addr[i].is_port)
            cJSON_AddNumberToObject(end_point, "port", service->addr[i].port);
        cJSON_AddItemToArray(end_points, end_point);
    }
    if (cJSON_GetArraySize(end_points))
        cJSON_AddItemToObject(binding, "pcfIpEndPoints", end_points);
    else
        cJSON_Delete(end_points);
}

static ogs_sbi_request_t *build_register(void *context, void *data)
{
    mbs_session_t *session = context;
    cJSON *binding = cJSON_CreateObject();
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request;
    char *text;

    ogs_assert(binding);
    if (!mbs_recovery_time) {
        mbs_recovery_time = ogs_sbi_gmtime_string(ogs_time_now());
        ogs_assert(mbs_recovery_time);
    }
    cJSON_AddItemToObject(binding, "mbsSessionId", cJSON_Duplicate(session->mbs_session_id, 1));
    add_own_address(binding);
    /* the pcfId and the recoveryTime tell the BSF that a binding of this PCF is from before a restart */
    cJSON_AddStringToObject(binding, "pcfId", ogs_sbi_self()->nf_instance->id);
    cJSON_AddStringToObject(binding, "recoveryTime", mbs_recovery_time);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.h.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_nbsf_management);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_PCF_MBS_BINDINGS;
    request = ogs_sbi_build_request(&message);
    if (request) {
        text = cJSON_PrintUnformatted(binding);
        ogs_assert(text);
        ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
        request->http.content = ogs_strdup(text);
        request->http.content_length = strlen(text);
        cJSON_free(text);
    }
    cJSON_Delete(binding);
    return request;
}

static ogs_sbi_request_t *build_deregister(void *context, void *data)
{
    mbs_session_t *session = context;
    ogs_sbi_message_t message;

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_DELETE;
    message.h.uri = session->binding_uri;
    return ogs_sbi_build_request(&message);
}

/* TS 29.521 V19.7.0 clause 4.2.4.4 */
static ogs_sbi_request_t *build_discover_binding(void *context, void *data)
{
    mbs_session_t *session = context;
    char *id = cJSON_PrintUnformatted(session->mbs_session_id);
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request;

    ogs_assert(id);
    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_GET;
    message.h.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_nbsf_management);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_PCF_MBS_BINDINGS;
    request = ogs_sbi_build_request(&message);
    if (request)
        ogs_sbi_header_set(request->http.params, "mbs-session-id", id);
    cJSON_free(id);
    return request;
}

static void session_clear_binding(mbs_session_t *session)
{
    session->binding = BINDING_NONE;
    cJSON_Delete(session->other_pcf);
    session->other_pcf = NULL;
    if (session->binding_uri)
        ogs_free(session->binding_uri);
    session->binding_uri = NULL;
}

/* The end of a request to the BSF: the operations that wait for it continue. One of them may end others, so the list is read again each time. */
static void session_binding_done(mbs_session_t *session, binding_state_e state)
{
    bool was_closing = session->binding == BINDING_CLOSING;
    mbs_operation_t *op = NULL;

    client_stop(&session->bsf);
    if (state == BINDING_NONE)
        session_clear_binding(session);
    session->binding = state;

    ogs_list_for_each(&session->operation_list, op) {
        if (op->waits_bsf)
            op->resumes = true;
        op->waits_bsf = false;
    }
    session->holds++;
    for (;;) {
        ogs_list_for_each(&session->operation_list, op)
            if (op->resumes)
                break;
        if (!op)
            break;
        op->resumes = false;
        if (was_closing)
            operation_ask_bsf(op);
        else
            operation_run(op);
    }
    session->holds--;
    session_release(session);
}

/* Without a resource or an operation the PCF does not serve the MBS session any more */
static void session_release(mbs_session_t *session)
{
    if (session->holds)
        return;
    if (ogs_list_first(&session->association_list) || ogs_list_first(&session->app_list) || ogs_list_first(&session->operation_list))
        return;
    if (session->binding == BINDING_PENDING || session->binding == BINDING_OTHER_PCF || session->binding == BINDING_CLOSING)
        return;
    if (session->binding == BINDING_REGISTERED && session->binding_uri) {
        session->binding = BINDING_CLOSING;
        if (client_send(&session->bsf, OpenAPI_service_name_nbsf_management, build_deregister, session))
            return;
    }
    session_free(session);
}

/* The address that the BSF gives in a 403 is that of this PCF */
static bool is_own_address(const cJSON *problem)
{
    const char *fqdn = ogs_sbi_json_get_string(problem, "pcfFqdn");
    cJSON *self = cJSON_CreateObject();
    bool own;

    ogs_assert(self);
    add_own_address(self);
    own = (fqdn && ogs_sbi_json_get_string(self, "pcfFqdn") && !ogs_strcasecmp(fqdn, ogs_sbi_json_get_string(self, "pcfFqdn"))) ||
        (!fqdn && ogs_sbi_json_get(problem, "pcfIpEndPoints") &&
         ogs_sbi_json_is_equal(ogs_sbi_json_get(problem, "pcfIpEndPoints"), ogs_sbi_json_get(self, "pcfIpEndPoints")));
    cJSON_Delete(self);
    return own;
}

/* The apiRoot of the PCF that the BSF gives in a 403, NULL if it is not there */
static char *other_pcf_api_root(ogs_sbi_stream_t *stream, const cJSON *problem)
{
    const char *fqdn = ogs_sbi_json_get_string(problem, "pcfFqdn");
    const cJSON *end_point = NULL;
    ogs_sbi_server_t *server = ogs_sbi_server_from_stream(stream);
    const char *scheme;
    char *api_root = NULL;

    ogs_assert(server);
    scheme = server->scheme == OpenAPI_uri_scheme_https ? "https" : "http";

    end_point = cJSON_GetArrayItem(ogs_sbi_json_get(problem, "pcfIpEndPoints"), 0);
    {
        const char *ipv4 = ogs_sbi_json_get_string(end_point, "ipv4Address"), *ipv6 = ogs_sbi_json_get_string(end_point, "ipv6Address");
        const cJSON *port = ogs_sbi_json_get(end_point, "port");
        const char *host = fqdn ? fqdn : ipv4 ? ipv4 : ipv6;
        bool bracket = !fqdn && !ipv4 && ipv6;
        char suffix[8] = "";

        if (ogs_sbi_json_is_integer(port, 1, 65535))
            ogs_snprintf(suffix, sizeof(suffix), ":%d", port->valueint);
        if (host)
            api_root = ogs_msprintf("%s://%s%s%s%s", scheme, bracket ? "[" : "", host, bracket ? "]" : "", suffix);
    }
    return api_root;
}

static void send_redirection(ogs_sbi_stream_t *stream, const char *api_root, const char *pcf_id)
{
    ogs_sbi_message_t message;
    ogs_sbi_response_t *response = NULL;

    memset(&message, 0, sizeof(message));
    message.http.location = (char *)api_root;
    response = ogs_sbi_build_response(&message, OGS_SBI_HTTP_STATUS_PERMANENT_REDIRECT);
    ogs_assert(response);
    if (pcf_id) {
        /* TS 29.500 V19.7.1 clause 5.2.3.2.13 */
        char *target = ogs_msprintf("nfinst=%s", pcf_id);

        ogs_assert(target);
        ogs_sbi_header_set(response->http.headers, OGS_SBI_CUSTOM_TARGET_NF_ID, target);
        ogs_free(target);
    }
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));
}

/*
 * TS 29.537 V19.4.0 table 6.1.3.2.3.1-3: a 308 with the apiRoot of the PCF that already serves the MBS session.
 * [Implementation-defined] Jaime (UPV): also for the Npcf_MBSPolicyAuthorization, whose own table does not say it; otherwise two PCFs would
 * have policies for the MBS session.
 */
static void session_redirect(mbs_session_t *session, const cJSON *problem, const char *pcf_id)
{
    mbs_operation_t *op = NULL, *next = NULL;

    ogs_list_for_each_safe(&session->operation_list, next, op) {
        ogs_sbi_stream_t *stream;
        char *api_root;

        if (!op->waits_bsf)
            continue;
        stream = ogs_sbi_stream_find_by_id(op->stream_id);
        api_root = stream ? other_pcf_api_root(stream, problem) : NULL;
        if (stream && api_root) {
            ogs_info("Another PCF serves the MBS session [%s]", api_root);
            send_redirection(stream, api_root, pcf_id);
        } else if (stream) {
            send_error(stream, NULL, OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT, NULL, "The BSF does not say which PCF serves the MBS session");
        }
        if (api_root)
            ogs_free(api_root);
        operation_free(op);
    }
    session_binding_done(session, BINDING_NONE);
}

/*
 * There is a binding for the MBS session. If it is of another PCF, the BSF only says its address, and it is asked for its NF Instance ID, which
 * is in the binding. The binding of this PCF does not say its URI either, and it cannot be deleted: the BSF removes it with the recoveryTime
 * of the next one that this PCF registers.
 *
 * TS 29.500 V19.7.1 clause 6.10.9.1: “When redirecting a request to a different NF instance (e.g. in a same NF set), the NF (service) instance ID of the target NF (service) instance towards which the request is redirected should be indicated in the 3gpp-Sbi-Target-Nf-Id header”
 */
static void session_find_other_pcf(mbs_session_t *session, const char *content)
{
    session->other_pcf = content ? cJSON_Parse(content) : NULL;
    if (is_own_address(session->other_pcf)) {
        /* this PCF does not know of it: it is from before a restart */
        session_binding_done(session, BINDING_REGISTERED);
        return;
    }
    client_stop(&session->bsf);
    session->binding = BINDING_OTHER_PCF;
    if (!client_send(&session->bsf, OpenAPI_service_name_nbsf_management, build_discover_binding, session))
        session_redirect(session, session->other_pcf, NULL);
}

static void session_other_pcf_found(mbs_session_t *session, int status, const char *content)
{
    cJSON *bindings = status == OGS_SBI_HTTP_STATUS_OK && content ? cJSON_Parse(content) : NULL;
    const cJSON *binding = cJSON_IsArray(bindings) ? cJSON_GetArrayItem(bindings, 0) : NULL;
    const char *pcf_id = ogs_sbi_json_get_string(binding, "pcfId");

    session_redirect(session, session->other_pcf, pcf_id);
    cJSON_Delete(bindings);
}

static void session_handle_bsf(mbs_session_t *session, int status, const char *location, const char *content)
{
    if (session->binding == BINDING_OTHER_PCF) {
        session_other_pcf_found(session, status, content);
        return;
    }
    if (session->binding == BINDING_CLOSING) {
        if (status != OGS_SBI_HTTP_STATUS_NO_CONTENT && status != OGS_SBI_HTTP_STATUS_NOT_FOUND)
            ogs_warn("The BSF does not remove the MBS session binding [%d]", status);
        session_binding_done(session, BINDING_NONE);
    } else if (session->binding == BINDING_PENDING) {
        if (status == OGS_SBI_HTTP_STATUS_CREATED && location) {
            session->binding_uri = ogs_strdup(location);
            ogs_assert(session->binding_uri);
            session_binding_done(session, BINDING_REGISTERED);
        } else if (status == OGS_SBI_HTTP_STATUS_FORBIDDEN) {
            session_find_other_pcf(session, content);
        } else {
            /* [Implementation-defined] Jaime (UPV): without an answer of the BSF the PCF serves the MBS session, as with no BSF */
            ogs_warn("The PCF is not registered at the BSF for the MBS session [%d]", status);
            session_binding_done(session, BINDING_NONE);
        }
    }
}

/* === MBS Session Policy Control Data of the UDR (TS 29.519 V19.9.0 clause 5.2.16) === */

static const cJSON *operation_serv_info(const mbs_operation_t *op)
{
    return ogs_sbi_json_get(op->body, "mbsServInfo");
}

/* The MbsServiceInfo that is asked for: that of the request, or what a PATCH makes of the one of the resource. NULL if there is none. */
static cJSON *operation_target_serv_info(const mbs_operation_t *op)
{
    const cJSON *in_request = operation_serv_info(op);
    mbs_app_t *app;
    cJSON *target;

    if (op->type != UPDATE_APP)
        return in_request ? cJSON_Duplicate(in_request, 1) : NULL;
    app = app_find(op->resource_id);
    if (!app || !in_request)
        return NULL;
    target = ogs_sbi_json_get(app->doc, "mbsServInfo") ?
        cJSON_Duplicate(ogs_sbi_json_get(app->doc, "mbsServInfo"), 1) : cJSON_CreateObject();
    ogs_assert(target);
    ogs_sbi_json_merge_patch(target, in_request);
    return target;
}

static ogs_sbi_request_t *build_policy_data_get(void *context, void *data)
{
    mbs_operation_t *op = context;
    cJSON *id = cJSON_CreateObject(), *serv_info = NULL;
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request;
    char *encoded;

    ogs_assert(id);
    if (op->by_application) {
        serv_info = operation_target_serv_info(op);
        cJSON_AddStringToObject(id, "afAppId", ogs_sbi_json_get_string(serv_info, "afAppId"));
        cJSON_Delete(serv_info);
    } else {
        cJSON *session_id = cJSON_AddObjectToObject(id, "mbsSessionId");

        cJSON_AddItemToObject(session_id, "ssm", cJSON_Duplicate(ogs_sbi_json_get(op->session->mbs_session_id, "ssm"), 1));
    }
    encoded = ogs_sbi_json_to_uri_component(id);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_GET;
    message.h.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_nudr_dr);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_POLICY_DATA;
    message.h.resource.component[1] = (char *)OGS_SBI_RESOURCE_NAME_MBS_SESSION_POL_DATA;
    message.h.resource.component[2] = encoded;
    message.http.accept = (char *)(OGS_SBI_CONTENT_JSON_TYPE "," OGS_SBI_CONTENT_PROBLEM_TYPE);
    request = ogs_sbi_build_request(&message);

    ogs_free(encoded);
    cJSON_Delete(id);
    return request;
}

static void operation_fail_udr(mbs_operation_t *op)
{
    ogs_sbi_stream_t *stream = ogs_sbi_stream_find_by_id(op->stream_id);
    mbs_session_t *session = op->session;

    if (stream)
        send_error(stream, NULL, OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT, NULL, "No answer from the UDR about the MBS session");
    operation_free(op);
    session_release(session);
}

static void operation_udr_done(mbs_operation_t *op)
{
    if (op->type == CREATE_APP)
        operation_ask_bsf(op);
    else
        operation_execute(op);
}

/* The data key is the source specific multicast address or the AF application identifier (TS 23.247 V19.3.0 clause 6.10.2) */
static void operation_ask_udr(mbs_operation_t *op, bool by_application)
{
    cJSON *serv_info = operation_target_serv_info(op);
    bool has_ssm = ogs_sbi_json_get(op->session->mbs_session_id, "ssm") != NULL;
    bool has_application = ogs_sbi_json_get_string(serv_info, "afAppId") != NULL, needs_data = pcf_mbs_use_udr() && serv_info;

    cJSON_Delete(serv_info);
    op->by_application = by_application || !has_ssm;
    if (!needs_data || (op->by_application && !has_application)) {
        operation_udr_done(op);
        return;
    }
    if (!client_send(&op->udr, OpenAPI_service_name_nudr_dr, build_policy_data_get, op))
        operation_fail_udr(op);
}

static void operation_handle_udr(mbs_operation_t *op, int status, const char *content)
{
    client_stop(&op->udr);
    if (status == OGS_SBI_HTTP_STATUS_OK) {
        op->policy_data = content ? cJSON_Parse(content) : NULL;
        if (cJSON_IsObject(op->policy_data)) {
            operation_udr_done(op);
            return;
        }
    } else if (status == OGS_SBI_HTTP_STATUS_NOT_FOUND) {
        if (op->by_application)
            operation_udr_done(op);
        else
            operation_ask_udr(op, true);
        return;
    }
    operation_fail_udr(op);
}

/* === Execution of the requests === */

static void operation_ask_bsf(mbs_operation_t *op)
{
    mbs_session_t *session = op->session;
    bool served = ogs_list_first(&session->association_list) || ogs_list_first(&session->app_list);
    bool ask = false;

    if (session->binding == BINDING_PENDING || session->binding == BINDING_OTHER_PCF || session->binding == BINDING_CLOSING) {
        op->waits_bsf = true;
        return;
    }
    if (pcf_mbs_use_bsf() && session->binding == BINDING_NONE && !served) {
        /* TS 29.537 V19.4.0 clause 5.2.2.2.2: for an instance of a location-dependent MBS service or without MBS service information */
        if (op->type == CREATE_ASSOCIATION)
            ask = !operation_serv_info(op) || ogs_sbi_json_get(op->body, "areaSessPolId");
        else
            ask = op->type == CREATE_APP;
    }
    if (ask) {
        session->binding = BINDING_PENDING;
        op->waits_bsf = true;
        if (client_send(&session->bsf, OpenAPI_service_name_nbsf_management, build_register, session))
            return;
        session_handle_bsf(session, 0, NULL, NULL);
        return;
    }
    operation_run(op);
}

/* After the BSF, if it is asked. The UDR is asked before the BSF for an MBS application session context and after it for an association. */
static void operation_run(mbs_operation_t *op)
{
    if (op->type == CREATE_ASSOCIATION)
        operation_ask_udr(op, false);
    else
        operation_execute(op);
}

static char *new_resource_id(void)
{
    char *id = ogs_msprintf("%u", ++mbs_resource_seq);

    ogs_assert(id);
    return id;
}

static uint64_t negotiate(const cJSON *body, uint64_t supported)
{
    uint64_t low = 0, high = 0;

    ogs_sbi_features_from_string(ogs_sbi_json_get_string(body, "suppFeat"), &low, &high);
    return low & supported;
}

#define FEATURE_BIT(__n) ((uint64_t)1 << ((__n) - 1))
#define AREA_SESS_POLICY FEATURE_BIT(PCF_MBS_FEATURE_AREA_SESS_POLICY)
#define CONTROL_FEATURES (AREA_SESS_POLICY | FEATURE_BIT(PCF_MBS_FEATURE_5MBS2))

/* Give the association a decision; the return value is what changes in it */
static cJSON *association_provision(mbs_association_t *association, const cJSON *decision)
{
    cJSON *allowed = cJSON_Duplicate(decision, 1), *before = cJSON_Duplicate(association->decision, 1), *changes;

    ogs_assert(allowed);
    pcf_mbs_decision_strip(allowed, association->features);
    changes = pcf_mbs_decision_provision(&association->decision, association->failed, allowed);
    cJSON_Delete(allowed);
    if (changes) {
        cJSON_Delete(association->previous);
        association->previous = before;
    } else {
        cJSON_Delete(before);
    }
    association->revision = mbs_revision;
    return changes;
}

static void execute_create_association(mbs_operation_t *op, ogs_sbi_stream_t *stream)
{
    mbs_session_t *session = op->session;
    mbs_association_t *association = NULL, *old = NULL;
    pcf_mbs_reject_t reject;
    cJSON *derived = NULL, *changes;
    mbs_app_t *app = NULL;

    ogs_list_for_each(&session->association_list, old)
        if (same_area(old->doc, op->body))
            break;

    if (operation_serv_info(op)) {
        derived = pcf_mbs_decision_derive(operation_serv_info(op), session->mbs_session_id, op->policy_data,
                old ? old->decision : NULL, &reject);
        if (!derived) {
            send_reject(stream, &reject);
            pcf_mbs_reject_clear(&reject);
            return;
        }
    } else {
        app = session_bound_app(session, op->body);
        if (!app) {
            send_error(stream, NULL, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "ERROR_INPUT_PARAMETERS",
                    "No MBS service information, and no MBS policies were authorized before for the MBS session");
            return;
        }
    }

    association = ogs_calloc(1, sizeof(*association));
    ogs_assert(association);
    association->id = new_resource_id();
    association->session = session;
    association->doc = cJSON_Duplicate(op->body, 1);
    association->negotiated = ogs_sbi_json_get(op->body, "suppFeat") != NULL;
    association->features = negotiate(op->body, CONTROL_FEATURES);
    association->failed = cJSON_CreateObject();
    ogs_assert(association->doc && association->failed);
    ogs_list_add(&session->association_list, association);

    changes = association_provision(association, derived ? derived : app->decision);
    cJSON_Delete(changes);
    cJSON_Delete(derived);

    /*
     * [Implementation-defined] Jaime (UPV): an MB-SMF that asks again for the MBS policy association of an MBS session has lost the earlier one,
     * as after a restart; the new one takes its place.
     */
    if (old) {
        ogs_warn("MBS policy association [%s] is replaced with [%s]", old->id, association->id);
        association_free(old);
    }
    send_association(stream, OGS_SBI_HTTP_STATUS_CREATED, association, association->decision);
}

/*
 * The rules that the MB-SMF reports. One that is inactive leaves the decision and is not provisioned again unless it changes, because the
 * MB-SMF does not have it. One whose modification failed is still active:
 * TS 29.537 V19.4.0 clause 5.2.4.1: “retain the targeted existing MBS PCC rule(s) active in their current version (i.e. without any modification)”
 */
static void association_apply_report(mbs_association_t *association, const cJSON *report)
{
    const char *status = ogs_sbi_json_get_string(report, "mbsPccRuleStatus"), *code = ogs_sbi_json_get_string(report, "failureCode");
    cJSON *rules = ogs_sbi_json_get(association->decision, "mbsPccRules"), *decs = ogs_sbi_json_get(association->decision, "mbsQosDecs");
    const cJSON *id = NULL;

    if (!ogs_sbi_json_get(report, "mbsPccRuleIds"))
        ogs_warn("MBS policy association [%s]: the MB-SMF reports a failure of the MBS policy decision [%s]", association->id, code ? code : "");
    cJSON_ArrayForEach(id, ogs_sbi_json_get(report, "mbsPccRuleIds")) {
        const cJSON *rule = ogs_sbi_json_get(rules, id->valuestring), *before;
        const char *qos_id = rule ? cJSON_GetArrayItem(ogs_sbi_json_get(rule, "refMbsQosDec"), 0)->valuestring : NULL;
        bool inactive = status && !strcmp(status, "INACTIVE");

        ogs_warn("MBS policy association [%s]: the MB-SMF reports a failure of the MBS PCC rule [%s:%s:%s]", association->id,
                id->valuestring, status ? status : "", code ? code : "");
        if (!rule)
            continue;
        /* one that is there already has the version that the PCF wants, before what it did about the failure */
        if ((inactive || pcf_mbs_reaction_to(code).type != PCF_MBS_RETAIN) && !ogs_sbi_json_get(association->failed, id->valuestring)) {
            cJSON *entry = cJSON_CreateObject();

            ogs_assert(entry);
            cJSON_AddItemToObject(entry, "rule", cJSON_Duplicate(rule, 1));
            cJSON_AddItemToObject(entry, "qos", cJSON_Duplicate(ogs_sbi_json_get(decs, qos_id), 1));
            ogs_sbi_json_set(association->failed, id->valuestring, entry);
        }
        if (inactive) {
            cJSON_DeleteItemFromObjectCaseSensitive(rules, id->valuestring);
        } else if ((before = ogs_sbi_json_get(ogs_sbi_json_get(association->previous, "mbsPccRules"), id->valuestring))) {
            const cJSON *qos = ogs_sbi_json_get(ogs_sbi_json_get(association->previous, "mbsQosDecs"), qos_id);

            /* the QoS decision first: qos_id is in the rule that is replaced */
            if (qos)
                ogs_sbi_json_set(decs, qos_id, cJSON_Duplicate(qos, 1));
            ogs_sbi_json_set(rules, id->valuestring, cJSON_Duplicate(before, 1));
        }
    }
}

static void set_in(cJSON *decision, const char *map, const char *id, const cJSON *value)
{
    cJSON *entries = ogs_sbi_json_get(decision, map);

    if (!entries) {
        entries = cJSON_AddObjectToObject(decision, map);
        ogs_assert(entries);
    }
    ogs_sbi_json_set(entries, id, value ? cJSON_Duplicate(value, 1) : cJSON_CreateNull());
}

/*
 * TS 29.537 V19.4.0 clause 5.2.4.1: “Depending on the value of the "failureCode" attribute, the PCF may decide on the necessary updates to be applied to the MBS Policy Decision, if any, including whether to retain, re-install, modify or remove the existing MBS PCC rule(s), or any other action applies.”
 *
 * [Implementation-defined] Jaime (UPV): the operator chooses for each failure code; by default the rule is retained as the MB-SMF has it. A
 * version of a rule is installed again a number of times, and modified once: after that it is retained. *changes, what the answer
 * provisions, gets what is done.
 */
static void association_react(mbs_association_t *association, const cJSON *report, cJSON **changes)
{
    pcf_mbs_reaction_t reaction = pcf_mbs_reaction_to(ogs_sbi_json_get_string(report, "failureCode"));
    const cJSON *id = NULL;

    if (reaction.type == PCF_MBS_RETAIN)
        return;
    cJSON_ArrayForEach(id, ogs_sbi_json_get(report, "mbsPccRuleIds")) {
        cJSON *entry = ogs_sbi_json_get(association->failed, id->valuestring), *fallback = NULL;
        const cJSON *rule = ogs_sbi_json_get(entry, "rule"), *qos = ogs_sbi_json_get(entry, "qos"), *qos_char = NULL, *count;

        /* the PCF does not have it, or it has provisioned another version meanwhile */
        if (!entry)
            continue;
        if (!*changes) {
            *changes = cJSON_CreateObject();
            ogs_assert(*changes);
        }
        if (reaction.type == PCF_MBS_REMOVE) {
            if (!ogs_sbi_json_get(ogs_sbi_json_get(association->decision, "mbsPccRules"), id->valuestring))
                continue;
            cJSON_DeleteItemFromObjectCaseSensitive(ogs_sbi_json_get(association->decision, "mbsPccRules"), id->valuestring);
            set_in(*changes, "mbsPccRules", id->valuestring, NULL);
            continue;
        }
        if (reaction.type == PCF_MBS_REINSTALL) {
            int done = (count = ogs_sbi_json_get(entry, "reinstalled")) ? count->valueint : 0;

            if (done >= reaction.attempts || ogs_sbi_json_get(entry, "modified"))
                continue;
            ogs_sbi_json_set(entry, "reinstalled", cJSON_CreateNumber(done + 1));
        } else {
            if (ogs_sbi_json_get(entry, "modified"))
                continue;
            ogs_sbi_json_set(entry, "modified", cJSON_CreateTrue());
            fallback = pcf_mbs_qos_of_reference(reaction.qos_reference, qos, &qos_char);
            if (!fallback)
                continue;
            qos = fallback;
        }
        set_in(association->decision, "mbsPccRules", id->valuestring, rule);
        set_in(*changes, "mbsPccRules", id->valuestring, rule);
        set_in(association->decision, "mbsQosDecs", ogs_sbi_json_get_string(qos, "mbsQosId"), qos);
        set_in(*changes, "mbsQosDecs", ogs_sbi_json_get_string(qos, "mbsQosId"), qos);
        if (qos_char && !ogs_sbi_json_get(ogs_sbi_json_get(association->decision, "mbsQosChars"), qos_char->string)) {
            set_in(association->decision, "mbsQosChars", qos_char->string, qos_char);
            set_in(*changes, "mbsQosChars", qos_char->string, qos_char);
        }
        cJSON_Delete(fallback);
    }
    if (*changes && !(*changes)->child) {
        cJSON_Delete(*changes);
        *changes = NULL;
    }
}

static void execute_update_association(mbs_operation_t *op, ogs_sbi_stream_t *stream)
{
    mbs_association_t *association = association_find(op->resource_id);
    const cJSON *serv_info = operation_serv_info(op), *report = NULL;
    const cJSON *reports = ogs_sbi_json_get(ogs_sbi_json_get(op->body, "mbsErrorReport"), "mbsReports");
    pcf_mbs_reject_t reject;
    cJSON *decision = NULL, *changes = NULL, *before;
    mbs_app_t *app;

    if (!association) {
        send_error(stream, NULL, OGS_SBI_HTTP_STATUS_NOT_FOUND, "MBS_POLICY_ASSOCIATION_NOT_FOUND", "No such MBS policy association");
        return;
    }
    if (serv_info) {
        decision = pcf_mbs_decision_derive(serv_info, association->session->mbs_session_id, op->policy_data,
                association->decision, &reject);
        if (!decision) {
            send_reject(stream, &reject);
            pcf_mbs_reject_clear(&reject);
            return;
        }
    }

    cJSON_ArrayForEach(report, reports)
        association_apply_report(association, report);
    before = cJSON_Duplicate(association->decision, 1);

    if (decision) {
        /* [Implementation-defined] Jaime (UPV): the updated MBS service information is complete, it takes the place of the earlier one */
        ogs_sbi_json_set(association->doc, "mbsServInfo", cJSON_Duplicate(serv_info, 1));
        changes = association_provision(association, decision);
        cJSON_Delete(decision);
    } else {
        /* the policies that the AF, the NEF or the MBSF had changed since the MB-SMF was last given any */
        app = session_bound_app(association->session, association->doc);
        if (app && (int32_t)(app->revision - association->revision) > 0)
            changes = association_provision(association, app->decision);
    }
    cJSON_ArrayForEach(report, reports)
        association_react(association, report, &changes);
    if (changes) {
        cJSON_Delete(association->previous);
        association->previous = before;
    } else {
        cJSON_Delete(before);
    }
    send_association(stream, OGS_SBI_HTTP_STATUS_OK, association, changes);
    cJSON_Delete(changes);
}

static int assign_area_sess_pol_id(const mbs_session_t *session)
{
    int id;

    for (id = 1; id < 65535; id++) {
        mbs_app_t *app = NULL;
        mbs_association_t *association = NULL;
        const cJSON *used = NULL;

        ogs_list_for_each(&session->app_list, app)
            if ((used = ogs_sbi_json_get(app->doc, "areaSessPolId")) && used->valueint == id)
                break;
        if (app)
            continue;
        ogs_list_for_each(&session->association_list, association)
            if ((used = ogs_sbi_json_get(association->doc, "areaSessPolId")) && used->valueint == id)
                break;
        if (!association)
            break;
    }
    return id;
}

static void execute_create_app(mbs_operation_t *op, ogs_sbi_stream_t *stream)
{
    mbs_session_t *session = op->session;
    uint64_t features = negotiate(op->body, AREA_SESS_POLICY);
    pcf_mbs_reject_t reject;
    cJSON *decision = NULL;
    mbs_app_t *app;

    if (operation_serv_info(op)) {
        decision = pcf_mbs_decision_derive(operation_serv_info(op), session->mbs_session_id, op->policy_data, NULL, &reject);
        if (!decision) {
            send_reject(stream, &reject);
            pcf_mbs_reject_clear(&reject);
            return;
        }
    }
    app = ogs_calloc(1, sizeof(*app));
    ogs_assert(app);
    app->id = new_resource_id();
    app->session = session;
    app->decision = decision;
    app->revision = ++mbs_revision;
    app->doc = cJSON_Duplicate(op->body, 1);
    ogs_assert(app->doc);
    /* reqForLocDepMbs is only in the request and areaSessPolId only in the answer (table 6.2.6.2.2-1) */
    cJSON_DeleteItemFromObjectCaseSensitive(app->doc, "reqForLocDepMbs");
    cJSON_DeleteItemFromObjectCaseSensitive(app->doc, "areaSessPolId");
    cJSON_DeleteItemFromObjectCaseSensitive(app->doc, "contactPcfInd");
    if ((features & AREA_SESS_POLICY) && cJSON_IsTrue(ogs_sbi_json_get(op->body, "reqForLocDepMbs")))
        cJSON_AddNumberToObject(app->doc, "areaSessPolId", assign_area_sess_pol_id(session));
    if (ogs_sbi_json_get(op->body, "suppFeat")) {
        char *text = ogs_sbi_features_to_string(features, 0);

        ogs_assert(text);
        ogs_sbi_json_set(app->doc, "suppFeat", cJSON_CreateString(text));
        ogs_free(text);
    }
    ogs_list_add(&session->app_list, app);
    send_resource(stream, OGS_SBI_HTTP_STATUS_CREATED, OpenAPI_service_name_npcf_mbspolicyauth, OGS_SBI_RESOURCE_NAME_CONTEXTS, app->id, app->doc);
}

static void execute_update_app(mbs_operation_t *op, ogs_sbi_stream_t *stream)
{
    mbs_app_t *app = app_find(op->resource_id);
    cJSON *serv_info, *decision, *body;
    pcf_mbs_reject_t reject;
    bool changed = false;

    if (!app) {
        send_error(stream, NULL, OGS_SBI_HTTP_STATUS_NOT_FOUND, "MBS_SESSION_POL_AUTH_CTXT_NOT_FOUND", "No such MBS application session context");
        return;
    }
    serv_info = operation_target_serv_info(op);
    if (serv_info) {
        decision = pcf_mbs_decision_derive(serv_info, app->session->mbs_session_id, op->policy_data, app->decision, &reject);
        if (!decision) {
            cJSON_Delete(serv_info);
            send_reject(stream, &reject);
            pcf_mbs_reject_clear(&reject);
            return;
        }
        changed = !app->decision || !ogs_sbi_json_is_equal(app->decision, decision);
        cJSON_Delete(app->decision);
        app->decision = decision;
        ogs_sbi_json_set(app->doc, "mbsServInfo", serv_info);
        if (changed)
            app->revision = ++mbs_revision;
    }
    body = cJSON_Duplicate(app->doc, 1);
    ogs_assert(body);
    /* the MB-SMF is to ask the PCF for the policies that changed: the PCF has no notification for it */
    if (changed)
        cJSON_AddTrueToObject(body, "contactPcfInd");
    send_resource(stream, OGS_SBI_HTTP_STATUS_OK, OpenAPI_service_name_npcf_mbspolicyauth, OGS_SBI_RESOURCE_NAME_CONTEXTS, NULL, body);
    cJSON_Delete(body);
}

static void operation_execute(mbs_operation_t *op)
{
    ogs_sbi_stream_t *stream = ogs_sbi_stream_find_by_id(op->stream_id);
    mbs_session_t *session = op->session;

    if (!stream) {
        /* the consumer would not know of the resource, or of the change */
        ogs_error("STREAM has already been removed [%d]", op->stream_id);
    } else {
        switch (op->type) {
        case CREATE_ASSOCIATION:
            execute_create_association(op, stream);
            break;
        case UPDATE_ASSOCIATION:
            execute_update_association(op, stream);
            break;
        case CREATE_APP:
            execute_create_app(op, stream);
            break;
        case UPDATE_APP:
            execute_update_app(op, stream);
            break;
        }
    }
    operation_free(op);
    session_release(session);
}

static void operation_start(operation_type_e type, mbs_session_t *session, ogs_sbi_stream_t *stream, cJSON *body, const char *resource_id)
{
    mbs_operation_t *op = ogs_calloc(1, sizeof(*op));

    ogs_assert(op);
    op->type = type;
    op->session = session;
    op->stream_id = ogs_sbi_id_from_stream(stream);
    op->body = body;
    if (resource_id) {
        op->resource_id = ogs_strdup(resource_id);
        ogs_assert(op->resource_id);
    }
    client_init(&op->udr);
    ogs_list_add(&session->operation_list, op);

    if (type == CREATE_ASSOCIATION)
        operation_ask_bsf(op);
    else
        operation_ask_udr(op, false);
}

/* === Requests === */

static bool is_features(const cJSON *item)
{
    return cJSON_IsString(item) && strspn(item->valuestring, "0123456789abcdefABCDEF") == strlen(item->valuestring);
}

/* What the bodies of the two Create operations have in common; false after the answer if something is not valid */
static bool check_create(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, const cJSON *body)
{
    const cJSON *id = ogs_sbi_json_get(body, "mbsSessionId"), *snssai = ogs_sbi_json_get(body, "snssai");
    const cJSON *dnn = ogs_sbi_json_get(body, "dnn"), *features = ogs_sbi_json_get(body, "suppFeat");
    const cJSON *serv_info = ogs_sbi_json_get(body, "mbsServInfo");
    ogs_sbi_mbs_session_key_t key;

    if (!id) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "MANDATORY_IE_MISSING", "No [mbsSessionId]");
        return false;
    }
    if (!ogs_sbi_mbs_session_key_parse(&key, id)) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "MANDATORY_IE_INCORRECT", "Invalid [mbsSessionId]");
        return false;
    }
    ogs_sbi_mbs_session_key_free(&key);
    if ((dnn && !cJSON_IsString(dnn)) || (features && !is_features(features)) || (serv_info && !cJSON_IsObject(serv_info)) ||
        (snssai && !ogs_sbi_json_is_integer(ogs_sbi_json_get(snssai, "sst"), 0, 255))) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "OPTIONAL_IE_INCORRECT", "Invalid [dnn], [snssai], [mbsServInfo] or [suppFeat]");
        return false;
    }
    return true;
}

static bool check_update(const cJSON *body)
{
    const cJSON *serv_info = ogs_sbi_json_get(body, "mbsServInfo"), *triggers = ogs_sbi_json_get(body, "mbsPcrts");
    const cJSON *error_report = ogs_sbi_json_get(body, "mbsErrorReport"), *reports = ogs_sbi_json_get(error_report, "mbsReports");
    const cJSON *report = NULL, *id = NULL;

    if ((serv_info && !cJSON_IsObject(serv_info)) || (triggers && !cJSON_IsArray(triggers)) ||
        (error_report && !cJSON_IsObject(error_report)) || (reports && !cJSON_IsArray(reports)))
        return false;
    cJSON_ArrayForEach(report, reports) {
        const cJSON *ids = ogs_sbi_json_get(report, "mbsPccRuleIds");

        if (!cJSON_IsObject(report) || (ids && !cJSON_IsArray(ids)))
            return false;
        cJSON_ArrayForEach(id, ids)
            if (!cJSON_IsString(id))
                return false;
    }
    return true;
}

static cJSON *parse_body(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, const char *content)
{
    cJSON *body = content ? cJSON_Parse(content) : NULL;

    if (cJSON_IsObject(body))
        return body;
    cJSON_Delete(body);
    send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "INVALID_MSG_FORMAT", "The body is not a JSON object");
    return NULL;
}

static void create_association(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, const char *content)
{
    cJSON *body = parse_body(stream, recvmsg, content);
    const cJSON *area;

    if (!body)
        return;
    if (!check_create(stream, recvmsg, body)) {
        cJSON_Delete(body);
        return;
    }
    if (!(negotiate(body, CONTROL_FEATURES) & AREA_SESS_POLICY))
        cJSON_DeleteItemFromObjectCaseSensitive(body, "areaSessPolId");
    area = ogs_sbi_json_get(body, "areaSessPolId");
    if (area && !ogs_sbi_json_is_integer(area, 0, 65535)) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "OPTIONAL_IE_INCORRECT", "Invalid [areaSessPolId]");
        cJSON_Delete(body);
        return;
    }
    operation_start(CREATE_ASSOCIATION, session_find_or_add(ogs_sbi_json_get(body, "mbsSessionId")), stream, body, NULL);
}

static void create_app(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, const char *content)
{
    cJSON *body = parse_body(stream, recvmsg, content);

    if (!body)
        return;
    if (!check_create(stream, recvmsg, body)) {
        cJSON_Delete(body);
        return;
    }
    operation_start(CREATE_APP, session_find_or_add(ogs_sbi_json_get(body, "mbsSessionId")), stream, body, NULL);
}

static void delete_resource(ogs_sbi_stream_t *stream, mbs_session_t *session)
{
    ogs_assert(true == ogs_sbi_server_send_json(stream, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL, NULL));
    session_release(session);
}

static bool is_method(const ogs_sbi_message_t *recvmsg, const char *method)
{
    return !strcmp(recvmsg->h.method, method);
}

static void send_unknown_uri(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_NOT_FOUND, "RESOURCE_URI_STRUCTURE_NOT_FOUND", "Unknown resource URI");
}

void pcf_npcf_mbspolicycontrol_handle(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, const char *content)
{
    const char *id, *operation;
    mbs_association_t *association;
    mbs_session_t *session;
    cJSON *body;

    ogs_assert(stream);
    ogs_assert(recvmsg);
    id = recvmsg->h.resource.component[1];
    operation = recvmsg->h.resource.component[2];

    if (!recvmsg->h.resource.component[0] || strcmp(recvmsg->h.resource.component[0], OGS_SBI_RESOURCE_NAME_MBS_POLICIES) ||
        (operation && (strcmp(operation, OGS_SBI_RESOURCE_NAME_UPDATE) || recvmsg->h.resource.component[3]))) {
        send_unknown_uri(stream, recvmsg);
        return;
    }
    if (!id) {
        if (is_method(recvmsg, OGS_SBI_HTTP_METHOD_POST))
            create_association(stream, recvmsg, content);
        else
            ogs_assert(true == ogs_sbi_server_send_method_not_allowed(stream, recvmsg, "POST"));
        return;
    }
    if (operation ? !is_method(recvmsg, OGS_SBI_HTTP_METHOD_POST) :
            !is_method(recvmsg, OGS_SBI_HTTP_METHOD_GET) && !is_method(recvmsg, OGS_SBI_HTTP_METHOD_DELETE)) {
        ogs_assert(true == ogs_sbi_server_send_method_not_allowed(stream, recvmsg, operation ? "POST" : "GET, DELETE"));
        return;
    }
    association = association_find(id);
    if (!association) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_NOT_FOUND, "MBS_POLICY_ASSOCIATION_NOT_FOUND", "No such MBS policy association");
        return;
    }
    if (operation) {
        body = parse_body(stream, recvmsg, content);
        if (!body)
            return;
        if (!check_update(body)) {
            send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "OPTIONAL_IE_INCORRECT", "Invalid [mbsServInfo], [mbsPcrts] or [mbsErrorReport]");
            cJSON_Delete(body);
            return;
        }
        operation_start(UPDATE_ASSOCIATION, association->session, stream, body, id);
    } else if (is_method(recvmsg, OGS_SBI_HTTP_METHOD_GET)) {
        send_association(stream, OGS_SBI_HTTP_STATUS_OK, association, association->decision);
    } else {
        session = association->session;
        association_free(association);
        delete_resource(stream, session);
    }
}

void pcf_npcf_mbspolicyauthorization_handle(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, const char *content)
{
    mbs_session_t *session;
    mbs_app_t *app, *next;
    const cJSON *patch;
    const char *id;
    cJSON *body;

    ogs_assert(stream);
    ogs_assert(recvmsg);
    id = recvmsg->h.resource.component[1];

    if (!recvmsg->h.resource.component[0] || strcmp(recvmsg->h.resource.component[0], OGS_SBI_RESOURCE_NAME_CONTEXTS) ||
        recvmsg->h.resource.component[2]) {
        send_unknown_uri(stream, recvmsg);
        return;
    }
    if (!id) {
        if (is_method(recvmsg, OGS_SBI_HTTP_METHOD_POST))
            create_app(stream, recvmsg, content);
        else
            ogs_assert(true == ogs_sbi_server_send_method_not_allowed(stream, recvmsg, "POST"));
        return;
    }
    if (!is_method(recvmsg, OGS_SBI_HTTP_METHOD_GET) && !is_method(recvmsg, OGS_SBI_HTTP_METHOD_PATCH) &&
        !is_method(recvmsg, OGS_SBI_HTTP_METHOD_DELETE)) {
        ogs_assert(true == ogs_sbi_server_send_method_not_allowed(stream, recvmsg, "GET, PATCH, DELETE"));
        return;
    }
    app = app_find(id);
    if (!app) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_NOT_FOUND, "MBS_SESSION_POL_AUTH_CTXT_NOT_FOUND", "No such MBS application session context");
        return;
    }
    if (is_method(recvmsg, OGS_SBI_HTTP_METHOD_GET)) {
        send_resource(stream, OGS_SBI_HTTP_STATUS_OK, OpenAPI_service_name_npcf_mbspolicyauth, OGS_SBI_RESOURCE_NAME_CONTEXTS, NULL, app->doc);
    } else if (is_method(recvmsg, OGS_SBI_HTTP_METHOD_PATCH)) {
        body = parse_body(stream, recvmsg, content);
        if (!body)
            return;
        patch = ogs_sbi_json_get(body, "mbsServInfo");
        if (patch && !cJSON_IsObject(patch)) {
            send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "OPTIONAL_IE_INCORRECT", "Invalid [mbsServInfo]");
            cJSON_Delete(body);
            return;
        }
        operation_start(UPDATE_APP, app->session, stream, body, id);
    } else {
        session = app->session;
        next = NULL;
        if (app->decision && app == session_bound_app(session, app->doc)) {
            cJSON *doc = cJSON_Duplicate(app->doc, 1);

            app_free(app);
            /* the policies of another context, if there is one, are the ones that apply now */
            next = session_bound_app(session, doc);
            if (next)
                next->revision = ++mbs_revision;
            cJSON_Delete(doc);
        } else {
            app_free(app);
        }
        delete_resource(stream, session);
    }
}

/* === Events === */

/* The dialogue ended with an answer or, with the status 0, without one. When a time ends, a timer that runs is that of a later request. */
static void client_done(ogs_pool_id_t client_id, int status, const char *location, const char *content, bool timeout)
{
    mbs_session_t *session = NULL;
    mbs_operation_t *op = NULL;

    ogs_list_for_each(&mbs_session_list, session) {
        if (session->bsf.id == client_id) {
            if (!timeout || !session->bsf.timer->running)
                session_handle_bsf(session, status, location, content);
            return;
        }
        ogs_list_for_each(&session->operation_list, op) {
            if (op->udr.id == client_id) {
                if (!timeout || !op->udr.timer->running)
                    operation_handle_udr(op, status, content);
                return;
            }
        }
    }
    ogs_error("The MBS session has already been removed");
}

void pcf_mbs_policy_handle_response(ogs_sbi_xact_t *xact, ogs_sbi_message_t *recvmsg, const char *content)
{
    ogs_assert(xact);
    ogs_assert(recvmsg);
    client_done(xact->sbi_object_id, recvmsg->res_status, recvmsg->http.location, content, false);
}

void pcf_mbs_policy_handle_no_response(ogs_sbi_xact_t *xact)
{
    ogs_assert(xact);
    client_done(xact->sbi_object_id, 0, NULL, NULL, false);
}

void pcf_mbs_policy_handle_timeout(ogs_pool_id_t client_id)
{
    client_done(client_id, 0, NULL, NULL, true);
}

void pcf_mbs_policy_final(void)
{
    mbs_session_t *session = NULL, *next_session = NULL;

    ogs_list_for_each_safe(&mbs_session_list, next_session, session) {
        mbs_association_t *association = NULL, *next_association = NULL;
        mbs_app_t *app = NULL, *next_app = NULL;
        mbs_operation_t *op = NULL, *next_op = NULL;

        ogs_list_for_each_safe(&session->association_list, next_association, association)
            association_free(association);
        ogs_list_for_each_safe(&session->app_list, next_app, app)
            app_free(app);
        ogs_list_for_each_safe(&session->operation_list, next_op, op)
            operation_free(op);
        session_free(session);
    }
    if (mbs_recovery_time)
        ogs_free(mbs_recovery_time);
    mbs_recovery_time = NULL;
}
