/*
 * Unit tests of rows of the NEF that the other test programs of the NEF do not name: the list of the MBS FSA IDs and the Associated
 * Session ID of the creation of a broadcast MBS session, and the MBS Session Assistance information of a modification of the MBS
 * Parameters Provisioning. They use the harness of the unit tests of the NEF (tests/unit/nef-rows-harness.c): the request of the AF
 * goes to the entry point of the NEF that takes it, what the NEF asks of the MB-SMF and the UDM and what it answers the AF is what
 * the test reads.
 * Self-contained (its own main): `meson test nef-extra-rows`.
 */

#include "nef-rows-harness.h"
#include "nnef-pp.h"
#include "nnef-session.h"

#define SESS NEF_API_NAME_MBS_SESSION
#define SESSIONS NEF_RESOURCE_NAME_MBS_SESSIONS

#define PLMN "{\"mcc\":\"999\",\"mnc\":\"70\"}"
#define TMGI "{\"mbsServiceId\":\"000001\",\"plmnId\":" PLMN "}"
#define SESSION_ID "\"mbsSessionId\":{\"tmgi\":" TMGI "}"
#define TMGI1 "{\"tmgi\":{\"mbsServiceId\":\"000001\",\"plmnId\":" PLMN "}}"
#define TMGI2 "{\"tmgi\":{\"mbsServiceId\":\"000002\",\"plmnId\":" PLMN "}}"
#define U1 "msisdn-4915100000001"
#define U2 "msisdn-4915100000002"
#define U3 "msisdn-4915100000003"
#define FSA_LIST "[\"00abcd\",\"000007\"]"

static void s_req(const char *method, const char *seg1, const char *body)
{
    rows_af_request(nef_session_handle_request, SESS, method, SESSIONS, seg1, NULL, body);
}

static void pp_req(const char *method, const char *id, const char *body)
{
    rows_af_request(nef_pp_handle_request, NEF_API_NAME_MBS_SESSION, method, NEF_RESOURCE_NAME_MBS_PP, id, NULL, body);
}

static void reset(void)
{
    rows_clear();
    rows_af_clear();
    nef_res_remove_all();
    nef_self()->mbs_policy_authorization = false;
    nef_self()->mbs_pcf_binding_lookup = false;
}

/* The JSON of the member \p b of the member \p a of the JSON \p text (the member \p a when \p b is NULL), in a buffer until the next call */
static const char *jget(const char *text, const char *a, const char *b)
{
    static char buffer[2048];
    cJSON *doc = text ? cJSON_Parse(text) : NULL, *item = cJSON_GetObjectItemCaseSensitive(doc, a);
    char *printed = NULL;
    const char *value = NULL;

    if (b)
        item = cJSON_GetObjectItemCaseSensitive(item, b);
    if (item) {
        printed = cJSON_PrintUnformatted(item);
        snprintf(buffer, sizeof(buffer), "%s", printed);
        cJSON_free(printed);
        value = buffer;
    }
    cJSON_Delete(doc);

    return value;
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.3.2: “- within the " mbsFsaIdList" attribute, the list of MBS frequency selection area Identifiers (i.e. FSA IDs); and”
 * TS 29.522 V19.7.0 clause 4.4.29.3.2: “- within the "associatedSessionId" attribute, the Associated Session ID; and”
 * TS 29.532 V19.3.0 Table 6.2.8-1: “1 | MOCNS | Multiple Operators Core Network Support This feature indicates that the MB-SMF supports the resource sharing across broadcast MBS Sessions during network sharing as specified in clauses 6.18 and 7.3.7 of 3GPP TS 23.247 [14]. The NF service consumer may use the feature for selecting an MB-SMF supporting MOCN function, e.g. support of receiving the associatedSessionId attribute in the MbsSession data type (as defined in 3GPP TS 29.571 [18]) and communicating the same to the NG-RAN.”
 * The creation of a broadcast MBS session may carry the list of the MBS FSA IDs, which goes to the MB-SMF as it is; with the feature
 * 5MBS2 negotiated with the AF it may carry the Associated Session ID, which goes to the MB-SMF with the feature of its API that
 * supports the resource sharing during network sharing (MOCNS), and which is not passed on when the AF did not negotiate the feature.
 */
static void test_13f54aa542e7_b1aca8b86f15_8ad043b85835_the_fsa_ids_and_the_associated_session_id_of_a_broadcast_session_go_to_the_mbsmf(void)
{
    reset();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL,
            "{\"afId\":\"af-1\",\"mbsSession\":{\"serviceType\":\"BROADCAST\"," SESSION_ID ",\"mbsFsaIdList\":" FSA_LIST "}}");
    CHECK_INT(1, out.requests);
    CHECK_STR("nmbsmf-mbssession", out.service_name);
    CHECK_STR(OGS_SBI_HTTP_METHOD_POST, out.method);
    CHECK_JSON(FSA_LIST, jget(out.body, "mbsSession", "mbsFsaIdList"));
    CHECK(jget(out.body, "mbsSession", "associatedSessionId") == NULL);

    /* the feature negotiated: the Associated Session ID goes on, and the feature of the MB-SMF API that carries it is named */
    reset();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL,
            "{\"afId\":\"af-1\",\"suppFeat\":\"1\",\"mbsSession\":{\"serviceType\":\"BROADCAST\"," SESSION_ID
            ",\"mbsFsaIdList\":" FSA_LIST ",\"associatedSessionId\":\"assoc-1\"}}");
    CHECK_INT(1, out.requests);
    CHECK_JSON(FSA_LIST, jget(out.body, "mbsSession", "mbsFsaIdList"));
    CHECK_STR("\"assoc-1\"", jget(out.body, "mbsSession", "associatedSessionId"));
    CHECK_STR("\"1\"", jget(out.body, "supportedFeatures", NULL));

    /* the feature not negotiated: the Associated Session ID is not passed on, the FSA IDs are */
    reset();
    s_req(OGS_SBI_HTTP_METHOD_POST, NULL,
            "{\"afId\":\"af-1\",\"mbsSession\":{\"serviceType\":\"BROADCAST\"," SESSION_ID
            ",\"mbsFsaIdList\":" FSA_LIST ",\"associatedSessionId\":\"assoc-1\"}}");
    CHECK_INT(1, out.requests);
    CHECK_JSON(FSA_LIST, jget(out.body, "mbsSession", "mbsFsaIdList"));
    CHECK(jget(out.body, "mbsSession", "associatedSessionId") == NULL);
    reset();
}

/* The UDM answers the requests of the NEF, one after the other, until the AF is answered (a group that it does not know is a 404) */
static void udm_answers_until_the_af_is_answered(void)
{
    int guard;

    for (guard = 0; guard < 16 && sent.answers == 0; guard++) {
        int status = out.method && strcmp(out.method, OGS_SBI_HTTP_METHOD_GET) == 0 ? OGS_SBI_HTTP_STATUS_NOT_FOUND :
            OGS_SBI_HTTP_STATUS_NO_CONTENT;

        rows_producer_answers_last(nef_pp_handle_response, status, NULL, NULL);
    }
}

/*
 * TS 29.522 V19.7.0 Table 5.20.5.2.8-1: “mbsSessAssistInfo | MbsSessAssistInfo | O | 0..1 | Contains the updated MBS Session Assistance information data set(s) that the AF requests to provision. | 5MBS2”
 * TS 29.522 V19.7.0 clause 5.20.2.7.3.3: “This method enables an AF to request the modification of an existing Individual MBS Parameters Provisioning resource at the NEF.”
 * The AF modifies the Individual MBS Parameters Provisioning resource with the MBS Session Assistance information that it requests to
 * provision: the information that the resource held is the updated one, and the AF is answered 200 with the representation that holds it.
 */
static void test_12e5e13599ae_8ad043b85835_the_patch_of_the_provisioning_updates_the_assistance_information(void)
{
    nef_res_t *res = NULL;
    cJSON *doc = NULL, *data = NULL, *entry = NULL;

    reset();
    rows_clear_out();
    pp_req(OGS_SBI_HTTP_METHOD_POST, NULL,
            "{\"afId\":\"af-1\",\"suppFeat\":\"1\",\"mbsSessAssistInfo\":{\"mbsSessAssistData\":[{\"mbsSessionId\":" TMGI1
            ",\"assistanceInfo\":[\"" U1 "\",\"" U2 "\"]}]}}");
    res = out.res;
    CHECK(res != NULL);
    udm_answers_until_the_af_is_answered();
    CHECK_INT(201, sent.status);
    if (!res) {
        reset();
        return;
    }

    rows_clear();
    pp_req(OGS_SBI_HTTP_METHOD_PATCH, res->res_id,
            "{\"mbsSessAssistInfo\":{\"mbsSessAssistData\":[{\"mbsSessionId\":" TMGI2 ",\"assistanceInfo\":[\"" U3 "\"]}]}}");
    CHECK(out.requests >= 1);
    udm_answers_until_the_af_is_answered();
    CHECK_INT(200, sent.status);
    doc = sent.body ? cJSON_Parse(sent.body) : NULL;
    data = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(doc, "mbsSessAssistInfo"), "mbsSessAssistData");
    CHECK(cJSON_IsArray(data) && cJSON_GetArraySize(data) == 1);
    entry = cJSON_GetArrayItem(data, 0);
    {
        cJSON *tmgi = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(
                    cJSON_GetObjectItemCaseSensitive(entry, "mbsSessionId"), "tmgi"), "mbsServiceId");

        CHECK(cJSON_IsString(tmgi) && strcmp(tmgi->valuestring, "000002") == 0);
    }
    CHECK_HAS(sent.body, U3);
    CHECK_LACKS(sent.body, U1);
    cJSON_Delete(doc);

    /* what the AF retrieves afterwards is the same representation */
    rows_clear();
    pp_req(OGS_SBI_HTTP_METHOD_GET, res->res_id, NULL);
    CHECK_INT(200, sent.status);
    CHECK_HAS(sent.body, U3);
    CHECK_LACKS(sent.body, U1);
    reset();
}

int main(void)
{
    if (rows_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the NEF context\n");
        return 2;
    }

    test_13f54aa542e7_b1aca8b86f15_8ad043b85835_the_fsa_ids_and_the_associated_session_id_of_a_broadcast_session_go_to_the_mbsmf();
    test_12e5e13599ae_8ad043b85835_the_patch_of_the_provisioning_updates_the_assistance_information();

    rows_teardown();
    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
