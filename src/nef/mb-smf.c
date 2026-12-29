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

#include <regex.h>

#include "mb-smf.h"
#include "area.h"
#include "mbs-tmgi.h"
#include "northbound.h"

static void discovered(nef_txn_t *txn, nef_answer_t *answer);
static const cJSON *next_info(const cJSON *nf_instance, const cJSON *info);
static bool can_serve(const cJSON *nf_instance, const cJSON *criteria);
static bool serves_session(const cJSON *nf_instance, const cJSON *criteria);
static bool serves_tai(const cJSON *tai, const void *data);
static bool tac_is_in_range(const char *tac, const cJSON *range);
static bool regex_matches(const char *pattern, const char *s);
static bool slice_is_served(const cJSON *info, const cJSON *criteria);
static bool s_nssai_matches(const cJSON *s_nssai, const cJSON *served);
static bool tmgi_is_served(const cJSON *info, const cJSON *tmgi);
static void refuse_area(nef_txn_t *txn, const cJSON *criteria,
        const cJSON *best, const cJSON *nf_instances);
static void add_reduced_area(cJSON *problem, const cJSON *criteria,
        const cJSON *area, bool is_first);

static void add_preferred_features(cJSON *criteria, uint64_t features);

/*
 * TS 29.522 V19.8.0 clause 4.4.29.2.2: “the NEF shall determine the target MB-SMF either by querying the NRF to discover and select an MB-SMF (service) instance that can handle this request, or based on local configuration; and”
 */
void nef_mb_smf_select(nef_txn_t *txn,
        const nef_mb_smf_criteria_t *criteria, void (*next)(nef_txn_t *txn))
{
    ogs_sbi_nf_instance_t *nrf = ogs_sbi_self()->nrf_instance;
    ogs_sbi_client_t *client = nrf ? NF_INSTANCE_CLIENT(nrf) : NULL;
    const nef_tmgi_t *tmgi = NULL;
    nef_request_t request;
    ogs_sbi_header_t h;
    cJSON *json = NULL;
    char *uri = NULL;

    cJSON_DeleteItemFromObject(txn->state, "mbSmfId");
    cJSON_DeleteItemFromObject(txn->state, "criteria");

    tmgi = nef_tmgi_find(cJSON_GetObjectItemCaseSensitive(
                criteria->mbs_session_id, "tmgi"));
    if (tmgi) {
        nef_json_set_string(txn->state, "mbSmfId", tmgi->mb_smf_id);
        next(txn);
        return;
    }

    json = cJSON_CreateObject();
    ogs_assert(json);
    if (criteria->mbs_session_id)
        cJSON_AddItemToObject(json, "mbsSessionId",
                cJSON_Duplicate(criteria->mbs_session_id, true));
    if (criteria->area)
        cJSON_AddItemToObject(json, "area",
                cJSON_Duplicate(criteria->area, true));
    if (criteria->external_area)
        cJSON_AddItemToObject(json, "externalArea",
                cJSON_Duplicate(criteria->external_area, true));
    if (criteria->s_nssai)
        cJSON_AddItemToObject(json, "sNssai",
                cJSON_Duplicate(criteria->s_nssai, true));
    if (criteria->dnn)
        cJSON_AddStringToObject(json, "dnn", criteria->dnn);
    if (criteria->features)
        add_preferred_features(json, criteria->features);
    nef_json_set(txn->state, "criteria", json);

    /*
     * Without anything to choose with, or if the SCP discovers for the NEF,
     * the discovery of the library is enough.
     */
    if (!client || !json->child) {
        next(txn);
        return;
    }

    txn->handler = next;

    memset(&h, 0, sizeof(h));
    h.service.name = OpenAPI_service_name_ToString(
            OpenAPI_service_name_nnrf_disc);
    h.api.version = (char *)OGS_SBI_API_V1;
    h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_NF_INSTANCES;
    uri = ogs_sbi_client_uri(client, &h);
    ogs_assert(uri);

    memset(&request, 0, sizeof(request));
    request.service_name = OpenAPI_service_name_nnrf_disc;
    request.method = OGS_SBI_HTTP_METHOD_GET;
    request.uri = uri;
    request.param[0].name = OGS_SBI_PARAM_TARGET_NF_TYPE;
    request.param[0].value = OpenAPI_nf_type_ToString(OpenAPI_nf_type_MB_SMF);
    request.param[1].name = OGS_SBI_PARAM_REQUESTER_NF_TYPE;
    request.param[1].value = OpenAPI_nf_type_ToString(OpenAPI_nf_type_NEF);
    nef_txn_send(txn, &request, discovered);
    ogs_free(uri);
}

static void add_preferred_features(cJSON *criteria, uint64_t features)
{
    char *v = ogs_uint64_to_string(features);

    ogs_assert(v);
    cJSON_AddStringToObject(criteria, "features", v);
    ogs_free(v);
}

static void set_preferred_features(
        ogs_sbi_discovery_option_t *option, const cJSON *criteria);
static bool add_tai(const cJSON *tai, const void *data);

/*
 * TS 29.500 V19.7.1 clause 6.10.3.2: “it shall include in the HTTP/2 request
 * message the necessary NF service discovery factors”
 */
void nef_mb_smf_set_factors(
        const nef_txn_t *txn, ogs_sbi_discovery_option_t *option)
{
    const cJSON *criteria =
        cJSON_GetObjectItemCaseSensitive(txn->state, "criteria");
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(
            criteria, "mbsSessionId");
    const cJSON *s_nssai = cJSON_GetObjectItemCaseSensitive(criteria, "sNssai");
    const char *dnn = nef_json_string(criteria, "dnn");

    if (!criteria)
        return;

    /* The MB-SMF of an SSM is the one that has the session, if any has it */
    if (cJSON_GetObjectItemCaseSensitive(id, "tmgi")) {
        OpenAPI_mbs_session_id_t *MbsSessionId =
            OpenAPI_mbs_session_id_parseFromJSON((cJSON *)id);

        if (MbsSessionId) {
            ogs_sbi_discovery_option_add_mbs_session_id(option, MbsSessionId);
            OpenAPI_mbs_session_id_free(MbsSessionId);
        }
    }
    cJSON_Delete(nef_area_filter(
                cJSON_GetObjectItemCaseSensitive(criteria, "area"),
                add_tai, option));
    if (s_nssai) {
        const char *sd = nef_json_string(s_nssai, "sd");
        ogs_s_nssai_t value;

        value.sst = cJSON_GetNumberValue(
                cJSON_GetObjectItemCaseSensitive(s_nssai, "sst"));
        value.sd = ogs_s_nssai_sd_from_string(sd);
        ogs_sbi_discovery_option_add_snssais(option, &value);
    }
    if (dnn)
        ogs_sbi_discovery_option_set_dnn(option, (char *)dnn);
    set_preferred_features(option, criteria);
}

/* TS 29.532 V19.3.0 table 6.2.8-1: “The NF service consumer may use the feature for selecting an MB-SMF supporting the NrRedCapUeInfo” */
static void set_preferred_features(
        ogs_sbi_discovery_option_t *option, const cJSON *criteria)
{
    const char *features = nef_json_string(criteria, "features");

    if (features)
        ogs_sbi_discovery_option_add_preferred_features(option,
                OpenAPI_service_name_nmbsmf_mbssession, features);
}

static bool is_same_tai(const OpenAPI_tai_t *a, const OpenAPI_tai_t *b);

/* Once, though the area has several cells of it */
static bool add_tai(const cJSON *tai, const void *data)
{
    ogs_sbi_discovery_option_t *option = (ogs_sbi_discovery_option_t *)data;
    OpenAPI_tai_t *Tai = OpenAPI_tai_parseFromJSON((cJSON *)tai);
    OpenAPI_lnode_t *node = NULL;

    if (!Tai)
        return false;
    OpenAPI_list_for_each(option->tai_list, node)
        if (is_same_tai(node->data, Tai))
            break;
    if (!node)
        ogs_sbi_discovery_option_add_tai(option, Tai);
    OpenAPI_tai_free(Tai);
    return true;
}

static bool is_same_tai(const OpenAPI_tai_t *a, const OpenAPI_tai_t *b)
{
    return !strcmp(a->plmn_id->mcc, b->plmn_id->mcc) &&
        !strcmp(a->plmn_id->mnc, b->plmn_id->mnc) &&
        !ogs_strcasecmp(a->tac, b->tac) &&
        !ogs_strcasecmp(a->nid ? a->nid : "", b->nid ? b->nid : "");
}

const char *nef_mb_smf_id(const nef_txn_t *txn)
{
    return nef_json_string(txn->state, "mbSmfId");
}

static const char *choose(const cJSON *nf_instances, const cJSON *criteria);
static bool serves_area(const cJSON *nf_instance, const cJSON *area);

static void discovered(nef_txn_t *txn, nef_answer_t *answer)
{
    cJSON *criteria =
        cJSON_DetachItemFromObjectCaseSensitive(txn->state, "criteria");
    const cJSON *area = cJSON_GetObjectItemCaseSensitive(criteria, "area");
    const cJSON *nf_instances = cJSON_GetObjectItemCaseSensitive(
            answer->json, "nfInstances");
    const cJSON *nf_instance = NULL, *best = NULL;
    const char *chosen = NULL;
    OpenAPI_search_result_t *SearchResult = NULL;
    int best_count = 0;

    if (!NEF_IS_SUCCESS(answer->status) || !cJSON_IsArray(nf_instances)) {
        cJSON_Delete(criteria);
        nef_txn_fail(txn, OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE, NULL,
                "The MB-SMFs cannot be discovered");
        return;
    }

    /* the library sends the next requests with these profiles */
    SearchResult = OpenAPI_search_result_parseFromJSON(answer->json);
    if (SearchResult) {
        ogs_nnrf_disc_handle_nf_discover_search_result(SearchResult);
        OpenAPI_search_result_free(SearchResult);
    }

    cJSON_ArrayForEach(nf_instance, nf_instances) {
        cJSON *part = NULL;
        int count;

        if (!nef_json_string(nf_instance, "nfInstanceId") ||
            !can_serve(nf_instance, criteria))
            continue;

        part = area ? nef_area_filter(area, serves_tai, nf_instance) : NULL;
        count = nef_area_count(part);
        cJSON_Delete(part);

        if (count > best_count) {
            best = nf_instance;
            best_count = count;
        }
    }

    chosen = choose(nf_instances, criteria);
    if (area && !chosen && best_count < nef_area_count(area) && cJSON_GetArraySize(nf_instances)) {
        refuse_area(txn, criteria, best, nf_instances);
        cJSON_Delete(criteria);
        return;
    }

    if (chosen)
        nef_json_set_string(txn->state, "mbSmfId", chosen);
    cJSON_Delete(criteria);
    txn->handler(txn);
}

/*
 * The one that has the session, if any has it, and then the one with what is
 * preferred, and by priority and capacity
 */
static const char *choose(const cJSON *nf_instances, const cJSON *criteria)
{
    const cJSON *area = cJSON_GetObjectItemCaseSensitive(criteria, "area");
    ogs_sbi_discovery_option_t *option = ogs_sbi_discovery_option_new();
    ogs_sbi_candidate_t *candidates = NULL;
    const cJSON *nf_instance = NULL;
    ogs_sbi_nf_instance_t *chosen = NULL;
    bool has_session = false;
    int num = 0;

    candidates = ogs_calloc(
            cJSON_GetArraySize(nf_instances) + 1, sizeof(*candidates));
    ogs_assert(candidates);
    ogs_sbi_discovery_option_add_service_names(
            option, OpenAPI_service_name_nmbsmf_mbssession);
    set_preferred_features(option, criteria);
    if (ogs_sbi_self()->nf_profile.locality)
        ogs_sbi_discovery_option_set_preferred_locality(
                option, ogs_sbi_self()->nf_profile.locality);

    cJSON_ArrayForEach(nf_instance, nf_instances) {
        const char *id = nef_json_string(nf_instance, "nfInstanceId");
        ogs_sbi_nf_instance_t *known =
            id ? ogs_sbi_nf_instance_find((char *)id) : NULL;

        if (!known || !can_serve(nf_instance, criteria) ||
            !serves_area(nf_instance, area))
            continue;
        if (serves_session(nf_instance, criteria) != has_session) {
            if (has_session)
                continue;
            has_session = true;
            num = 0;
        }
        ogs_sbi_candidate_from_nf_instance(&candidates[num++], known, option);
    }

    num = ogs_sbi_candidate_prefer(
            candidates, num, option, OGS_SBI_PREFERENCE_LOCALITY);
    chosen = ogs_sbi_candidate_select(candidates, num, ogs_random32());
    ogs_free(candidates);
    ogs_sbi_discovery_option_free(option);
    return chosen ? chosen->id : NULL;
}

static bool serves_area(const cJSON *nf_instance, const cJSON *area)
{
    cJSON *part = NULL;
    int count;

    if (!area)
        return true;
    part = nef_area_filter(area, serves_tai, nf_instance);
    count = nef_area_count(part);
    cJSON_Delete(part);
    return count == nef_area_count(area);
}

/* === mbSmfInfoList ======================================================== */

/* Each MbSmfInfo of the profile; first the one of info NULL */
static const cJSON *next_info(const cJSON *nf_instance, const cJSON *info)
{
    return info ? info->next : cJSON_GetArrayItem(
            cJSON_GetObjectItemCaseSensitive(nf_instance, "mbSmfInfoList"), 0);
}

static bool can_serve(const cJSON *nf_instance, const cJSON *criteria)
{
    const cJSON *tmgi = cJSON_GetObjectItemCaseSensitive(
            cJSON_GetObjectItemCaseSensitive(criteria, "mbsSessionId"),
            "tmgi");
    const cJSON *info = next_info(nf_instance, NULL);

    if (!info) return true;

    for (; info; info = next_info(nf_instance, info))
        if (slice_is_served(info, criteria) &&
            (tmgi_is_served(info, tmgi) ||
             serves_session(nf_instance, criteria)))
            return true;

    return false;
}

static bool serves_session(const cJSON *nf_instance, const cJSON *criteria)
{
    const cJSON *wanted =
        cJSON_GetObjectItemCaseSensitive(criteria, "mbsSessionId");
    const cJSON *info = NULL, *session = NULL;

    if (!wanted) return false;

    for (info = next_info(nf_instance, NULL); info;
            info = next_info(nf_instance, info)) {
        cJSON_ArrayForEach(session, cJSON_GetObjectItemCaseSensitive(
                    info, "mbsSessionList")) {
            const cJSON *id =
                cJSON_GetObjectItemCaseSensitive(session, "mbsSessionId");
            const cJSON *tmgi =
                cJSON_GetObjectItemCaseSensitive(wanted, "tmgi");

            if (tmgi ? nef_tmgi_is_equal(tmgi,
                        cJSON_GetObjectItemCaseSensitive(id, "tmgi")) :
                    ogs_sbi_json_is_equal(id, wanted))
                return true;
        }
    }

    return false;
}

/*
 * TS 29.510 V19.8.0 table 6.1.6.2.85-1: “The absence of this attribute and the taiRangeList attribute indicates that the MB-SMF can be selected for any TAI in the serving network.”
 */
static bool serves_tai(const cJSON *tai, const void *data)
{
    const cJSON *nf_instance = data;
    const cJSON *info = next_info(nf_instance, NULL);

    if (!info) return true;

    for (; info; info = next_info(nf_instance, info)) {
        const cJSON *tais = cJSON_GetObjectItemCaseSensitive(info, "taiList");
        const cJSON *ranges =
            cJSON_GetObjectItemCaseSensitive(info, "taiRangeList");
        const cJSON *item = NULL, *range = NULL;

        if (!tais && !ranges) return true;

        cJSON_ArrayForEach(item, tais)
            if (nef_json_string(item, "tac") && nef_tai_is_equal(item, tai))
                return true;
        cJSON_ArrayForEach(item, ranges) {
            if (!ogs_sbi_json_is_equal(
                    cJSON_GetObjectItemCaseSensitive(item, "plmnId"),
                    cJSON_GetObjectItemCaseSensitive(tai, "plmnId")))
                continue;
            cJSON_ArrayForEach(range, cJSON_GetObjectItemCaseSensitive(
                        item, "tacRangeList"))
                if (tac_is_in_range(nef_json_string(tai, "tac"), range))
                    return true;
        }
    }

    return false;
}

static bool tac_is_in_range(const char *tac, const cJSON *range)
{
    const char *start = nef_json_string(range, "start");
    const char *end = nef_json_string(range, "end");
    const char *pattern = nef_json_string(range, "pattern");

    if (start && end)
        return strlen(start) == strlen(tac) &&
            ogs_strcasecmp(start, tac) <= 0 && ogs_strcasecmp(tac, end) <= 0;

    return pattern && regex_matches(pattern, tac);
}

static bool regex_matches(const char *pattern, const char *s)
{
    regex_t regex;
    bool matches;

    if (regcomp(&regex, pattern, REG_EXTENDED | REG_NOSUB) != 0) {
        ogs_error("Invalid pattern [%s]", pattern);
        return false;
    }
    matches = regexec(&regex, s, 0, NULL, 0) == 0;
    regfree(&regex);

    return matches;
}

static bool slice_is_served(const cJSON *info, const cJSON *criteria)
{
    const cJSON *list = cJSON_GetObjectItemCaseSensitive(
            info, "sNssaiInfoList");
    const cJSON *s_nssai =
        cJSON_GetObjectItemCaseSensitive(criteria, "sNssai");
    const char *dnn = nef_json_string(criteria, "dnn");
    const cJSON *item = NULL, *dnn_item = NULL;

    if (!list || (!s_nssai && !dnn)) return true;

    cJSON_ArrayForEach(item, list) {
        if (s_nssai && !s_nssai_matches(s_nssai,
                    cJSON_GetObjectItemCaseSensitive(item, "sNssai")))
            continue;
        if (!dnn) return true;
        cJSON_ArrayForEach(dnn_item, cJSON_GetObjectItemCaseSensitive(
                    item, "dnnInfoList")) {
            const char *served = nef_json_string(dnn_item, "dnn");

            if (served && (!strcmp(served, "*") ||
                        !ogs_strcasecmp(served, dnn)))
                return true;
        }
    }

    return false;
}

/* served is an ExtSnssai: it may have ranges of SD, or all of them */
static bool s_nssai_matches(const cJSON *s_nssai, const cJSON *served)
{
    const char *sd = nef_json_string(s_nssai, "sd");
    const char *served_sd = nef_json_string(served, "sd");
    const cJSON *range = NULL;

    if (!ogs_sbi_json_is_equal(cJSON_GetObjectItemCaseSensitive(s_nssai, "sst"),
                cJSON_GetObjectItemCaseSensitive(served, "sst")))
        return false;
    if (nef_json_is_true(served, "wildcardSd"))
        return true;
    if (!ogs_strcasecmp(sd ? sd : "", served_sd ? served_sd : ""))
        return true;

    cJSON_ArrayForEach(range,
            cJSON_GetObjectItemCaseSensitive(served, "sdRanges")) {
        const char *start = nef_json_string(range, "start");
        const char *end = nef_json_string(range, "end");

        if (sd && start && end && ogs_strcasecmp(start, sd) <= 0 &&
            ogs_strcasecmp(sd, end) <= 0)
            return true;
    }

    return false;
}

static bool tmgi_is_served(const cJSON *info, const cJSON *tmgi)
{
    const cJSON *ranges =
        cJSON_GetObjectItemCaseSensitive(info, "tmgiRangeList");
    const char *service_id = nef_json_string(tmgi, "mbsServiceId");
    const cJSON *range = NULL;

    if (!ranges || !service_id) return true;

    cJSON_ArrayForEach(range, ranges) {
        const char *start = nef_json_string(range, "mbsServiceIdStart");
        const char *end = nef_json_string(range, "mbsServiceIdEnd");

        if (start && end && ogs_sbi_json_is_equal(
                    cJSON_GetObjectItemCaseSensitive(range, "plmnId"),
                    cJSON_GetObjectItemCaseSensitive(tmgi, "plmnId")) &&
            ogs_strcasecmp(start, service_id) <= 0 &&
            ogs_strcasecmp(service_id, end) <= 0)
            return true;
    }

    return false;
}

/* === An area that no MB-SMF serves alone ================================== */

/*
 * TS 29.522 V19.8.0 table 5.19.7.3-1: “Indicates that the TMGI allocation request is rejected because the provided MBS Service Area cannot be supported by the network as it is too large to be served by a single MB-SMF.”
 */
static void refuse_area(nef_txn_t *txn, const cJSON *criteria,
        const cJSON *best, const cJSON *nf_instances)
{
    const cJSON *area = cJSON_GetObjectItemCaseSensitive(criteria, "area");
    const cJSON *nf_instance = NULL;
    cJSON *problem = NULL, *part = NULL;

    if (!best) {
        nef_txn_fail(txn, OGS_SBI_HTTP_STATUS_FORBIDDEN,
                "MBS_SERVICE_AREA_NOT_SUPPORTED", NULL);
        return;
    }

    problem = nef_problem(OGS_SBI_HTTP_STATUS_FORBIDDEN,
            "MBS_SERVICE_AREA_TOO_LARGE", NULL);
    part = nef_area_filter(area, serves_tai, best);
    add_reduced_area(problem, criteria, part, true);
    cJSON_Delete(part);

    cJSON_ArrayForEach(nf_instance, nf_instances) {
        if (nf_instance == best || !can_serve(nf_instance, criteria))
            continue;
        part = nef_area_filter(area, serves_tai, nf_instance);
        if (part)
            add_reduced_area(problem, criteria, part, false);
        cJSON_Delete(part);
    }

    nef_txn_respond_problem(txn, OGS_SBI_HTTP_STATUS_FORBIDDEN, problem);
    nef_txn_remove(txn);
}

/* In the same terms, tracking areas or places, as the area that the AF sent */
static void add_reduced_area(cJSON *problem, const cJSON *criteria,
        const cJSON *area, bool is_first)
{
    const cJSON *external =
        cJSON_GetObjectItemCaseSensitive(criteria, "externalArea");
    const char *name = external ?
        "reducedExtMbsServArea" : "reducedMbsServArea";
    const char *names = external ?
        "reducedExtMbsServAreas" : "reducedMbsServAreas";
    cJSON *reduced = external ? nef_area_to_external(external, area) :
        cJSON_Duplicate(area, true);
    cJSON *list = NULL;

    if (!reduced) return;

    if (is_first) {
        cJSON_AddItemToObject(problem, name, reduced);
        return;
    }

    list = cJSON_GetObjectItemCaseSensitive(problem, names);
    if (!list)
        list = cJSON_AddArrayToObject(problem, names);
    cJSON_AddItemToArray(list, reduced);
}
