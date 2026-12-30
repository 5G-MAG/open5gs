/*
 * Unit tests of the data types of the NF profile of the MB-SMF and the MB-UPF (TS 29.510 clauses 6.1.6.2.85 to 6.1.6.2.94)
 * and of the Nmbsmf_MBSSession API that carry the multicast transport address of the MB-UPF (TS 29.532 clauses 6.2.6.2.6,
 * 6.2.6.2.16 and 6.2.6.2.18). Each type is read from JSON by the SBI library and written again, as the NFs do when they register
 * a profile or exchange the message; the attributes, their presence and their names are those of the pinned OpenAPI files
 * (TS29510_Nnrf_NFManagement.yaml V19.8.0 and TS29532_Nmbsmf_MBSSession.yaml V19.3.0). They need no peer.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test mbs-types`. A test carries the board case id
 * of the sentence it checks in its name.
 */

#include <unistd.h>
#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "model/mbs_context_info.h"
#include "model/multicast_transport_address_change_info.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

#define CHECK_STR(expected, actual) do { \
    const char *a_ = (actual); \
    checks++; \
    if (!a_ || strcmp((expected), a_) != 0) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: expected [%s] got [%s]\n", \
                __FILE__, __LINE__, (expected), a_ ? a_ : "(null)"); \
    } \
} while (0)

#define TAI "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"000001\"}"
#define TAI_RANGE "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tacRangeList\":[{\"start\":\"000001\",\"end\":\"0000ff\"}]}"
#define SSM "{\"sourceIpAddr\":{\"ipv4Addr\":\"10.0.0.1\"},\"destIpAddr\":{\"ipv4Addr\":\"232.1.2.3\"}}"
#define PLMN "{\"mcc\":\"001\",\"mnc\":\"01\"}"

/* The type written again after it was read, NULL when the library refuses what it reads. */
#define ROUNDTRIP(name, type) \
static cJSON *name(const char *json_text) \
{ \
    cJSON *json = cJSON_Parse(json_text), *back = NULL; \
    OpenAPI_##type##_t *value = json ? OpenAPI_##type##_parseFromJSON(json) : NULL; \
    \
    if (json) cJSON_Delete(json); \
    if (!value) return NULL; \
    back = OpenAPI_##type##_convertToJSON(value); \
    OpenAPI_##type##_free(value); \
    return back; \
}

ROUNDTRIP(mb_upf_roundtrip, mb_upf_info)
ROUNDTRIP(mb_smf_roundtrip, mb_smf_info)
ROUNDTRIP(tmgi_range_roundtrip, tmgi_range)
ROUNDTRIP(mbs_session_roundtrip, mbs_session)
ROUNDTRIP(mtac_roundtrip, multicast_transport_address_change_info)
ROUNDTRIP(mbs_context_info_roundtrip, mbs_context_info)
ROUNDTRIP(context_update_rsp_roundtrip, nmbsmf_context_update_rsp_data)

#define MB_UPF(extra) \
    "{\"sNssaiMbUpfInfoList\":[{\"sNssai\":{\"sst\":1},\"dnnUpfInfoList\":[{\"dnn\":\"mbs\"}]}]" extra "}"
#define TMGI_RANGE(start, end) \
    "{\"mbsServiceIdStart\":" start ",\"mbsServiceIdEnd\":" end ",\"plmnId\":" PLMN "}"

static const char *str_of(cJSON *object, const char *name)
{
    cJSON *item = object ? cJSON_GetObjectItem(object, name) : NULL;

    return item && cJSON_IsString(item) ? item->valuestring : NULL;
}

static double num_of(cJSON *object, const char *name)
{
    cJSON *item = object ? cJSON_GetObjectItem(object, name) : NULL;

    return item && cJSON_IsNumber(item) ? item->valuedouble : -1;
}

/*
 * - TS 29.510 V19.8.0 Table 6.1.6.2.94-1: "taiList | array(Tai) | O | 1..N | The list of TAIs the MB-UPF can serve. The absence of this attribute and the taiRangeList attribute indicates that the MB-UPF can serve the whole MB-SMF service area defined by the MbSmfServingArea attribute."
 * The list is optional: the TAI of the list is kept, and an MbUpfInfo without it has none.
 */
static void test_248430f37263_the_mb_upf_info_carries_the_optional_tai_list(void)
{
    cJSON *with = mb_upf_roundtrip(MB_UPF(",\"taiList\":[" TAI "]"));
    cJSON *without = mb_upf_roundtrip(MB_UPF(""));
    cJSON *list = with ? cJSON_GetObjectItem(with, "taiList") : NULL;

    CHECK(with != NULL && without != NULL);
    CHECK(list && cJSON_GetArraySize(list) == 1);
    CHECK_STR("000001", str_of(list ? cJSON_GetArrayItem(list, 0) : NULL, "tac"));
    CHECK(without && cJSON_GetObjectItem(without, "taiList") == NULL);
    if (with) cJSON_Delete(with);
    if (without) cJSON_Delete(without);
}

/*
 * - TS 29.510 V19.8.0 Table 6.1.6.2.94-1: "taiRangeList | array(TaiRange) | O | 1..N | The range of TAIs the MB-UPF can serve. The absence of this attribute and the taiList attribute indicates that the MB-UPF can serve the whole MB-SMF service area defined by the MbSmfServingArea attribute."
 */
static void test_c2ec1cbc8ec3_the_mb_upf_info_carries_the_optional_tai_range_list(void)
{
    cJSON *with = mb_upf_roundtrip(MB_UPF(",\"taiRangeList\":[" TAI_RANGE "]"));
    cJSON *without = mb_upf_roundtrip(MB_UPF(""));
    cJSON *list = with ? cJSON_GetObjectItem(with, "taiRangeList") : NULL;
    cJSON *range = list ? cJSON_GetArrayItem(list, 0) : NULL;
    cJSON *tacs = range ? cJSON_GetObjectItem(range, "tacRangeList") : NULL;

    CHECK(with != NULL && without != NULL);
    CHECK(list && cJSON_GetArraySize(list) == 1);
    CHECK(tacs && cJSON_GetArraySize(tacs) == 1);
    CHECK_STR("000001", str_of(tacs ? cJSON_GetArrayItem(tacs, 0) : NULL, "start"));
    CHECK_STR("0000ff", str_of(tacs ? cJSON_GetArrayItem(tacs, 0) : NULL, "end"));
    CHECK(without && cJSON_GetObjectItem(without, "taiRangeList") == NULL);
    if (with) cJSON_Delete(with);
    if (without) cJSON_Delete(without);
}

/*
 * - TS 29.510 V19.8.0 Table 6.1.6.2.94-1: "mbSmfServingArea | array(string) | O | 1..N | The MB-SMF service area(s) the MB-UPF can serve. If not provided, the MB-UPF can serve any MB-SMF service area."
 */
static void test_d988d491e71b_the_mb_upf_info_carries_the_optional_mb_smf_serving_areas(void)
{
    cJSON *with = mb_upf_roundtrip(MB_UPF(",\"mbSmfServingArea\":[\"area-a\",\"area-b\"]"));
    cJSON *without = mb_upf_roundtrip(MB_UPF(""));
    cJSON *list = with ? cJSON_GetObjectItem(with, "mbSmfServingArea") : NULL;

    CHECK(with != NULL && without != NULL);
    CHECK(list && cJSON_GetArraySize(list) == 2);
    CHECK_STR("area-a", list && cJSON_GetArrayItem(list, 0) ? cJSON_GetArrayItem(list, 0)->valuestring : NULL);
    CHECK_STR("area-b", list && cJSON_GetArrayItem(list, 1) ? cJSON_GetArrayItem(list, 1)->valuestring : NULL);
    CHECK(without && cJSON_GetObjectItem(without, "mbSmfServingArea") == NULL);
    if (with) cJSON_Delete(with);
    if (without) cJSON_Delete(without);
}

/*
 * - TS 29.510 V19.8.0 Table 6.1.6.2.85-1: "taiList | array(Tai) | O | 1..N | List of TAIs the MB-SMF can serve. The absence of this attribute and the taiRangeList attribute indicates that the MB-SMF can be selected for any TAI in the serving network."
 */
static void test_8044ba2c27f4_the_mb_smf_info_carries_the_optional_tai_list(void)
{
    cJSON *with = mb_smf_roundtrip("{\"taiList\":[" TAI "]}");
    cJSON *without = mb_smf_roundtrip("{}");
    cJSON *list = with ? cJSON_GetObjectItem(with, "taiList") : NULL;

    CHECK(with != NULL && without != NULL);
    CHECK(list && cJSON_GetArraySize(list) == 1);
    CHECK_STR("000001", str_of(list ? cJSON_GetArrayItem(list, 0) : NULL, "tac"));
    CHECK(without && cJSON_GetObjectItem(without, "taiList") == NULL);
    if (with) cJSON_Delete(with);
    if (without) cJSON_Delete(without);
}

/*
 * - TS 29.510 V19.8.0 Table 6.1.6.2.85-1: "taiRangeList | array(TaiRange) | O | 1..N | The range of TAIs the MB-SMF can serve. The absence of this attribute and the taiList attribute indicates that the MB-SMF can be selected for any TAI in the serving network."
 */
static void test_b98bae6c5ba4_the_mb_smf_info_carries_the_optional_tai_range_list(void)
{
    cJSON *with = mb_smf_roundtrip("{\"taiRangeList\":[" TAI_RANGE "]}");
    cJSON *without = mb_smf_roundtrip("{}");
    cJSON *list = with ? cJSON_GetObjectItem(with, "taiRangeList") : NULL;
    cJSON *tacs = list && cJSON_GetArrayItem(list, 0) ? cJSON_GetObjectItem(cJSON_GetArrayItem(list, 0), "tacRangeList") : NULL;

    CHECK(with != NULL && without != NULL);
    CHECK(list && cJSON_GetArraySize(list) == 1);
    CHECK_STR("0000ff", str_of(tacs ? cJSON_GetArrayItem(tacs, 0) : NULL, "end"));
    CHECK(without && cJSON_GetObjectItem(without, "taiRangeList") == NULL);
    if (with) cJSON_Delete(with);
    if (without) cJSON_Delete(without);
}

/*
 * - TS 29.510 V19.8.0 Table 6.1.6.2.86-1: "mbsServiceIdStart | string | M | 1 | First MBS Service ID value identifying the start of a TMGI range. The value shall be coded as defined for the mbsServiceId attribute of the Tmgi data type defined in TS 29.571 [7]. Pattern: '^[A-Fa-f0-9]{6}$'"
 * The attribute is mandatory and a string: a range without it, or with a number in its place, is refused; the six hexadecimal digits
 * come back as they were given, in either case.
 */
static void test_35e5efa27465_the_tmgi_range_has_a_mandatory_mbs_service_id_start(void)
{
    cJSON *upper = tmgi_range_roundtrip(TMGI_RANGE("\"00AB1F\"", "\"FFFFFF\""));
    cJSON *lower = tmgi_range_roundtrip(TMGI_RANGE("\"00ab1f\"", "\"ffffff\""));
    cJSON *missing = tmgi_range_roundtrip("{\"mbsServiceIdEnd\":\"0000ff\",\"plmnId\":" PLMN "}");
    cJSON *number = tmgi_range_roundtrip(TMGI_RANGE("171", "\"0000ff\""));

    CHECK_STR("00AB1F", str_of(upper, "mbsServiceIdStart"));
    CHECK_STR("00ab1f", str_of(lower, "mbsServiceIdStart"));
    CHECK(missing == NULL);
    CHECK(number == NULL);
    if (upper) cJSON_Delete(upper);
    if (lower) cJSON_Delete(lower);
}

/*
 * - TS 29.510 V19.8.0 Table 6.1.6.2.86-1: "mbsServiceIdEnd | string | M | 1 | Last MBS Service ID value identifying the end of a TMGI range. The value shall be coded as defined for the mbsServiceId attribute of the Tmgi data type defined in TS 29.571 [7]. Pattern: '^[A-Fa-f0-9]{6}$'"
 */
static void test_44692a270018_the_tmgi_range_has_a_mandatory_mbs_service_id_end(void)
{
    cJSON *upper = tmgi_range_roundtrip(TMGI_RANGE("\"000000\"", "\"FFFFFF\""));
    cJSON *lower = tmgi_range_roundtrip(TMGI_RANGE("\"000000\"", "\"ffffff\""));
    cJSON *missing = tmgi_range_roundtrip("{\"mbsServiceIdStart\":\"000000\",\"plmnId\":" PLMN "}");
    cJSON *number = tmgi_range_roundtrip(TMGI_RANGE("\"000000\"", "255"));

    CHECK_STR("FFFFFF", str_of(upper, "mbsServiceIdEnd"));
    CHECK_STR("ffffff", str_of(lower, "mbsServiceIdEnd"));
    CHECK(missing == NULL);
    CHECK(number == NULL);
    if (upper) cJSON_Delete(upper);
    if (lower) cJSON_Delete(lower);
}

/*
 * - TS 29.510 V19.8.0 Table 6.1.6.2.87-1: "mbsSessionId | MbsSessionId | M | 1 | MBS session identifier"
 * An MbsSession without the identifier is refused; with it the TMGI comes back.
 */
static void test_b50d656c688d_the_mbs_session_has_a_mandatory_mbs_session_id(void)
{
    cJSON *with = mbs_session_roundtrip("{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000010\",\"plmnId\":" PLMN "}}}");
    cJSON *without = mbs_session_roundtrip("{}");
    cJSON *id = with ? cJSON_GetObjectItem(with, "mbsSessionId") : NULL;
    cJSON *tmgi = id ? cJSON_GetObjectItem(id, "tmgi") : NULL;

    CHECK_STR("000010", str_of(tmgi, "mbsServiceId"));
    CHECK(without == NULL);
    if (with) cJSON_Delete(with);
}

/*
 * - TS 29.510 V19.8.0 Table 6.1.6.2.87-1: "mbsAreaSessions | map(MbsServiceAreaInfo) | C | 1..N | Map of Area Session Id and related MBS Service Area information used for MBS session with location dependent content. The Area Session ID together with the mbsSessionId (TMGI) uniquely identifies the MBS session in a specific MBS service area. For an MBS session with location dependent content, one map entry shall be registered for each MBS Service Area served by the MBS session. The key of the map shall be the areaSessionId."
 * One entry for each MBS Service Area, keyed by the Area Session ID, each with its service area.
 */
static void test_e76f069afe7d_the_mbs_session_carries_one_map_entry_for_each_area_session(void)
{
    cJSON *back = mbs_session_roundtrip("{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000010\",\"plmnId\":" PLMN "}},"
            "\"mbsAreaSessions\":{\"1\":{\"areaSessionId\":1,\"mbsServiceArea\":{\"taiList\":[" TAI "]}},"
            "\"2\":{\"areaSessionId\":2,\"mbsServiceArea\":{\"taiList\":[" TAI "]}}}}");
    cJSON *areas = back ? cJSON_GetObjectItem(back, "mbsAreaSessions") : NULL;
    cJSON *one = areas ? cJSON_GetObjectItem(areas, "1") : NULL;
    cJSON *two = areas ? cJSON_GetObjectItem(areas, "2") : NULL;

    CHECK(areas && cJSON_GetArraySize(areas) == 2);
    CHECK(num_of(one, "areaSessionId") == 1 && cJSON_GetObjectItem(one, "mbsServiceArea") != NULL);
    CHECK(num_of(two, "areaSessionId") == 2 && cJSON_GetObjectItem(two, "mbsServiceArea") != NULL);
    if (back) cJSON_Delete(back);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.6.2.18-1: "cTeid | Uint32 | M | 1 | This IE shall contain the new Common TEID allocated by the MB-UPF to receive the MBS session data over the N19mb reference point."
 * The attribute is mandatory: without it the type is refused, with it the number comes back, also the largest Uint32.
 */
static void test_4b3ef6612de6_the_multicast_transport_address_change_info_has_a_mandatory_c_teid(void)
{
    cJSON *with = mtac_roundtrip("{\"llSsm\":" SSM ",\"cTeid\":4294967295}");
    cJSON *without = mtac_roundtrip("{\"llSsm\":" SSM "}");

    CHECK(with && num_of(with, "cTeid") == 4294967295.0);
    CHECK(without == NULL);
    if (with) cJSON_Delete(with);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.6.2.18-1: "llSsm | Ssm | M | 1 | This IE shall indicate the new multicast transport address (i.e. source IP address and destination multicast address) allocated by the MB-UPF to receive the MBS session data over the N19mb reference point."
 * The attribute is mandatory and has the source and the destination address; the Area Session ID of a location dependent session is optional.
 */
static void test_ba904eb4a8bc_the_multicast_transport_address_change_info_has_a_mandatory_ll_ssm(void)
{
    cJSON *with = mtac_roundtrip("{\"llSsm\":" SSM ",\"cTeid\":1,\"areaSessionId\":7}");
    cJSON *without = mtac_roundtrip("{\"cTeid\":1}");
    cJSON *ssm = with ? cJSON_GetObjectItem(with, "llSsm") : NULL;
    cJSON *src = ssm ? cJSON_GetObjectItem(ssm, "sourceIpAddr") : NULL;
    cJSON *dst = ssm ? cJSON_GetObjectItem(ssm, "destIpAddr") : NULL;

    CHECK_STR("10.0.0.1", str_of(src, "ipv4Addr"));
    CHECK_STR("232.1.2.3", str_of(dst, "ipv4Addr"));
    CHECK(num_of(with, "areaSessionId") == 7);
    CHECK(without == NULL);
    if (with) cJSON_Delete(with);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.6.2.16-1: "llSsm | Ssm | O | 0..1 | This IE may be present if multicast transport may be used over N19mb. When present, it shall contain the Low Layer Source Specific Multicast Address allocated by the MB-UPF."
 */
static void test_aeabe97a04bc_the_mbs_context_info_carries_the_optional_ll_ssm(void)
{
    cJSON *with = mbs_context_info_roundtrip("{\"llSsm\":" SSM "}");
    cJSON *without = mbs_context_info_roundtrip("{\"anyUeInd\":true}");
    cJSON *dst = with && cJSON_GetObjectItem(with, "llSsm") ? cJSON_GetObjectItem(cJSON_GetObjectItem(with, "llSsm"), "destIpAddr") : NULL;

    CHECK_STR("232.1.2.3", str_of(dst, "ipv4Addr"));
    CHECK(without != NULL && cJSON_GetObjectItem(without, "llSsm") == NULL);
    if (with) cJSON_Delete(with);
    if (without) cJSON_Delete(without);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.6.2.16-1: "cTeid | Uint32 | O | 0..1 | This IE may be present if multicast transport may be used over N19mb. When present, it shall contain the Common TEID allocated by the MB-UPF."
 * A Common TEID of 0 is a value and is kept, as is the absence of the attribute.
 */
static void test_b81e320fd9b8_the_mbs_context_info_carries_the_optional_c_teid(void)
{
    cJSON *with = mbs_context_info_roundtrip("{\"cTeid\":305419896}");
    cJSON *zero = mbs_context_info_roundtrip("{\"cTeid\":0}");
    cJSON *without = mbs_context_info_roundtrip("{\"anyUeInd\":true}");

    CHECK(with && num_of(with, "cTeid") == 305419896.0);
    CHECK(zero && cJSON_GetObjectItem(zero, "cTeid") != NULL && num_of(zero, "cTeid") == 0);
    CHECK(without != NULL && cJSON_GetObjectItem(without, "cTeid") == NULL);
    if (with) cJSON_Delete(with);
    if (zero) cJSON_Delete(zero);
    if (without) cJSON_Delete(without);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.6.2.6-1: "llSsm | Ssm | C | 0..1 | This IE shall be present if the n2Info IE is absent and multicast transport is used over N19mb. When present, it shall contain the Low Layer Source Specific Multicast Address allocated by the MB-UPF."
 * A ContextUpdateRspData without n2MbsSmInfo carries the Low Layer SSM, and one without it carries none.
 */
static void test_cd015e84ff11_the_context_update_rsp_data_carries_the_ll_ssm_without_n2_information(void)
{
    cJSON *with = context_update_rsp_roundtrip("{\"llSsm\":" SSM ",\"cTeid\":1}");
    cJSON *without = context_update_rsp_roundtrip("{}");
    cJSON *ssm = with ? cJSON_GetObjectItem(with, "llSsm") : NULL;

    CHECK(ssm != NULL && with && cJSON_GetObjectItem(with, "n2MbsSmInfo") == NULL);
    CHECK_STR("10.0.0.1", str_of(ssm ? cJSON_GetObjectItem(ssm, "sourceIpAddr") : NULL, "ipv4Addr"));
    CHECK(without != NULL && cJSON_GetObjectItem(without, "llSsm") == NULL);
    if (with) cJSON_Delete(with);
    if (without) cJSON_Delete(without);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.6.2.6-1: "cTeid | Uint32 | C | 0..1 | This IE shall be present if the n2Info IE is absent and multicast transport is used over N19mb. When present, it shall contain the Common TEID allocated by the MB-UPF."
 */
static void test_b6127796dd91_the_context_update_rsp_data_carries_the_c_teid_without_n2_information(void)
{
    cJSON *with = context_update_rsp_roundtrip("{\"llSsm\":" SSM ",\"cTeid\":2864434397}");
    cJSON *without = context_update_rsp_roundtrip("{}");

    CHECK(with && num_of(with, "cTeid") == 2864434397.0 && cJSON_GetObjectItem(with, "n2MbsSmInfo") == NULL);
    CHECK(without != NULL && cJSON_GetObjectItem(without, "cTeid") == NULL);
    if (with) cJSON_Delete(with);
    if (without) cJSON_Delete(without);
}

/*
 * - TS 29.503 V19.7.0 clause 6.1.3.31.3.1: "UDM shall return the 5MBS Subscription Data for the UE identified by the supi."
 * - TS 29.503 V19.7.0 Table 6.1.3.31.3.1-3: "MbsSubscriptionData | M | 1 | 200 OK | Upon success, a response body containing the 5MBS Subscription Data shall be returned."
 * - TS 29.503 V19.7.0 Table 6.1.3.1-1: "MbsSubscriptionData (Document) | /{supi}/mbs-data | GET | Retrieve the UE's 5MBS subscription data"
 * Implementation choice, the specification is inconsistent: the table and the resource clause name the resource mbs-data, the
 * OpenAPI file of the same version (TS29503_Nudm_SDM.yaml V19.7.0) names the path /{supi}/5mbs-data, and the code follows the file.
 * The GET of the UE of the SUPI on that path is read as the resource of the data, and a 200 answer with MbsSubscriptionData is
 * the body that the consumer reads back as the 5MBS subscription data of the UE.
 */
static void test_6aa8c8103284_83d7a953a144_aa01ef6d53bc_the_5mbs_data_resource_answers_with_the_mbs_subscription_data(void)
{
    static const char *supi = "imsi-999700000000001";
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    ogs_sbi_response_t *response = NULL;
    ogs_sbi_message_t parsed, message;
    cJSON *json = cJSON_Parse("{\"mbsAllowed\":true,\"mbsSessionIdList\":[{\"tmgi\":{\"mbsServiceId\":\"000001\","
            "\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}}]}");
    OpenAPI_mbs_subscription_data_t *data = json ? OpenAPI_mbs_subscription_data_parseFromJSON(json) : NULL;

    cJSON_Delete(json);
    CHECK(request != NULL && data != NULL);
    if (!request || !data) {
        if (request) ogs_sbi_request_free(request);
        if (data) OpenAPI_mbs_subscription_data_free(data);
        return;
    }

    /* the request: GET of the 5mbs-data of the SUPI of the Nudm_SDM service */
    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_GET);
    request->h.uri = ogs_strdup("/nudm-sdm/v2/imsi-999700000000001/5mbs-data");
    memset(&parsed, 0, sizeof(parsed));
    CHECK(ogs_sbi_parse_request(&parsed, request) == OGS_OK);
    CHECK_STR("nudm-sdm", parsed.h.service.name);
    CHECK_STR(supi, parsed.h.resource.component[0]);
    CHECK_STR(OGS_SBI_RESOURCE_NAME_5MBS_DATA, parsed.h.resource.component[1]);
    ogs_sbi_message_free(&parsed);
    ogs_sbi_request_free(request);

    /* the answer: 200 OK, the body is the MbsSubscriptionData, and the consumer reads it back */
    memset(&message, 0, sizeof(message));
    message.MbsSubscriptionData = data;
    response = ogs_sbi_build_response(&message, OGS_SBI_HTTP_STATUS_OK);
    CHECK(response != NULL);
    if (response) {
        cJSON *body = response->http.content ? cJSON_Parse(response->http.content) : NULL;

        CHECK(response->status == OGS_SBI_HTTP_STATUS_OK);
        CHECK(body && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(body, "mbsAllowed")));
        CHECK(body && cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(body, "mbsSessionIdList")) == 1);
        if (body) cJSON_Delete(body);

        response->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_GET);
        response->h.uri = ogs_strdup("http://udm.example/nudm-sdm/v2/imsi-999700000000001/5mbs-data");
        memset(&parsed, 0, sizeof(parsed));
        CHECK(ogs_sbi_parse_response(&parsed, response) == OGS_OK);
        CHECK(parsed.MbsSubscriptionData != NULL);
        if (parsed.MbsSubscriptionData) {
            CHECK(parsed.MbsSubscriptionData->is_mbs_allowed && parsed.MbsSubscriptionData->mbs_allowed);
            CHECK(parsed.MbsSubscriptionData->mbs_session_id_list &&
                    parsed.MbsSubscriptionData->mbs_session_id_list->count == 1);
        }
        ogs_sbi_message_free(&parsed);
        ogs_sbi_response_free(response);
    }
    OpenAPI_mbs_subscription_data_free(data);
}

/*
 * - TS 29.532 V19.3.0 Table 6.2.6.2.6-1: "n2MbsSmInfo | N2MbsSmInfo | C | 0..1 | This IE shall be present if N2 MBS Session Management Information (container) needs to be sent to the NF Service Consumer. |"
 * A ContextUpdateRspData with the N2 MBS Session Management Information carries it, with the type of the NGAP IE and the reference of
 * the container; one without it carries none (the answer of the MB-SMF without a container is a 204 and has no such body).
 */
static void test_61c06dad5dcd_the_context_update_rsp_data_carries_the_n2_mbs_sm_info_when_a_container_is_sent(void)
{
    cJSON *with = context_update_rsp_roundtrip("{\"n2MbsSmInfo\":{\"ngapIeType\":\"MBS_DIS_SETUP_RSP\",\"ngapData\":{\"contentId\":\"n2-1\"}}}");
    cJSON *without = context_update_rsp_roundtrip("{}");
    cJSON *info = with ? cJSON_GetObjectItem(with, "n2MbsSmInfo") : NULL;

    CHECK(info != NULL);
    CHECK_STR("MBS_DIS_SETUP_RSP", str_of(info, "ngapIeType"));
    CHECK_STR("n2-1", str_of(info ? cJSON_GetObjectItem(info, "ngapData") : NULL, "contentId"));
    CHECK(without != NULL && cJSON_GetObjectItem(without, "n2MbsSmInfo") == NULL);
    if (with) cJSON_Delete(with);
    if (without) cJSON_Delete(without);
}

int main(void)
{
    char dir[] = "/tmp/mbs-types-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "mbs-types", "-c", path, NULL };

    if (!mkdtemp(dir)) return 2;
    snprintf(path, sizeof(path), "%s/test.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return 2;
    fputs("logger:\n  level: error\nglobal:\n  max:\n    ue: 8\n", fp);
    fclose(fp);
    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) {
        fprintf(stderr, "FAIL: cannot initialise the application\n");
        return 2;
    }
    unlink(path);
    rmdir(dir);
    ogs_log_install_domain(&__ogs_sbi_domain, "sbi", OGS_LOG_FATAL);
    ogs_sbi_message_init(16, 16);

    test_248430f37263_the_mb_upf_info_carries_the_optional_tai_list();
    test_c2ec1cbc8ec3_the_mb_upf_info_carries_the_optional_tai_range_list();
    test_d988d491e71b_the_mb_upf_info_carries_the_optional_mb_smf_serving_areas();
    test_8044ba2c27f4_the_mb_smf_info_carries_the_optional_tai_list();
    test_b98bae6c5ba4_the_mb_smf_info_carries_the_optional_tai_range_list();
    test_35e5efa27465_the_tmgi_range_has_a_mandatory_mbs_service_id_start();
    test_44692a270018_the_tmgi_range_has_a_mandatory_mbs_service_id_end();
    test_b50d656c688d_the_mbs_session_has_a_mandatory_mbs_session_id();
    test_e76f069afe7d_the_mbs_session_carries_one_map_entry_for_each_area_session();
    test_4b3ef6612de6_the_multicast_transport_address_change_info_has_a_mandatory_c_teid();
    test_ba904eb4a8bc_the_multicast_transport_address_change_info_has_a_mandatory_ll_ssm();
    test_aeabe97a04bc_the_mbs_context_info_carries_the_optional_ll_ssm();
    test_b81e320fd9b8_the_mbs_context_info_carries_the_optional_c_teid();
    test_6aa8c8103284_83d7a953a144_aa01ef6d53bc_the_5mbs_data_resource_answers_with_the_mbs_subscription_data();
    test_61c06dad5dcd_the_context_update_rsp_data_carries_the_n2_mbs_sm_info_when_a_container_is_sent();
    test_cd015e84ff11_the_context_update_rsp_data_carries_the_ll_ssm_without_n2_information();
    test_b6127796dd91_the_context_update_rsp_data_carries_the_c_teid_without_n2_information();

    ogs_sbi_message_final();
    ogs_app_terminate();
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
