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
#include "sbi-path.h"
#include "mbs-sbi.h"
#include "nmbspolicycontrol-handler.h"
#include "model/redirect_response.h"

/* A copy of a model object through its JSON form, which every generated model supports */
#define DUP(name, src) ({ \
    cJSON *json_ = (src) ? OpenAPI_##name##_convertToJSON((OpenAPI_##name##_t *)(src)) : NULL; \
    OpenAPI_##name##_t *copy_ = json_ ? OpenAPI_##name##_parseFromJSON(json_) : NULL; \
    if (json_) cJSON_Delete(json_); \
    copy_; })

typedef enum {
    EX_POLICY_CREATE = 1,
    EX_POLICY_UPDATE,
    EX_APPCTX_CREATE,
    EX_APPCTX_UPDATE,
    EX_BSF_REGISTER,        /* after the answer to an MBS Application Session Context was sent */
    EX_BSF_DEREGISTER,
} ex_kind_e;

typedef enum {
    STEP_NONE = 0,
    STEP_BSF_REGISTER,
    STEP_UDR_GET,
    STEP_BSF_DEREGISTER,
} step_e;

/* The state of one service operation that waits for the BSF or the UDR */
typedef struct pcf_mbs_ex_s {
    ogs_lnode_t lnode;
    ogs_sbi_object_t sbi;
    ogs_pool_id_t id;
    ogs_pool_id_t stream_id;
    ex_kind_e kind;

    char *target_id;                                        /* the Individual MBS Policy or Context of an update */
    OpenAPI_mbs_policy_ctxt_data_t *policy_request;
    OpenAPI_mbs_policy_ctxt_data_update_t *policy_update;
    OpenAPI_mbs_app_session_ctxt_t *app_request;
    OpenAPI_mbs_app_session_ctxt_patch_t *app_patch;

    OpenAPI_mbs_session_id_t *session_id;                   /* the MBS session of the operation */
    char *af_app_id;                                        /* the AF application of its service information, if any */
    char *base_key;                                         /* the MBS Session ID as a key, with no Area Session Policy ID */

    bool bsf_wanted, bsf_done, registered_here;
    bool udr_wanted;
    int udr_next;                                           /* the next key of the UDR to try: 0 session, 1 AF application, 2 none */
    OpenAPI_mbs_sess_pol_ctrl_data_t *udr;

    char *binding_uri;                                      /* the binding to remove, of EX_BSF_DEREGISTER */
    int redirects, retries;                                 /* the redirections that the DELETE followed, the times it was sent again */
    ogs_timer_t *retry_timer;                               /* the wait before it is sent again */
} pcf_mbs_ex_t;

/* The PCF for an MBS Session binding that this PCF registered at the BSF for an MBS session */
typedef struct binding_s {
    ogs_lnode_t lnode;
    char *base_key;
    char *uri;
} binding_t;

static OGS_POOL(ex_pool, pcf_mbs_ex_t);
static OGS_LIST(ex_list);
static OGS_LIST(binding_list);
static char *recovery_time;

void pcf_mbs_sbi_init(void)
{
    ogs_pool_init(&ex_pool, ogs_app()->pool.sess);
    ogs_list_init(&ex_list);
    ogs_list_init(&binding_list);
    recovery_time = ogs_sbi_gmtime_string(ogs_time_now());
}

static void ex_free(pcf_mbs_ex_t *ex);

void pcf_mbs_sbi_final(void)
{
    pcf_mbs_ex_t *ex, *next;
    binding_t *binding, *bnext;

    ogs_list_for_each_safe(&ex_list, next, ex)
        ex_free(ex);
    ogs_list_for_each_safe(&binding_list, bnext, binding) {
        ogs_list_remove(&binding_list, binding);
        ogs_free(binding->base_key);
        ogs_free(binding->uri);
        ogs_free(binding);
    }
    if (recovery_time) {
        ogs_free(recovery_time);
        recovery_time = NULL;
    }
    ogs_pool_final(&ex_pool);
}

/* The registration of a PCF at the BSF: the MBS session, the PCF that serves it by its FQDN and/or its IP end points, and
 * the instance of the PCF with the time it started.
 * Basis: 3GPP TS 29.521 V19.7.0, clause 4.2.2.4. */
OpenAPI_pcf_mbs_binding_t *pcf_mbs_binding_build(const OpenAPI_mbs_session_id_t *session_id, const char *pcf_id,
        const char *fqdn, OpenAPI_list_t *ip_end_points, const char *recovery)
{
    OpenAPI_pcf_mbs_binding_t *binding;

    ogs_assert(session_id);
    binding = ogs_calloc(1, sizeof(*binding));
    ogs_assert(binding);
    binding->mbs_session_id = DUP(mbs_session_id, session_id);
    binding->pcf_fqdn = fqdn ? ogs_strdup(fqdn) : NULL;
    binding->pcf_ip_end_points = ip_end_points;
    binding->pcf_id = pcf_id ? ogs_strdup(pcf_id) : NULL;
    binding->recovery_time = recovery ? ogs_strdup(recovery) : NULL;
    return binding;
}

/* The apiRoot of the PCF that already serves the session, from the members of the MbsBindingResp that the BSF returned: its FQDN,
 * else the first IP end point.
 * Basis: 3GPP TS 29.537 V19.4.0, clause 6.1.3.2.3.1 (the 308 answer carries the apiRoot of that PCF). */
char *pcf_mbs_binding_api_root(const char *scheme, const cJSON *existing)
{
    const cJSON *fqdn, *endpoints, *endpoint, *port;
    const char *host = NULL;

    if (!scheme || !existing) return NULL;
    fqdn = cJSON_GetObjectItemCaseSensitive((cJSON *)existing, "pcfFqdn");
    if (cJSON_IsString(fqdn) && fqdn->valuestring && fqdn->valuestring[0])
        return ogs_msprintf("%s://%s", scheme, fqdn->valuestring);

    endpoints = cJSON_GetObjectItemCaseSensitive((cJSON *)existing, "pcfIpEndPoints");
    endpoint = cJSON_IsArray(endpoints) ? cJSON_GetArrayItem(endpoints, 0) : NULL;
    if (!cJSON_IsObject(endpoint)) return NULL;
    {
        const cJSON *v4 = cJSON_GetObjectItemCaseSensitive((cJSON *)endpoint, "ipv4Address");
        const cJSON *v6 = cJSON_GetObjectItemCaseSensitive((cJSON *)endpoint, "ipv6Address");

        if (cJSON_IsString(v4) && v4->valuestring) host = v4->valuestring;
        else if (cJSON_IsString(v6) && v6->valuestring) host = v6->valuestring;
    }
    if (!host) return NULL;
    port = cJSON_GetObjectItemCaseSensitive((cJSON *)endpoint, "port");
    if (cJSON_IsNumber(port))
        return ogs_msprintf(strchr(host, ':') ? "%s://[%s]:%d" : "%s://%s:%d", scheme, host, (int)port->valuedouble);
    return ogs_msprintf(strchr(host, ':') ? "%s://[%s]" : "%s://%s", scheme, host);
}

/* The identifier of the PCF that already serves the session, in the form of the header that names the target NF of a redirect.
 * Basis: 3GPP TS 29.537 V19.4.0, clause 6.1.3.2.3.1; the form is that of 3GPP TS 29.500 V19.7.1, clause 5.2.3.2.13. */
char *pcf_mbs_binding_target_nf_id(const cJSON *existing)
{
    const cJSON *id;

    if (!existing) return NULL;
    id = cJSON_GetObjectItemCaseSensitive((cJSON *)existing, "pcfId");
    if (!cJSON_IsString(id) || !id->valuestring || !id->valuestring[0]) return NULL;
    return ogs_msprintf("nfinst=%s", id->valuestring);
}

/* A Create checks the BSF when the PCF may serve a session that another PCF serves: the service information is not present, or
 * the MBS session is an instance of a location-dependent MBS service and this PCF has no association for it yet.
 * Basis: 3GPP TS 29.537 V19.4.0, clause 5.2.2.2.2. */
bool pcf_mbs_bsf_check_wanted(const OpenAPI_mbs_policy_ctxt_data_t *request, uint64_t features, bool session_in_use,
        bool bound)
{
    ogs_assert(request);
    if (bound || session_in_use) return false;
    if (!request->mbs_serv_info) return true;
    return request->is_area_sess_pol_id && (features & PCF_MBS_FEATURE_AREA_SESS_POLICY);
}

/* The bindings that this PCF holds */

static binding_t *binding_find(const char *base_key)
{
    binding_t *binding;

    ogs_list_for_each(&binding_list, binding)
        if (!strcmp(binding->base_key, base_key)) return binding;
    return NULL;
}

static void binding_store(const char *base_key, const char *uri)
{
    binding_t *binding = binding_find(base_key);

    if (!binding) {
        binding = ogs_calloc(1, sizeof(*binding));
        ogs_assert(binding);
        binding->base_key = ogs_strdup(base_key);
        ogs_list_add(&binding_list, binding);
    }
    if (binding->uri) ogs_free(binding->uri);
    binding->uri = ogs_strdup(uri);
}

/* The exchanges */

static pcf_mbs_ex_t *ex_find(ogs_pool_id_t id)
{
    return ogs_pool_find_by_id(&ex_pool, id);
}

static pcf_mbs_ex_t *ex_new(ex_kind_e kind, ogs_sbi_stream_t *stream)
{
    pcf_mbs_ex_t *ex = NULL;

    ogs_pool_id_calloc(&ex_pool, &ex);
    if (!ex) {
        ogs_error("MBS policy exchange pool is exhausted");
        return NULL;
    }
    ex->sbi.type = PCF_MBS_SBI_OBJ_TYPE;
    ex->kind = kind;
    ex->stream_id = stream ? ogs_sbi_id_from_stream(stream) : OGS_INVALID_POOL_ID;
    ogs_list_add(&ex_list, ex);
    return ex;
}

static void ex_free(pcf_mbs_ex_t *ex)
{
    ogs_list_remove(&ex_list, ex);
    ogs_sbi_xact_remove_all(&ex->sbi);
    ogs_sbi_object_free(&ex->sbi);
    if (ex->target_id) ogs_free(ex->target_id);
    if (ex->policy_request) OpenAPI_mbs_policy_ctxt_data_free(ex->policy_request);
    if (ex->policy_update) OpenAPI_mbs_policy_ctxt_data_update_free(ex->policy_update);
    if (ex->app_request) OpenAPI_mbs_app_session_ctxt_free(ex->app_request);
    if (ex->app_patch) OpenAPI_mbs_app_session_ctxt_patch_free(ex->app_patch);
    if (ex->session_id) OpenAPI_mbs_session_id_free(ex->session_id);
    if (ex->af_app_id) ogs_free(ex->af_app_id);
    if (ex->base_key) ogs_free(ex->base_key);
    if (ex->udr) OpenAPI_mbs_sess_pol_ctrl_data_free(ex->udr);
    if (ex->binding_uri) ogs_free(ex->binding_uri);
    if (ex->retry_timer) ogs_timer_delete(ex->retry_timer);
    ogs_pool_id_free(&ex_pool, ex);
}

static ogs_sbi_stream_t *ex_stream(const pcf_mbs_ex_t *ex)
{
    if (ex->stream_id < OGS_MIN_POOL_ID || ex->stream_id > OGS_MAX_POOL_ID) return NULL;
    return ogs_sbi_stream_find_by_id(ex->stream_id);
}

/* The requests */

/* The addresses that the BSF stores for this PCF: those of its own service */
static void own_end_points(char **fqdn, OpenAPI_list_t **list)
{
    ogs_sbi_nf_instance_t *self = ogs_sbi_self()->nf_instance;
    ogs_sbi_nf_service_t *service;
    int i;

    *fqdn = NULL;
    *list = NULL;
    if (!self) return;
    service = ogs_sbi_nf_service_find_by_name(self, OpenAPI_service_name_npcf_mbspolicycontrol);
    if (!service) service = ogs_sbi_nf_service_find_by_name(self, OpenAPI_service_name_npcf_mbspolicyauth);
    if (!service) return;

    if (service->fqdn) *fqdn = service->fqdn;
    for (i = 0; i < service->num_of_addr; i++) {
        ogs_sockaddr_t *ipv4 = service->addr[i].ipv4, *ipv6 = service->addr[i].ipv6;
        OpenAPI_ip_end_point_t *end_point;

        if (!ipv4 && !ipv6) continue;
        if (!*list) *list = OpenAPI_list_create();
        end_point = ogs_calloc(1, sizeof(*end_point));
        ogs_assert(end_point);
        if (ipv4) end_point->ipv4_address = ogs_ipstrdup(ipv4);
        if (ipv6) end_point->ipv6_address = ogs_ipstrdup(ipv6);
        end_point->is_port = service->addr[i].is_port;
        end_point->port = service->addr[i].port;
        OpenAPI_list_add(*list, end_point);
    }
}

static ogs_sbi_request_t *build_bsf_register(pcf_mbs_ex_t *ex, void *data)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request;
    OpenAPI_pcf_mbs_binding_t *binding;
    OpenAPI_list_t *end_points;
    char *fqdn;

    own_end_points(&fqdn, &end_points);
    if (!fqdn && !end_points) {
        /* at least the FQDN or an IP end point of the PCF has to be given */
        ogs_error("The PCF has neither an FQDN nor an IP end point to register at the BSF");
        return NULL;
    }
    binding = pcf_mbs_binding_build(ex->session_id, ogs_sbi_self()->nf_instance->id, fqdn, end_points, recovery_time);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.h.service.name = OpenAPI_service_name_ToString(OpenAPI_service_name_nbsf_management);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_PCF_MBS_BINDINGS;
    message.PcfMbsBinding = binding;
    request = ogs_sbi_build_request(&message);
    OpenAPI_pcf_mbs_binding_free(binding);
    return request;
}

static ogs_sbi_request_t *build_bsf_deregister(pcf_mbs_ex_t *ex, void *data)
{
    ogs_sbi_message_t message;

    ogs_assert(ex->binding_uri);
    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_DELETE;
    message.h.uri = ex->binding_uri;
    return ogs_sbi_build_request(&message);
}

/* The MBS Session policy control data of a session, read by its polSessionId.
 * Basis: 3GPP TS 29.519 V19.9.0, clause 5.2.16.3.1. */
static ogs_sbi_request_t *build_udr_get(pcf_mbs_ex_t *ex, void *data)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request;
    char *encoded = ogs_sbi_url_encode((const char *)data);

    if (!encoded) return NULL;
    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_GET;
    message.h.service.name = OpenAPI_service_name_ToString(OpenAPI_service_name_nudr_dr);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_POLICY_DATA;
    message.h.resource.component[1] = (char *)OGS_SBI_RESOURCE_NAME_MBS_SESSION_POL_DATA;
    message.h.resource.component[2] = encoded;
    request = ogs_sbi_build_request(&message);
    ogs_free(encoded);
    return request;
}

static bool ex_send(pcf_mbs_ex_t *ex, step_e step, OpenAPI_service_name_e service,
        ogs_sbi_request_t *(*build)(pcf_mbs_ex_t *ex, void *data), void *data)
{
    ogs_sbi_xact_t *xact;

    xact = ogs_sbi_xact_add(ex->id, &ex->sbi, service, NULL, (ogs_sbi_build_f)build, ex, data);
    if (!xact) {
        ogs_error("the request to the %s could not be built", OpenAPI_service_name_ToString(service));
        return false;
    }
    xact->state = step;
    if (ogs_sbi_discover_and_send(xact) != OGS_OK) {
        ogs_error("the request to the %s could not be sent", OpenAPI_service_name_ToString(service));
        ogs_sbi_xact_remove(xact);
        return false;
    }
    return true;
}

/* The operation itself, once the BSF and the UDR were asked */

static void send_answer(const pcf_mbs_ex_t *ex, ogs_sbi_stream_t *stream, pcf_mbs_answer_t *answer)
{
    bool control = ex->kind == EX_POLICY_CREATE || ex->kind == EX_POLICY_UPDATE;

    pcf_mbs_send_answer(stream, NULL, answer,
            control ? OpenAPI_service_name_npcf_mbspolicycontrol : OpenAPI_service_name_npcf_mbspolicyauth,
            control ? OGS_SBI_RESOURCE_NAME_MBS_POLICIES : OGS_SBI_RESOURCE_NAME_CONTEXTS,
            control ? (answer->policy ? answer->policy->id : ex->target_id) :
                      (answer->appctx ? answer->appctx->id : ex->target_id));
}

static void ex_deregister(const char *base_key);

static void ex_register_after(const OpenAPI_mbs_session_id_t *session_id, const char *base_key)
{
    pcf_mbs_ex_t *ex = ex_new(EX_BSF_REGISTER, NULL);

    if (!ex) return;
    ex->session_id = DUP(mbs_session_id, session_id);
    ex->base_key = ogs_strdup(base_key);
    ex->bsf_done = true;
    if (!ex_send(ex, STEP_BSF_REGISTER, OpenAPI_service_name_nbsf_management, build_bsf_register, NULL))
        ex_free(ex);
}

static void ex_execute(pcf_mbs_ex_t *ex)
{
    ogs_sbi_stream_t *stream = ex_stream(ex);
    pcf_mbs_answer_t answer;

    memset(&answer, 0, sizeof(answer));
    if (!stream) {
        /* nobody waits for the answer any more, so nothing is created or changed */
        ogs_warn("The stream of an MBS policy operation was removed before its answer");
        if (ex->registered_here) ex_deregister(ex->base_key);
        ex_free(ex);
        return;
    }

    switch (ex->kind) {
    case EX_POLICY_CREATE:
        pcf_mbs_policy_create_with(ex->policy_request, ex->udr, &answer);
        /* a registration at the BSF for a session that the PCF then does not serve is removed again */
        if (answer.status != OGS_SBI_HTTP_STATUS_CREATED && ex->registered_here) ex_deregister(ex->base_key);
        break;
    case EX_POLICY_UPDATE:
        pcf_mbs_policy_update_with(ex->target_id, ex->policy_update, ex->udr, &answer);
        break;
    case EX_APPCTX_CREATE:
        pcf_mbs_appctx_create_with(ex->app_request, ex->udr, &answer);
        /* the registration at the BSF follows the answer, and it is for a session that this PCF holds no binding for */
        if (answer.status == OGS_SBI_HTTP_STATUS_CREATED && pcf_mbs_config()->bsf_binding && !binding_find(ex->base_key))
            ex_register_after(ex->session_id, ex->base_key);
        break;
    case EX_APPCTX_UPDATE:
        pcf_mbs_appctx_update_with(ex->target_id, ex->app_patch, ex->udr, &answer);
        break;
    default:
        ogs_assert_if_reached();
    }
    send_answer(ex, stream, &answer);
    ex_free(ex);
}

/* The steps before it: the BSF first (a Create that is for a session another PCF may serve), then the keys of the UDR */
static void ex_run(pcf_mbs_ex_t *ex)
{
    if (ex->bsf_wanted && !ex->bsf_done) {
        ex->bsf_done = true;
        if (ex_send(ex, STEP_BSF_REGISTER, OpenAPI_service_name_nbsf_management, build_bsf_register, NULL)) return;
    }
    while (ex->udr_wanted && !ex->udr && ex->udr_next < 2) {
        char *key = pcf_mbs_udr_key(ex->session_id, ex->af_app_id, ex->udr_next++);

        if (!key) continue;
        if (ex_send(ex, STEP_UDR_GET, OpenAPI_service_name_nudr_dr, build_udr_get, key)) {
            ogs_free(key);
            return;
        }
        ogs_free(key);
    }
    ex_execute(ex);
}

/* The base key of the key of a session: the Area Session Policy ID is not part of what the BSF binds */
static char *base_key_of(const char *session_key)
{
    const char *hash = strchr(session_key, '#');

    return hash ? ogs_strndup(session_key, hash - session_key) : ogs_strdup(session_key);
}

/* A PCF no longer holds an MBS Policy Association or an MBS Application Session Context for the session, so it is no longer
 * the PCF that handles it and its binding at the BSF is removed.
 * Basis: 3GPP TS 29.513 V19.7.0, clause 8.6.3.4. */
static void ex_deregister(const char *base_key)
{
    binding_t *binding = binding_find(base_key);
    pcf_mbs_ex_t *ex;

    if (!binding || pcf_mbs_session_in_use(base_key)) return;
    ex = ex_new(EX_BSF_DEREGISTER, NULL);
    if (ex) {
        ex->binding_uri = ogs_strdup(binding->uri);
        ex->base_key = ogs_strdup(base_key);
    }
    ogs_list_remove(&binding_list, binding);
    ogs_free(binding->base_key);
    ogs_free(binding->uri);
    ogs_free(binding);
    if (ex && !ex_send(ex, STEP_BSF_DEREGISTER, OpenAPI_service_name_nbsf_management, build_bsf_deregister, NULL))
        ex_free(ex);
}

/* The answers */

/* \p uri is an absolute http or https URI with a host */
static bool is_absolute_http_uri(const char *uri)
{
    return (!strncmp(uri, "http://", 7) && uri[7] && uri[7] != '/') ||
           (!strncmp(uri, "https://", 8) && uri[8] && uri[8] != '/');
}

/* The URI that a 307 or 308 answer sends the request to: the apiRoot of the SCP or the SEPP that a RedirectResponse names, with the
 * path of the request, else the Location (a path on the origin of the request URI is taken too). NULL when none can be used. */
static char *redirect_target(const char *request_uri, const char *location, const char *body, size_t body_len)
{
    OpenAPI_redirect_response_t *redirect = NULL;
    const char *other_proxy = NULL;
    const char *path;
    char *target = NULL;

    if (body && body_len) {
        cJSON *json = cJSON_ParseWithLength(body, body_len);

        if (json) {
            redirect = OpenAPI_redirect_response_parseFromJSON(json);
            cJSON_Delete(json);
        }
        if (redirect && redirect->cause) {
            if (!strcmp(redirect->cause, "SCP_REDIRECTION")) other_proxy = redirect->target_scp;
            else if (!strcmp(redirect->cause, "SEPP_REDIRECTION")) other_proxy = redirect->target_sepp;
        }
    }

    if (other_proxy) {
        size_t len = strlen(other_proxy);

        while (len && other_proxy[len - 1] == '/') len--;
        path = strstr(request_uri, "://");
        path = path ? strchr(path + 3, '/') : NULL;
        if (len && is_absolute_http_uri(other_proxy))
            target = ogs_msprintf("%.*s%s", (int)len, other_proxy, path ? path : "");
    } else if (location && is_absolute_http_uri(location)) {
        target = ogs_strdup(location);
    } else if (location && location[0] == '/' && location[1] != '/' && is_absolute_http_uri(request_uri)) {
        const char *authority = strstr(request_uri, "://") + 3;
        const char *end = strchr(authority, '/');

        target = ogs_msprintf("%.*s%s", (int)(end ? end - request_uri : (long)strlen(request_uri)), request_uri, location);
    }
    if (redirect) OpenAPI_redirect_response_free(redirect);
    return target;
}

/* The seconds of a Retry-After that is a number of seconds, within [1, PCF_MBS_BSF_RETRY_MAX_SECONDS]; the default for one that is
 * missing or that is a date (a date needs a clock that agrees with the BSF, and no clause asks for it) */
static int retry_after_seconds(const char *retry_after)
{
    long value = 0;
    const char *c = retry_after;

    if (!c) return PCF_MBS_BSF_RETRY_DEFAULT_SECONDS;
    while (*c == ' ' || *c == '\t') c++;
    if (*c < '0' || *c > '9') return PCF_MBS_BSF_RETRY_DEFAULT_SECONDS;
    for (; *c >= '0' && *c <= '9'; c++) {
        value = value * 10 + (*c - '0');
        if (value > PCF_MBS_BSF_RETRY_MAX_SECONDS) value = PCF_MBS_BSF_RETRY_MAX_SECONDS;
    }
    while (*c == ' ' || *c == '\t') c++;
    if (*c) return PCF_MBS_BSF_RETRY_DEFAULT_SECONDS;
    return value < 1 ? 1 : (int)value;
}

/* Why: the answer to the DELETE of a binding is a success for 204 and for 404 (the BSF holds none, which is what the PCF wants),
 * the DELETE goes to the other BSF for 307 and 308, and it is sent again after the wait of the BSF for 429 and 503 (traffic that
 * the BSF cannot take is abated by the sender, TS 29.500 clauses 6.4.2.1 to 6.4.2.3); every other code is a refusal.
 * Basis: 3GPP TS 29.521 V19.7.0, clause 5.3.10.3.2; 3GPP TS 29.500 V19.7.1, clauses 5.2.7.1, 6.10.9.1 and 6.4.2.3. */
pcf_mbs_bsf_delete_action_e pcf_mbs_bsf_delete_decide(int status, const char *request_uri, const char *location,
        const char *retry_after, const char *body, size_t body_len, int redirects, int retries, char **target,
        int *delay_seconds)
{
    ogs_assert(request_uri);
    ogs_assert(target);
    ogs_assert(delay_seconds);

    *target = NULL;
    switch (status) {
    case OGS_SBI_HTTP_STATUS_NO_CONTENT:
    case OGS_SBI_HTTP_STATUS_NOT_FOUND:
        return PCF_MBS_BSF_DELETE_DONE;
    case OGS_SBI_HTTP_STATUS_TEMPORARY_REDIRECT:
    case OGS_SBI_HTTP_STATUS_PERMANENT_REDIRECT:
        if (redirects >= PCF_MBS_BSF_REDIRECT_MAX_HOPS) return PCF_MBS_BSF_DELETE_FAILED;
        *target = redirect_target(request_uri, location, body, body_len);
        return *target ? PCF_MBS_BSF_DELETE_REDIRECT : PCF_MBS_BSF_DELETE_FAILED;
    case OGS_SBI_HTTP_STATUS_TOO_MANY_REQUESTS:
    case OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE:
        if (retries >= PCF_MBS_BSF_RETRY_MAX) return PCF_MBS_BSF_DELETE_FAILED;
        *delay_seconds = retry_after_seconds(retry_after);
        return PCF_MBS_BSF_DELETE_RETRY;
    default:
        return PCF_MBS_BSF_DELETE_FAILED;
    }
}

/* The client for a URI that the BSF gave (the binding, or the BSF that a redirection names); one is added when there is none */
static bool client_ensure(const char *uri)
{
    OpenAPI_uri_scheme_e scheme = OpenAPI_uri_scheme_NULL;
    char *fqdn = NULL;
    uint16_t fqdn_port = 0;
    ogs_sockaddr_t *addr = NULL, *addr6 = NULL;
    bool ok = true;

    if (!ogs_sbi_getaddr_from_uri(&scheme, &fqdn, &fqdn_port, &addr, &addr6, (char *)uri) ||
            scheme == OpenAPI_uri_scheme_NULL) {
        ogs_error("[%s] is not a URI", uri);
        return false;
    }
    if (!ogs_sbi_client_find(scheme, fqdn, fqdn_port, addr, addr6) &&
            !ogs_sbi_client_add(scheme, fqdn, fqdn_port, addr, addr6)) {
        ogs_error("The client of the BSF could not be added [%s]", uri);
        ok = false;
    }
    if (fqdn) ogs_free(fqdn);
    ogs_freeaddrinfo(addr);
    ogs_freeaddrinfo(addr6);
    return ok;
}

/* The binding that the BSF created: its Location is the resource to remove later, and the client of the BSF is kept for it */
static void binding_created(pcf_mbs_ex_t *ex, ogs_sbi_message_t *recvmsg)
{
    if (!recvmsg->http.location) {
        ogs_error("The BSF created a binding without a Location");
        return;
    }
    if (!client_ensure(recvmsg->http.location)) return;
    binding_store(ex->base_key, recvmsg->http.location);
    ex->registered_here = true;
}

/* The DELETE of the binding is sent, to the URI that the exchange holds; the exchange ends when it cannot be sent */
static void bsf_delete_send(pcf_mbs_ex_t *ex)
{
    if (!ex_send(ex, STEP_BSF_DEREGISTER, OpenAPI_service_name_nbsf_management, build_bsf_deregister, NULL))
        ex_free(ex);
}

static void retry_timer_cb(void *data)
{
    pcf_event_t *e = pcf_event_new(PCF_EVT_MBS_BSF_DELETE_RETRY);

    ogs_assert(e);
    /* the timer's data names the exchange, never a pointer */
    e->h.sbi.data = data;
    if (ogs_queue_push(ogs_app()->queue, e) != OGS_OK) {
        ogs_error("ogs_queue_push() failed for the new DELETE of a binding");
        ogs_event_free(e);
    }
}

void pcf_mbs_ex_handle_retry(ogs_pool_id_t ex_id)
{
    pcf_mbs_ex_t *ex = ex_find(ex_id);

    if (!ex || ex->kind != EX_BSF_DEREGISTER) return;
    ogs_info("The BSF is asked again to remove the binding [%s]", ex->binding_uri);
    bsf_delete_send(ex);
}

/* The answer of the BSF to the DELETE of the binding; what to do is decided by pcf_mbs_bsf_delete_decide() */
static void bsf_delete_answered(pcf_mbs_ex_t *ex, ogs_sbi_message_t *recvmsg, const ogs_sbi_response_t *response)
{
    const char *retry_after = response && response->http.headers ? ogs_sbi_header_get(response->http.headers, OGS_SBI_RETRY_AFTER) : NULL;
    char *target = NULL;
    int delay = 0;

    switch (pcf_mbs_bsf_delete_decide(recvmsg->res_status, ex->binding_uri, recvmsg->http.location, retry_after,
            response ? response->http.content : NULL, response ? response->http.content_length : 0, ex->redirects, ex->retries,
            &target, &delay)) {
    case PCF_MBS_BSF_DELETE_DONE:
        if (recvmsg->res_status == OGS_SBI_HTTP_STATUS_NOT_FOUND)
            ogs_info("The BSF holds no binding [%s]; nothing is left to remove", ex->binding_uri);
        break;
    case PCF_MBS_BSF_DELETE_REDIRECT:
        if (client_ensure(target)) {
            ogs_info("The BSF redirected the removal of the binding [%d]; sent to [%s]", recvmsg->res_status, target);
            ex->redirects++;
            ogs_free(ex->binding_uri);
            ex->binding_uri = target;
            bsf_delete_send(ex);
            return;
        }
        ogs_error("The removal of the binding cannot be sent to [%s]", target);
        ogs_free(target);
        break;
    case PCF_MBS_BSF_DELETE_RETRY:
        if (!ex->retry_timer) ex->retry_timer = ogs_timer_add(ogs_app()->timer_mgr, retry_timer_cb, OGS_UINT_TO_POINTER(ex->id));
        if (ex->retry_timer) {
            ogs_warn("The BSF answered [%d] to the removal of the binding; sent again in [%d] seconds", recvmsg->res_status, delay);
            ex->retries++;
            ogs_timer_start(ex->retry_timer, ogs_time_from_sec(delay));
            return;
        }
        break;
    default:
        ogs_warn("The removal of the binding at the BSF was answered with [%d]; the binding is not removed", recvmsg->res_status);
        break;
    }
    ex_free(ex);
}

static void ex_bsf_answered(pcf_mbs_ex_t *ex, ogs_sbi_message_t *recvmsg)
{
    if (recvmsg->res_status == OGS_SBI_HTTP_STATUS_CREATED) {
        binding_created(ex, recvmsg);
        return;
    }
    if (recvmsg->res_status == OGS_SBI_HTTP_STATUS_FORBIDDEN && recvmsg->ProblemDetails &&
            recvmsg->ProblemDetails->cause && !strcmp(recvmsg->ProblemDetails->cause, "EXISTING_BINDING_INFO_FOUND")) {
        ogs_sbi_stream_t *stream = ex_stream(ex);
        ogs_sbi_server_t *server = stream ? ogs_sbi_server_from_stream(stream) : NULL;
        char *api_root = server ? pcf_mbs_binding_api_root(OpenAPI_uri_scheme_ToString(server->scheme),
                recvmsg->AcceptableMbsServInfo) : NULL;

        if (api_root && ex->kind == EX_POLICY_CREATE) {
            /* Another PCF already serves the MBS session, so the request is redirected to it.
             * Basis: 3GPP TS 29.537 V19.4.0, clause 6.1.3.2.3.1. */
            pcf_mbs_answer_t answer;

            memset(&answer, 0, sizeof(answer));
            answer.status = OGS_SBI_HTTP_STATUS_PERMANENT_REDIRECT;
            answer.location = api_root;
            answer.target_nf_id = pcf_mbs_binding_target_nf_id(recvmsg->AcceptableMbsServInfo);
            send_answer(ex, stream, &answer);
            ex_free(ex);
            return;
        }
        if (api_root) ogs_free(api_root);
        ogs_warn("Another PCF serves the MBS session and the PCF is not told which");
        return;
    }
    ogs_warn("The registration of the PCF for an MBS session at the BSF was answered with [%d]", recvmsg->res_status);
}

static void ex_udr_answered(pcf_mbs_ex_t *ex, ogs_sbi_message_t *recvmsg)
{
    if (recvmsg->res_status == OGS_SBI_HTTP_STATUS_OK && recvmsg->MbsSessPolCtrlData) {
        ex->udr = DUP(mbs_sess_pol_ctrl_data, recvmsg->MbsSessPolCtrlData);
        return;
    }
    /* no data for the key (404), or the UDR does not answer: the operator policies of the PCF decide alone */
    if (recvmsg->res_status != OGS_SBI_HTTP_STATUS_NOT_FOUND)
        ogs_warn("The retrieval of the MBS Session policy control data was answered with [%d]", recvmsg->res_status);
}

void pcf_mbs_ex_handle_response(ogs_sbi_xact_t *xact, ogs_sbi_message_t *recvmsg, const ogs_sbi_response_t *response)
{
    pcf_mbs_ex_t *ex;
    ogs_pool_id_t ex_id;
    int step;

    ogs_assert(xact);
    ogs_assert(recvmsg);
    ex_id = xact->sbi_object_id;
    ex = ex_find(ex_id);
    step = xact->state;
    ogs_sbi_xact_remove(xact);
    if (!ex) {
        ogs_error("The MBS policy exchange has already been removed");
        return;
    }

    switch (step) {
    case STEP_BSF_REGISTER:
        if (ex->kind == EX_BSF_REGISTER) {
            if (recvmsg->res_status == OGS_SBI_HTTP_STATUS_CREATED) binding_created(ex, recvmsg);
            else ogs_warn("The registration of the PCF at the BSF was answered with [%d]", recvmsg->res_status);
            ex_free(ex);
            return;
        }
        ex_bsf_answered(ex, recvmsg);
        /* a redirect answered and freed the exchange */
        if (!ex_find(ex_id)) return;
        break;
    case STEP_UDR_GET:
        ex_udr_answered(ex, recvmsg);
        break;
    case STEP_BSF_DEREGISTER:
        bsf_delete_answered(ex, recvmsg, response);
        return;
    default:
        ogs_assert_if_reached();
    }
    ex_run(ex);
}

/* The BSF or the UDR cannot be reached: the PCF goes on without it, as in a deployment where it is not needed */
static void ex_unavailable(pcf_mbs_ex_t *ex, int step)
{
    if (step == STEP_BSF_REGISTER && ex->kind == EX_BSF_REGISTER) {
        ex_free(ex);
        return;
    }
    if (step == STEP_BSF_DEREGISTER) {
        ex_free(ex);
        return;
    }
    if (step == STEP_UDR_GET) {
        ogs_warn("No UDR for the MBS Session policy control data; the operator policies decide");
        ex->udr_next = 2;
    } else ogs_warn("No BSF for the binding of the MBS session; the PCF serves it without a binding");
    ex_run(ex);
}

void pcf_mbs_ex_handle_discovered(ogs_sbi_xact_t *xact, bool found)
{
    pcf_mbs_ex_t *ex;
    int step;

    ogs_assert(xact);
    if (found) return;
    ex = ex_find(xact->sbi_object_id);
    step = xact->state;
    ogs_sbi_xact_remove(xact);
    if (ex) ex_unavailable(ex, step);
}

void pcf_mbs_ex_handle_timeout(ogs_sbi_xact_t *xact)
{
    pcf_mbs_ex_t *ex;
    int step;

    ogs_assert(xact);
    ex = ex_find(xact->sbi_object_id);
    step = xact->state;
    ogs_sbi_xact_remove(xact);
    if (ex) ex_unavailable(ex, step);
}

/* The service operations */

static void ex_set_session(pcf_mbs_ex_t *ex, const OpenAPI_mbs_session_id_t *session_id, const char *af_app_id)
{
    ex->session_id = DUP(mbs_session_id, session_id);
    ex->af_app_id = af_app_id ? ogs_strdup(af_app_id) : NULL;
    ex->base_key = pcf_mbs_session_key(session_id, false, 0);
}

void pcf_mbs_ex_policy_create(ogs_sbi_stream_t *stream, const OpenAPI_mbs_policy_ctxt_data_t *request)
{
    const pcf_mbs_config_t *config = pcf_mbs_config();
    pcf_mbs_answer_t answer;
    pcf_mbs_ex_t *ex;
    char *base_key;
    uint64_t features;
    bool bsf = false, udr;

    ogs_assert(request);
    /* a session that cannot be keyed is answered by the operation itself */
    base_key = pcf_mbs_session_id_valid(request->mbs_session_id) ? pcf_mbs_session_key(request->mbs_session_id, false, 0) : NULL;
    features = request->supp_feat ? ogs_uint64_from_string_hexadecimal((char *)request->supp_feat) &
            PCF_MBS_FEATURES_SUPPORTED : 0;
    if (base_key && config->bsf_binding)
        bsf = pcf_mbs_bsf_check_wanted(request, features, pcf_mbs_session_in_use(base_key), binding_find(base_key) != NULL);
    udr = base_key && config->udr_policy_data && request->mbs_serv_info;
    if (base_key) ogs_free(base_key);

    if (!bsf && !udr) {
        pcf_mbs_policy_create(request, &answer);
        pcf_mbs_send_answer(stream, NULL, &answer, OpenAPI_service_name_npcf_mbspolicycontrol,
                OGS_SBI_RESOURCE_NAME_MBS_POLICIES, answer.policy ? answer.policy->id : NULL);
        return;
    }

    ex = ex_new(EX_POLICY_CREATE, stream);
    if (!ex) {
        ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE, NULL,
                "No resources for the request", NULL, NULL));
        return;
    }
    ex->policy_request = DUP(mbs_policy_ctxt_data, request);
    ex_set_session(ex, request->mbs_session_id, request->mbs_serv_info ? request->mbs_serv_info->af_app_id : NULL);
    ex->bsf_wanted = bsf;
    ex->udr_wanted = udr;
    ex_run(ex);
}

void pcf_mbs_ex_policy_update(ogs_sbi_stream_t *stream, const char *id, const OpenAPI_mbs_policy_ctxt_data_update_t *request)
{
    pcf_mbs_policy_t *policy = pcf_mbs_policy_find(id);
    pcf_mbs_answer_t answer;
    pcf_mbs_ex_t *ex;

    ogs_assert(request);
    if (!policy || !pcf_mbs_config()->udr_policy_data || !request->mbs_serv_info || !policy->ctxt->mbs_session_id) {
        pcf_mbs_policy_update(id, request, &answer);
        pcf_mbs_send_answer(stream, NULL, &answer, OpenAPI_service_name_npcf_mbspolicycontrol,
                OGS_SBI_RESOURCE_NAME_MBS_POLICIES, id);
        return;
    }

    ex = ex_new(EX_POLICY_UPDATE, stream);
    if (!ex) {
        ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE, NULL,
                "No resources for the request", NULL, NULL));
        return;
    }
    ex->target_id = ogs_strdup(id);
    ex->policy_update = DUP(mbs_policy_ctxt_data_update, request);
    ex_set_session(ex, policy->ctxt->mbs_session_id, request->mbs_serv_info->af_app_id);
    ex->udr_wanted = true;
    ex_run(ex);
}

void pcf_mbs_ex_policy_delete(ogs_sbi_stream_t *stream, const char *id)
{
    pcf_mbs_policy_t *policy = pcf_mbs_policy_find(id);
    char *base_key = policy ? base_key_of(policy->session_key) : NULL;
    pcf_mbs_answer_t answer;

    pcf_mbs_policy_delete(id, &answer);
    /* the binding goes with the last association of the session (NOTE 3 and 4 of the Create) */
    if (base_key && answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT && pcf_mbs_config()->bsf_binding)
        ex_deregister(base_key);
    if (base_key) ogs_free(base_key);
    pcf_mbs_send_answer(stream, NULL, &answer, OpenAPI_service_name_npcf_mbspolicycontrol,
            OGS_SBI_RESOURCE_NAME_MBS_POLICIES, id);
}

void pcf_mbs_ex_appctx_create(ogs_sbi_stream_t *stream, const OpenAPI_mbs_app_session_ctxt_t *request)
{
    const pcf_mbs_config_t *config = pcf_mbs_config();
    pcf_mbs_answer_t answer;
    pcf_mbs_ex_t *ex;
    char *base_key = pcf_mbs_session_id_valid(request->mbs_session_id) ?
            pcf_mbs_session_key(request->mbs_session_id, false, 0) : NULL;
    bool udr = base_key && config->udr_policy_data && request->mbs_serv_info;

    if (!udr) {
        pcf_mbs_appctx_create(request, &answer);
        if (answer.status == OGS_SBI_HTTP_STATUS_CREATED && base_key && config->bsf_binding && !binding_find(base_key))
            ex_register_after(request->mbs_session_id, base_key);
        if (base_key) ogs_free(base_key);
        pcf_mbs_send_answer(stream, NULL, &answer, OpenAPI_service_name_npcf_mbspolicyauth,
                OGS_SBI_RESOURCE_NAME_CONTEXTS, answer.appctx ? answer.appctx->id : NULL);
        return;
    }
    if (base_key) ogs_free(base_key);

    ex = ex_new(EX_APPCTX_CREATE, stream);
    if (!ex) {
        ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE, NULL,
                "No resources for the request", NULL, NULL));
        return;
    }
    ex->app_request = DUP(mbs_app_session_ctxt, request);
    ex_set_session(ex, request->mbs_session_id, request->mbs_serv_info->af_app_id);
    ex->udr_wanted = true;
    ex_run(ex);
}

void pcf_mbs_ex_appctx_update(ogs_sbi_stream_t *stream, const char *id, const OpenAPI_mbs_app_session_ctxt_patch_t *request)
{
    pcf_mbs_appctx_t *appctx = pcf_mbs_appctx_find(id);
    pcf_mbs_answer_t answer;
    pcf_mbs_ex_t *ex;
    const char *af_app_id;

    ogs_assert(request);
    if (!appctx || !pcf_mbs_config()->udr_policy_data || !request->mbs_serv_info || !appctx->ctxt->mbs_session_id) {
        pcf_mbs_appctx_update(id, request, &answer);
        pcf_mbs_send_answer(stream, NULL, &answer, OpenAPI_service_name_npcf_mbspolicyauth,
                OGS_SBI_RESOURCE_NAME_CONTEXTS, id);
        return;
    }

    ex = ex_new(EX_APPCTX_UPDATE, stream);
    if (!ex) {
        ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE, NULL,
                "No resources for the request", NULL, NULL));
        return;
    }
    af_app_id = request->mbs_serv_info->af_app_id ? request->mbs_serv_info->af_app_id :
            (appctx->ctxt->mbs_serv_info ? appctx->ctxt->mbs_serv_info->af_app_id : NULL);
    ex->target_id = ogs_strdup(id);
    ex->app_patch = DUP(mbs_app_session_ctxt_patch, request);
    ex_set_session(ex, appctx->ctxt->mbs_session_id, af_app_id);
    ex->udr_wanted = true;
    ex_run(ex);
}

void pcf_mbs_ex_appctx_delete(ogs_sbi_stream_t *stream, const char *id)
{
    pcf_mbs_appctx_t *appctx = pcf_mbs_appctx_find(id);
    char *base_key = appctx ? base_key_of(appctx->session_key) : NULL;
    pcf_mbs_answer_t answer;

    pcf_mbs_appctx_delete(id, &answer);
    if (base_key && answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT && pcf_mbs_config()->bsf_binding)
        ex_deregister(base_key);
    if (base_key) ogs_free(base_key);
    pcf_mbs_send_answer(stream, NULL, &answer, OpenAPI_service_name_npcf_mbspolicyauth,
            OGS_SBI_RESOURCE_NAME_CONTEXTS, id);
}
