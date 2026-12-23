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

#include "pp-data.h"
#include "json-patch.h"

/* the log domain of the SBI library, which is installed wherever the data is handled (the UDR and the unit test) */
#undef OGS_LOG_DOMAIN
#define OGS_LOG_DOMAIN __ogs_sbi_domain

/* --- the UEs and their data in memory --- */

typedef struct memory_ue_s {
    struct memory_ue_s *next;
    char *ue_id;
    char *json;
} memory_ue_t;

typedef struct memory_store_s {
    udr_pp_data_store_t base;
    memory_ue_t *ues;
} memory_store_t;

static memory_ue_t *memory_find(memory_store_t *self, const char *ue_id)
{
    memory_ue_t *ue;

    for (ue = self->ues; ue; ue = ue->next)
        if (strcmp(ue->ue_id, ue_id) == 0) return ue;
    return NULL;
}

static int memory_read(void *ctx, const char *ue_id, char **json)
{
    memory_ue_t *ue = memory_find(ctx, ue_id);

    *json = NULL;
    if (!ue) return UDR_PP_DATA_NOT_FOUND;
    if (ue->json) *json = ogs_strdup(ue->json);
    return UDR_PP_DATA_OK;
}

static int memory_write(void *ctx, const char *ue_id, const char *json)
{
    memory_ue_t *ue = memory_find(ctx, ue_id);

    if (!ue) return UDR_PP_DATA_NOT_FOUND;
    if (ue->json) ogs_free(ue->json);
    ue->json = json ? ogs_strdup(json) : NULL;
    return UDR_PP_DATA_OK;
}

udr_pp_data_store_t *udr_pp_data_store_memory(void)
{
    memory_store_t *self = ogs_calloc(1, sizeof(*self));

    ogs_assert(self);
    self->base.ctx = self;
    self->base.read = memory_read;
    self->base.write = memory_write;
    return &self->base;
}

void udr_pp_data_store_memory_add_ue(udr_pp_data_store_t *store, const char *ue_id)
{
    memory_store_t *self = (memory_store_t *)store;
    memory_ue_t *ue;

    ogs_assert(store && ue_id);
    if (memory_find(self, ue_id)) return;
    ue = ogs_calloc(1, sizeof(*ue));
    ogs_assert(ue);
    ue->ue_id = ogs_strdup(ue_id);
    ue->next = self->ues;
    self->ues = ue;
}

void udr_pp_data_store_memory_final(udr_pp_data_store_t *store)
{
    memory_store_t *self = (memory_store_t *)store;

    while (self && self->ues) {
        memory_ue_t *ue = self->ues;

        self->ues = ue->next;
        ogs_free(ue->ue_id);
        if (ue->json) ogs_free(ue->json);
        ogs_free(ue);
    }
    if (self) ogs_free(self);
}

/* --- the operations --- */

static void answer_error(udr_mbs_group_answer_t *answer, int status, const char *title, const char *cause)
{
    answer->status = status;
    answer->title = title;
    answer->cause = cause;
}

static void answer_user_not_found(udr_mbs_group_answer_t *answer)
{
    answer_error(answer, OGS_SBI_HTTP_STATUS_NOT_FOUND, "The UE is not known", "USER_NOT_FOUND");
}

static void answer_store_error(udr_mbs_group_answer_t *answer)
{
    answer_error(answer, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, "The provisioned parameter data cannot be accessed", "SYSTEM_FAILURE");
}

void udr_pp_data_get(udr_pp_data_store_t *store, const char *ue_id, udr_mbs_group_answer_t *answer)
{
    char *json = NULL;
    int rv = store->read(store->ctx, ue_id, &json);

    if (rv == UDR_PP_DATA_NOT_FOUND) { answer_user_not_found(answer); return; }
    if (rv != UDR_PP_DATA_OK) { answer_store_error(answer); return; }
    answer->status = OGS_SBI_HTTP_STATUS_OK;
    answer->content = json ? json : ogs_strdup("{}");
}

/* An MbsSessionId has a TMGI or an SSM (TS 29.571 clause 5.9.4.1) */
static bool session_id_is_valid(const cJSON *session)
{
    return cJSON_IsObject(session) &&
            (cJSON_GetObjectItemCaseSensitive(session, "tmgi") || cJSON_GetObjectItemCaseSensitive(session, "ssm"));
}

/*
 * What the PpData must be after a modification: a PpData of the data model; for mbsAssistanceInfo, an MBS Session ID that has a
 * TMGI or an SSM and a list of GPSIs of at least one when there is one; for 5mbsAuthorizationInfo, a list of at least one MBS
 * Session ID.
 * Basis: 3GPP TS 29.503 V19.7.0, clauses 6.5.6.2.27 and 6.5.6.2.22.
 */
static bool pp_data_is_valid(cJSON *doc)
{
    OpenAPI_pp_data_t *pp_data;
    cJSON *info, *auth, *session, *list, *gpsi;

    if (!cJSON_IsObject(doc)) return false;
    info = cJSON_GetObjectItemCaseSensitive(doc, "mbsAssistanceInfo");
    auth = cJSON_GetObjectItemCaseSensitive(doc, "5mbsAuthorizationInfo");
    if (info) {
        if (!cJSON_IsObject(info)) return false;
        if (!session_id_is_valid(cJSON_GetObjectItemCaseSensitive(info, "mbsSessionId"))) return false;
        list = cJSON_GetObjectItemCaseSensitive(info, "assistanceInfo");
        if (list) {
            if (!cJSON_IsArray(list) || cJSON_GetArraySize(list) < 1) return false;
            cJSON_ArrayForEach(gpsi, list)
                if (!cJSON_IsString(gpsi) || !*gpsi->valuestring) return false;
        }
    }
    if (auth) {
        if (!cJSON_IsObject(auth)) return false;
        list = cJSON_GetObjectItemCaseSensitive(auth, "5mbsSessionIds");
        if (!cJSON_IsArray(list) || cJSON_GetArraySize(list) < 1) return false;
        cJSON_ArrayForEach(session, list)
            if (!session_id_is_valid(session)) return false;
    }
    pp_data = OpenAPI_pp_data_parseFromJSON(doc);
    if (!pp_data) return false;
    OpenAPI_pp_data_free(pp_data);
    return true;
}

/*
 * The instructions are applied to the data of the UE as a whole, or not at all; the result must be a valid PpData.
 * Basis: 3GPP TS 29.505 V19.6.0, clause 5.2.14.3.2.
 */
void udr_pp_data_patch(udr_pp_data_store_t *store, const char *ue_id, const char *body, udr_mbs_group_answer_t *answer)
{
    cJSON *patch, *doc;
    char *json = NULL, *text;
    int rv;

    patch = body ? cJSON_Parse(body) : NULL;
    /* array(PatchItem) is M, 1..N */
    if (!cJSON_IsArray(patch) || cJSON_GetArraySize(patch) < 1) {
        cJSON_Delete(patch);
        answer_error(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "The body is not an array of PatchItem", "MANDATORY_IE_INCORRECT");
        return;
    }

    rv = store->read(store->ctx, ue_id, &json);
    if (rv == UDR_PP_DATA_NOT_FOUND) { cJSON_Delete(patch); answer_user_not_found(answer); return; }
    if (rv != UDR_PP_DATA_OK) { cJSON_Delete(patch); answer_store_error(answer); return; }

    doc = json ? cJSON_Parse(json) : cJSON_CreateObject();
    if (json) ogs_free(json);
    if (!cJSON_IsObject(doc)) {
        cJSON_Delete(doc);
        doc = cJSON_CreateObject();
    }

    if (!udr_json_patch_apply(doc, patch, NULL) || !pp_data_is_valid(doc)) {
        cJSON_Delete(patch);
        cJSON_Delete(doc);
        answer_error(answer, UDR_PP_DATA_STATUS_UNPROCESSABLE, "The modification instructions cannot be processed", "UNPROCESSABLE_REQUEST");
        return;
    }
    cJSON_Delete(patch);

    /* nothing left: the UE has no provisioned data */
    text = doc->child ? cJSON_PrintUnformatted(doc) : NULL;
    cJSON_Delete(doc);
    rv = store->write(store->ctx, ue_id, text);
    if (text) cJSON_free(text);
    if (rv == UDR_PP_DATA_NOT_FOUND) { answer_user_not_found(answer); return; }
    if (rv != UDR_PP_DATA_OK) { answer_store_error(answer); return; }
    answer->status = OGS_SBI_HTTP_STATUS_NO_CONTENT;
}

void udr_pp_data_route(udr_pp_data_store_t *store, const ogs_sbi_message_t *message, const char *body, udr_mbs_group_answer_t *answer)
{
    const char *ue_id = message->h.resource.component[1];

    ogs_assert(store && message && answer);
    if (!ue_id || !*ue_id || !message->h.resource.component[2] || strcmp(message->h.resource.component[2], "pp-data") != 0 ||
            message->h.resource.component[3]) {
        answer_error(answer, OGS_SBI_HTTP_STATUS_NOT_FOUND, "The resource does not exist", NULL);
        return;
    }
    if (strcmp(message->h.method, OGS_SBI_HTTP_METHOD_GET) == 0) udr_pp_data_get(store, ue_id, answer);
    else if (strcmp(message->h.method, OGS_SBI_HTTP_METHOD_PATCH) == 0) udr_pp_data_patch(store, ue_id, body, answer);
    else answer_error(answer, OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, "The method is not supported on pp-data", NULL);
}

/* --- on the SBI --- */

static udr_pp_data_store_t *current_store = NULL;

udr_pp_data_store_t *udr_pp_data_store(void)
{
    return current_store ? current_store : udr_pp_data_store_dbi();
}

void udr_pp_data_store_set(udr_pp_data_store_t *store)
{
    current_store = store;
}

bool udr_nudr_dr_handle_pp_data(ogs_sbi_stream_t *stream, ogs_sbi_request_t *request, ogs_sbi_message_t *message)
{
    udr_mbs_group_answer_t answer;
    udr_pp_data_store_t *store = udr_pp_data_store();
    ogs_sbi_response_t *response;

    ogs_assert(stream && message);
    memset(&answer, 0, sizeof(answer));
    if (!store) answer_store_error(&answer);
    else udr_pp_data_route(store, message, request ? request->http.content : NULL, &answer);

    response = ogs_sbi_response_new();
    ogs_assert(response);
    response->status = answer.status;
    if (answer.status >= 300) {
        response->http.content = udr_mbs_group_problem_json(message, &answer);
        ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_PROBLEM_TYPE);
    } else if (answer.content) {
        response->http.content = answer.content;
        answer.content = NULL;
        ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
    }
    if (response->http.content) response->http.content_length = strlen(response->http.content);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));
    udr_mbs_group_answer_clear(&answer);
    return true;
}
