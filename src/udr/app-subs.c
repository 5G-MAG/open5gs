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
#include "app-subs.h"

/* A copy of a model object through its JSON form, which every generated model supports */
#define DUP(name, src) ({ \
    cJSON *json_ = (src) ? OpenAPI_##name##_convertToJSON((OpenAPI_##name##_t *)(src)) : NULL; \
    OpenAPI_##name##_t *copy_ = json_ ? OpenAPI_##name##_parseFromJSON(json_) : NULL; \
    if (json_) cJSON_Delete(json_); \
    copy_; })

typedef struct entry_s {
    ogs_lnode_t node;
    char *id;
    ogs_time_t expires;                         /* 0 when the subscription has no end */
    OpenAPI_application_data_subs_t *data;
} entry_t;

static OGS_LIST(entry_list);

static void entry_free(entry_t *entry)
{
    if (entry->id) ogs_free(entry->id);
    if (entry->data) OpenAPI_application_data_subs_free(entry->data);
    ogs_free(entry);
}

void udr_app_subs_init(void)
{
    ogs_list_init(&entry_list);
}

void udr_app_subs_final(void)
{
    entry_t *entry, *next;

    ogs_list_for_each_safe(&entry_list, next, entry) {
        ogs_list_remove(&entry_list, entry);
        entry_free(entry);
    }
}

static void fail(udr_app_subs_answer_t *answer, int status, const char *title, const char *cause)
{
    answer->status = status;
    answer->title = title;
    answer->cause = cause;
}

/* Why: a subscription ends at the expiry time that the UDR confirmed, which is the time that the consumer suggested.
 * Basis: 3GPP TS 29.519 V19.9.0, clause 6.4.2.10. */
static void entries_expire(void)
{
    entry_t *entry, *next;
    ogs_time_t now = ogs_time_now();

    ogs_list_for_each_safe(&entry_list, next, entry) {
        if (entry->expires && entry->expires <= now) {
            ogs_list_remove(&entry_list, entry);
            entry_free(entry);
        }
    }
}

static entry_t *entry_find(const char *id)
{
    entry_t *entry;

    entries_expire();
    ogs_list_for_each(&entry_list, entry)
        if (!strcmp(entry->id, id))
            return entry;
    return NULL;
}

/* Why: the notificationUri is mandatory and each data filter has to say the type of application data (dataInd is mandatory).
 * Basis: 3GPP TS 29.519 V19.9.0, clauses 6.4.2.10 and 6.4.2.12. */
static bool data_ok(const OpenAPI_application_data_subs_t *data, udr_app_subs_answer_t *answer, ogs_time_t *expires)
{
    OpenAPI_lnode_t *node;

    *expires = 0;
    if (!data->notification_uri || !data->notification_uri[0]) {
        fail(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "No notificationUri", "MANDATORY_IE_MISSING");
        return false;
    }
    if (data->data_filters)
        OpenAPI_list_for_each(data->data_filters, node) {
            OpenAPI_data_filter_t *filter = node->data;

            if (!filter || filter->data_ind == OpenAPI_data_ind_NULL) {
                fail(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "A data filter has no dataInd", "MANDATORY_IE_MISSING");
                return false;
            }
        }
    if (data->expiry && !ogs_sbi_time_from_string(expires, data->expiry)) {
        fail(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "The expiry is not a date and time", "OPTIONAL_IE_INCORRECT");
        return false;
    }
    return true;
}

/* The subscription as the consumer gets it: what the UDR holds, with the features that both sides support when the consumer offered
 * some, and without what the UDR does not do (the immediate reports) */
static OpenAPI_application_data_subs_t *answer_data(const entry_t *entry, const char *supp_feat)
{
    OpenAPI_application_data_subs_t *copy = DUP(application_data_subs, entry->data);

    ogs_assert(copy);
    if (copy->supported_features) {
        ogs_free(copy->supported_features);
        copy->supported_features = NULL;
    }
    if (supp_feat) {
        copy->supported_features = ogs_strdup("0");
        ogs_assert(copy->supported_features);
    }
    return copy;
}

static OpenAPI_application_data_subs_t *held_data(const OpenAPI_application_data_subs_t *data)
{
    OpenAPI_application_data_subs_t *copy = DUP(application_data_subs, data);

    ogs_assert(copy);
    /* Why: the UDR does not support the immediate reports (the feature ImmediateReportPcc) and keeps nothing of the features that
     * the consumer offered.
     * Basis: 3GPP TS 29.519 V19.9.0, clause 6.4.2.10. */
    copy->is_imm_rep = false;
    copy->imm_rep = 0;
    if (copy->supported_features) {
        ogs_free(copy->supported_features);
        copy->supported_features = NULL;
    }
    return copy;
}

void udr_app_subs_create(const OpenAPI_application_data_subs_t *data, udr_app_subs_answer_t *answer)
{
    entry_t *entry;
    ogs_time_t expires;
    ogs_uuid_t uuid;
    char id[OGS_UUID_FORMATTED_LENGTH + 1];

    ogs_assert(answer);
    memset(answer, 0, sizeof(*answer));
    ogs_assert(data);

    if (!data_ok(data, answer, &expires))
        return;

    entry = ogs_calloc(1, sizeof(*entry));
    ogs_assert(entry);
    ogs_uuid_get(&uuid);
    ogs_uuid_format(id, &uuid);
    entry->id = ogs_strdup(id);
    ogs_assert(entry->id);
    entry->expires = expires;
    entry->data = held_data(data);
    ogs_list_add(&entry_list, entry);

    answer->status = OGS_SBI_HTTP_STATUS_CREATED;
    answer->id = ogs_strdup(entry->id);
    ogs_assert(answer->id);
    answer->data = answer_data(entry, data->supported_features);
}

void udr_app_subs_put(const char *id, const OpenAPI_application_data_subs_t *data, udr_app_subs_answer_t *answer)
{
    entry_t *entry;
    ogs_time_t expires;

    ogs_assert(answer);
    memset(answer, 0, sizeof(*answer));
    ogs_assert(data);

    entry = id ? entry_find(id) : NULL;
    if (!entry) {
        fail(answer, OGS_SBI_HTTP_STATUS_NOT_FOUND, "No subscription", NULL);
        return;
    }
    if (!data_ok(data, answer, &expires))
        return;
    OpenAPI_application_data_subs_free(entry->data);
    entry->expires = expires;
    entry->data = held_data(data);
    answer->status = OGS_SBI_HTTP_STATUS_OK;
    answer->data = answer_data(entry, data->supported_features);
}

void udr_app_subs_get(const char *id, udr_app_subs_answer_t *answer)
{
    entry_t *entry;

    ogs_assert(answer);
    memset(answer, 0, sizeof(*answer));

    entry = id ? entry_find(id) : NULL;
    if (!entry) {
        fail(answer, OGS_SBI_HTTP_STATUS_NOT_FOUND, "No subscription", NULL);
        return;
    }
    answer->status = OGS_SBI_HTTP_STATUS_OK;
    answer->data = answer_data(entry, entry->data->supported_features);
}

void udr_app_subs_delete(const char *id, udr_app_subs_answer_t *answer)
{
    entry_t *entry;

    ogs_assert(answer);
    memset(answer, 0, sizeof(*answer));

    entry = id ? entry_find(id) : NULL;
    if (!entry) {
        fail(answer, OGS_SBI_HTTP_STATUS_NOT_FOUND, "No subscription", NULL);
        return;
    }
    ogs_list_remove(&entry_list, entry);
    entry_free(entry);
    answer->status = OGS_SBI_HTTP_STATUS_NO_CONTENT;
}

static bool text_in(const OpenAPI_list_t *list, const char *text, bool ignore_case)
{
    OpenAPI_lnode_t *node;

    if (!text)
        return false;
    OpenAPI_list_for_each(list, node)
        if (node->data && (ignore_case ? !ogs_strcasecmp(node->data, text) : !strcmp(node->data, text)))
            return true;
    return false;
}

static bool snssai_in(const OpenAPI_list_t *list, const OpenAPI_snssai_t *snssai)
{
    OpenAPI_lnode_t *node;

    if (!snssai)
        return false;
    OpenAPI_list_for_each(list, node) {
        OpenAPI_snssai_t *item = node->data;

        if (item && item->sst == snssai->sst &&
                ((!item->sd && !snssai->sd) || (item->sd && snssai->sd && !ogs_strcasecmp(item->sd, snssai->sd))))
            return true;
    }
    return false;
}

static bool has(const OpenAPI_list_t *list)
{
    return list && list->count > 0;
}

/*
 * Why: the subscription is for the application data of the type dataInd that contains one of the values of each attribute of the
 * data filter, whichever of dnns, snssais, internalGroupIds, supis and appIds the filter has; an attribute that the data does not
 * have is a value that the data does not contain, and an attribute that IPTV configuration data cannot have (the UE addresses, the
 * any UE indication and the like) leaves the filter without a match.
 * Basis: 3GPP TS 29.519 V19.9.0, clause 6.4.2.12.
 */
static bool filter_matches_iptv(const OpenAPI_data_filter_t *filter, const OpenAPI_iptv_config_data_t *config)
{
    if (filter->data_ind != OpenAPI_data_ind_IPTV)
        return false;
    if (has(filter->ue_ipv4s) || has(filter->ue_ipv6s) || has(filter->ue_macs) || filter->is_any_ue_ind ||
            has(filter->dnn_snssai_infos) || has(filter->dnais) || has(filter->roam_ue_plmn_ids) || has(filter->roam_ue_net_descs))
        return false;
    if (has(filter->dnns) && !text_in(filter->dnns, config->dnn, true))
        return false;
    if (has(filter->snssais) && !snssai_in(filter->snssais, config->snssai))
        return false;
    if (has(filter->internal_group_ids) && !text_in(filter->internal_group_ids, config->inter_group_id, false))
        return false;
    if (has(filter->supis) && !text_in(filter->supis, config->supi, false))
        return false;
    if (has(filter->app_ids) && !text_in(filter->app_ids, config->af_app_id, false))
        return false;
    return true;
}

/* Why: without dataFilters the subscription is for the changes of all application data, those of the IPTV configuration data too.
 * Basis: 3GPP TS 29.519 V19.9.0, clause 6.4.2.10. */
static bool subs_matches_iptv(const OpenAPI_application_data_subs_t *subs, const OpenAPI_iptv_config_data_t *config)
{
    OpenAPI_lnode_t *node;

    if (!config)
        return false;
    if (!has(subs->data_filters))
        return true;
    OpenAPI_list_for_each(subs->data_filters, node)
        if (node->data && filter_matches_iptv(node->data, config))
            return true;
    return false;
}

/* True when two filters ask for the same data: the query filter is matched by an entry of dataFilters that has its values, even when
 * the entry has more attributes.
 * Basis: 3GPP TS 29.519 V19.9.0, clause 6.2.13.3.2. */
static bool list_covers(const OpenAPI_list_t *wanted, const OpenAPI_list_t *have)
{
    OpenAPI_lnode_t *node;

    if (!has(wanted))
        return true;
    OpenAPI_list_for_each(wanted, node)
        if (node->data && !text_in(have, node->data, false))
            return false;
    return true;
}

static bool entry_covers(const OpenAPI_data_filter_t *wanted, const OpenAPI_data_filter_t *have)
{
    OpenAPI_lnode_t *node;

    if (wanted->data_ind != have->data_ind)
        return false;
    if (!list_covers(wanted->dnns, have->dnns) || !list_covers(wanted->internal_group_ids, have->internal_group_ids) ||
            !list_covers(wanted->supis, have->supis) || !list_covers(wanted->app_ids, have->app_ids))
        return false;
    if (has(wanted->snssais))
        OpenAPI_list_for_each(wanted->snssais, node)
            if (node->data && !snssai_in(have->snssais, node->data))
                return false;
    return true;
}

void udr_app_subs_query(const OpenAPI_data_filter_t *filter, udr_app_subs_answer_t *answer)
{
    entry_t *entry;
    OpenAPI_lnode_t *node;

    ogs_assert(answer);
    memset(answer, 0, sizeof(*answer));

    entries_expire();
    answer->list = OpenAPI_list_create();
    ogs_assert(answer->list);
    ogs_list_for_each(&entry_list, entry) {
        bool match = !filter;

        if (filter && has(entry->data->data_filters))
            OpenAPI_list_for_each(entry->data->data_filters, node)
                if (node->data && entry_covers(filter, node->data))
                    match = true;
        if (match)
            OpenAPI_list_add(answer->list, answer_data(entry, entry->data->supported_features));
    }
    answer->status = OGS_SBI_HTTP_STATUS_OK;
}

OpenAPI_list_t *udr_app_subs_iptv_targets(const OpenAPI_iptv_config_data_t *before, const OpenAPI_iptv_config_data_t *after)
{
    OpenAPI_list_t *targets = OpenAPI_list_create();
    entry_t *entry;

    ogs_assert(targets);
    entries_expire();
    ogs_list_for_each(&entry_list, entry) {
        udr_app_subs_target_t *target;

        /* Why: a subscription is matched whether the data matches before the change, after it, or both.
         * Basis: 3GPP TS 29.519 V19.9.0, clause 6.4.2.12. */
        if (!subs_matches_iptv(entry->data, before) && !subs_matches_iptv(entry->data, after))
            continue;
        target = ogs_calloc(1, sizeof(*target));
        ogs_assert(target);
        target->notification_uri = ogs_strdup(entry->data->notification_uri);
        ogs_assert(target->notification_uri);
        if (entry->data->notif_id) {
            target->notif_id = ogs_strdup(entry->data->notif_id);
            ogs_assert(target->notif_id);
        }
        OpenAPI_list_add(targets, target);
    }
    return targets;
}

void udr_app_subs_targets_free(OpenAPI_list_t *targets)
{
    OpenAPI_lnode_t *node;

    if (!targets)
        return;
    OpenAPI_list_for_each(targets, node) {
        udr_app_subs_target_t *target = node->data;

        if (target->notification_uri) ogs_free(target->notification_uri);
        if (target->notif_id) ogs_free(target->notif_id);
        ogs_free(target);
    }
    OpenAPI_list_free(targets);
}

/* Why: the notification of a creation or an update carries the data, the one of a deletion only the resUri; the resUri is mandatory.
 * Basis: 3GPP TS 29.519 V19.9.0, clause 6.4.2.11. */
OpenAPI_application_data_change_notif_t *udr_app_subs_iptv_notif(const OpenAPI_iptv_config_data_t *after, const char *res_uri,
        const char *notif_id)
{
    OpenAPI_application_data_change_notif_t *notif;

    ogs_assert(res_uri);
    notif = ogs_calloc(1, sizeof(*notif));
    ogs_assert(notif);
    notif->res_uri = ogs_strdup(res_uri);
    ogs_assert(notif->res_uri);
    if (notif_id) {
        notif->notif_id = ogs_strdup(notif_id);
        ogs_assert(notif->notif_id);
    }
    if (after) {
        notif->iptv_config_data = DUP(iptv_config_data, after);
        ogs_assert(notif->iptv_config_data);
        /* the URI of the resource is the resUri of the notification, and the data is not answering a GET */
        if (notif->iptv_config_data->res_uri) {
            ogs_free(notif->iptv_config_data->res_uri);
            notif->iptv_config_data->res_uri = NULL;
        }
    }
    return notif;
}

void udr_app_subs_answer_clear(udr_app_subs_answer_t *answer)
{
    if (answer->id) ogs_free(answer->id);
    if (answer->data) OpenAPI_application_data_subs_free(answer->data);
    if (answer->list) {
        OpenAPI_lnode_t *node;

        OpenAPI_list_for_each(answer->list, node)
            OpenAPI_application_data_subs_free(node->data);
        OpenAPI_list_free(answer->list);
    }
    memset(answer, 0, sizeof(*answer));
}
