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

#include <ctype.h>
#include "context.h"
#include "iptv-config.h"

/* A copy of a model object through its JSON form, which every generated model supports */
#define DUP(name, src) ({ \
    cJSON *json_ = (src) ? OpenAPI_##name##_convertToJSON((OpenAPI_##name##_t *)(src)) : NULL; \
    OpenAPI_##name##_t *copy_ = json_ ? OpenAPI_##name##_parseFromJSON(json_) : NULL; \
    if (json_) cJSON_Delete(json_); \
    copy_; })

typedef struct entry_s {
    ogs_lnode_t node;
    char *id;
    OpenAPI_iptv_config_data_t *data;
} entry_t;

static OGS_LIST(entry_list);

static void entry_free(entry_t *entry)
{
    if (entry->id) ogs_free(entry->id);
    if (entry->data) OpenAPI_iptv_config_data_free(entry->data);
    ogs_free(entry);
}

void udr_iptv_config_init(void)
{
    ogs_list_init(&entry_list);
}

void udr_iptv_config_final(void)
{
    entry_t *entry, *next;

    ogs_list_for_each_safe(&entry_list, next, entry) {
        ogs_list_remove(&entry_list, entry);
        entry_free(entry);
    }
}

static void fail(udr_iptv_answer_t *answer, int status, const char *title, const char *cause)
{
    answer->status = status;
    answer->title = title;
    answer->cause = cause;
}

static entry_t *entry_find(const char *id)
{
    entry_t *entry;

    ogs_list_for_each(&entry_list, entry)
        if (!strcmp(entry->id, id))
            return entry;
    return NULL;
}

/* Why: the identifier is a path segment of the resource, so it keeps to the naming convention of the path segments: lower case
 * letters and digits, words separated by single hyphens.
 * Basis: 3GPP TS 29.519 V19.9.0, clause 6.2.12.2. */
static bool id_ok(const char *id)
{
    const char *p;
    bool word = false;

    if (!id || !id[0])
        return false;
    for (p = id; *p; p++) {
        if (islower((unsigned char)*p) || isdigit((unsigned char)*p)) {
            word = true;
        } else if (*p == '-' && word && p[1]) {
            word = false;
        } else {
            return false;
        }
    }
    return word;
}

/* Why: an IPTV configuration is for a user or for a group, never both, and has multicast address access control to give.
 * Basis: 3GPP TS 29.519 V19.9.0, clause 6.4.2.9. */
static bool data_ok(const OpenAPI_iptv_config_data_t *data, udr_iptv_answer_t *answer)
{
    OpenAPI_lnode_t *node;

    if (!data->af_app_id || !data->af_app_id[0] ||
            (!data->supi && !data->inter_group_id) || !data->multi_acc_ctrls) {
        fail(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "Incomplete IPTV configuration", "MANDATORY_IE_MISSING");
        return false;
    }
    if ((data->supi && data->inter_group_id) || data->multi_acc_ctrls->count < 1) {
        fail(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "Invalid IPTV configuration", "MANDATORY_IE_INCORRECT");
        return false;
    }
    OpenAPI_list_for_each(data->multi_acc_ctrls, node) {
        OpenAPI_map_t *pair = node->data;

        if (!pair || !pair->key || !pair->value) {
            fail(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "Invalid IPTV configuration", "MANDATORY_IE_INCORRECT");
            return false;
        }
    }
    return true;
}

/* The data as the consumer gets it: what the UDR holds, with the features that both sides support when the consumer offered some */
static OpenAPI_iptv_config_data_t *answer_data(const OpenAPI_iptv_config_data_t *data, const char *supp_feat)
{
    OpenAPI_iptv_config_data_t *copy = DUP(iptv_config_data, data);

    ogs_assert(copy);
    if (copy->supp_feat) {
        ogs_free(copy->supp_feat);
        copy->supp_feat = NULL;
    }
    if (supp_feat) {
        uint64_t negotiated = ogs_uint64_from_string_hexadecimal((char *)supp_feat) & UDR_IPTV_FEATURES_SUPPORTED;

        copy->supp_feat = negotiated ? ogs_uint64_to_string(negotiated) : ogs_strdup("0");
        ogs_assert(copy->supp_feat);
    }
    return copy;
}

/* What the UDR holds of the data: neither the URI of the resource, which only a GET answers, nor the identifiers of the
 * temporary data, nor the features of the consumer */
static OpenAPI_iptv_config_data_t *held_data(const OpenAPI_iptv_config_data_t *data)
{
    OpenAPI_iptv_config_data_t *copy = DUP(iptv_config_data, data);

    ogs_assert(copy);
    if (copy->supp_feat) { ogs_free(copy->supp_feat); copy->supp_feat = NULL; }
    if (copy->res_uri) { ogs_free(copy->res_uri); copy->res_uri = NULL; }
    if (copy->reset_ids) {
        OpenAPI_lnode_t *node;

        OpenAPI_list_for_each(copy->reset_ids, node)
            ogs_free(node->data);
        OpenAPI_list_free(copy->reset_ids);
        copy->reset_ids = NULL;
    }
    return copy;
}

void udr_iptv_config_put(const char *id, const OpenAPI_iptv_config_data_t *data, udr_iptv_answer_t *answer)
{
    entry_t *entry;

    ogs_assert(answer);
    memset(answer, 0, sizeof(*answer));
    ogs_assert(data);

    if (!id_ok(id)) {
        fail(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "Invalid configurationId", NULL);
        return;
    }
    if (!data_ok(data, answer))
        return;

    entry = entry_find(id);
    if (entry) {
        answer->before = entry->data;
    } else {
        entry = ogs_calloc(1, sizeof(*entry));
        ogs_assert(entry);
        entry->id = ogs_strdup(id);
        ogs_assert(entry->id);
        ogs_list_add(&entry_list, entry);
        answer->created = true;
    }
    entry->data = held_data(data);
    answer->status = answer->created ? OGS_SBI_HTTP_STATUS_CREATED : OGS_SBI_HTTP_STATUS_OK;
    answer->data = answer_data(entry->data, data->supp_feat);
}

void udr_iptv_config_patch(const char *id, const OpenAPI_iptv_config_data_patch_t *patch, udr_iptv_answer_t *answer)
{
    entry_t *entry;
    OpenAPI_list_t *merged;
    OpenAPI_lnode_t *node, *pnode;

    ogs_assert(answer);
    memset(answer, 0, sizeof(*answer));
    ogs_assert(patch);

    if (!id_ok(id)) {
        fail(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "Invalid configurationId", NULL);
        return;
    }
    entry = entry_find(id);
    if (!entry) {
        fail(answer, OGS_SBI_HTTP_STATUS_NOT_FOUND, "No IPTV configuration", NULL);
        return;
    }

    /* Why: a key of the patch with a value puts the entry, a key with null removes it, the other entries stay, and the map
     * keeps one entry at least.
     * Basis: 3GPP TS 29.522 V19.7.0, clause 5.9.2.3.4. */
    merged = OpenAPI_list_create();
    OpenAPI_list_for_each(entry->data->multi_acc_ctrls, node) {
        OpenAPI_map_t *pair = node->data;
        bool named = false;

        if (patch->multi_acc_ctrls)
            OpenAPI_list_for_each(patch->multi_acc_ctrls, pnode) {
                OpenAPI_map_t *p = pnode->data;

                if (p && p->key && !strcmp(p->key, pair->key))
                    named = true;
            }
        if (!named)
            OpenAPI_list_add(merged, OpenAPI_map_create(ogs_strdup(pair->key),
                        OpenAPI_multicast_access_control_copy(NULL, pair->value)));
    }
    if (patch->multi_acc_ctrls)
        OpenAPI_list_for_each(patch->multi_acc_ctrls, pnode) {
            OpenAPI_map_t *p = pnode->data;

            if (p && p->key && p->value)
                OpenAPI_list_add(merged, OpenAPI_map_create(ogs_strdup(p->key),
                            OpenAPI_multicast_access_control_copy(NULL, p->value)));
        }

    if (merged->count < 1) {
        OpenAPI_list_for_each(merged, node) {
            OpenAPI_map_t *pair = node->data;

            ogs_free(pair->key);
            OpenAPI_multicast_access_control_free(pair->value);
            OpenAPI_map_free(pair);
        }
        OpenAPI_list_free(merged);
        fail(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "The IPTV configuration would have no multicast address access control",
                "MANDATORY_IE_INCORRECT");
        return;
    }
    OpenAPI_list_for_each(entry->data->multi_acc_ctrls, node) {
        OpenAPI_map_t *pair = node->data;

        ogs_free(pair->key);
        OpenAPI_multicast_access_control_free(pair->value);
        OpenAPI_map_free(pair);
    }
    OpenAPI_list_free(entry->data->multi_acc_ctrls);
    entry->data->multi_acc_ctrls = merged;

    answer->status = OGS_SBI_HTTP_STATUS_OK;
    answer->data = answer_data(entry->data, NULL);
}

void udr_iptv_config_delete(const char *id, udr_iptv_answer_t *answer)
{
    entry_t *entry;

    ogs_assert(answer);
    memset(answer, 0, sizeof(*answer));

    entry = id_ok(id) ? entry_find(id) : NULL;
    if (!entry) {
        fail(answer, OGS_SBI_HTTP_STATUS_NOT_FOUND, "No IPTV configuration", NULL);
        return;
    }
    ogs_list_remove(&entry_list, entry);
    answer->before = entry->data;
    entry->data = NULL;
    entry_free(entry);
    answer->status = OGS_SBI_HTTP_STATUS_NO_CONTENT;
}

/* The values of a comma separated query parameter; NULL for a parameter that is not there, and an empty list for one that has
 * no value (which the caller refuses) */
static OpenAPI_list_t *split_values(const char *text)
{
    OpenAPI_list_t *list;
    char *copy, *token, *saveptr = NULL;

    if (!text)
        return NULL;
    list = OpenAPI_list_create();
    copy = ogs_strdup(text);
    ogs_assert(copy);
    for (token = ogs_strtok_r(copy, ",", &saveptr); token; token = ogs_strtok_r(NULL, ",", &saveptr))
        if (token[0])
            OpenAPI_list_add(list, ogs_strdup(token));
    ogs_free(copy);
    return list;
}

static void values_free(OpenAPI_list_t *list)
{
    OpenAPI_lnode_t *node;

    if (!list)
        return;
    OpenAPI_list_for_each(list, node)
        ogs_free(node->data);
    OpenAPI_list_free(list);
}

static bool values_have(const OpenAPI_list_t *list, const char *value)
{
    OpenAPI_lnode_t *node;

    OpenAPI_list_for_each(list, node)
        if (value && !strcmp(node->data, value))
            return true;
    return false;
}

static bool snssais_have(const OpenAPI_list_t *list, const OpenAPI_snssai_t *snssai)
{
    OpenAPI_lnode_t *node;

    if (!snssai)
        return false;
    OpenAPI_list_for_each(list, node) {
        OpenAPI_snssai_t *wanted = node->data;

        if (wanted->sst == snssai->sst &&
                ((!wanted->sd && !snssai->sd) || (wanted->sd && snssai->sd && !strcasecmp(wanted->sd, snssai->sd))))
            return true;
    }
    return false;
}

static OpenAPI_list_t *parse_snssais(const char *text)
{
    cJSON *json, *item;
    OpenAPI_list_t *list;

    json = cJSON_Parse(text);
    if (!json || !cJSON_IsArray(json) || cJSON_GetArraySize(json) < 1) {
        if (json) cJSON_Delete(json);
        return NULL;
    }
    list = OpenAPI_list_create();
    cJSON_ArrayForEach(item, json) {
        OpenAPI_snssai_t *snssai = cJSON_IsObject(item) ? OpenAPI_snssai_parseFromJSON(item) : NULL;
        OpenAPI_lnode_t *node;

        if (!snssai) {
            OpenAPI_list_for_each(list, node)
                OpenAPI_snssai_free(node->data);
            OpenAPI_list_free(list);
            cJSON_Delete(json);
            return NULL;
        }
        OpenAPI_list_add(list, snssai);
    }
    cJSON_Delete(json);
    return list;
}

void udr_iptv_config_query(const udr_iptv_query_t *query, udr_iptv_answer_t *answer)
{
    OpenAPI_list_t *config_ids, *dnns, *snssais = NULL, *supis, *group_ids;
    entry_t *entry;
    OpenAPI_lnode_t *node;
    bool bad;

    ogs_assert(query);
    ogs_assert(answer);
    memset(answer, 0, sizeof(*answer));

    /* Why: a query has at least one of its parameters.
     * Basis: 3GPP TS 29.519 V19.9.0, clause 6.2.11.3.1. */
    if (!query->config_ids && !query->dnns && !query->snssais && !query->supis && !query->inter_group_ids) {
        fail(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "No query parameter", "MANDATORY_QUERY_PARAM_MISSING");
        return;
    }
    config_ids = split_values(query->config_ids);
    dnns = split_values(query->dnns);
    supis = split_values(query->supis);
    group_ids = split_values(query->inter_group_ids);
    if (query->snssais)
        snssais = parse_snssais(query->snssais);
    bad = (config_ids && !config_ids->count) || (dnns && !dnns->count) || (supis && !supis->count) ||
        (group_ids && !group_ids->count) || (query->snssais && !snssais);
    if (bad) {
        fail(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "Invalid query parameter", NULL);
        goto done;
    }

    answer->status = OGS_SBI_HTTP_STATUS_OK;
    answer->list = OpenAPI_list_create();
    /* Why: the parameters of a query all have to match, each with one of its values; a resource that has no such attribute does
     * not match, so a query for SUPIs and groups at once finds nothing, a resource being for a user or for a group.
     * Basis: 3GPP TS 29.519 V19.9.0, clause 6.2.11.3.1. */
    ogs_list_for_each(&entry_list, entry) {
        OpenAPI_iptv_config_data_t *data;

        if ((config_ids && !values_have(config_ids, entry->id)) ||
                (dnns && !values_have(dnns, entry->data->dnn)) ||
                (snssais && !snssais_have(snssais, entry->data->snssai)) ||
                (supis && !values_have(supis, entry->data->supi)) ||
                (group_ids && !values_have(group_ids, entry->data->inter_group_id)))
            continue;
        data = answer_data(entry->data, NULL);
        if (query->res_uri_base) {
            data->res_uri = ogs_msprintf("%s/%s", query->res_uri_base, entry->id);
            ogs_assert(data->res_uri);
        }
        OpenAPI_list_add(answer->list, data);
    }

done:
    values_free(config_ids);
    values_free(dnns);
    values_free(supis);
    values_free(group_ids);
    if (snssais) {
        OpenAPI_list_for_each(snssais, node)
            OpenAPI_snssai_free(node->data);
        OpenAPI_list_free(snssais);
    }
}

void udr_iptv_answer_clear(udr_iptv_answer_t *answer)
{
    if (answer->data) OpenAPI_iptv_config_data_free(answer->data);
    if (answer->before) OpenAPI_iptv_config_data_free(answer->before);
    if (answer->list) {
        OpenAPI_lnode_t *node;

        OpenAPI_list_for_each(answer->list, node)
            OpenAPI_iptv_config_data_free(node->data);
        OpenAPI_list_free(answer->list);
    }
    memset(answer, 0, sizeof(*answer));
}
