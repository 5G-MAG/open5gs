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
#include <strings.h>
#include "context.h"
#include "mbs-session-policy.h"

/* A copy of a model object through its JSON form, which every generated model supports */
#define DUP(name, src) ({ \
    cJSON *json_ = (src) ? OpenAPI_##name##_convertToJSON((OpenAPI_##name##_t *)(src)) : NULL; \
    OpenAPI_##name##_t *copy_ = json_ ? OpenAPI_##name##_parseFromJSON(json_) : NULL; \
    if (json_) cJSON_Delete(json_); \
    copy_; })

typedef struct entry_s {
    ogs_lnode_t node;
    OpenAPI_mbs_sess_pol_data_id_t *id;
    OpenAPI_mbs_sess_pol_ctrl_data_t *data;
} entry_t;

static OGS_LIST(entry_list);

static void entry_free(entry_t *entry)
{
    if (entry->id) OpenAPI_mbs_sess_pol_data_id_free(entry->id);
    if (entry->data) OpenAPI_mbs_sess_pol_ctrl_data_free(entry->data);
    ogs_free(entry);
}

void udr_mbs_sess_pol_init(void)
{
    ogs_list_init(&entry_list);
}

void udr_mbs_sess_pol_final(void)
{
    entry_t *entry, *next;

    ogs_list_for_each_safe(&entry_list, next, entry) {
        ogs_list_remove(&entry_list, entry);
        entry_free(entry);
    }
}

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

/* The identifier names the MBS session by its source specific multicast address or the AF application by its identifier.
 * Basis: 3GPP TS 29.519 V19.9.0, clause 5.4.2.32. */
static bool id_ok(const OpenAPI_mbs_sess_pol_data_id_t *id)
{
    bool ssm;

    if (!id) return false;
    ssm = id->mbs_session_id && id->mbs_session_id->ssm && id->mbs_session_id->ssm->dest_ip_addr &&
        (id->mbs_session_id->ssm->dest_ip_addr->ipv4_addr || id->mbs_session_id->ssm->dest_ip_addr->ipv6_addr);
    return (ssm && !id->af_app_id) || (!ssm && !id->mbs_session_id && id->af_app_id && id->af_app_id[0]);
}

static bool id_equal(const OpenAPI_mbs_sess_pol_data_id_t *a, const OpenAPI_mbs_sess_pol_data_id_t *b)
{
    if (a->af_app_id || b->af_app_id)
        return a->af_app_id && b->af_app_id && !strcmp(a->af_app_id, b->af_app_id);
    return ip_addr_equal(a->mbs_session_id->ssm->source_ip_addr, b->mbs_session_id->ssm->source_ip_addr) &&
        ip_addr_equal(a->mbs_session_id->ssm->dest_ip_addr, b->mbs_session_id->ssm->dest_ip_addr);
}

static bool parse_rate(const char *value)
{
    return value && strchr(value, ' ') && ogs_sbi_bitrate_from_string((char *)value) > 0;
}

/* udr.mbsSessionPolicy: a list of entries, each one for an MBS session (ssmSource with ssmDestination) or for an AF
 * application (afAppId), with 5qis, maxMbsArpLevel, maxMbsSessionAmbr and maxGbr as in the MbsSessPolCtrlData */
int udr_mbs_sess_pol_parse_config(ogs_yaml_iter_t *parent)
{
    ogs_yaml_iter_t list_iter;

    ogs_yaml_iter_recurse(parent, &list_iter);
    while (ogs_yaml_iter_next(&list_iter)) {
        ogs_yaml_iter_t iter;
        cJSON *id_json = cJSON_CreateObject(), *data_json = cJSON_CreateObject(), *ssm = NULL;
        const char *source = NULL, *destination = NULL, *af_app_id = NULL;
        entry_t *entry;
        int rv = OGS_OK;

        ogs_assert(id_json);
        ogs_assert(data_json);
        ogs_yaml_iter_recurse(&list_iter, &iter);
        while (rv == OGS_OK && ogs_yaml_iter_next(&iter)) {
            const char *key = ogs_yaml_iter_key(&iter);
            /* the value of a list (5qis) is read by its own iterator; every other key has a scalar */
            const char *value = (key && strcmp(key, "5qis")) ? ogs_yaml_iter_value(&iter) : NULL;

            ogs_assert(key);
            if (!strcmp(key, "ssmSource")) source = value;
            else if (!strcmp(key, "ssmDestination")) destination = value;
            else if (!strcmp(key, "afAppId")) af_app_id = value;
            else if (!strcmp(key, "5qis")) {
                cJSON *array = cJSON_AddArrayToObject(data_json, "5qis");
                ogs_yaml_iter_t qi_iter;

                ogs_assert(array);
                ogs_yaml_iter_recurse(&iter, &qi_iter);
                while (ogs_yaml_iter_next(&qi_iter)) {
                    const char *qi = ogs_yaml_iter_value(&qi_iter);
                    int v = qi ? atoi(qi) : -1;

                    if (v < 0 || v > 255) {
                        ogs_error("`udr.mbsSessionPolicy.5qis` [%s] is not a 5QI", qi ? qi : "");
                        rv = OGS_ERROR;
                        break;
                    }
                    cJSON_AddItemToArray(array, cJSON_CreateNumber(v));
                }
            } else if (!strcmp(key, "maxMbsArpLevel")) {
                int level = value ? atoi(value) : 0;

                if (level < 1 || level > 15) {
                    ogs_error("`udr.mbsSessionPolicy.maxMbsArpLevel` [%s] is not 1 to 15", value ? value : "");
                    rv = OGS_ERROR;
                } else
                    cJSON_AddNumberToObject(data_json, "maxMbsArpLevel", level);
            } else if (!strcmp(key, "maxMbsSessionAmbr") || !strcmp(key, "maxGbr")) {
                if (!parse_rate(value)) {
                    ogs_error("`udr.mbsSessionPolicy.%s` [%s] is not a bit rate with its unit, for example 10 Mbps", key,
                            value ? value : "");
                    rv = OGS_ERROR;
                } else
                    cJSON_AddStringToObject(data_json, key, value);
            } else {
                ogs_error("unknown key `udr.mbsSessionPolicy.%s`", key);
                rv = OGS_ERROR;
            }
        }

        if (rv == OGS_OK) {
            if (source && destination && !af_app_id) {
                /* a source specific multicast address is the source with the destination (TS 29.571 V19.7.0, Ssm) */
                ssm = cJSON_AddObjectToObject(cJSON_AddObjectToObject(id_json, "mbsSessionId"), "ssm");
                ogs_assert(ssm);
                cJSON_AddStringToObject(cJSON_AddObjectToObject(ssm, "sourceIpAddr"),
                        strchr(source, ':') ? "ipv6Addr" : "ipv4Addr", source);
                cJSON_AddStringToObject(cJSON_AddObjectToObject(ssm, "destIpAddr"),
                        strchr(destination, ':') ? "ipv6Addr" : "ipv4Addr", destination);
            } else if (af_app_id && !destination && !source) {
                cJSON_AddStringToObject(id_json, "afAppId", af_app_id);
            } else {
                ogs_error("an `udr.mbsSessionPolicy` entry names its MBS session by `ssmSource` with `ssmDestination` or its "
                        "AF application by `afAppId`, one of them");
                rv = OGS_ERROR;
            }
        }

        entry = rv == OGS_OK ? ogs_calloc(1, sizeof(*entry)) : NULL;
        if (entry) {
            entry->id = OpenAPI_mbs_sess_pol_data_id_parseFromJSON(id_json);
            entry->data = OpenAPI_mbs_sess_pol_ctrl_data_parseFromJSON(data_json);
            if (!id_ok(entry->id) || !entry->data) {
                ogs_error("an `udr.mbsSessionPolicy` entry is not an MbsSessPolDataId with its MbsSessPolCtrlData");
                entry_free(entry);
                entry = NULL;
                rv = OGS_ERROR;
            }
        }
        cJSON_Delete(id_json);
        cJSON_Delete(data_json);
        if (!entry) return OGS_ERROR;
        ogs_list_add(&entry_list, entry);
    }
    return OGS_OK;
}

static void fail(udr_mbs_answer_t *answer, int status, const char *title, const char *cause)
{
    answer->status = status;
    answer->title = title;
    answer->cause = cause;
}

void udr_mbs_sess_pol_get(const char *pol_session_id, const char *supp_feat, udr_mbs_answer_t *answer)
{
    OpenAPI_mbs_sess_pol_data_id_t *id = NULL;
    entry_t *entry;
    cJSON *json;

    ogs_assert(answer);
    memset(answer, 0, sizeof(*answer));

    json = pol_session_id ? cJSON_Parse(pol_session_id) : NULL;
    if (json) {
        id = OpenAPI_mbs_sess_pol_data_id_parseFromJSON(json);
        cJSON_Delete(json);
    }
    if (!id_ok(id)) {
        if (id) OpenAPI_mbs_sess_pol_data_id_free(id);
        fail(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "Invalid polSessionId", "MANDATORY_IE_INCORRECT");
        return;
    }

    ogs_list_for_each(&entry_list, entry) {
        if (!id_equal(entry->id, id)) continue;

        answer->status = OGS_SBI_HTTP_STATUS_OK;
        answer->data = DUP(mbs_sess_pol_ctrl_data, entry->data);
        ogs_assert(answer->data);
        if (answer->data->supp_feat) {
            ogs_free(answer->data->supp_feat);
            answer->data->supp_feat = NULL;
        }
        if (supp_feat) {
            /* the features that both sides support, none beyond the base data */
            uint64_t negotiated = ogs_uint64_from_string_hexadecimal((char *)supp_feat) & UDR_MBS_FEATURES_SUPPORTED;

            answer->data->supp_feat = negotiated ? ogs_uint64_to_string(negotiated) : ogs_strdup("0");
            ogs_assert(answer->data->supp_feat);
        }
        OpenAPI_mbs_sess_pol_data_id_free(id);
        return;
    }
    OpenAPI_mbs_sess_pol_data_id_free(id);
    fail(answer, OGS_SBI_HTTP_STATUS_NOT_FOUND, "No MBS Session Policy Control Data", NULL);
}

void udr_mbs_answer_clear(udr_mbs_answer_t *answer)
{
    if (answer->data) OpenAPI_mbs_sess_pol_ctrl_data_free(answer->data);
    memset(answer, 0, sizeof(*answer));
}
