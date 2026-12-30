/*
 * Copyright (C) 2019-2024 by Sukchan Lee <acetcom@gmail.com>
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

#include "nnrf-handler.h"
#include "sbi-path.h"

static char *profile_etag(ogs_sbi_nf_instance_t *nf_instance);

static int discover_handler(
        int status, ogs_sbi_response_t *response, void *data);
static void handle_nf_discover_search_result(
        OpenAPI_search_result_t *SearchResult);

/**
 * Handles NF registration in NRF. Validates the PLMN-ID against configured
 * serving PLMN-IDs and registers the NF instance if valid.
 *
 * @param nf_instance The NF instance being registered.
 * @param stream The SBI stream for communication.
 * @param recvmsg The received SBI message.
 * @return true if registration is successful; otherwise, false.
 */
bool nrf_nnrf_handle_nf_register(ogs_sbi_nf_instance_t *nf_instance,
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    int status;
    ogs_sbi_response_t *response = NULL;

    OpenAPI_nf_profile_t *NFProfile = NULL;

    OpenAPI_lnode_t *node = NULL;
    bool plmn_valid = false;
    int i;

    ogs_assert(nf_instance);
    ogs_assert(stream);
    ogs_assert(recvmsg);

    NFProfile = recvmsg->NFProfile;
    if (!NFProfile) {
        ogs_error("No NFProfile");
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                recvmsg, "No NFProfile", NULL, NULL));
        return false;
    }

    if (!NFProfile->nf_instance_id) {
        ogs_error("No NFProfile.NFInstanceId");
        ogs_assert(true ==
            ogs_sbi_server_send_error(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                recvmsg, "No NFProfile.NFInstanceId", NULL, NULL));
        return false;
    }

    if (!NFProfile->nf_type) {
        ogs_error("No NFProfile.NFType");
        ogs_assert(true ==
            ogs_sbi_server_send_error(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                recvmsg, "No NFProfile.NFType", NULL, NULL));
        return false;
    }

    if (!NFProfile->nf_status) {
        ogs_error("No NFProfile.NFStatus");
        ogs_assert(true ==
            ogs_sbi_server_send_error(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                recvmsg, "No NFProfile.NFStatus", NULL, NULL));
        return false;
    }

    /*
     * Reject non-positive heartBeatTimer before it reaches the timer layer.
     *
     * A non-positive value would otherwise be stored as-is in
     * nf_instance->time.heartbeat_interval and later passed to
     * ogs_timer_start(), where ogs_assert(duration) aborts the NRF
     * (heartBeatTimer == -no_heartbeat_margin yields a zero duration),
     * or schedules an already-expired timer for other negative values.
     */
    if (NFProfile->is_heart_beat_timer == true &&
            NFProfile->heart_beat_timer <= 0) {
        ogs_error("Invalid heartBeatTimer [%d]",
                NFProfile->heart_beat_timer);
        ogs_assert(true ==
            ogs_sbi_server_send_error(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                recvmsg, "Invalid heartBeatTimer", NULL, NULL));
        return false;
    }

    /* Validate the PLMN-ID against configured serving PLMN-IDs */
    if (NFProfile->plmn_list) {
        /* Set PLMN status to invalid */
        plmn_valid = false;

        if (ogs_local_conf()->num_of_serving_plmn_id > 0 && NFProfile->plmn_list) {
            OpenAPI_list_for_each(NFProfile->plmn_list, node) {
                OpenAPI_plmn_id_t *PlmnId = node->data;
                if (PlmnId == NULL) {
                    continue;
                }
                for (i = 0; i < ogs_local_conf()->num_of_serving_plmn_id; i++) {
                    if (ogs_sbi_compare_plmn_list(
                                &ogs_local_conf()->serving_plmn_id[i],
                                PlmnId) == true) {
                        plmn_valid = true;
                        break;
                    }
                }
                if (plmn_valid) {
                    break;
                }
            }
        }

        /* Reject the registration if PLMN-ID is invalid */
        if (!plmn_valid) {
            ogs_error("PLMN-ID in NFProfile is not allowed");
            ogs_assert(true == ogs_sbi_server_send_error(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg,
                "PLMN-ID not allowed", NULL, NULL));
            return false;
        }
    }

    /*
     * Why: a registration of an NF that is registered replaces its profile as a whole, so the NF services that the new profile does not
     * have are not the NF's any more.
     * Basis: 3GPP TS 29.510 V19.8.0, clause 5.2.2.3.1A.
     */
    ogs_sbi_nf_service_remove_all(nf_instance);

    if (ogs_nnrf_nfm_handle_nf_profile(nf_instance, NFProfile) == false) {
        ogs_error("[%s] Invalid NFProfile", NFProfile->nf_instance_id);

        /*
         * Do not finalize or remove nf_instance here. This handler is called
         * from the NRF NF state machine. The caller performs OGS_FSM_TRAN()
         * on &nf_instance->sm immediately after this function returns, so
         * freeing nf_instance here would cause a use-after-free.
         *
         * Return failure and let the FSM dispatcher perform cleanup after the
         * transition to nrf_nf_state_exception.
         */
        ogs_assert(true == ogs_sbi_server_send_error(
            stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
            recvmsg, "Invalid NFProfile", NFProfile->nf_instance_id, NULL));

        return false;
    }
    ogs_sbi_client_associate(nf_instance);

    /* an AMF that registers serves its GUAMIs again */
    ogs_sbi_nf_instance_clear_amf_failed(nf_instance);

    /* ---------------------------------------------------------- */
    /* Validate usable endpoint after association                 */
    /* ---------------------------------------------------------- */
    if (!nf_instance_has_usable_client(nf_instance)) {

        ogs_error("NFProfile has no usable endpoint: id=%s type=%s",
            nf_instance->id,
            OpenAPI_nf_type_ToString(nf_instance->nf_type));

        ogs_assert(true ==
            ogs_sbi_server_send_error(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg,
                "NFProfile has no usable endpoint", nf_instance->id, NULL));

        return false;
    }

    switch (nf_instance->nf_type) {
    case OpenAPI_nf_type_SEPP:
        ogs_sbi_self()->sepp_instance = nf_instance;
        break;
    case OpenAPI_nf_type_SCP:
        ogs_sbi_self()->scp_instance = nf_instance;
        break;
    default:
        break;
    }

    /*
     * TS29.510
     * Table 6.1.6.2.2-1: Definition of type NFProfile
     * If not provided, the PLMN of the NRF are assumed for the NF.
     */
    if (ogs_local_conf()->num_of_serving_plmn_id &&
            NFProfile->plmn_list == NULL) {
        /* NRF has PLMN and NF does NOT have PLMN,
         * so, copy NRF PLMN to NF PLMN */
        memcpy(nf_instance->plmn_id, ogs_local_conf()->serving_plmn_id,
                sizeof(nf_instance->plmn_id));
        nf_instance->num_of_plmn_id = ogs_local_conf()->num_of_serving_plmn_id;
    }

    if (OGS_FSM_CHECK(&nf_instance->sm, nrf_nf_state_will_register)) {
        recvmsg->http.location = recvmsg->h.uri;
        status = OGS_SBI_HTTP_STATUS_CREATED;
    } else if (OGS_FSM_CHECK(&nf_instance->sm, nrf_nf_state_registered)) {
        status = OGS_SBI_HTTP_STATUS_OK;
    } else
        ogs_assert_if_reached();

    /* NRF uses pre-configured heartbeat if NFs did not send it */
    if (NFProfile->is_heart_beat_timer == false)
        nf_instance->time.heartbeat_interval =
            ogs_local_conf()->time.nf_instance.heartbeat_interval;

    /*
     * TS29.510
     * Annex B (normative):NF Profile changes in NFRegister and NFUpdate
     * (NF Profile Complete Replacement) responses
     */
    if (NFProfile->is_nf_profile_changes_support_ind == true &&
        NFProfile->nf_profile_changes_support_ind == true) {

        OpenAPI_nf_profile_t NFProfileChanges;
        ogs_sbi_message_t sendmsg;

        OpenAPI_plmn_id_t *PlmnId = NULL;
        OpenAPI_lnode_t *node = NULL;

        memset(&NFProfileChanges, 0, sizeof(NFProfileChanges));
        NFProfileChanges.nf_instance_id = NFProfile->nf_instance_id;
        NFProfileChanges.nf_type = NFProfile->nf_type;
        NFProfileChanges.nf_status = NFProfile->nf_status;
        if (NFProfile->is_heart_beat_timer == false) {
            if (nf_instance->time.heartbeat_interval) {
                NFProfileChanges.is_heart_beat_timer = true;
                NFProfileChanges.heart_beat_timer =
                    nf_instance->time.heartbeat_interval;
            }
        }
        NFProfileChanges.is_nf_profile_changes_ind = true;
        NFProfileChanges.nf_profile_changes_ind = true;

        if (ogs_local_conf()->num_of_serving_plmn_id &&
                NFProfile->plmn_list == NULL) {
            OpenAPI_list_t *PlmnIdList = NULL;

            PlmnIdList = OpenAPI_list_create();
            ogs_assert(PlmnIdList);

            for (i = 0; i < ogs_local_conf()->num_of_serving_plmn_id; i++) {
                PlmnId = ogs_sbi_build_plmn_id(
                        &ogs_local_conf()->serving_plmn_id[i]);
                ogs_assert(PlmnId);
                OpenAPI_list_add(PlmnIdList, PlmnId);
            }

            if (PlmnIdList->count)
                NFProfileChanges.plmn_list = PlmnIdList;
            else
                OpenAPI_list_free(PlmnIdList);
        }

        memset(&sendmsg, 0, sizeof(sendmsg));
        sendmsg.http.location = recvmsg->http.location;
        sendmsg.NFProfile = &NFProfileChanges;

        sendmsg.http.etag = profile_etag(nf_instance);
        response = ogs_sbi_build_response(&sendmsg, status);
        if (sendmsg.http.etag)
            ogs_free(sendmsg.http.etag);

        OpenAPI_list_for_each(NFProfileChanges.plmn_list, node) {
            PlmnId = node->data;
            if (PlmnId)
                ogs_sbi_free_plmn_id(PlmnId);
        }
        OpenAPI_list_free(NFProfileChanges.plmn_list);

    } else {

        if (NFProfile->is_heart_beat_timer == false) {
            if (nf_instance->time.heartbeat_interval) {
                NFProfile->is_heart_beat_timer = true;
                NFProfile->heart_beat_timer =
                    nf_instance->time.heartbeat_interval;
            }
        }

        recvmsg->http.etag = profile_etag(nf_instance);
        response = ogs_sbi_build_response(recvmsg, status);
        if (recvmsg->http.etag) {
            ogs_free(recvmsg->http.etag);
            recvmsg->http.etag = NULL;
        }

    }

    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));

    return true;
}

static bool handle_nf_update(ogs_sbi_nf_instance_t *nf_instance,
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);

bool nrf_nnrf_profile_has_changed(OpenAPI_nf_status_e old_status, const char *old_recovery_time,
        const ogs_sbi_nf_instance_t *nf_instance)
{
    ogs_assert(nf_instance);

    if (nf_instance->nf_status != old_status)
        return true;
    if (old_recovery_time && nf_instance->recovery_time)
        return strcmp(old_recovery_time, nf_instance->recovery_time) != 0;
    return (old_recovery_time != NULL) != (nf_instance->recovery_time != NULL);
}

#define PATCH_PATH_SHUTDOWN_TIME "/shutdownTime"
#define PATCH_PATH_SERVICE_LIST "/nfServiceList/"

/* the item adds, replaces or removes the plmnList of the NF profile */
static bool is_plmn_list_item(const OpenAPI_patch_item_t *item)
{
    return item && item->path && strcmp(item->path, OGS_SBI_PATCH_PATH_PLMN_LIST) == 0 &&
            (item->op == OpenAPI_patch_operation_add || item->op == OpenAPI_patch_operation_replace ||
             item->op == OpenAPI_patch_operation__remove);
}

/*
 * The target of a PATCH item that acts on a shutdownTime: 0 when the path is not one of those, 1 for the shutdownTime of the NF profile
 * (/shutdownTime), 2 for the one of an NF service (/nfServiceList/<id>/shutdownTime, set in *service), 3 for a path of an NF service
 * that is not registered. The id is the key of the map of the NF services, as a JSON pointer token (~1 for the slash, ~0 for the tilde).
 */
static int shutdown_time_target(ogs_sbi_nf_instance_t *nf_instance, const char *path, ogs_sbi_nf_service_t **service)
{
    size_t prefix = strlen(PATCH_PATH_SERVICE_LIST), suffix = strlen(PATCH_PATH_SHUTDOWN_TIME), len;
    char *id, *to;
    const char *from;

    *service = NULL;
    if (!path)
        return 0;
    if (strcmp(path, PATCH_PATH_SHUTDOWN_TIME) == 0)
        return 1;
    len = strlen(path);
    if (len <= prefix + suffix || strncmp(path, PATCH_PATH_SERVICE_LIST, prefix) != 0 ||
            strcmp(path + len - suffix, PATCH_PATH_SHUTDOWN_TIME) != 0)
        return 0;

    id = ogs_strndup(path + prefix, len - prefix - suffix);
    ogs_assert(id);
    for (from = to = id; *from; from++) {
        if (from[0] == '~' && from[1] == '1') {
            *to++ = '/';
            from++;
        } else if (from[0] == '~' && from[1] == '0') {
            *to++ = '~';
            from++;
        } else
            *to++ = *from;
    }
    *to = '\0';
    *service = ogs_sbi_nf_service_find_by_id(nf_instance, id);
    ogs_free(id);
    return *service ? 2 : 3;
}

/*
 * Why: an NF that leaves the status UNDISCOVERABLE removes the shutdownTime of its profile or of one of its NF services with a partial
 * update, which adds, replaces or deletes an individual parameter; the operations are executed all or none, and one on an IE that
 * does not exist is a conflict.
 * Basis: 3GPP TS 29.510 V19.8.0, clauses 5.2.2.3.1B and 6.1.6.2.2.
 * The items of the PATCH on a shutdownTime are checked in order (commit false: the answer is 0 or the status to send, with the reason
 * in *detail) and applied (commit true, after every other check has passed).
 */
static int handle_shutdown_time_patch(ogs_sbi_nf_instance_t *nf_instance, OpenAPI_list_t *PatchItemList, bool commit, const char **detail)
{
    struct { ogs_sbi_nf_service_t *service; bool present; } *state = NULL;
    ogs_sbi_nf_service_t *service = NULL;
    OpenAPI_lnode_t *node;
    int num = 0, status = 0, kind, i;

    *detail = NULL;
    if (!commit) {
        ogs_list_for_each(&nf_instance->nf_service_list, service)
            num++;
        state = ogs_calloc(num + 1, sizeof(*state));
        ogs_assert(state);
        state[0].present = nf_instance->shutdown_time != NULL;
        i = 1;
        ogs_list_for_each(&nf_instance->nf_service_list, service) {
            state[i].service = service;
            state[i].present = service->shutdown_time != NULL;
            i++;
        }
    }

    OpenAPI_list_for_each(PatchItemList, node) {
        const OpenAPI_patch_item_t *item = node->data;
        char **where;

        if (!item)
            continue;
        kind = shutdown_time_target(nf_instance, item->path, &service);
        if (kind == 0)
            continue;
        if (item->op != OpenAPI_patch_operation_add && item->op != OpenAPI_patch_operation_replace &&
                item->op != OpenAPI_patch_operation__remove)
            continue;
        if (kind == 3) {
            status = OGS_SBI_HTTP_STATUS_CONFLICT;
            *detail = "No such NF service";
            break;
        }
        if (item->op != OpenAPI_patch_operation__remove &&
                !(item->value && item->value->json && cJSON_IsString(item->value->json))) {
            status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
            *detail = "The shutdownTime is a DateTime";
            break;
        }

        if (!commit) {
            for (i = 0; i <= num; i++)
                if (state[i].service == (kind == 2 ? service : NULL))
                    break;
            ogs_assert(i <= num);
            if (item->op == OpenAPI_patch_operation_add) {
                state[i].present = true;
            } else if (!state[i].present) {
                status = OGS_SBI_HTTP_STATUS_CONFLICT;
                *detail = "No shutdownTime to change";
                break;
            } else if (item->op == OpenAPI_patch_operation__remove) {
                state[i].present = false;
            }
            continue;
        }

        where = (kind == 2) ? &service->shutdown_time : &nf_instance->shutdown_time;
        if (*where)
            ogs_free(*where);
        *where = (item->op == OpenAPI_patch_operation__remove) ? NULL : ogs_strdup(item->value->json->valuestring);
    }

    if (state)
        ogs_free(state);
    return status;
}

/* the value of a plmnList: the PLMNs in the order of the request, up to max (0, or the status to send with the reason in *detail) */
static int plmn_list_from_json(const cJSON *array, ogs_plmn_id_t *list, int max, int *num, const char **detail)
{
    const cJSON *plmn_item;
    bool valid = false;
    int i;

    *num = 0;
    if (!cJSON_IsArray(array)) {
        *detail = "The plmnList is an array of PlmnId";
        return OGS_SBI_HTTP_STATUS_BAD_REQUEST;
    }

    /* every item is read: the list is kept whole, and every item of it has to be a PlmnId */
    cJSON_ArrayForEach(plmn_item, array) {
        const cJSON *mcc = cJSON_GetObjectItemCaseSensitive(plmn_item, "mcc");
        const cJSON *mnc = cJSON_GetObjectItemCaseSensitive(plmn_item, "mnc");
        OpenAPI_plmn_id_t plmn_id;

        if (*num >= max) {
            *detail = "Too many PLMN IDs";
            return OGS_SBI_HTTP_STATUS_BAD_REQUEST;
        }
        if (!cJSON_IsString(mcc) || !cJSON_IsString(mnc)) {
            *detail = "Invalid PLMN item";
            return OGS_SBI_HTTP_STATUS_BAD_REQUEST;
        }

        memset(&plmn_id, 0, sizeof(plmn_id));
        plmn_id.mcc = mcc->valuestring;
        plmn_id.mnc = mnc->valuestring;
        ogs_sbi_parse_plmn_id(&list[*num], &plmn_id);
        (*num)++;

        /* one PLMN of the NRF among them is enough, as for a registration */
        for (i = 0; i < ogs_local_conf()->num_of_serving_plmn_id; i++)
            if (ogs_sbi_compare_plmn_list(&ogs_local_conf()->serving_plmn_id[i], &plmn_id) == true)
                valid = true;
    }

    if (!valid) {
        *detail = "PLMN-ID not allowed";
        return OGS_SBI_HTTP_STATUS_BAD_REQUEST;
    }
    return 0;
}

/*
 * Why: a partial update of the plmnList adds, replaces or removes the plmnList as a whole, so the NRF keeps the list that the request
 * carries; the operations of one request are executed in order, all or none, and one on a plmnList that the profile has not is a conflict.
 * Basis: 3GPP TS 29.510 V19.8.0, clauses 5.2.2.3.1B and 6.1.6.2.2.
 * The items of the PATCH on /plmnList are checked in order (commit false: the answer is 0 or the status to send, with the reason in
 * *detail) and applied (commit true, after every other check has passed).
 */
static int handle_plmn_list_patch(ogs_sbi_nf_instance_t *nf_instance, OpenAPI_list_t *PatchItemList, bool commit, const char **detail)
{
    ogs_plmn_id_t list[OGS_ARRAY_SIZE(nf_instance->plmn_id)];
    OpenAPI_lnode_t *node;
    int num = nf_instance->num_of_plmn_id, status = 0;
    bool touched = false;

    memcpy(list, nf_instance->plmn_id, sizeof(list));
    *detail = NULL;

    OpenAPI_list_for_each(PatchItemList, node) {
        const OpenAPI_patch_item_t *item = node->data;
        ogs_plmn_id_t new_list[OGS_ARRAY_SIZE(list)];
        int new_num = 0;

        if (!is_plmn_list_item(item))
            continue;
        memset(new_list, 0, sizeof(new_list));

        if (item->op == OpenAPI_patch_operation__remove) {
            if (num == 0) {
                status = OGS_SBI_HTTP_STATUS_CONFLICT;
                *detail = "No plmnList to remove";
                break;
            }
            num = 0;
            touched = true;
            continue;
        }

        /* an add of a member that exists replaces its value (RFC 6902, clause 4.1); a replace needs the target to exist (clause 4.3) */
        if (item->op == OpenAPI_patch_operation_replace && num == 0) {
            status = OGS_SBI_HTTP_STATUS_CONFLICT;
            *detail = "No plmnList to replace";
            break;
        }
        status = plmn_list_from_json(item->value ? item->value->json : NULL, new_list, OGS_ARRAY_SIZE(new_list), &new_num, detail);
        if (status)
            break;
        memcpy(list, new_list, sizeof(list));
        num = new_num;
        touched = true;
    }

    if (!status && commit && touched) {
        memcpy(nf_instance->plmn_id, list, sizeof(list));
        nf_instance->num_of_plmn_id = num;
    }
    return status;
}

/*
 * The entity-tag of the NF profile of an NF instance: a strong validator, the digest of the profile as the NRF has it (the caller frees
 * it). A change of the profile is a change of the tag.
 * Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.2.2.4.
 */
static char *profile_etag(ogs_sbi_nf_instance_t *nf_instance)
{
    OpenAPI_nf_profile_t *profile = ogs_nnrf_nfm_build_nf_profile(nf_instance, OpenAPI_service_name_NULL, NULL, true);
    cJSON *json = profile ? OpenAPI_nf_profile_convertToJSON(profile) : NULL;
    char *text = json ? cJSON_PrintUnformatted(json) : NULL, *etag = NULL;
    uint8_t digest[32];
    char hex[2 * 16 + 1];
    int i;

    if (text) {
        ogs_sha256((const uint8_t *)text, (uint32_t)strlen(text), digest);
        for (i = 0; i < 16; i++)
            snprintf(hex + 2 * i, 3, "%02x", digest[i]);
        etag = ogs_msprintf("\"%s\"", hex);
    }
    if (text)
        cJSON_free(text);
    if (json)
        cJSON_Delete(json);
    if (profile)
        ogs_nnrf_nfm_free_nf_profile(profile);
    return etag;
}

/*
 * The If-Match of a request holds the update against the entity-tag of the NF profile: it is fulfilled when it is "*" or one of its tags
 * is the one of the profile (strong comparison, RFC 9110 clause 13.1.1); without an If-Match there is no precondition.
 * Basis: 3GPP TS 29.510 V19.8.0, clause 5.2.2.3.1B.
 */
static bool if_match_is_fulfilled(ogs_sbi_nf_instance_t *nf_instance, const char *if_match)
{
    char *etag = NULL, *copy = NULL, *token = NULL, *save = NULL;
    size_t n;
    bool fulfilled = false;

    if (!if_match)
        return true;
    etag = profile_etag(nf_instance);
    copy = ogs_strdup(if_match);
    ogs_assert(copy);
    for (token = strtok_r(copy, ",", &save); token; token = strtok_r(NULL, ",", &save)) {
        while (*token == ' ' || *token == '\t')
            token++;
        n = strlen(token);
        while (n && (token[n - 1] == ' ' || token[n - 1] == '\t'))
            token[--n] = '\0';
        if (strcmp(token, "*") == 0 || (etag && strcmp(token, etag) == 0)) {
            fulfilled = true;
            break;
        }
    }
    ogs_free(copy);
    if (etag)
        ogs_free(etag);
    return fulfilled;
}

/* an update that is only the Heart-Beat: the items replace the nfStatus or the load (no entity-tag goes in its response) */
static bool is_heart_beat(OpenAPI_list_t *PatchItemList)
{
    OpenAPI_lnode_t *node;
    bool any = false;

    OpenAPI_list_for_each(PatchItemList, node) {
        const OpenAPI_patch_item_t *item = node->data;

        if (!item || !item->path || item->op != OpenAPI_patch_operation_replace ||
                (strcmp(item->path, OGS_SBI_PATCH_PATH_NF_STATUS) != 0 && strcmp(item->path, OGS_SBI_PATCH_PATH_LOAD) != 0))
            return false;
        any = true;
    }
    return any;
}

/*
 * The items of a PATCH that no other part of the NRF handles (the mbsSessionList, the shutdownTime, the plmnList, the nfStatus and
 * the load have theirs) are the other parameters of the NF profile and its NF services, which they add, replace or remove.
 * Basis: 3GPP TS 29.510 V19.8.0, clause 5.2.2.3.1B.
 */
static bool is_generic_patch_item(ogs_sbi_nf_instance_t *nf_instance, const OpenAPI_patch_item_t *item)
{
    ogs_sbi_nf_service_t *service = NULL;

    if (!item || !item->path)
        return false;
    if (item->op != OpenAPI_patch_operation_add && item->op != OpenAPI_patch_operation_replace &&
            item->op != OpenAPI_patch_operation__remove)
        return false;
    if (ogs_nnrf_is_mb_smf_info_list_path(item->path) || is_plmn_list_item(item))
        return false;
    if (shutdown_time_target(nf_instance, item->path, &service))
        return false;
    if (item->op == OpenAPI_patch_operation_replace &&
            (strcmp(item->path, OGS_SBI_PATCH_PATH_NF_STATUS) == 0 || strcmp(item->path, OGS_SBI_PATCH_PATH_LOAD) == 0))
        return false;
    return true;
}

/* the next token of a JSON pointer (RFC 6901): after the "/" that *cursor is at, with "~1" for "/" and "~0" for "~"; the caller frees it */
static char *pointer_token(const char **cursor)
{
    const char *start = *cursor + 1, *end = start;
    char *token, *out;

    while (*end && *end != '/')
        end++;
    token = ogs_calloc(1, (size_t)(end - start) + 1);
    ogs_assert(token);
    for (out = token; start < end; start++) {
        if (*start == '~' && start + 1 < end && start[1] == '1') {
            *out++ = '/';
            start++;
        } else if (*start == '~' && start + 1 < end && start[1] == '0') {
            *out++ = '~';
            start++;
        } else {
            *out++ = *start;
        }
    }
    *cursor = end;
    return token;
}

/* the index that a token of a JSON pointer is in an array: false when it is not a number */
static bool pointer_index(const char *token, int *index)
{
    size_t i;

    if (!*token || strlen(token) > 6)
        return false;
    for (i = 0; token[i]; i++)
        if (token[i] < '0' || token[i] > '9')
            return false;
    if (token[0] == '0' && token[1])
        return false;
    *index = atoi(token);
    return true;
}

static cJSON *pointer_child(cJSON *parent, const char *token)
{
    int index;

    if (cJSON_IsObject(parent))
        return cJSON_GetObjectItemCaseSensitive(parent, token);
    if (cJSON_IsArray(parent) && pointer_index(token, &index))
        return cJSON_GetArrayItem(parent, index);
    return NULL;
}

/*
 * One item of a PATCH applied to the JSON of the NF profile (RFC 6902): add puts the value in the member of the object (replacing it
 * when it is there) or in the array at the index ("-" is the end); replace and remove need the target to be there. 0 when it is done, else
 * the status to send, with the reason in *detail.
 */
static int apply_patch_item(cJSON *document, const OpenAPI_patch_item_t *item, const char **detail)
{
    const char *cursor = item->path;
    cJSON *parent = document, *child = NULL, *value = NULL, *existing = NULL;
    char *token = NULL;
    int index = 0, size = 0, status = 0;
    bool is_object;

    if (item->path[0] != '/' || item->path[1] == '\0') {
        *detail = "The path is not a JSON pointer to a parameter of the NF profile";
        return OGS_SBI_HTTP_STATUS_BAD_REQUEST;
    }
    for (;;) {
        token = pointer_token(&cursor);
        if (*cursor == '\0')
            break;
        child = pointer_child(parent, token);
        ogs_free(token);
        if (!child) {
            *detail = "The path leads to a parameter that is not in the NF profile";
            return OGS_SBI_HTTP_STATUS_CONFLICT;
        }
        parent = child;
    }

    is_object = cJSON_IsObject(parent);
    if (!is_object && !cJSON_IsArray(parent)) {
        *detail = "The parent of the parameter is not an object or an array";
        status = OGS_SBI_HTTP_STATUS_CONFLICT;
        goto out;
    }
    if (!is_object) {
        size = cJSON_GetArraySize(parent);
        if (strcmp(token, "-") == 0 && item->op == OpenAPI_patch_operation_add) {
            index = size;
        } else if (!pointer_index(token, &index)) {
            *detail = "The member of the array is not an index";
            status = OGS_SBI_HTTP_STATUS_CONFLICT;
            goto out;
        }
    }
    existing = pointer_child(parent, token);

    if (item->op == OpenAPI_patch_operation__remove) {
        if (!existing) {
            *detail = "No parameter to remove";
            status = OGS_SBI_HTTP_STATUS_CONFLICT;
            goto out;
        }
        if (is_object)
            cJSON_DeleteItemFromObjectCaseSensitive(parent, token);
        else
            cJSON_DeleteItemFromArray(parent, index);
        goto out;
    }

    if (item->op == OpenAPI_patch_operation_replace && !existing) {
        *detail = "No parameter to replace";
        status = OGS_SBI_HTTP_STATUS_CONFLICT;
        goto out;
    }
    if (!item->value || !item->value->json) {
        *detail = "The item has no value";
        status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
        goto out;
    }
    value = cJSON_Duplicate(item->value->json, true);
    ogs_assert(value);

    if (is_object) {
        if (existing)
            cJSON_ReplaceItemInObjectCaseSensitive(parent, token, value);
        else
            cJSON_AddItemToObject(parent, token, value);
    } else if (existing && item->op == OpenAPI_patch_operation_replace) {
        cJSON_ReplaceItemInArray(parent, index, value);
    } else if (index > size) {
        cJSON_Delete(value);
        *detail = "The index is beyond the end of the array";
        status = OGS_SBI_HTTP_STATUS_CONFLICT;
    } else if (index == size) {
        cJSON_AddItemToArray(parent, value);
    } else {
        cJSON_InsertItemInArray(parent, index, value);
    }

out:
    ogs_free(token);
    return status;
}

typedef struct generic_patch_s {
    /* the NF profile that the items make, and the one that it replaces (to be put back if it cannot be kept) */
    OpenAPI_nf_profile_t *replacement;
    OpenAPI_nf_profile_t *previous;
} generic_patch_t;

static void generic_patch_free(generic_patch_t *patch)
{
    if (patch->replacement)
        OpenAPI_nf_profile_free(patch->replacement);
    if (patch->previous)
        ogs_nnrf_nfm_free_nf_profile(patch->previous);
    memset(patch, 0, sizeof(*patch));
}

/*
 * The items of the PATCH for the other parameters of the NF profile and of its NF services are applied, in order, to the NF profile
 * as the NRF has it (the NF services as nfServiceList, the map the paths of the items go through), and the NF profile that results has to
 * be one: all the items are applied or none is. 0 when the profile is ready in *patch (or there are no such items), else the status to send.
 * Basis: 3GPP TS 29.510 V19.8.0, clause 5.2.2.3.1B.
 */
static int generic_patch_prepare(ogs_sbi_nf_instance_t *nf_instance, OpenAPI_list_t *PatchItemList, generic_patch_t *patch, const char **detail)
{
    OpenAPI_lnode_t *node = NULL;
    OpenAPI_nf_profile_t *current = NULL;
    cJSON *document = NULL;
    int status = 0;
    bool any = false;

    memset(patch, 0, sizeof(*patch));
    *detail = NULL;
    OpenAPI_list_for_each(PatchItemList, node)
        if (is_generic_patch_item(nf_instance, node->data))
            any = true;
    if (!any)
        return 0;

    current = ogs_nnrf_nfm_build_nf_profile(nf_instance, OpenAPI_service_name_NULL, NULL, true);
    ogs_assert(current);
    document = OpenAPI_nf_profile_convertToJSON(current);
    if (!document) {
        ogs_nnrf_nfm_free_nf_profile(current);
        *detail = "The NF profile cannot be read";
        return OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR;
    }
    patch->previous = current;

    OpenAPI_list_for_each(PatchItemList, node) {
        if (!is_generic_patch_item(nf_instance, node->data))
            continue;
        status = apply_patch_item(document, node->data, detail);
        if (status)
            goto out;
    }

    patch->replacement = OpenAPI_nf_profile_parseFromJSON(document);
    if (!patch->replacement || !patch->replacement->nf_instance_id || !patch->replacement->nf_type || !patch->replacement->nf_status) {
        *detail = "The NF profile that the items make is not valid";
        status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
    } else if (!nf_instance->id || ogs_strcasecmp(patch->replacement->nf_instance_id, nf_instance->id) != 0) {
        *detail = "The nfInstanceId of the NF profile cannot be changed";
        status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
    }

out:
    cJSON_Delete(document);
    if (status)
        generic_patch_free(patch);
    return status;
}

/* the NF profile that the items made replaces the one of the NF instance; when it cannot be kept the previous one is put back (false) */
static bool generic_patch_commit(ogs_sbi_nf_instance_t *nf_instance, generic_patch_t *patch)
{
    bool kept = true;

    if (!patch->replacement)
        return true;
    /* the NF services of the profile are those of the items: the ones that they leave out are gone */
    ogs_sbi_nf_service_remove_all(nf_instance);
    if (ogs_nnrf_nfm_handle_nf_profile(nf_instance, patch->replacement) == false) {
        ogs_error("[%s] The NF profile of the PATCH cannot be kept", nf_instance->id);
        ogs_sbi_nf_service_remove_all(nf_instance);
        ogs_assert(ogs_nnrf_nfm_handle_nf_profile(nf_instance, patch->previous) == true);
        kept = false;
    }
    generic_patch_free(patch);
    return kept;
}

/*
 * Why: the NRF notifies the NFs subscribed to the changes of a profile when the recovery time of the profile or its status changes,
 * which tells them that an NF has restarted or has stopped being available.
 * Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.2.2.
 */
bool nrf_nnrf_handle_nf_update(ogs_sbi_nf_instance_t *nf_instance,
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    OpenAPI_nf_status_e old_status;
    char *old_recovery_time = NULL;
    bool *was_authorized = NULL;
    int num_of_subscribers = 0;
    bool rc, changed;

    ogs_assert(nf_instance);

    old_status = nf_instance->nf_status;
    if (nf_instance->recovery_time)
        old_recovery_time = ogs_strdup(nf_instance->recovery_time);

    /* who may access the NF instance now: a change of that is told to the subscribers that it concerns */
    was_authorized = nrf_nnrf_nfm_subscribers_authorized(
            nf_instance, &num_of_subscribers);

    rc = handle_nf_update(nf_instance, stream, recvmsg);

    changed = nrf_nnrf_profile_has_changed(old_status, old_recovery_time, nf_instance);
    if (old_recovery_time)
        ogs_free(old_recovery_time);

    if (rc)
        ogs_assert(true ==
            nrf_nnrf_nfm_send_nf_profile_changed(
                nf_instance, was_authorized, num_of_subscribers, changed));

    ogs_free(was_authorized);

    return rc;
}

static bool handle_nf_update(ogs_sbi_nf_instance_t *nf_instance,
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    ogs_sbi_response_t *response = NULL;
    OpenAPI_list_t *PatchItemList = NULL;
    OpenAPI_lnode_t *node;

    ogs_assert(nf_instance);
    ogs_assert(stream);
    ogs_assert(recvmsg);

    int mbs_status = 0;
    const char *mbs_detail = NULL;
    ogs_sbi_nf_service_t *shutdown_service = NULL;
    generic_patch_t generic;

    memset(&generic, 0, sizeof(generic));

    SWITCH(recvmsg->h.method)
    CASE(OGS_SBI_HTTP_METHOD_PUT)
        return nrf_nnrf_handle_nf_register(
                nf_instance, stream, recvmsg);

    CASE(OGS_SBI_HTTP_METHOD_PATCH)
        PatchItemList = recvmsg->PatchItemList;
        if (!PatchItemList) {
            ogs_error("No PatchItemList Array");
            ogs_assert(true ==
                ogs_sbi_server_send_error(
                    stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                    recvmsg, "No PatchItemList", NULL, NULL));
            return false;
        }

        /*
         * The precondition of the request: an entity-tag that is not the one of the profile makes the update fail.
         * Basis: 3GPP TS 29.510 V19.8.0, clause 5.2.2.3.1B.
         */
        if (if_match_is_fulfilled(nf_instance, recvmsg->http.if_match) == false) {
            ogs_error("[%s] NFUpdate refused: the entity-tag does not match [%s]",
                    nf_instance->id, recvmsg->http.if_match);
            ogs_assert(true == ogs_sbi_server_send_error(
                stream, OGS_SBI_HTTP_STATUS_PRECONDITION_FAILED, recvmsg,
                "Precondition Failed", "The entity-tag of the NF profile is not the one of If-Match", NULL));
            return false;
        }

        /*
         * The items for the mbsSessionList of an MbSmfInfo are applied
         * together with the others or not at all: they are checked here, and
         * kept after the loop, when nothing else has failed.
         */
        mbs_status = ogs_nnrf_handle_mb_smf_patch(
                nf_instance, PatchItemList, false, &mbs_detail);
        if (mbs_status) {
            ogs_error("[%s] NFUpdate of the mbsSessionList refused [%d:%s]",
                    nf_instance->id, mbs_status, mbs_detail);
            ogs_assert(true == ogs_sbi_server_send_error(
                stream, mbs_status, recvmsg,
                "Invalid mbSmfInfoList update", mbs_detail, NULL));
            return false;
        }

        /* the shutdownTime items too are applied together with the others or not at all */
        mbs_status = handle_shutdown_time_patch(
                nf_instance, PatchItemList, false, &mbs_detail);
        if (mbs_status) {
            ogs_error("[%s] NFUpdate of the shutdownTime refused [%d:%s]",
                    nf_instance->id, mbs_status, mbs_detail);
            ogs_assert(true == ogs_sbi_server_send_error(
                stream, mbs_status, recvmsg,
                "Invalid shutdownTime update", mbs_detail, NULL));
            return false;
        }

        /* the plmnList items too are applied together with the others or not at all */
        mbs_status = handle_plmn_list_patch(
                nf_instance, PatchItemList, false, &mbs_detail);
        if (mbs_status) {
            ogs_error("[%s] NFUpdate of the plmnList refused [%d:%s]",
                    nf_instance->id, mbs_status, mbs_detail);
            ogs_assert(true == ogs_sbi_server_send_error(
                stream, mbs_status, recvmsg,
                "Invalid plmnList update", mbs_detail, NULL));
            return false;
        }

        /* the items for the other parameters and the NF services are applied together with the others or not at all */
        mbs_status = generic_patch_prepare(
                nf_instance, PatchItemList, &generic, &mbs_detail);
        if (mbs_status) {
            ogs_error("[%s] NFUpdate refused [%d:%s]",
                    nf_instance->id, mbs_status, mbs_detail);
            ogs_assert(true == ogs_sbi_server_send_error(
                stream, mbs_status, recvmsg,
                "Invalid NF profile update", mbs_detail, NULL));
            return false;
        }

        /* Iterate through the PatchItemList */
        OpenAPI_list_for_each(PatchItemList, node) {
            OpenAPI_patch_item_t *patch_item = node->data;
            if (!patch_item) {
                generic_patch_free(&generic);
                ogs_error("No PatchItem");
                ogs_assert(true == ogs_sbi_server_send_error(
                    stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg,
                    "No PatchItem", NULL, NULL));
                return false;
            }

            if (ogs_nnrf_is_mb_smf_info_list_path(patch_item->path))
                continue;

            /* applied after the loop, when nothing else has failed */
            if (is_generic_patch_item(nf_instance, patch_item))
                continue;
            if (is_plmn_list_item(patch_item))
                continue;
            if (shutdown_time_target(nf_instance, patch_item->path,
                        &shutdown_service) &&
                    (patch_item->op == OpenAPI_patch_operation_add ||
                     patch_item->op == OpenAPI_patch_operation__remove ||
                     patch_item->op == OpenAPI_patch_operation_replace))
                continue;

            if (patch_item->op != OpenAPI_patch_operation_replace) {
                ogs_error("Unknown PatchItem.Operation [%s]",
                        OpenAPI_patch_operation_ToString(patch_item->op));
                continue;
            }

            SWITCH(patch_item->path)
            CASE(OGS_SBI_PATCH_PATH_NF_STATUS)
                /* the status the NF says it has is the one of its profile */
                if (patch_item->value && patch_item->value->json &&
                        cJSON_IsString(patch_item->value->json)) {
                    OpenAPI_nf_status_e nf_status =
                        OpenAPI_nf_status_FromString(
                            patch_item->value->json->valuestring);

                    if (nf_status)
                        nf_instance->nf_status = nf_status;
                    else
                        ogs_error("Unknown nfStatus [%s]",
                                patch_item->value->json->valuestring);
                }
                break;
            CASE(OGS_SBI_PATCH_PATH_LOAD)
                break;
            DEFAULT
                ogs_error("Unknown PatchItem.Path [%s]", patch_item->path);
            END
        }

        /* nothing failed: the items of the other parameters, the mbsSessionList, shutdownTime and plmnList items are kept */
        if (generic_patch_commit(nf_instance, &generic) == false) {
            ogs_assert(true == ogs_sbi_server_send_error(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg,
                "Invalid NF profile update", "The NF profile cannot be kept", NULL));
            return false;
        }
        mbs_status = ogs_nnrf_handle_mb_smf_patch(
                nf_instance, PatchItemList, true, &mbs_detail);
        ogs_assert(mbs_status == 0);
        mbs_status = handle_shutdown_time_patch(
                nf_instance, PatchItemList, true, &mbs_detail);
        ogs_assert(mbs_status == 0);
        mbs_status = handle_plmn_list_patch(
                nf_instance, PatchItemList, true, &mbs_detail);
        ogs_assert(mbs_status == 0);

        /* the entity-tag of the profile as it is now goes in the response of an update, not in that of the Heart-Beat */
        if (!is_heart_beat(PatchItemList))
            recvmsg->http.etag = profile_etag(nf_instance);
        response = ogs_sbi_build_response(
                recvmsg, OGS_SBI_HTTP_STATUS_NO_CONTENT);
        ogs_assert(response);
        if (recvmsg->http.etag) {
            ogs_free(recvmsg->http.etag);
            recvmsg->http.etag = NULL;
        }
        ogs_assert(true == ogs_sbi_server_send_response(stream, response));
        break;

    DEFAULT
        ogs_error("[%s] Invalid HTTP method [%s]",
                nf_instance->id, recvmsg->h.method);
        ogs_assert_if_reached();
    END

    return true;
}

bool nrf_nnrf_handle_nf_status_subscribe(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    bool rc;
    int status;
    ogs_sbi_response_t *response = NULL;
    OpenAPI_subscription_data_t *SubscriptionData = NULL;
    OpenAPI_subscr_cond_t *SubscrCond = NULL;
    ogs_sbi_subscription_data_t *subscription_data = NULL;
    ogs_sbi_client_t *client = NULL;
    OpenAPI_uri_scheme_e scheme = OpenAPI_uri_scheme_NULL;
    char *fqdn = NULL;
    uint16_t fqdn_port = 0;
    ogs_sockaddr_t *addr = NULL, *addr6 = NULL;

    ogs_sbi_server_t *server = NULL;
    ogs_sbi_header_t header;

    ogs_uuid_t uuid;
    char id[OGS_UUID_FORMATTED_LENGTH + 1];

    ogs_assert(stream);
    ogs_assert(recvmsg);

    if (recvmsg->h.resource.component[1]) {
        ogs_error("Invalid POST Format [%s]",
                recvmsg->h.resource.component[1]);
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                recvmsg, "Invalid POST Format",
                recvmsg->h.resource.component[1], NULL));
        return false;
    }

    SubscriptionData = recvmsg->SubscriptionData;
    if (!SubscriptionData) {
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                recvmsg, "No SubscriptionData", NULL, NULL));
        return false;
    }

    if (!SubscriptionData->nf_status_notification_uri) {
        ogs_error("No nfStatusNotificationUri");
        ogs_assert(true ==
            ogs_sbi_server_send_error(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                recvmsg, "No SubscriptionData", "NFStatusNotificationURL",
                NULL));
        return false;
    }

    ogs_uuid_get(&uuid);
    ogs_uuid_format(id, &uuid);

    subscription_data = ogs_sbi_subscription_data_add();
    if (!subscription_data) {
        ogs_error("ogs_sbi_subscription_data_add() failed");
        ogs_assert(true ==
            ogs_sbi_server_send_error(
                stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR,
                recvmsg, "No subscription data available", NULL, NULL));
        return false;
    }

    ogs_sbi_subscription_data_set_id(subscription_data, id);
    ogs_assert(subscription_data->id);

    subscription_data->req_nf_type = SubscriptionData->req_nf_type;
    if (SubscriptionData->req_nf_instance_id) {
        subscription_data->req_nf_instance_id =
            ogs_strdup(SubscriptionData->req_nf_instance_id);
        if (!subscription_data->req_nf_instance_id) {
            ogs_error("ogs_strdup() failed");
            ogs_sbi_subscription_data_remove(subscription_data);
            return false;
        }
    }

    /* the NRF authorizes the subscription with what the subscriber says about itself */
    ogs_nnrf_nfm_handle_subscription_requester(
            subscription_data, SubscriptionData);

    if (SubscriptionData->subscription_id) {
        ogs_warn("[%s] NF should not send SubscriptionID",
                SubscriptionData->subscription_id);
        ogs_free(SubscriptionData->subscription_id);
    }
    SubscriptionData->subscription_id = ogs_strdup(subscription_data->id);
    if (!SubscriptionData->subscription_id) {
        ogs_error("ogs_strdup() failed");
        ogs_sbi_subscription_data_remove(subscription_data);
        return false;
    }

    if (SubscriptionData->requester_features) {
        subscription_data->requester_features =
            ogs_uint64_from_string_hexadecimal(
                    SubscriptionData->requester_features);

        /* No need to send SubscriptionData->requester_features to the NF */
        ogs_free(SubscriptionData->requester_features);
        SubscriptionData->requester_features = NULL;
    } else {
        subscription_data->requester_features = 0;
    }

    OGS_SBI_FEATURES_SET(subscription_data->nrf_supported_features,
            OGS_SBI_NNRF_NFM_SERVICE_MAP);
    SubscriptionData->nrf_supported_features =
        ogs_uint64_to_string(subscription_data->nrf_supported_features);
    if (!SubscriptionData->nrf_supported_features) {
        ogs_error("ogs_strdup() failed");
        ogs_sbi_subscription_data_remove(subscription_data);
        return false;
    }

    SubscrCond = SubscriptionData->subscr_cond;
    if (SubscrCond) {

    /* Issue #2630 : The format of subscrCond is invalid. Must be 'oneOf'. */
        if (SubscrCond->nf_type && SubscrCond->service_name) {
            ogs_error("SubscrCond must be either an NF type or a service name");
            ogs_sbi_subscription_data_remove(subscription_data);
            ogs_assert(true ==
                ogs_sbi_server_send_error(
                    stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                    recvmsg, "SubscrCond must be either an NF type or a service name",
                    NULL, NULL));
            return false;
        }

        if (SubscrCond->nf_type)
            subscription_data->subscr_cond.nf_type = SubscrCond->nf_type;
        else if (SubscrCond->service_name)
            subscription_data->subscr_cond.service_name =
                SubscrCond->service_name;
        else if (SubscrCond->nf_instance_id)
            subscription_data->subscr_cond.nf_instance_id = 
                ogs_strdup(SubscrCond->nf_instance_id);
        else {
            ogs_error("Requested SubscrCond is not supported yet");
            ogs_sbi_subscription_data_remove(subscription_data);
            ogs_assert(true ==
                ogs_sbi_server_send_error(
                    stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                    recvmsg, "Requested SubscrCond is not supported yet",
                    NULL, NULL));
            return false;
        }
    } else {
        ogs_error("No SubscrCond found in NF Subscription message");
        ogs_sbi_subscription_data_remove(subscription_data);
        ogs_assert(true ==
            ogs_sbi_server_send_error(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                recvmsg, "No SubscrCond found in NF Subscription message",
                NULL, NULL));
        return false;
    }

    subscription_data->notification_uri =
            ogs_strdup(SubscriptionData->nf_status_notification_uri);
    ogs_assert(subscription_data->notification_uri);

    rc = ogs_sbi_getaddr_from_uri(&scheme, &fqdn, &fqdn_port, &addr, &addr6,
            subscription_data->notification_uri);
    if (rc == false || scheme == OpenAPI_uri_scheme_NULL) {
        ogs_assert(true ==
            ogs_sbi_server_send_error(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                recvmsg, "Invalid URI", subscription_data->notification_uri,
                NULL));
        ogs_sbi_subscription_data_remove(subscription_data);
        return false;
    }

    client = ogs_sbi_client_find(scheme, fqdn, fqdn_port, addr, addr6);
    if (!client) {
        ogs_debug("%s: ogs_sbi_client_add()", OGS_FUNC);
        client = ogs_sbi_client_add(scheme, fqdn, fqdn_port, addr, addr6);
        if (!client) {
            ogs_error("ogs_sbi_client_add() failed");
            ogs_assert(true ==
                ogs_sbi_server_send_error(
                    stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR,
                    recvmsg, "No SBI client available",
                    subscription_data->notification_uri, NULL));
            ogs_free(fqdn);
            ogs_freeaddrinfo(addr);
            ogs_freeaddrinfo(addr6);
            ogs_sbi_subscription_data_remove(subscription_data);
            return false;
        }
    }
    OGS_SBI_SETUP_CLIENT(subscription_data, client);

    ogs_free(fqdn);
    ogs_freeaddrinfo(addr);
    ogs_freeaddrinfo(addr6);

    /*
     * The NRF validity is initially set in configuration.
     */
    subscription_data->validity_duration =
        ogs_time_from_sec(
                ogs_local_conf()->time.subscription.validity_duration);

    if (subscription_data->validity_duration) {
        SubscriptionData->validity_time = ogs_sbi_localtime_string(
            ogs_time_now() + subscription_data->validity_duration);
        ogs_assert(SubscriptionData->validity_time);

        if (!subscription_data->t_validity) {
            subscription_data->t_validity =
                ogs_timer_add(ogs_app()->timer_mgr,
                    nrf_timer_subscription_validity, subscription_data);
            ogs_assert(subscription_data->t_validity);
        }
        ogs_timer_start(subscription_data->t_validity,
                subscription_data->validity_duration);
    }

    ogs_info("[%s] Subscription created until %s "
            "[duration:%lld,validity:%d.%06d]",
            subscription_data->id,
            SubscriptionData->validity_time,
            (long long)subscription_data->validity_duration,
            (int)ogs_time_sec(subscription_data->validity_duration),
            (int)ogs_time_usec(subscription_data->validity_duration));

    /* Location */
    server = ogs_sbi_server_from_stream(stream);
    ogs_assert(server);

    memset(&header, 0, sizeof(header));
    header.service.name =
        OpenAPI_service_name_ToString(OpenAPI_service_name_nnrf_nfm);
    header.api.version = (char *)OGS_SBI_API_V1;
    header.resource.component[0] =
        (char *)OGS_SBI_RESOURCE_NAME_SUBSCRIPTIONS;
    header.resource.component[1] = subscription_data->id;

    recvmsg->http.location = ogs_sbi_server_uri(server, &header);

    status = OGS_SBI_HTTP_STATUS_CREATED;

    response = ogs_sbi_build_response(recvmsg, status);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));

    if (recvmsg->http.location)
        ogs_free(recvmsg->http.location);

    return true;
}

bool nrf_nnrf_handle_nf_status_update(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    ogs_sbi_response_t *response = NULL;

    OpenAPI_list_t *PatchItemList = NULL;
    OpenAPI_lnode_t *node;

    ogs_sbi_message_t sendmsg;
    OpenAPI_subscription_data_t SubscriptionData;
    char *validity_time = NULL;

    ogs_sbi_subscription_data_t *subscription_data = NULL;

    ogs_time_t time, validity;

    ogs_assert(stream);
    ogs_assert(recvmsg);

    memset(&SubscriptionData, 0, sizeof(SubscriptionData));

    if (!recvmsg->h.resource.component[1]) {
        ogs_error("No SubscriptionId");
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream,
                OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                recvmsg, "No SubscriptionId", NULL, NULL));
        return false;
    }

    subscription_data = ogs_sbi_subscription_data_find(
            recvmsg->h.resource.component[1]);
    if (!subscription_data) {
        ogs_error("[%s] Not found", recvmsg->h.resource.component[1]);
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream,
                OGS_SBI_HTTP_STATUS_NOT_FOUND,
                recvmsg, "Not found", recvmsg->h.resource.component[1],
                NULL));
        return false;
    }
    ogs_assert(subscription_data->id);

    PatchItemList = recvmsg->PatchItemList;
    if (!PatchItemList) {
        ogs_error("[%s] No PatchItemList Array", subscription_data->id);
        ogs_assert(true ==
            ogs_sbi_server_send_error(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                recvmsg, "No PatchItemList", subscription_data->id,
                NULL));
        return false;
    }

    OpenAPI_list_for_each(PatchItemList, node) {
        OpenAPI_patch_item_t *patch_item = node->data;
        if (!patch_item) {
            ogs_error("No PatchItem");
            ogs_assert(true ==
                ogs_sbi_server_send_error(stream,
                    OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                    recvmsg, "No PatchItem", NULL, NULL));
            return false;
        }

        if (patch_item->op != OpenAPI_patch_operation_replace) {
            ogs_error("Unknown PatchItem.Operation [%s]",
                    OpenAPI_patch_operation_ToString(patch_item->op));
            continue;
        }

        SWITCH(patch_item->path)
        CASE(OGS_SBI_PATCH_PATH_VALIDITY_TIME)
            if (patch_item->value && patch_item->value->json)
                validity_time =
                    cJSON_GetStringValue(patch_item->value->json);
            break;
        DEFAULT
            ogs_error("Unknown PatchItem.Path [%s]", patch_item->path);
        END
    }

    if (!validity_time) {
        ogs_error("[%s] No validityTime", subscription_data->id);
        ogs_assert(true ==
            ogs_sbi_server_send_error(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                recvmsg, "No validityTime", subscription_data->id,
                NULL));
        return false;
    }

    if (ogs_sbi_time_from_string(&time, validity_time) == false) {
        ogs_error("[%s] Subscription updated until %s [parser error]",
                subscription_data->id, validity_time);
        ogs_assert(true ==
            ogs_sbi_server_send_error(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                recvmsg, "parse error", subscription_data->id,
                validity_time));
        return false;
    }

    validity = time - ogs_time_now();
    if (validity < 0) {
        ogs_error("[%s] Subscription updated until %s [validity:%d.%06d]",
                subscription_data->id, validity_time,
                (int)ogs_time_sec(validity), (int)ogs_time_usec(validity));
        ogs_assert(true ==
            ogs_sbi_server_send_error(
                stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                recvmsg, "invalid validity", subscription_data->id,
                validity_time));
        return false;
    }

    /*
     * The NRF validity is updated if NF sent the PATCH Request.
     */
    subscription_data->validity_duration =
        /* Normalize seconds */
        ogs_time_from_sec(ogs_time_to_sec(validity));

    if (!subscription_data->t_validity) {
        subscription_data->t_validity =
            ogs_timer_add(ogs_app()->timer_mgr,
                nrf_timer_subscription_validity, subscription_data);
        ogs_assert(subscription_data->t_validity);
    }
    ogs_timer_start(subscription_data->t_validity,
            subscription_data->validity_duration);

    ogs_info("[%s] Subscription updated until %s "
            "[duration:%lld,validity:%d.%06d]",
            subscription_data->id, validity_time,
            (long long)subscription_data->validity_duration,
            (int)ogs_time_sec(subscription_data->validity_duration),
            (int)ogs_time_usec(subscription_data->validity_duration));

    /* To send SubscriptionData to the NF */
    memset(&sendmsg, 0, sizeof(sendmsg));

#if 0 /* Use HTTP_STATUS_NO_CONTENT(204) instead of HTTP_STATUS_OK(200) */
    sendmsg.SubscriptionData = &SubscriptionData;

    /* Mandatory */
    SubscriptionData.nf_status_notification_uri =
        subscription_data->notification_uri;

    /* Validity Time */
    SubscriptionData.validity_time = ogs_sbi_localtime_string(
        ogs_time_now() + subscription_data->validity_duration);
    ogs_assert(SubscriptionData.validity_time);

    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_OK);
#else
    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_NO_CONTENT);
#endif
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));

    ogs_free(SubscriptionData.validity_time);

    return true;
}

bool nrf_nnrf_handle_nf_status_unsubscribe(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    ogs_sbi_response_t *response = NULL;
    ogs_sbi_subscription_data_t *subscription_data = NULL;

    ogs_assert(stream);
    ogs_assert(recvmsg);

    if (!recvmsg->h.resource.component[1]) {
        ogs_error("No SubscriptionId");
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream,
                OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                recvmsg, "No SubscriptionId", NULL, NULL));
        return false;
    }

    subscription_data = ogs_sbi_subscription_data_find(
            recvmsg->h.resource.component[1]);
    if (!subscription_data) {
        ogs_error("[%s] Not found", recvmsg->h.resource.component[1]);
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream,
                OGS_SBI_HTTP_STATUS_NOT_FOUND,
                recvmsg, "Not found", recvmsg->h.resource.component[1],
                NULL));
        return false;
    }

    ogs_info("[%s] Removing local subscription data after NRF unsubscribe "
            "[duration:%lld,validity:%d.%06d]",
            subscription_data->id,
            (long long)subscription_data->validity_duration,
            (int)ogs_time_sec(subscription_data->validity_duration),
            (int)ogs_time_usec(subscription_data->validity_duration));

    ogs_assert(subscription_data->id);
    ogs_sbi_subscription_data_remove(subscription_data);

    response = ogs_sbi_build_response(
            recvmsg, OGS_SBI_HTTP_STATUS_NO_CONTENT);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));

    return true;
}

bool nrf_nnrf_handle_nf_list_retrieval(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    ogs_sbi_message_t sendmsg;
    ogs_sbi_server_t *server = NULL;
    ogs_sbi_response_t *response = NULL;
    ogs_sbi_nf_instance_t *nf_instance = NULL;
    int i = 0;

    ogs_sbi_links_t *links = NULL;
    OpenAPI_lnode_t *node = NULL;

    ogs_assert(stream);
    server = ogs_sbi_server_from_stream(stream);
    ogs_assert(recvmsg);

    links = ogs_calloc(1, sizeof(*links));
    ogs_assert(links);

    links->items = OpenAPI_list_create();
    ogs_assert(links->items);

    links->self = ogs_sbi_server_uri(server, &recvmsg->h);

    i = 0;
    ogs_list_for_each(&ogs_sbi_self()->nf_instance_list, nf_instance) {
        if (NF_INSTANCE_EXCLUDED_FROM_DISCOVERY(nf_instance))
            continue;

        if (recvmsg->param.nf_type &&
            recvmsg->param.nf_type != nf_instance->nf_type)
            continue;

        if (!recvmsg->param.limit ||
             (recvmsg->param.limit && i < recvmsg->param.limit)) {
            char *str = ogs_msprintf("%s/%s", links->self, nf_instance->id);
            ogs_assert(str);
            OpenAPI_list_add(links->items, str);
        }

        i++;
    }

    ogs_assert(links->self);

    memset(&sendmsg, 0, sizeof(sendmsg));
    sendmsg.links = links;
    sendmsg.http.content_type = (char *)OGS_SBI_CONTENT_3GPPHAL_TYPE;

    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_OK);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));

    OpenAPI_list_for_each(links->items, node) {
        if (!node->data) continue;
        ogs_free(node->data);
    }
    OpenAPI_list_free(links->items);
    ogs_free(links->self);
    ogs_free(links);

    return true;
}

bool nrf_nnrf_handle_nf_profile_retrieval(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;
    ogs_sbi_nf_instance_t *nf_instance = NULL;

    ogs_assert(stream);
    ogs_assert(recvmsg);

    ogs_assert(recvmsg->h.resource.component[1]);
    nf_instance = ogs_sbi_nf_instance_find(recvmsg->h.resource.component[1]);
    if (!nf_instance) {
        ogs_error("Not found [%s]", recvmsg->h.resource.component[1]);
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream,
                OGS_SBI_HTTP_STATUS_NOT_FOUND,
                recvmsg, "Not found", recvmsg->h.resource.component[1],
                NULL));
        return false;
    }

    memset(&sendmsg, 0, sizeof(sendmsg));

    /*
     * Why: the NF services go in the map nfServiceList only to a consumer that says it supports the Service-Map feature, and in the
     * array nfServices to any other.
     * Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.2.2 (NOTE 15).
     */
    sendmsg.NFProfile = ogs_nnrf_nfm_build_nf_profile(
            nf_instance, OpenAPI_service_name_NULL, NULL,
            recvmsg->param.discovery_option &&
            OGS_SBI_FEATURES_IS_SET(
                recvmsg->param.discovery_option->requester_features,
                OGS_SBI_NNRF_NFM_SERVICE_MAP) ? true : false);
    if (!sendmsg.NFProfile) {
        ogs_error("ogs_nnrf_nfm_build_nf_profile() failed");
        return false;
    }

    sendmsg.http.etag = profile_etag(nf_instance);
    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_OK);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));

    if (sendmsg.http.etag)
        ogs_free(sendmsg.http.etag);
    ogs_nnrf_nfm_free_nf_profile(sendmsg.NFProfile);

    return true;
}

/*
 * The NF services of the profile that the NRF returns are those that allow the requester: the NFService that does not is taken out,
 * with the entry of its map when the profile has an nfServiceList.
 * Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.2.3, NOTE 5.
 */
static void drop_services_that_refuse(
        OpenAPI_nf_profile_t *NFProfile, ogs_sbi_nf_instance_t *nf_instance,
        OpenAPI_nf_type_e requester_nf_type, ogs_sbi_discovery_option_t *discovery_option)
{
    OpenAPI_list_t **lists[2] = { &NFProfile->nf_services, &NFProfile->nf_service_list };
    int l;

    for (l = 0; l < 2; l++) {
        OpenAPI_list_t *list = *lists[l], *kept = NULL;
        OpenAPI_lnode_t *node = NULL;
        bool dropped = false;

        if (!list)
            continue;
        kept = OpenAPI_list_create();
        ogs_assert(kept);
        OpenAPI_list_for_each(list, node) {
            OpenAPI_map_t *map = l == 1 ? node->data : NULL;
            OpenAPI_nf_service_t *NFService = l == 1 ? (map ? map->value : NULL) : node->data;
            ogs_sbi_nf_service_t *nf_service = NFService && NFService->service_instance_id ?
                ogs_sbi_nf_service_find_by_id(nf_instance, NFService->service_instance_id) : NULL;

            if (nf_service && ogs_sbi_nf_service_requester_is_authorized(
                        nf_instance, nf_service, requester_nf_type, discovery_option) == false) {
                dropped = true;
                ogs_nnrf_nfm_free_nf_service(NFService);
                if (map)
                    ogs_free(map);      /* its key is the id of the NF service of the NF instance */
                continue;
            }
            OpenAPI_list_add(kept, node->data);
        }
        if (!dropped) {
            OpenAPI_list_free(kept);
            continue;
        }
        OpenAPI_list_free(list);
        *lists[l] = kept->count ? kept : NULL;
        if (!kept->count)
            OpenAPI_list_free(kept);
    }
}

bool nrf_nnrf_handle_nf_discover(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;
    ogs_sbi_nf_instance_t *nf_instance = NULL;
    ogs_sbi_discovery_option_t *discovery_option = NULL;

    OpenAPI_search_result_t *SearchResult = NULL;
    OpenAPI_nf_profile_t *NFProfile = NULL;
    OpenAPI_lnode_t *node = NULL;
    int i, pass;
    uint32_t required = 0;

    ogs_assert(stream);
    ogs_assert(recvmsg);

    if (!recvmsg->param.target_nf_type) {
        ogs_error("No target-nf-type [%s]", recvmsg->h.uri);
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                recvmsg, "No target-nf-type", NULL, NULL));
        return false;
    }
    if (!recvmsg->param.requester_nf_type) {
        ogs_error("No requester-nf-type [%s]", recvmsg->h.uri);
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                recvmsg, "No requester-nf-type", NULL, NULL));
        return false;
    }

    ogs_debug("NF-Discover : Requester[%s] Target[%s]",
            OpenAPI_nf_type_ToString(recvmsg->param.requester_nf_type),
            OpenAPI_nf_type_ToString(recvmsg->param.target_nf_type));

    if (recvmsg->param.discovery_option)
        discovery_option = recvmsg->param.discovery_option;

    if (discovery_option) {
        if (discovery_option->target_nf_instance_id) {
            ogs_debug("target-nf-instance-id[%s]",
                discovery_option->target_nf_instance_id);
        }
        if (discovery_option->requester_nf_instance_id) {
            ogs_debug("requester-nf-instance-id[%s]",
                discovery_option->requester_nf_instance_id);
        }
        if (discovery_option->num_of_service_names) {
            for (i = 0; i < discovery_option->num_of_service_names; i++)
                ogs_debug("[%d] service-names[%s]", i,
                        OpenAPI_service_name_ToString(
                            discovery_option->service_names[i]));
        }
        if (discovery_option->num_of_snssais) {
            for (i = 0; i < discovery_option->num_of_snssais; i++)
                ogs_debug("[%d] snssais[SST:%d SD:0x%x]", i,
                        discovery_option->snssais[i].sst,
                        discovery_option->snssais[i].sd.v);
        }
        if (discovery_option->dnn) {
            ogs_debug("dnn[%s]", discovery_option->dnn);
        }
        if (discovery_option->tai_presence) {
            ogs_debug("tai[PLMN_ID:%06x,TAC:%d]",
                        ogs_plmn_id_hexdump(
                            &discovery_option->tai.plmn_id),
                        discovery_option->tai.tac.v);
        }
        if (discovery_option->num_of_tai_list) {
            for (i = 0; i < discovery_option->num_of_tai_list; i++)
                ogs_debug("[%d] tai-list[PLMN_ID:%06x,TAC:%d]", i,
                        ogs_plmn_id_hexdump(
                            &discovery_option->tai_list[i].plmn_id),
                        discovery_option->tai_list[i].tac.v);
        }
        if (discovery_option->supported_features) {
            ogs_debug("supported-features[0x%llx]",
                (long long)discovery_option->supported_features);
        }
        if (discovery_option->guami_presence) {
            ogs_debug("guami[PLMN_ID:%06x,AMF_ID:%x]",
                        ogs_plmn_id_hexdump(
                            &discovery_option->guami.plmn_id),
                        ogs_amf_id_hexdump(
                            &discovery_option->guami.amf_id));
        }
        if (discovery_option->num_of_target_plmn_list) {
            for (i = 0; i < discovery_option->num_of_target_plmn_list; i++)
                ogs_debug("[%d] target-plmn-list[MCC:%03d,MNC:%03d]", i,
                    ogs_plmn_id_mcc(
                        &discovery_option->target_plmn_list[i]),
                    ogs_plmn_id_mnc(
                        &discovery_option->target_plmn_list[i]));
        }
        if (discovery_option->num_of_requester_plmn_list) {
            for (i = 0; i < discovery_option->num_of_requester_plmn_list; i++)
                ogs_debug("[%d] requester-plmn-list[MCC:%03d,MNC:%03d]", i,
                    ogs_plmn_id_mcc(
                        &discovery_option->requester_plmn_list[i]),
                    ogs_plmn_id_mnc(
                        &discovery_option->requester_plmn_list[i]));
        }
        if (discovery_option->hnrf_uri) {
            ogs_debug("hnrf_uri[%s]", discovery_option->hnrf_uri);
        }
        if (discovery_option->requester_features) {
            ogs_debug("requester-features[0x%llx]",
                (long long)discovery_option->requester_features);
        }
    }

    /*
     * TS 33.518 4.2.2.2.1 - NF discovery authorization for specific slice
     *
     * When the discovery request carries S-NSSAI filters, verify that the
     * requesting NF is authorized for those slices.  The requester's
     * registered sNssais (from its NFProfile) define the set of slices
     * it may legitimately query.  If the requester registered with sNssais
     * and none of the requested slices match, reject with 403 Forbidden.
     */
    if (discovery_option &&
            discovery_option->num_of_snssais &&
            discovery_option->requester_nf_instance_id) {

        ogs_sbi_nf_instance_t *requester = NULL;

        requester = ogs_sbi_nf_instance_find(
                        discovery_option->requester_nf_instance_id);
        if (requester && requester->num_of_s_nssai) {
            bool authorized = false;
            int ri, qi;

            for (qi = 0; qi < discovery_option->num_of_snssais; qi++) {
                for (ri = 0; ri < requester->num_of_s_nssai; ri++) {
                    if (discovery_option->snssais[qi].sst ==
                            requester->s_nssai[ri].sst &&
                        discovery_option->snssais[qi].sd.v ==
                            requester->s_nssai[ri].sd.v) {
                        authorized = true;
                        break;
                    }
                }
                if (authorized) break;
            }

            if (!authorized) {
                ogs_error("NF [%s] not authorized for requested S-NSSAI",
                        discovery_option->requester_nf_instance_id);
                ogs_assert(true ==
                    ogs_sbi_server_send_error(stream,
                        OGS_SBI_HTTP_STATUS_FORBIDDEN,
                        recvmsg,
                        "Requester not authorized for requested S-NSSAI",
                        discovery_option->requester_nf_instance_id, NULL));
                return false;
            }
        }
    }

    SearchResult = ogs_calloc(1, sizeof(*SearchResult));
    ogs_assert(SearchResult);

    ogs_assert(ogs_local_conf()->time.nf_instance.validity_duration);
    SearchResult->validity_period =
        ogs_local_conf()->time.nf_instance.validity_duration;
    ogs_assert(SearchResult->validity_period);

    SearchResult->nf_instances = OpenAPI_list_create();
    ogs_assert(SearchResult->nf_instances);

    /* the preferences of the query that the NFs returned have to meet: those that some NF meets, when some NF meets all of them */
    required = discovery_option ?
        ogs_sbi_discovery_required_preferences(
                recvmsg->param.target_nf_type,
                recvmsg->param.requester_nf_type, discovery_option) : 0;

    i = 0;
    pass = 0;
again:
    ogs_list_for_each(&ogs_sbi_self()->nf_instance_list, nf_instance) {
        if (NF_INSTANCE_EXCLUDED_FROM_DISCOVERY(nf_instance))
            continue;

        /*
         * The collocated MB-SMF has a profile of its own: only the target NF type matches.
         * Basis: 3GPP TS 29.510 V19.8.0, clause 5.3.2.2.2.
         */
        if (nf_instance->nf_type != recvmsg->param.target_nf_type)
            continue;

        /*
         * Why: an NF instance whose nfStatus is SUSPENDED or UNDISCOVERABLE cannot be discovered by other NFs.
         * Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.3.7.
         */
        if (ogs_sbi_nf_instance_is_discoverable(nf_instance) == false)
            continue;

        /*
         * Why: the type, the PLMN, the NF domain and the slices of the requester have to be allowed by the NF services of the NF
         * that the query asks for (by the profile of the NF for what a service does not have).
         * Basis: 3GPP TS 29.510 V19.8.0, clause 6.2.3.2.3.1, NOTE 12, and clause 6.1.6.2.3, NOTE 5.
         */
        if (ogs_sbi_nf_instance_allows_requester(
                nf_instance, recvmsg->param.requester_nf_type, discovery_option) == false)
            continue;

        /* the second pass names the AMFs that act as a backup for the GUAMI (see below) */
        if (discovery_option &&
            (pass == 0 ?
                ogs_sbi_discovery_option_is_matched(
                    nf_instance,
                    recvmsg->param.requester_nf_type,
                    discovery_option) :
                ogs_sbi_discovery_option_is_backup_amf_matched(
                    nf_instance,
                    recvmsg->param.requester_nf_type,
                    discovery_option)) == false)
            continue;

        /* the NFs that meet the preferences of the query, when some NF does */
        if (pass == 0 && required &&
                (required & ~ogs_sbi_discovery_option_preferences_met(
                                nf_instance, discovery_option)) != 0)
            continue;

        if (recvmsg->param.limit && i >= recvmsg->param.limit)
            break;

        ogs_info("[%s:%d] NF-Discovered [NF-Type:%s,NF-Status:%s,"
                "IPv4:%d,IPv6:%d,FQDN:%s]", nf_instance->id, i,
                OpenAPI_nf_type_ToString(nf_instance->nf_type),
                OpenAPI_nf_status_ToString(nf_instance->nf_status),
                nf_instance->num_of_ipv4, nf_instance->num_of_ipv6,
                nf_instance->fqdn ? nf_instance->fqdn : "NULL");

        NFProfile = ogs_nnrf_nfm_build_nf_profile(
                nf_instance, OpenAPI_service_name_NULL, discovery_option,
                discovery_option &&
                OGS_SBI_FEATURES_IS_SET(
                    discovery_option->requester_features,
                    OGS_SBI_NNRF_DISC_SERVICE_MAP) ? true : false);

        if (!NFProfile) {
            ogs_error("No NFProfile");
            continue;
        }

        /* the NF services that do not allow the requester are not in the profile returned */
        drop_services_that_refuse(NFProfile, nf_instance, recvmsg->param.requester_nf_type, discovery_option);

        /*
         * TS 29.510 V19.8.0 table 6.2.6.2.2-1: “NF instance profiles included in this IE shall not contain authorization attributes
         * (such as the "allowedXXX" attributes of the NFProfile or NFService data types).” The NF instances were selected with their
         * complete profiles.
         */
        ogs_nnrf_nfm_remove_authorization_attributes(NFProfile);
        OpenAPI_list_add(SearchResult->nf_instances, NFProfile);

        i++;
    }

    /*
     * No AMF that serves the GUAMI is available (it failed, or it is removed as planned): the AMFs that act as a backup
     * for it are returned.
     * Basis: 3GPP TS 29.510 V19.8.0, clause 6.2.3.2.3.1.
     */
    if (pass == 0 && i == 0 && discovery_option &&
            discovery_option->guami_presence &&
            recvmsg->param.target_nf_type == OpenAPI_nf_type_AMF) {
        pass = 1;
        goto again;
    }

    if (recvmsg->param.limit) SearchResult->num_nf_inst_complete = i;

    memset(&sendmsg, 0, sizeof(sendmsg));

    if (SearchResult->nf_instances->count) {

        /* NF-Instances are Discovered */

        sendmsg.SearchResult = SearchResult;
        sendmsg.http.cache_control =
            ogs_msprintf("max-age=%d", SearchResult->validity_period);
        ogs_assert(sendmsg.http.cache_control);

        response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_OK);
        ogs_assert(response);
        ogs_assert(true == ogs_sbi_server_send_response(stream, response));

        goto cleanup;

    } else if (discovery_option &&
            discovery_option->num_of_target_plmn_list &&
            discovery_option->num_of_requester_plmn_list) {

        /* No Discovery, Try to find different PLMN */

        bool rc;
        ogs_sbi_nf_instance_t *nf_instance = NULL;
        ogs_sbi_client_t *client = NULL;
        ogs_sbi_request_t *request = NULL;

        nrf_assoc_t *assoc = NULL;

        ogs_list_for_each(&ogs_sbi_self()->nf_instance_list, nf_instance) {
            if (NF_INSTANCE_ID_IS_SELF(nf_instance->id))
                continue;

            if (nf_instance->nf_type != OpenAPI_nf_type_NRF)
                continue;

            if (ogs_sbi_discovery_option_target_plmn_list_is_matched(
                        nf_instance, discovery_option) == false)
                continue;

            /*
             * NRFs in Home PLMN are categorized into those with and without
             * hnrf-uri. Since Open5GS includes hnrf-uri in the Discovery
             * message, NRFs must be differentiated based on the presence or
             * absence of hnrf-uri, so the following match routine is used.
             */
            if (ogs_sbi_discovery_option_hnrf_uri_is_matched(
                        nf_instance, discovery_option) == false)
                continue;

            break;
        }

        if (!nf_instance) {
            nf_instance = ogs_sbi_nf_instance_add();
            if (!nf_instance) {
                ogs_error("Can't add NRF instance due to insufficient space");
                ogs_assert(true == ogs_sbi_server_send_error(
                        stream, OGS_SBI_HTTP_STATUS_PAYLOAD_TOO_LARGE,
                        recvmsg, "Insufficient space", NULL, NULL));
                goto cleanup;
            }
            ogs_sbi_nf_instance_set_type(nf_instance, OpenAPI_nf_type_NRF);

            /*
             * If nrf_nf_fsm_init() is not executed, nf_instance->sm is NULL.
             *
             * Since nf_instance->sm is NULL, nrf_nf_fsm_final()
             * is not executed later in nrf_context_final().
             */

            memcpy(nf_instance->plmn_id,
                    discovery_option->target_plmn_list,
                    sizeof(nf_instance->plmn_id));
            nf_instance->num_of_plmn_id =
                discovery_option->num_of_target_plmn_list;

            /*
             * NRFs with a Home PLMN can use the target_plmn information
             * to extract the FQDN. However, the standards documentation
             * describes hnrf-uri, so if hnrf-uri is included in discovery,
             * we implement it so that the FQDN of an NRF with a Home PLMN
             * is created using hnrf-uri.
             */
            if (discovery_option->hnrf_uri) {
                OpenAPI_uri_scheme_e scheme = OpenAPI_uri_scheme_NULL;
                char *fqdn = NULL;
                uint16_t fqdn_port = 0;
                ogs_sockaddr_t *addr = NULL, *addr6 = NULL;

                rc = ogs_sbi_getaddr_from_uri(
                        &scheme, &fqdn, &fqdn_port, &addr, &addr6,
                        discovery_option->hnrf_uri);
                if (rc == false || scheme == OpenAPI_uri_scheme_NULL) {
                    ogs_error("Invalid hnrf-uri [%s]",
                            discovery_option->hnrf_uri);

                    ogs_sbi_nf_instance_remove(nf_instance);

                    ogs_assert(true == ogs_sbi_server_send_error(
                            stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                            recvmsg, "Invalid hnrf-uri",
                            discovery_option->hnrf_uri, NULL));
                    goto cleanup;
                } else {
            /*
             * If there is an hnrf-uri, this value creates an nf-instance->fqdn,
             * which in turn creates a client->fqdn from the hnrf-uri.
             */
                    nf_instance->hnrf_uri =
                        ogs_strdup(discovery_option->hnrf_uri);
                    nf_instance->fqdn = ogs_strdup(fqdn);

                    ogs_free(fqdn);
                    ogs_freeaddrinfo(addr);
                    ogs_freeaddrinfo(addr6);
                }
            }

            if (!nf_instance->fqdn) {
                nf_instance->fqdn =
                    ogs_nrf_fqdn_from_plmn_id(nf_instance->plmn_id);
                ogs_assert(nf_instance->fqdn);
            }

            /*
             * At this stage, the client->fqdn is set and this is
             * passed through to the Target-apiRoot to the Home PLMN.
             *
             * As mentioned above, if there is an hnrf-uri, this value creates
             * an nf-instance->fqdn, which in turn creates a client->fqdn
             * from the hnrf-uri.
             */
            ogs_sbi_client_associate(nf_instance);

            ogs_info("New NRF [fqdn:%s, hnrf_uri:%s]",
                    nf_instance->fqdn ? nf_instance->fqdn : "NULL",
                    nf_instance->hnrf_uri ? nf_instance->hnrf_uri : "NULL");

        } else {
            ogs_info("NRF Found [fqdn:%s, hnrf_uri:%s]",
                    nf_instance->fqdn ? nf_instance->fqdn : "NULL",
                    nf_instance->hnrf_uri ? nf_instance->hnrf_uri : "NULL");
        }

        client = NF_INSTANCE_CLIENT(nf_instance);
        ogs_assert(client);

        /*
         * TS29.510
         * 5.3.2.2.3 Service Discovery in a different PLMN
         *
         * Then, steps 1-2 in Figure 5.3.2.2.3-1 are executed,
         * between the NRF in the Serving PLMN and the NRF in the Home PLMN.
         * In this step, the presence of the PLMN ID of the Home NRF
         * in the query parameter of the URI is not required.
         */
        discovery_option->num_of_target_plmn_list = 0;
        ogs_sbi_discovery_option_clear_hnrf_uri(discovery_option);

        assoc = nrf_assoc_add(stream);
        if (!assoc) {
            ogs_error("nrf_assoc_add() failed");
            ogs_assert(true == ogs_sbi_server_send_error(
                    stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR,
                    recvmsg, "nrf_assoc_add() failed", NULL, NULL));
            goto cleanup;
        }

        request = ogs_nnrf_disc_build_discover(
                    recvmsg->param.target_nf_type,
                    recvmsg->param.requester_nf_type,
                    discovery_option);
        if (!request) {
            ogs_error("ogs_nnrf_disc_build_discover() failed");
            ogs_assert(true == ogs_sbi_server_send_error(
                    stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR,
                    recvmsg, "ogs_nnrf_disc_build_discover() failed", NULL,
                    NULL));
            nrf_assoc_remove(assoc);
            goto cleanup;
        }

        rc = ogs_sbi_send_request_to_client(
                client, discover_handler, request, assoc);
        if (rc == false) {
            ogs_error("ogs_sbi_send_request_to_client");
            ogs_assert(true == ogs_sbi_server_send_error(
                    stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR,
                    recvmsg, "ogs_sbi_send_request_to_client() failed", NULL,
                    NULL));
            ogs_sbi_request_free(request);
            nrf_assoc_remove(assoc);
            goto cleanup;
        }

        ogs_sbi_request_free(request);

    } else {

        /* No Discovery */

        sendmsg.SearchResult = SearchResult;
        sendmsg.http.cache_control =
            ogs_msprintf("max-age=%d", SearchResult->validity_period);
        ogs_assert(sendmsg.http.cache_control);

        response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_OK);
        ogs_assert(response);
        ogs_assert(true == ogs_sbi_server_send_response(stream, response));

        goto cleanup;
    }

cleanup:
    OpenAPI_list_for_each(SearchResult->nf_instances, node) {
        NFProfile = node->data;
        if (NFProfile) ogs_nnrf_nfm_free_nf_profile(NFProfile);
    }
    OpenAPI_list_free(SearchResult->nf_instances);

    if (sendmsg.http.cache_control)
        ogs_free(sendmsg.http.cache_control);

    ogs_free(SearchResult);

    return true;
}

static int discover_handler(
        int status, ogs_sbi_response_t *response, void *data)
{
    int rv;
    int ret = OGS_OK;
    ogs_sbi_message_t message;

    nrf_assoc_t *assoc = data;
    ogs_sbi_stream_t *stream = NULL;

    ogs_assert(assoc);

    /*
     * Zero-init so the unified cleanup: below can always call
     * ogs_sbi_message_free() unconditionally. The free function
     * is fully NULL-guarded per field, and ogs_sbi_parse_response()
     * (via parse_header()) zeroes the struct itself on entry,
     * so this single initialization covers every goto cleanup path.
     */
    memset(&message, 0, sizeof(message));

    /*
     * Resolve the originating inbound stream (GH#4476).
     *
     * Per the lib/sbi/client.c callback convention:
     *   status == OGS_OK              -> response is non-NULL
     *   OGS_DONE / TIMEUP / ERROR     -> response is NULL
     *
     * The stream may already be gone if the original inter-PLMN
     * client RST_STREAM'd or timed out before this (possibly
     * delayed) Home-NRF reply arrived. All paths converge on
     * cleanup: below, which dispatches over (stream, response).
     */
    stream = ogs_sbi_stream_find_by_id(assoc->stream_id);

    if (status != OGS_OK) {
        ogs_log_message(
                status == OGS_DONE ? OGS_LOG_DEBUG : OGS_LOG_WARN, 0,
                "response_handler() failed [%d]", status);
        ret = OGS_ERROR;
        goto cleanup;
    }

    ogs_assert(response);

    if (!stream) {
        ogs_error("nnrf-disc: originating SBI stream already closed; "
                "dropping delayed Home-NRF response [assoc_stream_id:%d]",
                (int)assoc->stream_id);
        goto cleanup;
    }

    rv = ogs_sbi_parse_response(&message, response);
    if (rv != OGS_OK) {
        ogs_error("cannot parse HTTP response");
        goto cleanup;
    }

    if (message.res_status != OGS_SBI_HTTP_STATUS_OK) {
        ogs_error("NF-Discover failed [%d]", message.res_status);
        goto cleanup;
    }

    if (!message.SearchResult) {
        ogs_error("No SearchResult");
        goto cleanup;
    }

    handle_nf_discover_search_result(message.SearchResult);

cleanup:
    /*
     * Dispatch over (stream, response):
     *   alive + resp  -> forward (proxy: parseable or not)
     *   alive + null  -> synthesize HTTP 500
     *   gone  + resp  -> drop orphaned response (#4476)
     *   gone  + null  -> nothing to dispose
     */
    if (stream && response)
        ogs_expect(true ==
            ogs_sbi_server_send_response(stream, response));
    else if (stream)
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream,
                OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, NULL,
                "response_handler() failed", NULL, NULL));
    else if (response)
        ogs_sbi_response_free(response);

    ogs_sbi_message_free(&message);
    nrf_assoc_remove(assoc);

    return ret;
}

static void handle_nf_discover_search_result(
        OpenAPI_search_result_t *SearchResult)
{
    OpenAPI_lnode_t *node = NULL;
    ogs_sbi_nf_instance_t *nf_instance = NULL;

    ogs_assert(SearchResult);

    OpenAPI_list_for_each(SearchResult->nf_instances, node) {
        OpenAPI_nf_profile_t *NFProfile = NULL;
        bool nf_instance_created = false;

        if (!node->data) continue;

        NFProfile = node->data;

        if (!NFProfile) {
            ogs_error("No NFProfile");
            continue;
        }

        if (!NFProfile->nf_instance_id) {
            ogs_error("No NFProfile.NFInstanceId");
            continue;
        }

        if (!NFProfile->nf_type) {
            ogs_error("No NFProfile.NFType");
            continue;
        }

        if (!NFProfile->nf_status) {
            ogs_error("No NFProfile.NFStatus");
            continue;
        }

        nf_instance = ogs_sbi_nf_instance_find(NFProfile->nf_instance_id);
        if (!nf_instance) {
            nf_instance = ogs_sbi_nf_instance_add();
            if (!nf_instance) {
                ogs_error("Can't add discovered NF instance [%s:%s] "
                        "due to insufficient space",
                        NFProfile->nf_instance_id,
                        OpenAPI_nf_type_ToString(NFProfile->nf_type));
                continue;
            }

            ogs_sbi_nf_instance_set_id(nf_instance, NFProfile->nf_instance_id);
            nf_instance_created = true;

            /*
             * If nrf_nf_fsm_init() is not executed, nf_instance->sm is NULL.
             *
             * Since nf_instance->sm is NULL, nrf_nf_fsm_final()
             * is not executed later in nrf_context_final().
             */

            ogs_info("[%s] (NF-discover) NF registered [type:%s]",
                    NFProfile->nf_instance_id,
                    OpenAPI_nf_type_ToString(NFProfile->nf_type));
        } else {

            ogs_warn("[%s] (NF-discover) NF has already been added [type:%s]",
                    NFProfile->nf_instance_id,
                    OpenAPI_nf_type_ToString(NFProfile->nf_type));
        }

        if (NF_INSTANCE_ID_IS_OTHERS(nf_instance->id)) {
            if (ogs_nnrf_nfm_handle_nf_profile(
                        nf_instance, NFProfile) == false) {
                ogs_error("[%s] (NF-discover) Invalid NFProfile [type:%s]",
                        NFProfile->nf_instance_id,
                        OpenAPI_nf_type_ToString(NFProfile->nf_type));

                /*
                 * Only roll back nf_instances we just created here. A
                 * pre-existing cache entry will be corrected by the next
                 * inter-NRF discovery cycle; removing it now would cause
                 * a temporary blackhole. (No fsm_fini: this code path
                 * never calls nrf_nf_fsm_init() for newly added entries
                 * per the comment at line 1517-1522, so sm is NULL.)
                 */
                if (nf_instance_created)
                    ogs_sbi_nf_instance_remove(nf_instance);
                continue;
            }

            ogs_sbi_client_associate(nf_instance);

            switch (nf_instance->nf_type) {
            case OpenAPI_nf_type_SEPP:
                ogs_sbi_self()->sepp_instance = nf_instance;
                break;
            default:
                break;
            }

            ogs_info("[%s] (NF-discover) NF Profile updated [type:%s]",
                        nf_instance->id,
                        OpenAPI_nf_type_ToString(nf_instance->nf_type));
        }
    }
}
