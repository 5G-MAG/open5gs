/*
 * The AMF set and the broadcast MBS session contexts. See namf-mbs-set.h.
 *
 * Basis: 3GPP TS 23.527 V19.5.0, clause 8.3.2.4; 3GPP TS 29.518 V19.8.0, clauses 5.6.2.5 and 6.5.6.2.8.
 */

#include "namf-mbs-set.h"
#include "namf-handler.h"
#include "namf-build.h"
#include "sbi-path.h"

/* The version of the JSON that carries a copy of a context between AMFs */
#define REPLICA_VERSION 1

/* The NF instances that the NRF has told this AMF are gone: their copies are taken over, and an instance that is registered
 * again is taken out */
typedef struct lost_s {
    ogs_lnode_t lnode;
    char *instance_id;
} lost_t;

static ogs_list_t lost_list;
static bool closing;

static const char *own_instance_id(void)
{
    return ogs_sbi_self()->nf_instance ? ogs_sbi_self()->nf_instance->id : NULL;
}

/*
 * The AMF set of this AMF: the AMF Set ID and the AMF Region ID of its first GUAMI (an AMF Set is unique within an AMF Region).
 * Basis: 3GPP TS 23.501 V19.9.0, clause 3.1.
 */
static bool own_set(uint16_t *set_id, uint8_t *region_id)
{
    if (amf_self()->num_of_served_guami <= 0)
        return false;
    *set_id = ogs_amf_set_id(&amf_self()->served_guami[0].amf_id);
    *region_id = ogs_amf_region_id(&amf_self()->served_guami[0].amf_id);
    return true;
}

/* An AMF of the AMF set of this AMF, other than this AMF, that the NRF has registered */
static bool is_peer(ogs_sbi_nf_instance_t *nf_instance)
{
    ogs_sbi_nf_info_t *nf_info = NULL;
    uint16_t set_id;
    uint8_t region_id;
    const char *own = own_instance_id();

    if (!nf_instance->id || !own || strcmp(nf_instance->id, own) == 0 || nf_instance->nf_type != OpenAPI_nf_type_AMF ||
            nf_instance->nf_status != OpenAPI_nf_status_REGISTERED || !own_set(&set_id, &region_id))
        return false;
    ogs_list_for_each(&nf_instance->nf_info_list, nf_info)
        if (nf_info->nf_type == OpenAPI_nf_type_AMF && nf_info->amf.amf_set_id == set_id &&
                nf_info->amf.amf_region_id == region_id)
            return true;
    return false;
}

int amf_mbs_set_peers(const char **ids, int max)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL;
    int n = 0;

    ogs_list_for_each(&ogs_sbi_self()->nf_instance_list, nf_instance) {
        if (n >= max)
            break;
        if (is_peer(nf_instance))
            ids[n++] = nf_instance->id;
    }
    return n;
}

static bool is_lost(const char *instance_id)
{
    lost_t *lost = NULL;

    ogs_list_for_each(&lost_list, lost)
        if (strcmp(lost->instance_id, instance_id) == 0)
            return true;
    return false;
}

/* The NRF tells this AMF of every NF instance that is gone, of any type: the list keeps the last ones only */
#define MAX_LOST 256

static void lost_add(const char *instance_id)
{
    lost_t *lost = NULL;

    if (is_lost(instance_id))
        return;
    if (ogs_list_count(&lost_list) >= MAX_LOST) {
        lost = ogs_list_first(&lost_list);
        ogs_list_remove(&lost_list, lost);
        ogs_free(lost->instance_id);
        ogs_free(lost);
    }
    lost = ogs_calloc(1, sizeof(*lost));
    ogs_assert(lost);
    lost->instance_id = ogs_strdup(instance_id);
    ogs_assert(lost->instance_id);
    ogs_list_add(&lost_list, lost);
}

static void lost_remove(const char *instance_id)
{
    lost_t *lost = NULL, *next = NULL;

    ogs_list_for_each_safe(&lost_list, next, lost) {
        if (strcmp(lost->instance_id, instance_id) == 0) {
            ogs_list_remove(&lost_list, lost);
            ogs_free(lost->instance_id);
            ogs_free(lost);
        }
    }
}

void amf_mbs_set_final(void)
{
    lost_t *lost = NULL, *next = NULL;

    /* the contexts that are removed now are not told to the other AMFs: this AMF is going */
    closing = true;
    ogs_list_for_each_safe(&lost_list, next, lost) {
        ogs_list_remove(&lost_list, lost);
        ogs_free(lost->instance_id);
        ogs_free(lost);
    }
}

/*
 * The messages to the other AMFs
 */

static int replica_cb(int status, ogs_sbi_response_t *response, void *data)
{
    if (status != OGS_OK) {
        ogs_log_message(status == OGS_DONE ? OGS_LOG_DEBUG : OGS_LOG_WARN, 0,
                "the copy of a broadcast MBS context in an AMF of the AMF set failed [%d]", status);
        return OGS_ERROR;
    }

    ogs_assert(response);
    if (response->status != OGS_SBI_HTTP_STATUS_NO_CONTENT)
        ogs_warn("the copy of a broadcast MBS context in an AMF of the AMF set was refused [%d]", response->status);
    ogs_sbi_response_free(response);
    return OGS_OK;
}

static void send_to_peer(const char *instance_id, const char *method, const char *ref, const char *body)
{
    ogs_sbi_nf_instance_t *nf_instance = ogs_sbi_nf_instance_find((char *)instance_id);
    ogs_sbi_client_t *client = NULL;
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;
    bool rc;

    if (!nf_instance) {
        ogs_debug("the AMF instance [%s] of the AMF set is not known", instance_id);
        return;
    }
    client = ogs_sbi_client_find_by_service(nf_instance, OpenAPI_service_name_namf_mbs_bc);
    if (!client) {
        ogs_warn("the AMF instance [%s] of the AMF set has no [namf-mbs-bc] client", instance_id);
        return;
    }

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)method;
    message.h.service.name = (char *)OGS_SBI_SERVICE_NAME_NAMF_MBS_BC;
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_MBS_CONTEXTS;
    message.h.resource.component[1] = (char *)ref;
    message.h.resource.component[2] = (char *)AMF_MBS_SET_RESOURCE_NAME_REPLICA;
    request = ogs_sbi_build_request(&message);
    if (!request) {
        ogs_error("ogs_sbi_build_request() failed for the copy of a broadcast MBS context");
        return;
    }
    if (body) {
        request->http.content = ogs_strdup(body);
        ogs_assert(request->http.content);
        request->http.content_length = strlen(body);
        ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
    }

    rc = ogs_sbi_send_request_to_client(client, replica_cb, request, NULL);
    ogs_expect(rc == true);
    ogs_sbi_request_free(request);
}

/*
 * The state of a context as JSON: what another AMF needs to be the AMF of the session (its identity and the identity of the
 * MBS session, the notification URI of the MB-SMF, the MBS service area, the last N2 MBS SM container and the Associated
 * Session ID), the NF instance ID of the AMF that holds the context, and the AMFs that hold a copy. The members that have a
 * type in TS 29.518 are coded as the type is.
 */
static cJSON *area_to_json(const ogs_mbs_service_area_t *area)
{
    OpenAPI_mbs_service_area_t *model = NULL;
    cJSON *json = NULL;

    model = ogs_sbi_build_mbs_service_area((ogs_mbs_service_area_t *)area);
    ogs_assert(model);
    if (area->intended_area_list && !ogs_list_empty(area->intended_area_list)) {
        ogs_intended_service_area_t *isa = NULL;

        model->intended_serv_area_list = OpenAPI_list_create();
        ogs_assert(model->intended_serv_area_list);
        ogs_list_for_each(area->intended_area_list, isa)
            OpenAPI_list_add(model->intended_serv_area_list, ogs_strdup(isa->bytes));
    }
    json = OpenAPI_mbs_service_area_convertToJSON(model);
    OpenAPI_mbs_service_area_free(model);
    return json;
}

static char *replica_build(const amf_mbs_context_t *ctx, const char **peer_ids, int num_peers)
{
    cJSON *root = NULL, *holders = NULL, *json = NULL;
    OpenAPI_mbs_session_id_t *mbs_session_id = NULL;
    char *text = NULL;
    int i;

    root = cJSON_CreateObject();
    ogs_assert(root);
    cJSON_AddNumberToObject(root, "version", REPLICA_VERSION);
    cJSON_AddStringToObject(root, "ownerNfInstanceId", own_instance_id());
    holders = cJSON_AddArrayToObject(root, "holders");
    for (i = 0; i < num_peers; i++)
        cJSON_AddItemToArray(holders, cJSON_CreateString(peer_ids[i]));
    cJSON_AddStringToObject(root, "mbsContextRef", ctx->mbs_context_ref);

    mbs_session_id = amf_namf_build_mbs_session_id(&ctx->tmgi, ctx->nid);
    ogs_assert(mbs_session_id);
    json = OpenAPI_mbs_session_id_convertToJSON(mbs_session_id);
    OpenAPI_mbs_session_id_free(mbs_session_id);
    ogs_assert(json);
    cJSON_AddItemToObject(root, "mbsSessionId", json);

    json = cJSON_AddObjectToObject(root, "snssai");
    cJSON_AddNumberToObject(json, "sst", ctx->s_nssai.sst);
    if (ctx->s_nssai.sd.v != OGS_S_NSSAI_NO_SD_VALUE) {
        char *sd = ogs_s_nssai_sd_to_string(ctx->s_nssai.sd);

        cJSON_AddStringToObject(json, "sd", sd);
        ogs_free(sd);
    }

    if (ctx->notify_uri)
        cJSON_AddStringToObject(root, "notifyUri", ctx->notify_uri);

    if (ctx->location_dependent) {
        amf_mbs_area_item_t *item = NULL;

        json = cJSON_AddArrayToObject(root, "mbsServiceAreaInfoList");
        ogs_list_for_each(&ctx->area_items, item) {
            cJSON *entry = cJSON_CreateObject();

            ogs_assert(entry);
            cJSON_AddNumberToObject(entry, "areaSessionId", item->area_session_id);
            if (item->area)
                cJSON_AddItemToObject(entry, "mbsServiceArea", area_to_json(item->area));
            cJSON_AddItemToArray(json, entry);
        }
    } else if (ctx->mbs_service_area)
        cJSON_AddItemToObject(root, "mbsServiceArea", area_to_json(ctx->mbs_service_area));

    if (ctx->associated_session_id && ctx->associated_session_id_len) {
        char *id = ogs_strndup((const char *)ctx->associated_session_id, ctx->associated_session_id_len);

        ogs_assert(id);
        cJSON_AddStringToObject(root, "associatedSessionId", id);
        ogs_free(id);
    }

    if (ctx->n2_mbs_sm_request && ctx->n2_mbs_sm_request->len > 0) {
        int size = ogs_base64_encoded_size(ctx->n2_mbs_sm_request->len);
        char *encoded = size > 0 ? ogs_calloc(1, size) : NULL;

        ogs_assert(encoded);
        ogs_base64_encode_from_buffer(encoded, size, ctx->n2_mbs_sm_request->data, ctx->n2_mbs_sm_request->len);
        cJSON_AddStringToObject(root, "n2MbsSmInfo", encoded);
        ogs_free(encoded);
    }

    text = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return text;
}

/* Sends the state of \p ctx to the AMFs of the AMF set that are known, and notes them as the ones that hold a copy */
void amf_mbs_set_context_changed(amf_mbs_context_t *ctx)
{
    const char *peer_ids[AMF_MBS_SET_MAX_HOLDERS];
    char *body = NULL;
    int num_peers, i;

    ogs_assert(ctx);

    if (closing || ctx->standby || !own_instance_id())
        return;

    num_peers = amf_mbs_set_peers(peer_ids, AMF_MBS_SET_MAX_HOLDERS);
    if (num_peers == 0 && ctx->num_holders == 0)
        return;

    body = replica_build(ctx, peer_ids, num_peers);
    ogs_assert(body);
    for (i = 0; i < num_peers; i++)
        send_to_peer(peer_ids[i], OGS_SBI_HTTP_METHOD_PUT, ctx->mbs_context_ref, body);
    ogs_free(body);

    /* the AMFs that left the set are not told anything: they are gone; those that hold a copy now are the peers */
    for (i = 0; i < ctx->num_holders; i++)
        ogs_free(ctx->holder_instance_id[i]);
    ctx->num_holders = 0;
    for (i = 0; i < num_peers; i++) {
        ctx->holder_instance_id[i] = ogs_strdup(peer_ids[i]);
        ogs_assert(ctx->holder_instance_id[i]);
        ctx->num_holders++;
    }
}

void amf_mbs_set_context_ended(amf_mbs_context_t *ctx)
{
    int i;

    ogs_assert(ctx);

    if (closing || ctx->standby)
        return;

    for (i = 0; i < ctx->num_holders; i++)
        send_to_peer(ctx->holder_instance_id[i], OGS_SBI_HTTP_METHOD_DELETE, ctx->mbs_context_ref, NULL);
}

/*
 * The copy of a context that another AMF of the set sends
 */

static void replica_free_fields(amf_mbs_context_t *ctx)
{
    int i;

    for (i = 0; i < ctx->num_holders; i++)
        ogs_free(ctx->holder_instance_id[i]);
    ctx->num_holders = 0;
    if (ctx->owner_instance_id) {
        ogs_free(ctx->owner_instance_id);
        ctx->owner_instance_id = NULL;
    }
}

static bool json_string(const cJSON *root, const char *name, const char **out)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, name);

    if (!cJSON_IsString(item) || !item->valuestring || !*item->valuestring)
        return false;
    *out = item->valuestring;
    return true;
}

/* Makes the copy of the context that \p root describes, with the mbsContextRef \p ref. NULL, with \p why set, when it
 * describes none that can be kept. */
static amf_mbs_context_t *replica_apply(const char *ref, cJSON *root, const char **why)
{
    amf_mbs_context_t *ctx = NULL, *old = NULL;
    OpenAPI_mbs_session_id_t *mbs_session_id = NULL;
    cJSON *item = NULL, *entry = NULL;
    ogs_tmgi_t tmgi;
    const char *owner = NULL, *mbs_context_ref = NULL, *notify_uri = NULL;
    const char *own = own_instance_id();
    if (!cJSON_IsObject(root) || !cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(root, "version")) ||
            (int)cJSON_GetObjectItemCaseSensitive(root, "version")->valuedouble != REPLICA_VERSION) {
        *why = "the version of the copy is not known";
        return NULL;
    }
    if (!json_string(root, "ownerNfInstanceId", &owner) || (own && strcmp(owner, own) == 0)) {
        *why = "no ownerNfInstanceId, or this AMF";
        return NULL;
    }
    if (!json_string(root, "mbsContextRef", &mbs_context_ref) || strcmp(mbs_context_ref, ref) != 0) {
        *why = "the mbsContextRef of the body is not the one of the path";
        return NULL;
    }
    if (!json_string(root, "notifyUri", &notify_uri) || !amf_namf_notify_uri_is_valid(notify_uri)) {
        *why = "no notifyUri that can be used";
        return NULL;
    }

    item = cJSON_GetObjectItemCaseSensitive(root, "mbsSessionId");
    if (!item || !(mbs_session_id = OpenAPI_mbs_session_id_parseFromJSON(item)) ||
            !amf_namf_tmgi_is_valid(mbs_session_id->tmgi) || !amf_namf_nid_is_valid(mbs_session_id->nid)) {
        *why = "no valid mbsSessionId";
        goto failed;
    }
    item = cJSON_GetObjectItemCaseSensitive(root, "snssai");
    if (!cJSON_IsObject(item) || !cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(item, "sst"))) {
        *why = "no snssai";
        goto failed;
    }

    old = amf_mbs_context_find_by_ref(ref);
    if (old && !old->standby) {
        *why = "this AMF holds the context";
        goto failed;
    }
    if (old)
        amf_mbs_context_remove(old);

    memset(&tmgi, 0, sizeof(tmgi));
    ogs_sbi_parse_tmgi(&tmgi, mbs_session_id->tmgi);
    ctx = amf_mbs_context_create(&tmgi);
    if (!ctx) {
        *why = "no context available";
        goto failed;
    }
    /* the reference is the one of the AMF that holds the context, and the context is its copy */
    ogs_free(ctx->mbs_context_ref);
    ctx->mbs_context_ref = ogs_strdup(ref);
    ogs_assert(ctx->mbs_context_ref);
    ctx->standby = true;
    ctx->owner_instance_id = ogs_strdup(owner);
    ogs_assert(ctx->owner_instance_id);

    item = cJSON_GetObjectItemCaseSensitive(root, "holders");
    cJSON_ArrayForEach(entry, item) {
        if (!cJSON_IsString(entry) || !entry->valuestring || ctx->num_holders >= AMF_MBS_SET_MAX_HOLDERS)
            continue;
        ctx->holder_instance_id[ctx->num_holders] = ogs_strdup(entry->valuestring);
        ogs_assert(ctx->holder_instance_id[ctx->num_holders]);
        ctx->num_holders++;
    }

    if (!amf_mbs_context_set_nid(ctx, mbs_session_id->nid) ||
            !amf_namf_set_mbs_context_notify_client(ctx, notify_uri, "the copy of a context")) {
        *why = "the context cannot be kept";
        goto failed;
    }

    item = cJSON_GetObjectItemCaseSensitive(root, "snssai");
    ctx->s_nssai.sst = (uint8_t)cJSON_GetObjectItemCaseSensitive(item, "sst")->valuedouble;
    ctx->s_nssai.sd.v = OGS_S_NSSAI_NO_SD_VALUE;
    if (json_string(item, "sd", &notify_uri))
        ctx->s_nssai.sd = ogs_s_nssai_sd_from_string(notify_uri);

    item = cJSON_GetObjectItemCaseSensitive(root, "mbsServiceAreaInfoList");
    if (cJSON_IsArray(item)) {
        OpenAPI_list_t *list = OpenAPI_list_create();

        ogs_assert(list);
        cJSON_ArrayForEach(entry, item) {
            OpenAPI_mbs_service_area_info_t *info = OpenAPI_mbs_service_area_info_parseFromJSON(entry);

            if (info)
                OpenAPI_list_add(list, info);
        }
        if (list->count > 0) {
            ctx->location_dependent = true;
            amf_namf_parse_area_info_list(list, &ctx->area_items, &ctx->mbs_service_area);
            ctx->area_session_id = ((amf_mbs_area_item_t *)ogs_list_first(&ctx->area_items))->area_session_id;
        }
        {
            OpenAPI_lnode_t *node = NULL;

            OpenAPI_list_for_each(list, node)
                OpenAPI_mbs_service_area_info_free(node->data);
            OpenAPI_list_free(list);
        }
    } else {
        item = cJSON_GetObjectItemCaseSensitive(root, "mbsServiceArea");
        if (item) {
            OpenAPI_mbs_service_area_t *area = OpenAPI_mbs_service_area_parseFromJSON(item);

            if (area) {
                amf_namf_parse_mbs_service_area(&ctx->mbs_service_area, area);
                OpenAPI_mbs_service_area_free(area);
            }
        }
    }

    if (json_string(root, "associatedSessionId", &notify_uri)) {
        ctx->associated_session_id = (uint8_t *)ogs_strdup(notify_uri);
        ogs_assert(ctx->associated_session_id);
        ctx->associated_session_id_len = strlen(notify_uri);
    }

    if (json_string(root, "n2MbsSmInfo", &notify_uri)) {
        int size = ogs_base64_decoded_size(notify_uri);

        if (size > 0) {
            ogs_pkbuf_t *container = ogs_pkbuf_alloc(NULL, size);

            ogs_assert(container);
            size = ogs_base64_decode_to_buffer(ogs_pkbuf_put(container, size), size, notify_uri);
            if (size > 0) {
                ogs_pkbuf_trim(container, size);
                amf_mbs_context_store_n2_container(ctx, container);
            }
            ogs_pkbuf_free(container);
        }
    }

    OpenAPI_mbs_session_id_free(mbs_session_id);
    return ctx;

failed:
    if (mbs_session_id)
        OpenAPI_mbs_session_id_free(mbs_session_id);
    if (ctx)
        amf_mbs_context_remove(ctx);
    return NULL;
}

bool amf_mbs_set_is_replica_request(const ogs_sbi_message_t *message)
{
    ogs_assert(message);

    if (!message->h.service.name || !message->h.method ||
            ogs_sbi_service_name_id_from_string(message->h.service.name) != OpenAPI_service_name_namf_mbs_bc)
        return false;
    if (strcmp(message->h.method, OGS_SBI_HTTP_METHOD_PUT) != 0 && strcmp(message->h.method, OGS_SBI_HTTP_METHOD_DELETE) != 0)
        return false;
    return message->h.resource.component[0] &&
            strcmp(message->h.resource.component[0], OGS_SBI_RESOURCE_NAME_MBS_CONTEXTS) == 0 &&
            message->h.resource.component[1] && message->h.resource.component[2] &&
            strcmp(message->h.resource.component[2], AMF_MBS_SET_RESOURCE_NAME_REPLICA) == 0 &&
            !message->h.resource.component[3];
}

bool amf_namf_handle_mbs_broadcast_replica(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, const char *content)
{
    const char *ref = NULL, *why = NULL;
    amf_mbs_context_t *ctx = NULL;
    ogs_sbi_response_t *response = NULL;
    ogs_sbi_message_t sendmsg;
    cJSON *root = NULL;

    ogs_assert(stream);
    ogs_assert(recvmsg);

    ref = recvmsg->h.resource.component[1];
    if (!ref) {
        ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg, "Bad Request",
                    "No mbsContextRef in the path of the copy of a broadcast MBS context", NULL));
        return false;
    }

    if (strcmp(recvmsg->h.method, OGS_SBI_HTTP_METHOD_DELETE) == 0) {
        ctx = amf_mbs_context_find_by_ref(ref);
        if (!ctx || !ctx->standby) {
            ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, recvmsg, "Not Found",
                        "This AMF holds no copy of the broadcast MBS context", NULL));
            return false;
        }
        amf_mbs_context_remove(ctx);
    } else {
        if (!content || !(root = cJSON_Parse(content))) {
            ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg, "Bad Request",
                        "The body of the copy of a broadcast MBS context is no JSON", NULL));
            return false;
        }
        ctx = replica_apply(ref, root, &why);
        cJSON_Delete(root);
        if (!ctx) {
            ogs_error("The copy of the broadcast MBS context [%s] is refused: %s", ref, why);
            ogs_assert(true == ogs_sbi_server_send_error(stream,
                        !strcmp(why, "this AMF holds the context") ? OGS_SBI_HTTP_STATUS_CONFLICT :
                        OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg, "Refused", why, NULL));
            return false;
        }
        ogs_info("[%s] A copy of the broadcast MBS context of the AMF [%s]", ctx->mbs_context_ref, ctx->owner_instance_id);
    }

    memset(&sendmsg, 0, sizeof(sendmsg));
    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_NO_CONTENT);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));
    return true;
}

/*
 * The takeover
 */

/* The AMF of the AMFs that hold a copy of \p ctx that has failed: the one with the lowest NF instance ID of those that are not
 * gone. Every AMF that holds a copy reads the same holders and is told of the same AMFs that are gone. */
static bool is_selected(const amf_mbs_context_t *ctx)
{
    const char *best = NULL, *own = own_instance_id();
    int i;

    if (!own)
        return false;
    for (i = 0; i < ctx->num_holders; i++) {
        const char *id = ctx->holder_instance_id[i];

        if (is_lost(id) || (ctx->owner_instance_id && strcmp(id, ctx->owner_instance_id) == 0))
            continue;
        if (!best || strcmp(id, best) < 0)
            best = id;
    }
    return best && strcmp(best, own) == 0;
}

static int amf_change_cb(int status, ogs_sbi_response_t *response, void *data)
{
    if (status != OGS_OK) {
        ogs_log_message(status == OGS_DONE ? OGS_LOG_DEBUG : OGS_LOG_WARN, 0,
                "the ContextStatusNotify with the AMF_CHANGE failed [%d]", status);
        return OGS_ERROR;
    }

    ogs_assert(response);
    if (response->status != OGS_SBI_HTTP_STATUS_NO_CONTENT)
        ogs_warn("the ContextStatusNotify with the AMF_CHANGE was answered [%d]", response->status);
    ogs_sbi_response_free(response);
    return OGS_OK;
}

/* The ContextStatusNotify to the notification URI of the context: an operation event AMF_CHANGE with \p amf_id, the NF
 * instance ID of this AMF, that takes over the control of the Broadcast MBS session.
 * Basis: 3GPP TS 29.518 V19.8.0, clauses 5.6.2.5 and 6.5.6.2.8. */
static bool send_amf_change(amf_mbs_context_t *ctx, const char *amf_id)
{
    bool rc = true;
    ogs_list_t n2_info_list;
    int i;

    if (!ctx->notify_client) {
        ogs_warn("[%s] MBS Broadcast ContextStatusNotify: no notify_client for this session, not sent", ctx->mbs_context_ref);
        return false;
    }

    ogs_list_init(&n2_info_list);
    /* one notification for each Area Session ID of the context
     * Basis: 3GPP TS 29.518 V19.8.0, clause 5.6.2.5. */
    for (i = 0; i < amf_namf_mbs_notify_area_count(ctx); i++) {
        ogs_sbi_request_t *request = amf_namf_build_mbs_broadcast_context_status_notify_area(ctx, &n2_info_list,
                OpenAPI_operation_status_NULL, false, NULL, OpenAPI_ngran_failure_indication_NG_RAN_REQUIRED_RELEASE, amf_id,
                i);

        if (!request) {
            ogs_error("amf_namf_build_mbs_broadcast_context_status_notify_area() failed");
            rc = false;
            continue;
        }
        if (!ogs_sbi_send_request_to_client(ctx->notify_client, amf_change_cb, request, NULL)) {
            ogs_error("the ContextStatusNotify with the AMF_CHANGE was not sent");
            rc = false;
        }
        ogs_sbi_request_free(request);
    }
    return rc;
}

void amf_mbs_context_take_over(amf_mbs_context_t *ctx, bool report)
{
    amf_gnb_t *gnb = NULL;
    const char *own = own_instance_id();

    ogs_assert(ctx);

    if (!ctx->standby)
        return;

    ogs_info("[%s] This AMF becomes the AMF of the broadcast MBS session of the AMF [%s]", ctx->mbs_context_ref,
            ctx->owner_instance_id ? ctx->owner_instance_id : "");
    ctx->standby = false;
    replica_free_fields(ctx);

    /* The NG-RAN nodes that serve the MBS service area hold the session: the AMF that held the context set it up there. The
     * ones that are connected to this AMF are the ones its later requests go to. */
    ogs_list_for_each(&amf_self()->gnb_list, gnb) {
        amf_mbs_gnb_t *involved = NULL;

        if (!amf_gnb_takes_mbs_session(gnb, ctx))
            continue;
        amf_mbs_context_involve_gnb(ctx, gnb);
        involved = amf_mbs_context_find_involved_gnb(ctx, gnb);
        if (involved)
            involved->awaiting = false;
    }

    if (report && own)
        send_amf_change(ctx, own);

    amf_mbs_set_context_changed(ctx);
}

void amf_mbs_set_nf_status(const char *instance_id, bool registered)
{
    amf_mbs_context_t *ctx = NULL, *next = NULL;
    ogs_sbi_nf_instance_t *nf_instance = NULL;

    ogs_assert(instance_id);

    if (closing)
        return;

    if (registered) {
        lost_remove(instance_id);
        nf_instance = ogs_sbi_nf_instance_find((char *)instance_id);
        if (!nf_instance || !is_peer(nf_instance))
            return;
        /* an AMF that is new in the set gets the contexts of this AMF */
        ogs_list_for_each(&amf_self()->amf_mbs_context_list, ctx)
            if (!ctx->standby)
                amf_mbs_set_context_changed(ctx);
        return;
    }

    /* this AMF is not gone while it reads the notification */
    if (own_instance_id() && strcmp(instance_id, own_instance_id()) == 0)
        return;

    lost_add(instance_id);
    ogs_list_for_each_safe(&amf_self()->amf_mbs_context_list, next, ctx) {
        if (ctx->standby && ctx->owner_instance_id && is_lost(ctx->owner_instance_id) && is_selected(ctx))
            amf_mbs_context_take_over(ctx, true);
    }
}

void amf_mbs_set_nf_status_notified(const OpenAPI_notification_data_t *notification, bool handled)
{
    const char *last = NULL;

    if (!notification || !notification->nf_instance_uri)
        return;
    last = strrchr(notification->nf_instance_uri, '/');
    if (!last || !last[1])
        return;

    if (notification->event == OpenAPI_notification_event_type_NF_DEREGISTERED)
        amf_mbs_set_nf_status(last + 1, false);
    else if (handled && notification->event == OpenAPI_notification_event_type_NF_REGISTERED &&
            notification->nf_profile && notification->nf_profile->nf_type == OpenAPI_nf_type_AMF)
        amf_mbs_set_nf_status(last + 1, true);
}
