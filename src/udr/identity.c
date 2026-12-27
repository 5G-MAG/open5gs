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
#include "identity.h"
#include "iptv-yaml.h"

typedef struct entry_s {
    ogs_lnode_t lnode;
    cJSON *doc;
} entry_t;

static OGS_LIST(identity_list);
static OGS_LIST(group_list);

static cJSON *member(const cJSON *doc, const char *name)
{
    return cJSON_GetObjectItemCaseSensitive((cJSON *)doc, name);
}

static const char *string_of(const cJSON *doc, const char *name)
{
    cJSON *item = member(doc, name);

    return cJSON_IsString(item) ? item->valuestring : NULL;
}

static bool array_has(const cJSON *array, const char *text)
{
    cJSON *item = NULL;

    cJSON_ArrayForEach(item, (cJSON *)array)
        if (cJSON_IsString(item) && !strcmp(item->valuestring, text))
            return true;
    return false;
}

static bool map_has_value(const cJSON *map, const char *text)
{
    cJSON *item = NULL;

    if (!cJSON_IsObject(map))
        return false;
    cJSON_ArrayForEach(item, (cJSON *)map)
        if (cJSON_IsString(item) && !strcmp(item->valuestring, text))
            return true;
    return false;
}

/* \p array of \p out under \p name (created on first use), without a text that it has */
static void add_unique(cJSON *out, const char *name, const char *text)
{
    cJSON *array = member(out, name);

    if (!array)
        array = cJSON_AddArrayToObject(out, name);
    ogs_assert(array);
    if (!array_has(array, text))
        cJSON_AddItemToArray(array, cJSON_CreateString(text));
}

static void add_all(cJSON *out, const char *name, const cJSON *from)
{
    cJSON *item = NULL;

    if (!cJSON_IsArray(from))
        return;
    cJSON_ArrayForEach(item, (cJSON *)from)
        if (cJSON_IsString(item))
            add_unique(out, name, item->valuestring);
}

/* The entries of the map \p name of \p from that \p out does not have yet */
static void add_map(cJSON *out, const char *name, const cJSON *from)
{
    cJSON *item = NULL, *map = member(out, name);

    if (!cJSON_IsObject(from))
        return;
    if (!map)
        map = cJSON_AddObjectToObject(out, name);
    ogs_assert(map);
    cJSON_ArrayForEach(item, (cJSON *)from)
        if (cJSON_IsString(item) && !member(map, item->string))
            cJSON_AddStringToObject(map, item->string, item->valuestring);
}

static bool is_supi(const char *ue_id)
{
    return !strncmp(ue_id, "imsi-", 5) || !strncmp(ue_id, "nai-", 4);
}

/* the digits of "imsi-" and "msisdn-", which the subscriber database holds; NULL for other identifiers */
static const char *digits_of(const char *ue_id)
{
    const char *digits = !strncmp(ue_id, "imsi-", 5) ? ue_id + 5 : !strncmp(ue_id, "msisdn-", 7) ? ue_id + 7 : NULL;
    size_t i, len = digits ? strlen(digits) : 0;

    if (len < 5 || len > 15)
        return NULL;
    for (i = 0; i < len; i++)
        if (digits[i] < '0' || digits[i] > '9')
            return NULL;
    return digits;
}

static void failed(udr_identity_answer_t *answer, int status, const char *title, const char *cause)
{
    answer->status = status;
    answer->title = title;
    answer->cause = cause;
}

void udr_identity_data_query(const char *ue_id, udr_identity_answer_t *answer)
{
    ogs_msisdn_data_t db;
    cJSON *out = cJSON_CreateObject(), *entry_doc = NULL;
    entry_t *entry = NULL;
    const char *digits = digits_of(ue_id);
    char key[OGS_MAX_IMSI_BCD_LEN + 1], text[OGS_MAX_IMSI_BCD_LEN + 16];
    bool by_supi = is_supi(ue_id), found = false, in_db = false, any_af = false;
    char db_supi[OGS_MAX_IMSI_BCD_LEN + 8] = "";
    const char *list_name = by_supi ? "gpsiList" : "supiList";
    int i;

    ogs_assert(out);
    memset(answer, 0, sizeof(*answer));
    memset(&db, 0, sizeof(db));

    /* The subscriber database holds the IMSI and the MSISDNs of a subscriber */
    if (digits) {
        ogs_cpystrn(key, digits, sizeof(key));
        if (ogs_dbi_msisdn_data(key, &db) == OGS_OK) {
            in_db = found = true;
            if (by_supi) {
                for (i = 0; i < db.num_of_msisdn; i++) {
                    ogs_snprintf(text, sizeof(text), "msisdn-%s", db.msisdn[i].bcd);
                    add_unique(out, "gpsiList", text);
                }
            } else {
                ogs_snprintf(db_supi, sizeof(db_supi), "imsi-%s", db.imsi.bcd);
                add_unique(out, "supiList", db_supi);
            }
        }
    }

    ogs_list_for_each(&identity_list, entry) {
        const char *supi = string_of(entry->doc, "supi");
        cJSON *gpsis = member(entry->doc, "gpsiList"), *allowed = member(entry->doc, "allowedAfIds");
        bool match;

        if (by_supi)
            match = supi && !strcmp(supi, ue_id);
        else
            match = (supi && *db_supi && !strcmp(supi, db_supi)) || array_has(gpsis, ue_id) ||
                map_has_value(member(entry->doc, "afIdGpsis"), ue_id);
        if (!match)
            continue;
        found = true;
        if (by_supi) {
            add_all(out, "gpsiList", gpsis);
            add_map(out, "afIdGpsis", member(entry->doc, "afIdGpsis"));
            add_map(out, "applicationPortIds", member(entry->doc, "applicationPortIds"));
            add_map(out, "mtcProviderGpsis", member(entry->doc, "mtcProviderGpsis"));
        } else if (supi) {
            add_unique(out, "supiList", supi);
        }
        /* an entry without allowedAfIds lets any AF retrieve the identities */
        if (cJSON_IsArray(allowed) && cJSON_GetArraySize(allowed) > 0) {
            add_all(out, "allowedAfIds", allowed);
        } else {
            any_af = true;
        }
    }
    /* the subscriber of the database that no entry names has no restriction either */
    if (!by_supi && in_db) {
        bool named = false;

        ogs_list_for_each(&identity_list, entry)
            if (string_of(entry->doc, "supi") && !strcmp(string_of(entry->doc, "supi"), db_supi))
                named = true;
        if (!named)
            any_af = true;
    }
    if (any_af)
        cJSON_DeleteItemFromObject(out, "allowedAfIds");

    entry_doc = member(out, list_name);
    if (!found) {
        failed(answer, OGS_SBI_HTTP_STATUS_NOT_FOUND, "User not found", "USER_NOT_FOUND");
    } else if (!cJSON_IsArray(entry_doc) || cJSON_GetArraySize(entry_doc) == 0) {
        failed(answer, OGS_SBI_HTTP_STATUS_NOT_FOUND, "Identity data not found", "DATA_NOT_FOUND");
    } else {
        answer->identity_data = OpenAPI_identity_data_parseFromJSON(out);
        if (answer->identity_data)
            answer->status = OGS_SBI_HTTP_STATUS_OK;
        else
            failed(answer, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, "Identity data not valid", NULL);
    }
    cJSON_Delete(out);
}

void udr_group_identifiers_query(const char *ext_group_id, const char *int_group_id, bool ue_id_ind,
        udr_identity_answer_t *answer)
{
    entry_t *entry = NULL;
    cJSON *out = NULL;

    memset(answer, 0, sizeof(*answer));
    ogs_list_for_each(&group_list, entry) {
        const char *ext = string_of(entry->doc, "extGroupId"), *inter = string_of(entry->doc, "intGroupId");

        if ((!ext_group_id || (ext && !strcmp(ext, ext_group_id))) && (!int_group_id || (inter && !strcmp(inter, int_group_id))))
            break;
    }
    if (!entry) {
        failed(answer, OGS_SBI_HTTP_STATUS_NOT_FOUND, "Group not found", "GROUP_IDENTIFIER_NOT_FOUND");
        return;
    }
    out = cJSON_Duplicate(entry->doc, 1);
    ogs_assert(out);
    /* the identifiers of the members are in the answer when they are required */
    if (!ue_id_ind)
        cJSON_DeleteItemFromObject(out, "ueIdList");
    answer->group_identifiers = OpenAPI_group_identifiers_parseFromJSON(out);
    cJSON_Delete(out);
    if (answer->group_identifiers)
        answer->status = OGS_SBI_HTTP_STATUS_OK;
    else
        failed(answer, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, "Group identifiers not valid", NULL);
}

void udr_identity_answer_clear(udr_identity_answer_t *answer)
{
    if (answer->identity_data)
        OpenAPI_identity_data_free(answer->identity_data);
    if (answer->group_identifiers)
        OpenAPI_group_identifiers_free(answer->group_identifiers);
    memset(answer, 0, sizeof(*answer));
}

/* ---------------------------------------------------------------- the configuration */

static bool strings_ok(const cJSON *item, bool is_map)
{
    cJSON *child = NULL;

    if (!item)
        return true;
    if (!(is_map ? cJSON_IsObject(item) : cJSON_IsArray(item)))
        return false;
    cJSON_ArrayForEach(child, (cJSON *)item)
        if (!cJSON_IsString(child) || !child->valuestring[0])
            return false;
    return true;
}

static bool identity_ok(const cJSON *doc)
{
    const char *supi = string_of(doc, "supi");

    return supi && *supi && strings_ok(member(doc, "gpsiList"), false) && strings_ok(member(doc, "allowedAfIds"), false) &&
        strings_ok(member(doc, "afIdGpsis"), true) && strings_ok(member(doc, "applicationPortIds"), true) &&
        strings_ok(member(doc, "mtcProviderGpsis"), true);
}

static bool group_ok(const cJSON *doc)
{
    OpenAPI_group_identifiers_t *data = NULL;
    OpenAPI_lnode_t *node = NULL;
    bool ok;

    if (!string_of(doc, "extGroupId") && !string_of(doc, "intGroupId"))
        return false;
    data = OpenAPI_group_identifiers_parseFromJSON((cJSON *)doc);
    ok = data != NULL;
    if (data && data->ue_id_list)
        OpenAPI_list_for_each(data->ue_id_list, node) {
            OpenAPI_ue_id_t *ue = node->data;

            if (!ue || !ue->supi)
                ok = false;
        }
    if (data)
        OpenAPI_group_identifiers_free(data);
    return ok;
}

static bool add_entry(ogs_list_t *list, const char *json, bool (*check)(const cJSON *))
{
    cJSON *doc = cJSON_Parse(json);
    entry_t *entry = NULL;

    if (!doc || !cJSON_IsObject(doc) || !check(doc)) {
        if (doc)
            cJSON_Delete(doc);
        return false;
    }
    entry = ogs_calloc(1, sizeof(*entry));
    ogs_assert(entry);
    entry->doc = doc;
    ogs_list_add(list, entry);
    return true;
}

bool udr_identity_add(const char *json)
{
    return add_entry(&identity_list, json, identity_ok);
}

bool udr_group_identifiers_add(const char *json)
{
    return add_entry(&group_list, json, group_ok);
}

void udr_identity_clear(void)
{
    entry_t *entry = NULL, *next = NULL;

    ogs_list_for_each_safe(&identity_list, next, entry) {
        ogs_list_remove(&identity_list, entry);
        cJSON_Delete(entry->doc);
        ogs_free(entry);
    }
    ogs_list_for_each_safe(&group_list, next, entry) {
        ogs_list_remove(&group_list, entry);
        cJSON_Delete(entry->doc);
        ogs_free(entry);
    }
}

static int parse_list(ogs_yaml_iter_t *parent, const char *section, bool (*add)(const char *))
{
    ogs_yaml_iter_t list_iter;

    ogs_yaml_iter_recurse(parent, &list_iter);
    while (ogs_yaml_iter_next(&list_iter)) {
        cJSON *json = udr_yaml_to_json(&list_iter, NULL);
        char *text = json ? cJSON_PrintUnformatted(json) : NULL;
        bool ok = text && add(text);

        if (text)
            cJSON_free(text);
        if (json)
            cJSON_Delete(json);
        if (!ok) {
            ogs_error("an `udr.%s` entry is not valid; see configs/open5gs/udr.yaml.in", section);
            return OGS_ERROR;
        }
    }
    return OGS_OK;
}

int udr_identity_parse_config(ogs_yaml_iter_t *parent)
{
    return parse_list(parent, "identityData", udr_identity_add);
}

int udr_group_identifiers_parse_config(ogs_yaml_iter_t *parent)
{
    return parse_list(parent, "groupIdentifiers", udr_group_identifiers_add);
}

/* ---------------------------------------------------------------- the SBI */

static bool send_answer(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, udr_identity_answer_t *answer)
{
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;
    bool ok = answer->status == OGS_SBI_HTTP_STATUS_OK;

    if (ok) {
        memset(&sendmsg, 0, sizeof(sendmsg));
        sendmsg.IdentityData = answer->identity_data;
        sendmsg.GroupIdentifiers = answer->group_identifiers;
        response = ogs_sbi_build_response(&sendmsg, answer->status);
        ogs_assert(response);
        ogs_assert(true == ogs_sbi_server_send_response(stream, response));
    } else {
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, answer->status, recvmsg, answer->title, recvmsg->h.uri, answer->cause));
    }
    udr_identity_answer_clear(answer);
    return ok;
}

bool udr_nudr_dr_handle_identity_data(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    udr_identity_answer_t answer;

    ogs_assert(stream);
    ogs_assert(recvmsg);
    if (strcmp(recvmsg->h.method, OGS_SBI_HTTP_METHOD_GET) != 0) {
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, recvmsg,
                "Invalid HTTP method", recvmsg->h.method, NULL));
        return false;
    }
    if (!recvmsg->h.resource.component[1]) {
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg, "No ueId", recvmsg->h.uri, NULL));
        return false;
    }
    udr_identity_data_query(recvmsg->h.resource.component[1], &answer);
    return send_answer(stream, recvmsg, &answer);
}

bool udr_nudr_dr_handle_group_identifiers(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    udr_identity_answer_t answer;

    ogs_assert(stream);
    ogs_assert(recvmsg);
    if (strcmp(recvmsg->h.method, OGS_SBI_HTTP_METHOD_GET) != 0) {
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, recvmsg,
                "Invalid HTTP method", recvmsg->h.method, NULL));
        return false;
    }
    /* Either the ext-group-id or the int-group-id shall be present in the request. */
    if (!recvmsg->param.ext_group_id && !recvmsg->param.int_group_id) {
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg, "No group identifier",
                recvmsg->h.uri, "MANDATORY_QUERY_PARAM_MISSING"));
        return false;
    }
    udr_group_identifiers_query(recvmsg->param.ext_group_id, recvmsg->param.int_group_id,
            recvmsg->param.ue_id_ind && !strcmp(recvmsg->param.ue_id_ind, "true"), &answer);
    return send_answer(stream, recvmsg, &answer);
}
