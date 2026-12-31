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

#include "mbs-group.h"

/* ---------------------------------------------------------------- configuration */

static udm_mbs_group_config_t config_self = { "", "", UDM_MBS_GROUP_DEFAULT_SERVICE_ID, NULL, 0 };

udm_mbs_group_config_t *udm_mbs_group_config(void)
{
    return &config_self;
}

void udm_mbs_group_config_clear(udm_mbs_group_config_t *config)
{
    int i;

    for (i = 0; i < config->num_of_allowed_af; i++)
        ogs_free(config->allowed_af[i]);
    if (config->allowed_af) ogs_free(config->allowed_af);
    memset(config, 0, sizeof(*config));
    config->group_service_id = UDM_MBS_GROUP_DEFAULT_SERVICE_ID;
}

static bool all_digits(const char *s, size_t min, size_t max)
{
    size_t n = s ? strlen(s) : 0, i;

    if (n < min || n > max) return false;
    for (i = 0; i < n; i++)
        if (!isdigit((unsigned char)s[i])) return false;
    return true;
}

int udm_mbs_group_config_parse(ogs_yaml_iter_t *mbs_group_iter)
{
    udm_mbs_group_config_t *config = udm_mbs_group_config();
    ogs_yaml_iter_t iter;

    ogs_yaml_iter_recurse(mbs_group_iter, &iter);
    while (ogs_yaml_iter_next(&iter)) {
        const char *key = ogs_yaml_iter_key(&iter);

        ogs_assert(key);
        if (!strcmp(key, "plmn_id")) {
            ogs_yaml_iter_t plmn_iter;

            ogs_yaml_iter_recurse(&iter, &plmn_iter);
            while (ogs_yaml_iter_next(&plmn_iter)) {
                const char *plmn_key = ogs_yaml_iter_key(&plmn_iter);
                const char *v = ogs_yaml_iter_value(&plmn_iter);

                ogs_assert(plmn_key);
                if (!strcmp(plmn_key, "mcc") && all_digits(v, 3, 3)) {
                    ogs_cpystrn(config->mcc, v, sizeof(config->mcc));
                } else if (!strcmp(plmn_key, "mnc") && all_digits(v, 2, 3)) {
                    ogs_cpystrn(config->mnc, v, sizeof(config->mnc));
                } else {
                    ogs_error("udm.mbs_group.plmn_id: [%s] is not a valid mcc or mnc (3 digits, 2 or 3 digits)", plmn_key);
                    return OGS_ERROR;
                }
            }
        } else if (!strcmp(key, "group_service_id")) {
            const char *v = ogs_yaml_iter_value(&iter);

            if (!all_digits(v, 1, 10)) {
                ogs_error("udm.mbs_group.group_service_id [%s] is not a number", v ? v : "");
                return OGS_ERROR;
            }
            config->group_service_id = (uint32_t)strtoul(v, NULL, 10);
        } else if (!strcmp(key, "allowed_af")) {
            ogs_yaml_iter_t list_iter;

            ogs_yaml_iter_recurse(&iter, &list_iter);
            while (ogs_yaml_iter_next(&list_iter)) {
                const char *v = ogs_yaml_iter_value(&list_iter);

                if (!v || !*v) continue;
                config->allowed_af = ogs_realloc(config->allowed_af, (config->num_of_allowed_af + 1) * sizeof(char *));
                ogs_assert(config->allowed_af);
                config->allowed_af[config->num_of_allowed_af++] = ogs_strdup(v);
            }
        } else {
            ogs_warn("unknown key `%s`", key);
        }
    }
    if ((config->mcc[0] && !config->mnc[0]) || (!config->mcc[0] && config->mnc[0])) {
        ogs_error("udm.mbs_group.plmn_id needs both mcc and mnc");
        return OGS_ERROR;
    }
    return OGS_OK;
}

/* ---------------------------------------------------------------- answers and requests */

void udm_mbs_group_nudr_request_clear(udm_mbs_group_nudr_request_t *request)
{
    if (!request) return;
    if (request->content) ogs_free(request->content);
    memset(request, 0, sizeof(*request));
}

void udm_mbs_group_answer_clear(udm_mbs_group_answer_t *answer)
{
    if (!answer) return;
    if (answer->invalid_param) ogs_free(answer->invalid_param);
    if (answer->content) ogs_free(answer->content);
    memset(answer, 0, sizeof(*answer));
}

static void answer_error(udm_mbs_group_answer_t *answer, int status, const char *title, const char *cause)
{
    udm_mbs_group_answer_clear(answer);
    answer->status = status;
    answer->title = title;
    answer->cause = cause;
}

static void answer_status(udm_mbs_group_answer_t *answer, int status)
{
    udm_mbs_group_answer_clear(answer);
    answer->status = status;
}

/* ---------------------------------------------------------------- patterns */

/* ExtGroupId, pattern "^extgroupid-[^@]+@[^@]+$" (TS 29.571 clause 5.3.2) */
bool udm_mbs_group_ext_group_id_is_valid(const char *ext_group_id)
{
    const char *prefix = "extgroupid-", *at;

    if (!ext_group_id || strncmp(ext_group_id, prefix, strlen(prefix)) != 0) return false;
    at = strchr(ext_group_id + strlen(prefix), '@');
    if (!at || at == ext_group_id + strlen(prefix)) return false;
    if (!at[1] || strchr(at + 1, '@')) return false;
    return true;
}

static bool is_hex(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

/* GroupId, pattern "^[A-Fa-f0-9]{8}-[0-9]{3}-[0-9]{2,3}-([A-Fa-f0-9][A-Fa-f0-9]){1,10}$" (TS 29.571 clause 5.3.2) */
bool udm_mbs_group_internal_group_id_is_valid(const char *id)
{
    size_t i, n;

    if (!id || strlen(id) < 8 + 1 + 3 + 1 + 2 + 1 + 2) return false;
    for (i = 0; i < 8; i++) if (!is_hex(id[i])) return false;
    if (id[8] != '-') return false;
    for (i = 9; i < 12; i++) if (!isdigit((unsigned char)id[i])) return false;
    if (id[12] != '-') return false;
    for (n = 0, i = 13; isdigit((unsigned char)id[i]); i++) n++;
    if (n < 2 || n > 3 || id[i] != '-') return false;
    i++;
    for (n = 0; id[i + n]; n++) if (!is_hex(id[i + n])) return false;
    return n >= 2 && n <= 20 && n % 2 == 0;
}

/*
 * The Internal Group ID is composed of the Group Service Identifier (4 octets), the MCC, the MNC and a Local Group Id, which differs
 * from the one of any other Internal Group ID of the PLMN and service: a random one of 5 octets (the UDR refuses a duplicate).
 * Basis: 3GPP TS 23.003 V19.9.0, clause 19.9.
 */
char *udm_mbs_group_internal_group_id_new(const udm_mbs_group_config_t *config)
{
    uint8_t local[5];
    char hex[2 * sizeof(local) + 1];

    if (!config->mcc[0] || !config->mnc[0]) return NULL;
    ogs_random(local, sizeof(local));
    ogs_hex_to_ascii(local, sizeof(local), hex, sizeof(hex));
    return ogs_msprintf("%08x-%s-%s-%s", config->group_service_id, config->mcc, config->mnc, hex);
}

/*
 * The AF ID of a request is checked when there is one; without it the check is skipped. Which AFs may provision groups is the
 * local configuration of the UDM (assumption A-AF): none configured means the AF authorization is not required.
 * Basis: 3GPP TS 29.503 V19.7.0, clause 5.6.2.3.4.
 */
bool udm_mbs_group_af_is_allowed(const udm_mbs_group_config_t *config, const char *af_id)
{
    int i;

    if (!af_id) return true;
    if (config->num_of_allowed_af == 0) return true;
    for (i = 0; i < config->num_of_allowed_af; i++)
        if (strcmp(config->allowed_af[i], af_id) == 0) return true;
    return false;
}

static void answer_af_not_allowed(udm_mbs_group_answer_t *answer)
{
    answer_error(answer, OGS_SBI_HTTP_STATUS_FORBIDDEN, "The AF is not allowed to perform this operation", "AF_NOT_ALLOWED");
}

/* ---------------------------------------------------------------- the request */

static bool has_type(const char *content_type, const char *type)
{
    return content_type && strncmp(content_type, type, strlen(type)) == 0;
}

/*
 * The members of a MulticastMbsGroupMemb (TS 29.503 clause 6.5.6.2.23): a list of GPSIs; false, with the answer, when it is not one
 * (or is not present while it is mandatory).
 */
static bool check_members(cJSON *members, udm_mbs_group_answer_t *answer)
{
    cJSON *m;

    if (!cJSON_IsArray(members) || cJSON_GetArraySize(members) < 1) {
        answer_error(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "multicastGroupMemb has at least one GPSI", "MANDATORY_IE_INCORRECT");
        return false;
    }
    cJSON_ArrayForEach(m, members) {
        if (!cJSON_IsString(m) || !m->valuestring || !*m->valuestring) {
            answer_error(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "A member of multicastGroupMemb is not a GPSI", "MANDATORY_IE_INCORRECT");
            return false;
        }
    }
    return true;
}

/* internalGroupIdentifier is absent but in the exchanges on Nudr (clause 6.5.6.2.23) */
static bool check_no_internal_group_id(cJSON *item, udm_mbs_group_answer_t *answer)
{
    if (cJSON_GetObjectItemCaseSensitive(item, "internalGroupIdentifier")) {
        answer_error(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "internalGroupIdentifier is not part of the request", "OPTIONAL_IE_INCORRECT");
        return false;
    }
    return true;
}

static bool request_put(const udm_mbs_group_config_t *config, const char *content_type, const char *body,
        udm_mbs_group_nudr_request_t *nudr, udm_mbs_group_answer_t *answer)
{
    cJSON *item = body ? cJSON_Parse(body) : NULL, *members, *af, *out;
    char *internal_group_id;

    if (!has_type(content_type, "application/json")) {
        if (item) cJSON_Delete(item);
        answer_error(answer, OGS_SBI_HTTP_STATUS_UNSUPPORTED_MEDIA_TYPE, "The body of a PUT is application/json", NULL);
        return false;
    }
    if (!cJSON_IsObject(item)) {
        if (item) cJSON_Delete(item);
        answer_error(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "The body is not a MulticastMbsGroupMemb", "UNSPECIFIED_MSG_FAILURE");
        return false;
    }
    members = cJSON_GetObjectItemCaseSensitive(item, "multicastGroupMemb");
    af = cJSON_GetObjectItemCaseSensitive(item, "afInstanceId");
    if (!members) {
        cJSON_Delete(item);
        answer_error(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "multicastGroupMemb is mandatory", "MANDATORY_IE_MISSING");
        return false;
    }
    if (!check_members(members, answer) || !check_no_internal_group_id(item, answer)) {
        cJSON_Delete(item);
        return false;
    }
    if (af && (!cJSON_IsString(af) || !af->valuestring)) {
        cJSON_Delete(item);
        answer_error(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "afInstanceId is not a string", "OPTIONAL_IE_INCORRECT");
        return false;
    }
    if (!udm_mbs_group_af_is_allowed(config, af ? af->valuestring : NULL)) {
        cJSON_Delete(item);
        answer_af_not_allowed(answer);
        return false;
    }
    /*
     * A new multicast MBS group gets a unique Internal Group ID from the UDM, which includes it in the Nudr_DM_Create Request.
     * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.9.
     */
    internal_group_id = udm_mbs_group_internal_group_id_new(config);
    if (!internal_group_id) {
        cJSON_Delete(item);
        answer_error(answer, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR,
                "No PLMN is configured for the Internal Group IDs of the 5G MBS Groups", "SYSTEM_FAILURE");
        return false;
    }
    out = cJSON_CreateObject();
    ogs_assert(out);
    cJSON_AddItemToObject(out, "multicastGroupMemb", cJSON_Duplicate(members, 1));
    if (af) cJSON_AddStringToObject(out, "afInstanceId", af->valuestring);
    cJSON_AddStringToObject(out, "internalGroupIdentifier", internal_group_id);
    nudr->method = OGS_SBI_HTTP_METHOD_PUT;
    nudr->content_type = OGS_SBI_CONTENT_JSON_TYPE;
    nudr->content = cJSON_PrintUnformatted(out);
    cJSON_Delete(out);
    cJSON_Delete(item);
    ogs_free(internal_group_id);
    return true;
}

/*
 * The PATCH body is a JSON merge patch of a MulticastMbsGroupMemb (application/merge-patch+json): the member list replaces the
 * stored one, a string afInstanceId replaces the AF and null removes it. The UDR takes the same as JSON Patch instructions.
 */
static bool request_patch(const udm_mbs_group_config_t *config, const char *content_type, const char *body,
        udm_mbs_group_nudr_request_t *nudr, udm_mbs_group_answer_t *answer)
{
    cJSON *item = body ? cJSON_Parse(body) : NULL, *members, *af, *patch, *op;

    if (!has_type(content_type, "application/merge-patch+json")) {
        if (item) cJSON_Delete(item);
        answer_error(answer, OGS_SBI_HTTP_STATUS_UNSUPPORTED_MEDIA_TYPE, "The body of a PATCH is application/merge-patch+json", NULL);
        return false;
    }
    if (!cJSON_IsObject(item)) {
        if (item) cJSON_Delete(item);
        answer_error(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "The body is not a MulticastMbsGroupMemb", "UNSPECIFIED_MSG_FAILURE");
        return false;
    }
    members = cJSON_GetObjectItemCaseSensitive(item, "multicastGroupMemb");
    af = cJSON_GetObjectItemCaseSensitive(item, "afInstanceId");
    if (!members && !af) {
        cJSON_Delete(item);
        answer_error(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "The request modifies nothing", "MANDATORY_IE_MISSING");
        return false;
    }
    if ((members && !check_members(members, answer)) || !check_no_internal_group_id(item, answer)) {
        cJSON_Delete(item);
        return false;
    }
    if (af && !cJSON_IsNull(af) && (!cJSON_IsString(af) || !af->valuestring)) {
        cJSON_Delete(item);
        answer_error(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "afInstanceId is not a string", "OPTIONAL_IE_INCORRECT");
        return false;
    }
    if (!udm_mbs_group_af_is_allowed(config, af && cJSON_IsString(af) ? af->valuestring : NULL)) {
        cJSON_Delete(item);
        answer_af_not_allowed(answer);
        return false;
    }

    patch = cJSON_CreateArray();
    ogs_assert(patch);
    if (members) {
        op = cJSON_CreateObject();
        cJSON_AddStringToObject(op, "op", "replace");
        cJSON_AddStringToObject(op, "path", "/multicastGroupMemb");
        cJSON_AddItemToObject(op, "value", cJSON_Duplicate(members, 1));
        cJSON_AddItemToArray(patch, op);
    }
    if (af) {
        op = cJSON_CreateObject();
        if (cJSON_IsNull(af)) {
            cJSON_AddStringToObject(op, "op", "remove");
            cJSON_AddStringToObject(op, "path", "/afInstanceId");
        } else {
            cJSON_AddStringToObject(op, "op", "add");
            cJSON_AddStringToObject(op, "path", "/afInstanceId");
            cJSON_AddStringToObject(op, "value", af->valuestring);
        }
        cJSON_AddItemToArray(patch, op);
    }
    nudr->method = OGS_SBI_HTTP_METHOD_PATCH;
    nudr->content_type = OGS_SBI_CONTENT_PATCH_TYPE;
    nudr->content = cJSON_PrintUnformatted(patch);
    cJSON_Delete(patch);
    cJSON_Delete(item);
    return true;
}

bool udm_mbs_group_pp_request(const udm_mbs_group_config_t *config, const char *method, const char *ext_group_id,
        const char *content_type, const char *body, const char *af_id, udm_mbs_group_nudr_request_t *nudr,
        udm_mbs_group_answer_t *answer)
{
    ogs_assert(config && method && nudr && answer);
    memset(nudr, 0, sizeof(*nudr));
    memset(answer, 0, sizeof(*answer));

    if (!udm_mbs_group_ext_group_id_is_valid(ext_group_id)) {
        answer_error(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "extGroupId does not match its pattern", "MANDATORY_IE_INCORRECT");
        return false;
    }
    if (strcmp(method, OGS_SBI_HTTP_METHOD_PUT) == 0)
        return request_put(config, content_type, body, nudr, answer);
    if (strcmp(method, OGS_SBI_HTTP_METHOD_PATCH) == 0)
        return request_patch(config, content_type, body, nudr, answer);
    if (strcmp(method, OGS_SBI_HTTP_METHOD_DELETE) == 0) {
        if (!udm_mbs_group_af_is_allowed(config, af_id)) {
            answer_af_not_allowed(answer);
            return false;
        }
        nudr->method = OGS_SBI_HTTP_METHOD_DELETE;
        return true;
    }
    if (strcmp(method, OGS_SBI_HTTP_METHOD_GET) == 0) {
        nudr->method = OGS_SBI_HTTP_METHOD_GET;
        return true;
    }
    answer_error(answer, OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, "Invalid HTTP method", NULL);
    return false;
}

/* ---------------------------------------------------------------- the response */

/* The cause and the first JSON pointer of the invalidParams of a ProblemDetails of the UDR; both freed by the caller */
static void read_problem(const char *content, char **cause, char **invalid_param)
{
    cJSON *item = content ? cJSON_Parse(content) : NULL, *v, *list;

    *cause = NULL;
    *invalid_param = NULL;
    if (!item) return;
    v = cJSON_GetObjectItemCaseSensitive(item, "cause");
    if (cJSON_IsString(v) && v->valuestring) *cause = ogs_strdup(v->valuestring);
    list = cJSON_GetObjectItemCaseSensitive(item, "invalidParams");
    if (cJSON_IsArray(list) && cJSON_GetArraySize(list) > 0) {
        v = cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(list, 0), "param");
        if (cJSON_IsString(v) && v->valuestring) *invalid_param = ogs_strdup(v->valuestring);
    }
    cJSON_Delete(item);
}

/* The group as the UDM gives it: the members and the AF, not the Internal Group ID (present on Nudr only) */
static char *group_without_internal_group_id(const char *content)
{
    cJSON *item = content ? cJSON_Parse(content) : NULL;
    char *json;

    if (!cJSON_IsObject(item)) {
        if (item) cJSON_Delete(item);
        return NULL;
    }
    cJSON_DeleteItemFromObjectCaseSensitive(item, "internalGroupIdentifier");
    json = cJSON_PrintUnformatted(item);
    cJSON_Delete(item);
    return json;
}

void udm_mbs_group_pp_response(const char *method, int nudr_status, const char *nudr_content, udm_mbs_group_answer_t *answer)
{
    char *cause = NULL, *invalid_param = NULL;
    bool is_put = !strcmp(method, OGS_SBI_HTTP_METHOD_PUT);
    bool is_patch = !strcmp(method, OGS_SBI_HTTP_METHOD_PATCH);
    bool is_get = !strcmp(method, OGS_SBI_HTTP_METHOD_GET);
    int success = is_put ? OGS_SBI_HTTP_STATUS_CREATED : is_get ? OGS_SBI_HTTP_STATUS_OK : OGS_SBI_HTTP_STATUS_NO_CONTENT;

    ogs_assert(answer);
    memset(answer, 0, sizeof(*answer));

    if (nudr_status >= 400) read_problem(nudr_content, &cause, &invalid_param);

    if (nudr_status == success && is_get) {
        char *group = group_without_internal_group_id(nudr_content);

        if (group) {
            answer_status(answer, OGS_SBI_HTTP_STATUS_OK);
            answer->content = group;
        } else {
            answer_error(answer, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, "The UDR gave no 5G MBS Group", "SYSTEM_FAILURE");
        }
    } else if (nudr_status == success) {
        /* 201 Created of a PUT: upon success, an empty response shall be returned (clause 6.5.3.5.3.1) */
        answer_status(answer, success);
    } else if (nudr_status == OGS_SBI_HTTP_STATUS_NOT_FOUND) {
        answer_error(answer, OGS_SBI_HTTP_STATUS_NOT_FOUND, "The external group id does not exist", "GROUP_IDENTIFIER_NOT_FOUND");
    } else if (nudr_status == OGS_SBI_HTTP_STATUS_FORBIDDEN && is_put && cause &&
            !strcmp(cause, "INTERNAL_GROUP_ID_NOT_UNIQUE")) {
        /* the Internal Group ID that this UDM assigned is taken: a failure of the UDM, not a refusal of the request */
        answer_error(answer, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR,
                "The Internal Group ID assigned to the 5G MBS Group already exists", "SYSTEM_FAILURE");
    } else if (nudr_status == OGS_SBI_HTTP_STATUS_FORBIDDEN && is_put) {
        answer_error(answer, OGS_SBI_HTTP_STATUS_FORBIDDEN, "The 5G MBS Group cannot be created", "CREATION_NOT_ALLOWED");
    } else if (nudr_status == OGS_SBI_HTTP_STATUS_FORBIDDEN && is_patch) {
        answer_error(answer, OGS_SBI_HTTP_STATUS_FORBIDDEN, "The modification is not allowed", "MODIFICATION_NOT_ALLOWED");
        answer->invalid_param = invalid_param;
        invalid_param = NULL;
    } else {
        answer_error(answer, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, "The UDR cannot serve the request", "SYSTEM_FAILURE");
    }
    if (cause) ogs_free(cause);
    if (invalid_param) ogs_free(invalid_param);
}
