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

#include <unistd.h>

#include "context.h"
#include "nnrf-handler.h"
#include "sbi-path.h"
#include "bounded.h"

static int failed = 0;
static int checks = 0;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s:%d: %s\n", __func__, __LINE__, #cond); \
        failed++; \
    } \
} while (0)

/* --- Doubles --- */

static int last_status = 0;
static OpenAPI_search_result_t *last_result = NULL;
static OpenAPI_notification_event_type_e last_event = 0;

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);
bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    last_status = response->status;
    if (last_result)
        OpenAPI_search_result_free(last_result);
    last_result = NULL;
    if (response->http.content) {
        cJSON *item = cJSON_Parse(response->http.content);

        if (item && cJSON_GetObjectItem(item, "nfInstances"))
            last_result = OpenAPI_search_result_parseFromJSON(item);
        cJSON_Delete(item);
    }
    ogs_sbi_response_free(response);
    return true;
}

bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause);
bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause)
{
    last_status = status;
    return true;
}

bool __wrap_nrf_nnrf_nfm_send_nf_status_notify_all(
        OpenAPI_notification_event_type_e event, ogs_sbi_nf_instance_t *nf_instance);
bool __wrap_nrf_nnrf_nfm_send_nf_status_notify_all(
        OpenAPI_notification_event_type_e event, ogs_sbi_nf_instance_t *nf_instance)
{
    last_event = event;
    return true;
}

/* --- Helpers --- */

#define STREAM ((ogs_sbi_stream_t *)&checks)

#define MB_SMF_ID "11111111-1111-4111-8111-111111111111"
#define PLMN "{\"mcc\":\"001\",\"mnc\":\"01\"}"
#define TAI(tac) "{\"plmnId\":" PLMN ",\"tac\":\"" tac "\"}"
#define TMGI(id) "{\"tmgi\":{\"mbsServiceId\":\"" id "\",\"plmnId\":" PLMN "}}"
#define SSM(src, dst) "{\"ssm\":{\"sourceIpAddr\":{\"ipv4Addr\":\"" src "\"},\"destIpAddr\":{\"ipv4Addr\":\"" dst "\"}}}"

static ogs_sbi_nf_instance_t *register_nf(const char *id, const char *type, const char *attributes)
{
    char *json = ogs_msprintf("{\"nfInstanceId\":\"%s\",\"nfType\":\"%s\",\"nfStatus\":\"REGISTERED\","
            "\"ipv4Addresses\":[\"127.0.0.1\"]%s%s}", id, type, *attributes ? "," : "", attributes);
    cJSON *item = cJSON_Parse(json);
    OpenAPI_nf_profile_t *profile = NULL;
    ogs_sbi_nf_instance_t *nf_instance = NULL;

    ogs_assert(item);
    profile = OpenAPI_nf_profile_parseFromJSON(item);
    ogs_assert(profile);
    nf_instance = ogs_sbi_nf_instance_add();
    ogs_assert(nf_instance);
    ogs_sbi_nf_instance_set_id(nf_instance, (char *)id);
    ogs_assert(ogs_nnrf_nfm_handle_nf_profile(nf_instance, profile) == true);
    OpenAPI_nf_profile_free(profile);
    nf_instance->profile = item;
    ogs_free(json);
    return nf_instance;
}

static int patch(ogs_sbi_nf_instance_t *nf_instance, const char *json)
{
    ogs_sbi_message_t message;
    cJSON *array = cJSON_Parse(json), *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    ogs_assert(array);
    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_PATCH;
    message.PatchItemList = OpenAPI_list_create();
    cJSON_ArrayForEach(item, array)
        OpenAPI_list_add(message.PatchItemList, OpenAPI_patch_item_parseFromJSON(item));
    last_status = 0;
    last_event = 0;
    nrf_nnrf_handle_nf_update(nf_instance, STREAM, &message);
    OpenAPI_list_for_each(message.PatchItemList, node)
        OpenAPI_patch_item_free(node->data);
    OpenAPI_list_free(message.PatchItemList);
    cJSON_Delete(array);
    return last_status;
}

/* The services of a UDM that an NF knows of after a discovery that returns one of them */
static int num_of_services_after(const char *service)
{
#define UDM_ID "7cb58eca-4e84-41ed-aa10-9f892634b770"
    char *text = ogs_msprintf("{\"validityPeriod\":30,\"nfInstances\":[{\"nfInstanceId\":\"" UDM_ID "\",\"nfType\":\"UDM\",\"nfStatus\":\"REGISTERED\","
            "\"ipv4Addresses\":[\"127.0.0.12\"],\"nfServices\":[{\"serviceInstanceId\":\"%s\",\"serviceName\":\"%s\",\"versions\":[{\"apiVersionInUri\":\"v1\","
            "\"apiFullVersion\":\"1.0.0\"}],\"scheme\":\"http\",\"nfServiceStatus\":\"REGISTERED\"}]}]}", service, service);
    cJSON *json = cJSON_Parse(text);
    OpenAPI_search_result_t *result = OpenAPI_search_result_parseFromJSON(json);
    ogs_sbi_nf_instance_t *udm = NULL;

    ogs_assert(result);
    ogs_nnrf_disc_handle_nf_discover_search_result(result);
    OpenAPI_search_result_free(result);
    cJSON_Delete(json);
    ogs_free(text);
    udm = ogs_sbi_nf_instance_find((char *)UDM_ID);
    return udm ? ogs_list_count(&udm->nf_service_list) : -1;
}

/* The number of profiles that the NRF returns for the query, which goes as the NF would send it */
static int discover(OpenAPI_nf_type_e target, const char *query)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    ogs_sbi_message_t message;
    cJSON *object = cJSON_Parse(query), *item = NULL;
    int count = -1;

    ogs_assert(object);
    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_GET);
    request->h.uri = ogs_strdup("/nnrf-disc/v1/nf-instances");
    ogs_sbi_header_set(request->http.params, OGS_SBI_PARAM_TARGET_NF_TYPE, OpenAPI_nf_type_ToString(target));
    ogs_sbi_header_set(request->http.params, OGS_SBI_PARAM_REQUESTER_NF_TYPE, "SMF");
    cJSON_ArrayForEach(item, object) {
        char *value = cJSON_IsString(item) ? ogs_strdup(item->valuestring) : cJSON_PrintUnformatted(item);

        ogs_sbi_header_set(request->http.params, item->string, value);
        ogs_free(value);
    }

    last_status = 0;
    if (ogs_sbi_parse_request(&message, request) == OGS_OK) {
        nrf_nnrf_handle_nf_discover(STREAM, &message);
        count = last_result && last_result->nf_instances ? last_result->nf_instances->count : 0;
        ogs_sbi_message_free(&message);
    }
    ogs_sbi_request_free(request);
    cJSON_Delete(object);
    return count;
}

/* --- Tests --- */

static void test_mb_smf_is_discovered_by_its_tmgi_range(void)
{
    ogs_sbi_nf_instance_t *mb_smf = register_nf(MB_SMF_ID, "MB_SMF",
            "\"mbSmfInfoList\":{\"1\":{\"tmgiRangeList\":{\"1\":{\"mbsServiceIdStart\":\"000100\","
            "\"mbsServiceIdEnd\":\"0001FF\",\"plmnId\":" PLMN "}},\"taiList\":[" TAI("000001") "]}}");
    OpenAPI_nf_profile_t *profile = NULL;

    CHECK(discover(OpenAPI_nf_type_MB_SMF, "{\"mbs-session-id-list\":[" TMGI("000150") "]}") == 1);
    profile = last_result->nf_instances->first->data;
    CHECK(profile->mb_smf_info_list && profile->mb_smf_info_list->count == 1);
    CHECK(last_result->nrf_supported_features &&
            OGS_SBI_FEATURES_IS_SET(ogs_uint64_from_string_hexadecimal(last_result->nrf_supported_features),
                OGS_SBI_NNRF_DISC_QUERY_MBS));

    CHECK(discover(OpenAPI_nf_type_MB_SMF, "{\"mbs-session-id-list\":[" TMGI("000200") "]}") == 0);
    /* one of the list is enough */
    CHECK(discover(OpenAPI_nf_type_MB_SMF,
                "{\"mbs-session-id-list\":[" TMGI("000200") "," TMGI("0001ff") "]}") == 1);
    CHECK(discover(OpenAPI_nf_type_MB_SMF,
                "{\"mbs-session-id-list\":[" TMGI("000150") "],\"tai\":" TAI("000001") "}") == 1);
    CHECK(discover(OpenAPI_nf_type_MB_SMF,
                "{\"mbs-session-id-list\":[" TMGI("000150") "],\"tai\":" TAI("000002") "}") == 0);
    /* an Area Session ID is only of a session being served */
    CHECK(discover(OpenAPI_nf_type_MB_SMF,
                "{\"mbs-session-id-list\":[" TMGI("000150") "],\"area-session-id\":1}") == 0);
    /* an SMF is not an MB-SMF */
    CHECK(discover(OpenAPI_nf_type_SMF, "{}") == 0);
    CHECK(discover(OpenAPI_nf_type_MB_SMF, "{\"mbs-session-id-list\":[{}]}") == -1);
    CHECK(discover(OpenAPI_nf_type_MB_SMF, "{\"mbs-session-id-list\":[]}") == -1);
    CHECK(discover(OpenAPI_nf_type_MB_SMF, "{\"area-session-id\":70000}") == -1);

    ogs_sbi_nf_instance_remove(mb_smf);
}

/* TS 23.247 V19.3.0 clause 6.5.2: “In SNPN (Stand-alone Non-Public Network), TMGI is used together with NID (Network Identifier) defined in TS 23.003 [12]
 * to identify an MBS Session.” */
static void test_mb_smf_is_discovered_by_the_nid_of_the_session(void)
{
#define SNPN_ID(id, nid) "{\"tmgi\":{\"mbsServiceId\":\"" id "\",\"plmnId\":" PLMN "},\"nid\":\"" nid "\"}"
#define BY(session) "{\"mbs-session-id-list\":[" session "]}"
    ogs_sbi_nf_instance_t *mb_smf = register_nf(MB_SMF_ID, "MB_SMF",
            "\"mbSmfInfoList\":{\"1\":{\"tmgiRangeList\":{\"1\":{\"mbsServiceIdStart\":\"000100\",\"mbsServiceIdEnd\":\"0001FF\","
            "\"plmnId\":" PLMN ",\"nid\":\"123456789ab\"}},\"mbsSessionList\":{\"a\":{\"mbsSessionId\":" SNPN_ID("000001", "123456789ab") "}}}}");

    CHECK(discover(OpenAPI_nf_type_MB_SMF, BY(SNPN_ID("000150", "123456789AB"))) == 1 && discover(OpenAPI_nf_type_MB_SMF, BY(SNPN_ID("000001", "123456789AB"))) == 1);
    CHECK(discover(OpenAPI_nf_type_MB_SMF, BY(SNPN_ID("000150", "123456789ac"))) == 0 && discover(OpenAPI_nf_type_MB_SMF, BY(SNPN_ID("000001", "123456789ac"))) == 0);
    CHECK(discover(OpenAPI_nf_type_MB_SMF, BY(TMGI("000150"))) == 0 && discover(OpenAPI_nf_type_MB_SMF, BY(TMGI("000001"))) == 0);
    ogs_sbi_nf_instance_remove(mb_smf);

    /* The one of the PLMN does not have the sessions of an SNPN */
    mb_smf = register_nf(MB_SMF_ID, "MB_SMF",
            "\"mbSmfInfoList\":{\"1\":{\"tmgiRangeList\":{\"1\":{\"mbsServiceIdStart\":\"000100\",\"mbsServiceIdEnd\":\"0001FF\",\"plmnId\":" PLMN "}},"
            "\"mbsSessionList\":{\"a\":{\"mbsSessionId\":" TMGI("000001") "}}}}");
    CHECK(discover(OpenAPI_nf_type_MB_SMF, BY(SNPN_ID("000150", "123456789ab"))) == 0 && discover(OpenAPI_nf_type_MB_SMF, BY(SNPN_ID("000001", "123456789ab"))) == 0);
    CHECK(discover(OpenAPI_nf_type_MB_SMF, BY(TMGI("000150"))) == 1 && discover(OpenAPI_nf_type_MB_SMF, BY(TMGI("000001"))) == 1);
    ogs_sbi_nf_instance_remove(mb_smf);
}

static void test_mb_smf_is_discovered_by_the_sessions_it_adds(void)
{
    ogs_sbi_nf_instance_t *mb_smf = register_nf(MB_SMF_ID, "MB_SMF", "\"mbSmfInfoList\":{\"1\":{}}");
    const char *ssm = "{\"mbs-session-id-list\":[" SSM("10.0.0.1", "232.0.0.1") "]}";

    CHECK(discover(OpenAPI_nf_type_MB_SMF, ssm) == 0);
    CHECK(patch(mb_smf, "[{\"op\":\"add\",\"path\":\"/mbSmfInfoList/1/mbsSessionList\",\"value\":{\"a\":"
                "{\"mbsSessionId\":" SSM("10.0.0.1", "232.0.0.1") "}}},"
                "{\"op\":\"replace\",\"path\":\"/nfStatus\",\"value\":\"REGISTERED\"}]") ==
            OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(last_event == OpenAPI_notification_event_type_NF_PROFILE_CHANGED);
    CHECK(discover(OpenAPI_nf_type_MB_SMF, ssm) == 1);
    CHECK(discover(OpenAPI_nf_type_MB_SMF, "{\"mbs-session-id-list\":[" SSM("10.0.0.2", "232.0.0.1") "]}") == 0);

    /* a location dependent session, with an area for each Area Session ID */
    CHECK(patch(mb_smf, "[{\"op\":\"add\",\"path\":\"/mbSmfInfoList/1/mbsSessionList/b\",\"value\":"
                "{\"mbsSessionId\":" TMGI("000001") ",\"mbsAreaSessions\":{"
                "\"1\":{\"areaSessionId\":1,\"mbsServiceArea\":{\"taiList\":[" TAI("000001") "]}},"
                "\"2\":{\"areaSessionId\":2,\"mbsServiceArea\":{\"ncgiList\":[{\"tai\":" TAI("000002") ",\"cellList\":"
                "[{\"plmnId\":" PLMN ",\"nrCellId\":\"000000010\"}]}]}}}}}]") == OGS_SBI_HTTP_STATUS_NO_CONTENT);
#define LOCATION "{\"mbs-session-id-list\":[" TMGI("000001") "]"
    CHECK(discover(OpenAPI_nf_type_MB_SMF, LOCATION "}") == 1);
    CHECK(discover(OpenAPI_nf_type_MB_SMF, LOCATION ",\"tai\":" TAI("000001") "}") == 1);
    CHECK(discover(OpenAPI_nf_type_MB_SMF, LOCATION ",\"tai\":" TAI("000002") "}") == 1);
    CHECK(discover(OpenAPI_nf_type_MB_SMF, LOCATION ",\"tai\":" TAI("000003") "}") == 0);
    CHECK(discover(OpenAPI_nf_type_MB_SMF, LOCATION ",\"area-session-id\":2}") == 1);
    CHECK(discover(OpenAPI_nf_type_MB_SMF, LOCATION ",\"area-session-id\":3}") == 0);
    CHECK(discover(OpenAPI_nf_type_MB_SMF, LOCATION ",\"area-session-id\":2,\"tai\":" TAI("000001") "}") == 0);

    CHECK(patch(mb_smf, "[{\"op\":\"remove\",\"path\":\"/mbSmfInfoList/1/mbsSessionList/a\"}]") ==
            OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(discover(OpenAPI_nf_type_MB_SMF, ssm) == 0);
    CHECK(discover(OpenAPI_nf_type_MB_SMF, LOCATION "}") == 1);

    /* a heartbeat does not change the profile */
    CHECK(patch(mb_smf, "[{\"op\":\"replace\",\"path\":\"/nfStatus\",\"value\":\"REGISTERED\"}]") ==
            OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(last_event == 0);

    ogs_sbi_nf_instance_remove(mb_smf);
}

/* any other attribute of the NFProfile, with the ones above or without them */
static void test_patch_of_the_nf_profile(void)
{
    ogs_sbi_nf_instance_t *amf = register_nf(MB_SMF_ID, "AMF", "\"capacity\":10,\"plmnList\":[" PLMN "],"
            "\"nfServiceList\":{\"1\":{\"serviceInstanceId\":\"1\",\"serviceName\":\"namf-comm\",\"scheme\":\"http\","
            "\"nfServiceStatus\":\"REGISTERED\",\"versions\":[{\"apiVersionInUri\":\"v1\",\"apiFullVersion\":\"1.0.0\"}]}}");
#define STATUS(s) "{\"op\":\"replace\",\"path\":\"/nfStatus\",\"value\":\"" s "\"}"

    ogs_plmn_id_build(&ogs_local_conf()->serving_plmn_id[0], 1, 1, 2);
    ogs_local_conf()->num_of_serving_plmn_id = 1;

    /* the load of the heartbeat is kept, and nobody is told */
    CHECK(patch(amf, "[" STATUS("REGISTERED") ",{\"op\":\"replace\",\"path\":\"/load\",\"value\":40}]") == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(amf->load == 40 && last_event == 0);
    CHECK(discover(OpenAPI_nf_type_AMF, "{}") == 1);

    /* one that is shutting down is not given to the other NFs */
    CHECK(patch(amf, "[" STATUS("UNDISCOVERABLE") "]") == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(last_event == OpenAPI_notification_event_type_NF_PROFILE_CHANGED);
    CHECK(discover(OpenAPI_nf_type_AMF, "{}") == 0);
    CHECK(patch(amf, "[" STATUS("REGISTERED") "]") == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(discover(OpenAPI_nf_type_AMF, "{}") == 1);

    CHECK(patch(amf, "[{\"op\":\"replace\",\"path\":\"/capacity\",\"value\":70},"
                "{\"op\":\"add\",\"path\":\"/allowedNfTypes\",\"value\":[\"UDM\"]}]") == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(last_event == OpenAPI_notification_event_type_NF_PROFILE_CHANGED);
    CHECK(amf->capacity == 70 && amf->load == 40 && amf->num_of_plmn_id == 1);
    CHECK(discover(OpenAPI_nf_type_AMF, "{}") == 0);
    CHECK(patch(amf, "[{\"op\":\"remove\",\"path\":\"/allowedNfTypes\"}]") == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(discover(OpenAPI_nf_type_AMF, "{}") == 1);
    CHECK(patch(amf, "[{\"op\":\"remove\",\"path\":\"/nfServiceList/1\"}]") == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(ogs_list_count(&amf->nf_service_list) == 0);

    /* The profile of a discovery only has the services of the query */
    CHECK(num_of_services_after("nudm-sdm") == 1);
    CHECK(num_of_services_after("nudm-uecm") == 2);

    /* all of them or none */
    CHECK(patch(amf, "[{\"op\":\"replace\",\"path\":\"/capacity\",\"value\":80},"
                "{\"op\":\"replace\",\"path\":\"/priority\",\"value\":1}]") == OGS_SBI_HTTP_STATUS_CONFLICT);
    CHECK(patch(amf, "[{\"op\":\"replace\",\"path\":\"/capacity\",\"value\":80}," STATUS("NONE") "]") == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(patch(amf, "[{\"op\":\"replace\",\"path\":\"/capacity\",\"value\":80},"
                "{\"op\":\"replace\",\"path\":\"/nfType\",\"value\":\"SMF\"}]") == OGS_SBI_HTTP_STATUS_FORBIDDEN);
    CHECK(patch(amf, "[{\"op\":\"replace\",\"path\":\"/capacity\",\"value\":80},"
                "{\"op\":\"replace\",\"path\":\"/plmnList\",\"value\":[{\"mcc\":\"999\",\"mnc\":\"70\"}]}]") ==
            OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(amf->capacity == 70 && last_event == 0);
    CHECK(patch(amf, "[{\"op\":\"replace\",\"path\":\"/plmnList\",\"value\":[{\"mcc\":\"999\",\"mnc\":\"70\"}," PLMN "]}]") ==
            OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(amf->num_of_plmn_id == 2);

    ogs_local_conf()->num_of_serving_plmn_id = 0;
    ogs_sbi_nf_instance_remove(amf);
}

static void test_refused_patch_changes_nothing(void)
{
    ogs_sbi_nf_instance_t *mb_smf = register_nf(MB_SMF_ID, "MB_SMF",
            "\"mbSmfInfoList\":{\"1\":{\"mbsSessionList\":{\"a\":{\"mbsSessionId\":" TMGI("000001") "}}}}");
    const char *session = "{\"mbs-session-id-list\":[" TMGI("000001") "]}";

    /* the first can be applied and the second cannot */
    CHECK(patch(mb_smf, "[{\"op\":\"remove\",\"path\":\"/mbSmfInfoList/1/mbsSessionList/a\"},"
                "{\"op\":\"remove\",\"path\":\"/mbSmfInfoList/1/mbsSessionList/b\"}]") ==
            OGS_SBI_HTTP_STATUS_CONFLICT);
    CHECK(last_event == 0);
    CHECK(discover(OpenAPI_nf_type_MB_SMF, session) == 1);
    CHECK(patch(mb_smf, "[{\"op\":\"replace\",\"path\":\"/mbSmfInfoList/1/mbsSessionList/a\",\"value\":{}}]") ==
            OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(patch(mb_smf, "[{\"op\":\"add\",\"path\":\"/mbUpfInfoList\",\"value\":{}}]") ==
            OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(discover(OpenAPI_nf_type_MB_SMF, session) == 1);

    ogs_sbi_nf_instance_remove(mb_smf);
}

static bool discovery_by_slice_dnn_and_area(void)
{
    ogs_sbi_nf_instance_t *mb_smf = register_nf(MB_SMF_ID, "MB_SMF",
            "\"mbSmfInfoList\":{\"1\":{\"sNssaiInfoList\":{"
            "\"1\":{\"sNssai\":{\"sst\":1},\"dnnInfoList\":[{\"dnn\":\"mbs\"}]},"
            "\"2\":{\"sNssai\":{\"sst\":2,\"sd\":\"000010\",\"sdRanges\":[{\"start\":\"000010\",\"end\":\"000020\"}]},"
            "\"dnnInfoList\":[{\"dnn\":\"*\"}]}},"
            "\"taiRangeList\":[{\"plmnId\":" PLMN ",\"tacRangeList\":[{\"start\":\"000010\",\"end\":\"00001f\"},"
            "{\"pattern\":\"^0000A[0-9]$\"},{\"pattern\":\"0000C\"},{\"pattern\":\"(((.{0,100}){100}){100}){100}\"}]}]}}");

    CHECK(discover(OpenAPI_nf_type_MB_SMF, "{\"snssais\":[{\"sst\":1}],\"dnn\":\"mbs\"}") == 1);
    CHECK(discover(OpenAPI_nf_type_MB_SMF, "{\"dnn\":\"MBS.mnc001.mcc001.gprs\"}") == 1);
    CHECK(discover(OpenAPI_nf_type_MB_SMF, "{\"snssais\":[{\"sst\":1}],\"dnn\":\"internet\"}") == 0);
    CHECK(discover(OpenAPI_nf_type_MB_SMF, "{\"snssais\":[{\"sst\":2,\"sd\":\"000018\"}],\"dnn\":\"any\"}") == 1);
    CHECK(discover(OpenAPI_nf_type_MB_SMF, "{\"snssais\":[{\"sst\":2,\"sd\":\"000021\"}],\"dnn\":\"any\"}") == 0);
    CHECK(discover(OpenAPI_nf_type_MB_SMF, "{\"snssais\":[{\"sst\":3}]}") == 0);

    CHECK(discover(OpenAPI_nf_type_MB_SMF, "{\"tai\":" TAI("00001f") "}") == 1);
    CHECK(discover(OpenAPI_nf_type_MB_SMF, "{\"tai\":" TAI("000020") "}") == 0);
    CHECK(discover(OpenAPI_nf_type_MB_SMF, "{\"tai\":" TAI("0000C1") "}") == 0);
    CHECK(discover(OpenAPI_nf_type_MB_SMF, "{\"tai-list\":[" TAI("000010") "," TAI("0000A5") "]}") == 1);
    CHECK(discover(OpenAPI_nf_type_MB_SMF, "{\"tai-list\":[" TAI("000010") "," TAI("0000B5") "]}") == 0);

    ogs_sbi_nf_instance_remove(mb_smf);
    return !failed;
}

/* One of the patterns of the area takes all the memory, if it is compiled */
static void test_mb_smf_is_discovered_by_slice_dnn_and_area(void)
{
    CHECK(is_bounded(discovery_by_slice_dnn_and_area));
}

static void test_mb_upf_is_discovered_by_area_and_features(void)
{
    ogs_sbi_nf_instance_t *mb_upf = register_nf("22222222-2222-4222-8222-222222222222", "MB_UPF",
            "\"mbUpfInfoList\":{\"1\":{\"sNssaiMbUpfInfoList\":[{\"sNssai\":{\"sst\":1},"
            "\"dnnUpfInfoList\":[{\"dnn\":\"mbs\"}]}],\"mbSmfServingArea\":[\"north\"],"
            "\"taiList\":[" TAI("000001") "," TAI("000002") "],\"supportedPfcpFeatures\":\"0a00000001\"}}");

    CHECK(discover(OpenAPI_nf_type_MB_UPF, "{\"mbsmf-serving-area\":\"north\"}") == 1);
    CHECK(discover(OpenAPI_nf_type_MB_UPF, "{\"mbsmf-serving-area\":\"south\"}") == 0);
    CHECK(discover(OpenAPI_nf_type_MB_UPF, "{\"required-pfcp-features\":\"0200000001\"}") == 1);
    CHECK(discover(OpenAPI_nf_type_MB_UPF, "{\"required-pfcp-features\":\"0400000001\"}") == 0);
    CHECK(discover(OpenAPI_nf_type_MB_UPF, "{\"required-pfcp-features\":\"0a0000000100000001\"}") == 0);
    CHECK(discover(OpenAPI_nf_type_MB_UPF, "{\"required-pfcp-features\":\"xx\"}") == -1);
    CHECK(discover(OpenAPI_nf_type_MB_UPF, "{\"snssais\":[{\"sst\":1}],\"dnn\":\"mbs\"}") == 1);
    CHECK(discover(OpenAPI_nf_type_MB_UPF, "{\"dnn\":\"internet\"}") == 0);
    CHECK(discover(OpenAPI_nf_type_MB_UPF, "{\"tai-list\":[" TAI("000001") "," TAI("000002") "]}") == 1);
    CHECK(discover(OpenAPI_nf_type_MB_UPF, "{\"tai\":" TAI("000003") "}") == 0);

    CHECK(patch(mb_upf, "[{\"op\":\"replace\",\"path\":\"/mbUpfInfoList/1/mbSmfServingArea\",\"value\":[\"south\"]}]") ==
            OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(discover(OpenAPI_nf_type_MB_UPF, "{\"mbsmf-serving-area\":\"south\"}") == 1);

    ogs_sbi_nf_instance_remove(mb_upf);
}

static void test_amf_is_discovered_by_a_list_of_tais(void)
{
    ogs_sbi_nf_instance_t *amf = register_nf("33333333-3333-4333-8333-333333333333", "AMF",
            "\"amfInfo\":{\"amfSetId\":\"001\",\"amfRegionId\":\"01\",\"guamiList\":[{\"plmnId\":" PLMN
            ",\"amfId\":\"010041\"}],\"taiList\":[" TAI("000001") "],"
            "\"taiRangeList\":[{\"plmnId\":" PLMN ",\"tacRangeList\":[{\"start\":\"000010\",\"end\":\"00001f\"}]}]}");

    CHECK(discover(OpenAPI_nf_type_AMF, "{\"tai-list\":[" TAI("000001") "," TAI("000012") "]}") == 1);
    CHECK(discover(OpenAPI_nf_type_AMF, "{\"tai-list\":[" TAI("000001") "," TAI("000002") "]}") == 0);
    CHECK(discover(OpenAPI_nf_type_AMF, "{\"tai\":" TAI("000001") "}") == 1);
    CHECK(discover(OpenAPI_nf_type_AMF, "{\"tai\":" TAI("000002") "}") == 0);

    ogs_sbi_nf_instance_remove(amf);
}

/* What an NF asks for is what the NRF gets, as query parameters and as the discovery headers for an SCP */
static void test_parameters_are_sent_and_read(void)
{
    ogs_sbi_discovery_option_t *option = ogs_sbi_discovery_option_new(), *read = NULL;
    cJSON *id = cJSON_Parse(TMGI("00ABCD")), *tai = cJSON_Parse(TAI("000001"));
    OpenAPI_mbs_session_id_t *session_id = OpenAPI_mbs_session_id_parseFromJSON(id);
    OpenAPI_tai_t *Tai = OpenAPI_tai_parseFromJSON(tai);
    int headers;

    ogs_sbi_discovery_option_add_mbs_session_id(option, session_id);
    ogs_sbi_discovery_option_set_area_session_id(option, 7);
    ogs_sbi_discovery_option_add_tai(option, Tai);
    option->mbsmf_serving_area = ogs_strdup("north east");
    option->required_pfcp_features = ogs_strdup("0a00");

    for (headers = 0; headers < 2; headers++) {
        const char *prefix = headers ? OGS_SBI_CUSTOM_DISCOVERY_COMMON : NULL;
        ogs_hash_t *hash = ogs_hash_make();
        ogs_hash_index_t *hi = NULL;
        int count = 0;

        read = ogs_sbi_discovery_option_new();
        ogs_sbi_discovery_option_set_mbs_params(option, hash, prefix);
        for (hi = ogs_hash_first(hash); hi; hi = ogs_hash_next(hi)) {
            const char *name = ogs_hash_this_key(hi);
            bool is_valid = false;

            if (prefix) {
                CHECK(strncmp(name, prefix, strlen(prefix)) == 0);
                name += strlen(prefix);
            }
            CHECK(ogs_sbi_discovery_option_parse_mbs_param(read, name, ogs_hash_this_val(hi), &is_valid) && is_valid);
            count++;
        }
        CHECK(count == 5);
        CHECK(read->mbs_session_id_list && read->mbs_session_id_list->count == 1 &&
                ogs_sbi_mbs_session_id_is_equal(read->mbs_session_id_list->first->data, session_id));
        CHECK(read->area_session_id_presence && read->area_session_id == 7);
        CHECK(read->tai_list && read->tai_list->count == 1);
        CHECK(read->mbsmf_serving_area && strcmp(read->mbsmf_serving_area, "north east") == 0);
        CHECK(read->required_pfcp_features && strcmp(read->required_pfcp_features, "0a00") == 0);
        ogs_sbi_discovery_option_free(read);
        ogs_sbi_http_hash_free(hash);
    }

    OpenAPI_mbs_session_id_free(session_id);
    OpenAPI_tai_free(Tai);
    cJSON_Delete(id);
    cJSON_Delete(tai);
    ogs_sbi_discovery_option_free(option);
}

static const char *test_config =
    "logger:\n  level: fatal\n"
    "global:\n  max:\n    ue: 16\n    peer: 16\n"
    "nrf:\n  serving:\n    - plmn_id:\n        mcc: 001\n        mnc: 01\n"
    "  sbi:\n    server:\n      - address: 127.0.0.10\n        port: 7777\n";

static int nrf_context_setup(void)
{
    char path[] = "/tmp/nrf-mbs-test-XXXXXX";
    const char *argv[] = { "nrf-mbs", "-c", path, NULL };
    int fd = mkstemp(path);
    int rv;

    if (fd < 0 || write(fd, test_config, strlen(test_config)) != (ssize_t)strlen(test_config))
        return OGS_ERROR;
    close(fd);
    rv = ogs_app_initialize(NULL, path, argv);
    unlink(path);
    if (rv != OGS_OK || ogs_app_parse_local_conf("nrf") != OGS_OK)
        return OGS_ERROR;
    ogs_sbi_context_init(OpenAPI_nf_type_NRF);
    nrf_context_init();
    return ogs_sbi_context_parse_config("nrf", NULL, "scp");
}

/* The NF instances returned, by the last digit of their identifiers, in their order */
static const char *found(OpenAPI_nf_type_e target, const char *query)
{
    static char ids[16];
    OpenAPI_lnode_t *node = NULL;
    size_t num = 0;

    memset(ids, 0, sizeof(ids));
    discover(target, query);
    if (last_result)
        OpenAPI_list_for_each(last_result->nf_instances, node) {
            OpenAPI_nf_profile_t *profile = node->data;

            ids[num++] = profile->nf_instance_id[strlen(profile->nf_instance_id) - 1];
        }
    return ids;
}

static OpenAPI_nf_profile_t *returned(int i)
{
    return OpenAPI_list_find(last_result->nf_instances, i)->data;
}

static void test_preferences(void)
{
#define ID(digit) "44444444-4444-4444-8444-44444444444" digit
#define SERVICE(attributes) "\"nfServices\":[{\"serviceInstanceId\":\"1\",\"serviceName\":\"nmbsmf-mbssession\",\"scheme\":\"http\"," \
    "\"nfServiceStatus\":\"REGISTERED\",\"versions\":[{\"apiVersionInUri\":\"v1\",\"apiFullVersion\":\"1.0.0\"}]" attributes "}]"
#define LIST(tac) "\"mbSmfInfoList\":{\"1\":{\"taiList\":[" TAI(tac) "]}}"
    ogs_sbi_nf_instance_t *nfs[] = {
        register_nf(ID("1"), "MB_SMF", "\"priority\":3,\"locality\":\"south\"," LIST("000001") "," SERVICE(",\"priority\":3")),
        register_nf(ID("2"), "MB_SMF", "\"priority\":7,\"locality\":\"north\"," LIST("000002") "," SERVICE(",\"priority\":9,\"supportedFeatures\":\"2\"")),
        register_nf(ID("3"), "MB_SMF", "\"priority\":2,\"locality\":\"east\"," LIST("000003") "," SERVICE(",\"priority\":2")
                ",\"collocatedNfInstances\":[{\"nfInstanceId\":\"" ID("9") "\",\"nfType\":\"SMF\"}]"),
    };
    OpenAPI_preferred_search_t *search = NULL;
    int i;

    /* Without any, by priority, and nothing is said about them */
    CHECK(!strcmp(found(OpenAPI_nf_type_MB_SMF, "{}"), "312"));
    CHECK(last_result->preferred_search == NULL && !last_result->is_altered_priority_ind && !last_result->is_num_nf_inst_complete);
    CHECK(OGS_SBI_FEATURES_IS_SET(ogs_uint64_from_string_hexadecimal(last_result->nrf_supported_features), OGS_SBI_NNRF_DISC_COLLOCATED_NF_SELECTION));

    CHECK(!strcmp(found(OpenAPI_nf_type_MB_SMF, "{\"limit\":2}"), "31"));
    CHECK(last_result->is_num_nf_inst_complete && last_result->num_nf_inst_complete == 3);
    CHECK(!strcmp(found(OpenAPI_nf_type_MB_SMF, "{\"limit\":3}"), "312") && !last_result->is_num_nf_inst_complete);

    /* The others are returned with a lower priority than those of the locality */
    CHECK(!strcmp(found(OpenAPI_nf_type_MB_SMF, "{\"preferred-locality\":\"north\"}"), "231"));
    CHECK(last_result->is_altered_priority_ind && last_result->altered_priority_ind);
    CHECK(returned(0)->locality && !strcmp(returned(0)->locality, "north") && returned(0)->priority == 7);
    CHECK(returned(1)->priority == 12 && returned(2)->priority == 13);
    CHECK(((OpenAPI_nf_service_t *)returned(1)->nf_services->first->data)->priority == 12);
    search = last_result->preferred_search;
    CHECK(search && search->preferred_locality_match_ind && search->is_other_locality_ind && search->other_locality_ind);
    CHECK(search && !search->is_preferred_tai_match_ind && !search->is_preferred_features_match_ind);
    CHECK(!strcmp(found(OpenAPI_nf_type_MB_SMF, "{\"preferred-locality\":\"west\"}"), "312"));
    CHECK(last_result->is_altered_priority_ind && !last_result->altered_priority_ind && returned(0)->priority == 2);
    search = last_result->preferred_search;
    CHECK(search && search->is_preferred_locality_match_ind && !search->preferred_locality_match_ind && search->other_locality_ind);
    CHECK(!strcmp(found(OpenAPI_nf_type_MB_SMF, "{\"preferred-locality\":\"north\",\"limit\":1}"), "2"));
    CHECK(last_result->preferred_search && !last_result->preferred_search->other_locality_ind && !last_result->altered_priority_ind);

    CHECK(!strcmp(found(OpenAPI_nf_type_MB_SMF, "{\"preferred-tai\":" TAI("000001") "}"), "1"));
    CHECK(last_result->preferred_search && last_result->preferred_search->preferred_tai_match_ind);
    CHECK(!strcmp(found(OpenAPI_nf_type_MB_SMF, "{\"preferred-tai\":" TAI("000009") "}"), "312"));
    search = last_result->preferred_search;
    CHECK(search && search->is_preferred_tai_match_ind && !search->preferred_tai_match_ind);

    CHECK(!strcmp(found(OpenAPI_nf_type_MB_SMF, "{\"preferred-features\":{\"nmbsmf-mbssession\":\"2\"}}"), "2"));
    search = last_result->preferred_search;
    CHECK(search && search->preferred_features_match_ind && search->is_no_preferred_features_ind && !search->no_preferred_features_ind);
    CHECK(!strcmp(found(OpenAPI_nf_type_MB_SMF, "{\"service-names\":\"nmbsmf-mbssession\",\"supported-features\":\"2\"}"), "2"));
    CHECK(!strcmp(found(OpenAPI_nf_type_MB_SMF, "{\"service-names\":\"nmbsmf-mbssession\",\"supported-features\":\"4\"}"), ""));
    CHECK(discover(OpenAPI_nf_type_MB_SMF, "{\"supported-features\":\"x\"}") == -1);

    CHECK(!strcmp(found(OpenAPI_nf_type_MB_SMF, "{\"preferred-collocated-nf-types\":\"SMF\"}"), "3"));
    CHECK(last_result->preferred_search && last_result->preferred_search->preferred_collocated_nf_type_ind);
    CHECK(!strcmp(found(OpenAPI_nf_type_MB_SMF, "{\"preferred-nf-instances\":\"" ID("2") "," ID("8") "\"}"), "2"));
    CHECK(last_result->preferred_search == NULL);
    /* The other parameters are before what is preferred */
    CHECK(!strcmp(found(OpenAPI_nf_type_MB_SMF, "{\"preferred-nf-instances\":\"" ID("2") "\",\"tai-list\":[" TAI("000001") "]}"), "1"));

    for (i = 0; i < OGS_ARRAY_SIZE(nfs); i++)
        ogs_sbi_nf_instance_remove(nfs[i]);
#undef ID
#undef SERVICE
#undef LIST
}

/* TS 29.510 V19.8.0 table 6.2.6.2.2-1: “NF instance profiles included in this IE shall not contain authorization attributes (such as the "allowedXXX" attributes of the NFProfile or NFService data types).” */
static void test_discovery_does_not_tell_the_authorization(void)
{
    ogs_sbi_nf_instance_t *nef = register_nf("55555555-5555-4555-8555-555555555555", "NEF",
            "\"allowedNfTypes\":[\"SMF\",\"AF\"],\"allowedNssais\":[{\"sst\":1}],"
            "\"nfServiceList\":{\"1\":{\"serviceInstanceId\":\"1\",\"serviceName\":\"nnef-pfdmanagement\",\"scheme\":\"http\","
            "\"nfServiceStatus\":\"REGISTERED\",\"allowedNfTypes\":[\"SMF\"],"
            "\"versions\":[{\"apiVersionInUri\":\"v1\",\"apiFullVersion\":\"1.0.0\"}]}}");
    static const char *service_map[] = { "{}", "{\"requester-features\":\"20\"}" };
    unsigned int i;

    for (i = 0; i < OGS_ARRAY_SIZE(service_map); i++) {
        OpenAPI_nf_profile_t *profile = NULL;
        OpenAPI_nf_service_t *service = NULL;

        CHECK(discover(OpenAPI_nf_type_NEF, service_map[i]) == 1);
        if (!last_result || !last_result->nf_instances || !last_result->nf_instances->first)
            continue;
        profile = last_result->nf_instances->first->data;
        CHECK(!profile->allowed_nf_types && !profile->allowed_nssais);
        CHECK(!!profile->nf_services != !!profile->nf_service_list);
        if (profile->nf_services)
            service = profile->nf_services->first->data;
        else if (profile->nf_service_list)
            service = ((OpenAPI_map_t *)profile->nf_service_list->first->data)->value;
        CHECK(service && !service->allowed_nf_types);
    }
    /* the NRF keeps them */
    CHECK(nef->num_of_allowed_nf_type == 2 && nef->num_of_allowed_nssai == 1);
    ogs_sbi_nf_instance_remove(nef);
}

int main(void)
{
    if (nrf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the NRF context\n");
        return 2;
    }

    test_mb_smf_is_discovered_by_its_tmgi_range();
    test_mb_smf_is_discovered_by_the_nid_of_the_session();
    test_mb_smf_is_discovered_by_the_sessions_it_adds();
    test_refused_patch_changes_nothing();
    test_patch_of_the_nf_profile();
    test_mb_smf_is_discovered_by_slice_dnn_and_area();
    test_mb_upf_is_discovered_by_area_and_features();
    test_amf_is_discovered_by_a_list_of_tais();
    test_parameters_are_sent_and_read();
    test_preferences();
    test_discovery_does_not_tell_the_authorization();

    printf("nrf-mbs: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
