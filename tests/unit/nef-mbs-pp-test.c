/*
 * Unit test of the MBS Parameters Provisioning resources of the MBSSession API of the NEF (TS 29.522 V19.7.0 clauses 5.20.2.6 and
 * 5.20.2.7, procedures of clause 4.4.29.4): the checks of what the AF sends, what the NEF keeps and answers, the plan of the requests
 * to the UDM (Nudm_ParameterProvision of TS 29.503 V19.7.0) and each request of it. All of it runs on strings, without a peer.
 *
 * The case ids are those of the board (ProjectTrackers board 84): b27571b705ef, ff423a61463a, 89f20e1680db, fd204b742c81,
 * 75276eb91df7, 5f62578d82cd, 9d9781a98a4f, a6d343726557 (task #420), c88760e068f7, 1b5b4adc40fd, 20c481e3a08d, 1eb69a191ac3,
 * 509a6d8958a1 (task #847), eacd8385ecb5 (task #463), 3adf28edde4a, 00c310850923, f1e87273aa6d, 5a0728bf08a1, 23ed795d0e55 (task #810),
 * 44effa2d1d17, 79993a3a9fbf, ee2b6ed2c33e, 52105b13ab7a, a3be9364d41c, c9ad975b9dfc, 7fa08de8df19 (task #812), 93f520abc7cb, 7a6e56e0966a
 * (task #619).
 */

#include <unistd.h>
#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "relay.h"
#include "nnef-relay-api.h"
#include "nnef-session.h"
#include "nnef-pp.h"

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

/* The text \p actual is the JSON document \p expected, whatever the order of the members */
#define CHECK_JSON(expected, actual) do { \
    char *t_ = (actual); \
    cJSON *a_ = t_ ? cJSON_Parse(t_) : NULL, *e_ = cJSON_Parse(expected); \
    checks++; \
    if (!a_ || !e_ || !cJSON_Compare(a_, e_, 1)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: expected %s got %s\n", __FILE__, __LINE__, (expected), t_ ? t_ : "(null)"); \
    } \
    cJSON_Delete(a_); \
    cJSON_Delete(e_); \
    if (t_) \
        ogs_free(t_); \
} while (0)

#define PLMN "{\"mcc\":\"999\",\"mnc\":\"70\"}"
#define TMGI1 "{\"tmgi\":{\"mbsServiceId\":\"000001\",\"plmnId\":" PLMN "}}"
#define TMGI2 "{\"tmgi\":{\"mbsServiceId\":\"000002\",\"plmnId\":" PLMN "}}"
#define SSM1 "{\"ssm\":{\"sourceIpAddr\":{\"ipv4Addr\":\"10.0.0.1\"},\"destIpAddr\":{\"ipv4Addr\":\"232.0.0.1\"}}}"
#define GROUP1 "extgroupid-g1@example.com"
#define GROUP2 "extgroupid-g2@example.com"
#define U1 "msisdn-4915100000001"
#define U2 "msisdn-4915100000002"

#define AUTH_DATA "{\"extGroupId\":\"" GROUP1 "\",\"gpsisList\":{\"a\":\"" U1 "\",\"b\":\"" U2 "\"}," \
        "\"mbsSessionIdList\":{\"5mbsSessionIds\":[" TMGI1 "]}}"
#define AUTH_DATA_NO_LIST "{\"extGroupId\":\"" GROUP1 "\",\"mbsSessionIdList\":{\"5mbsSessionIds\":[" TMGI1 "]}}"
#define ASSIST_LIST "{\"mbsSessionId\":" TMGI1 ",\"assistanceInfo\":[\"" U1 "\",\"" U2 "\"]}"
#define ASSIST_ALL "{\"mbsSessionId\":" TMGI2 "}"

static cJSON *J(const char *text)
{
    cJSON *doc = cJSON_Parse(text);

    ogs_assert(doc);
    return doc;
}

/* The status the check of \p text gives, with the attribute and cause */
static int check_data(const char *text, unsigned features, const char **detail, const char **cause)
{
    cJSON *doc = J(text);
    int status = nef_pp_check_data(doc, features, detail, cause);

    cJSON_Delete(doc);
    return status;
}

static int check_patch(const char *text, const char **detail, const char **cause)
{
    cJSON *doc = J(text);
    int status = nef_pp_check_patch(doc, detail, cause);

    cJSON_Delete(doc);
    return status;
}

/* The plan of a request on the stored data; the stored data of \p doc_text */
static char *stored_of(const char *doc_text)
{
    cJSON *doc = J(doc_text);
    char *stored = nef_pp_stored(doc);

    cJSON_Delete(doc);
    return stored;
}

static char *plan_of(const char *method, const char *old_doc, const char *new_doc, bool members_given)
{
    char *old_text = old_doc ? stored_of(old_doc) : NULL, *new_text = new_doc ? stored_of(new_doc) : NULL;
    char *plan = nef_pp_plan(method, old_text, new_text, members_given);

    if (old_text)
        ogs_free(old_text);
    if (new_text)
        ogs_free(new_text);
    return plan;
}

/* The steps of a plan, as JSON text */
static char *steps_of(char *plan)
{
    cJSON *doc = plan ? cJSON_Parse(plan) : NULL, *steps = cJSON_GetObjectItemCaseSensitive(doc, "steps");
    char *text = steps ? cJSON_PrintUnformatted(steps) : NULL, *copy = NULL;

    if (text) {
        copy = ogs_strdup(text);
        cJSON_free(text);
    }
    cJSON_Delete(doc);
    if (plan)
        ogs_free(plan);
    return copy;
}

#define DOC_AUTH "{\"afId\":\"af-1\",\"mbsSessAuthData\":" AUTH_DATA ",\"suppFeat\":\"1\"}"
#define DOC_AUTH_NO_LIST "{\"afId\":\"af-1\",\"mbsSessAuthData\":" AUTH_DATA_NO_LIST "}"
#define DOC_ASSIST "{\"afId\":\"af-1\",\"mbsSessAssistInfo\":{\"mbsSessAssistData\":[" ASSIST_LIST "]},\"suppFeat\":\"1\"}"
#define DOC_BOTH "{\"afId\":\"af-1\",\"mbsSessAuthData\":" AUTH_DATA ",\"mbsSessAssistInfo\":{\"mbsSessAssistData\":[" \
        ASSIST_LIST "," ASSIST_ALL "]},\"suppFeat\":\"1\"}"

/*
 * The resources of the MBS Parameters Provisioning are below the API URI of the MBSSession API.
 * TS 29.522 V19.7.0 clause 5.20.2.1: “MBS Parameters Provisionings | /mbs-pp | GET | Retrieve all the MBS Parameters Provisioning resources.”
 * TS 29.522 V19.7.0 clause 5.20.2.6.2: “Resource URI: {apiRoot}/3gpp-mbs-session/v1/mbs-pp”
 * TS 29.522 V19.7.0 clause 5.20.2.7.2: “Resource URI: {apiRoot}/3gpp-mbs-session/v1/mbs-pp/{mbsPpId}”
 */
static void test_route(void)
{
    CHECK(nef_session_route("mbs-pp", NULL, NULL) == NEF_SESSION_ROUTE_PP);
    CHECK(nef_session_route("mbs-pp", "an-id", NULL) == NEF_SESSION_ROUTE_PP);
}

/*
 * A POST creates the MBS Parameters Provisioning of a multicast MBS group.
 * TS 29.522 V19.7.0 clause 4.4.29.4.2: “within the "afId" attribute, the identifier of the AF that is sending the request;”
 * TS 29.522 V19.7.0 clause 4.4.29.4.2: “within the "extGroupId" attribute, the external group identifier of the targeted multicast MBS Group; and”
 * TS 29.522 V19.7.0 clause 4.4.29.4.2: “within the "mbsSessionIdList" attribute, the identifier(s) of the multicast MBS Session(s) that the multicast MBS group is authorized to join;”
 * TS 29.522 V19.7.0 clause 5.20.5.2.6: “Contains the identifier of the AF that is sending the request.”
 * TS 29.503 V19.7.0 clause 6.5.3.5.2: “Represents the external Identifier of the 5G MBS group pattern: "^extgroupid-[^@]+@[^@]+$"”
 */
static void test_b28920a65491_b29e297d37c3_check_authorization(void)
{
    const char *detail = NULL, *cause = NULL;

    CHECK(check_data(DOC_AUTH, 0, &detail, &cause) == 0);
    CHECK(check_data(DOC_AUTH_NO_LIST, 0, &detail, &cause) == 0);

    CHECK(check_data("[]", 0, &detail, &cause) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("MANDATORY_IE_INCORRECT", cause);

    /* afId is mandatory */
    CHECK(check_data("{\"mbsSessAuthData\":" AUTH_DATA_NO_LIST "}", 0, &detail, &cause) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("afId", detail);
    CHECK_STR("MANDATORY_IE_MISSING", cause);
    CHECK(check_data("{\"afId\":7,\"mbsSessAuthData\":" AUTH_DATA_NO_LIST "}", 0, &detail, &cause) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("MANDATORY_IE_INCORRECT", cause);

    /* the request provisions something */
    CHECK(check_data("{\"afId\":\"af-1\"}", 0, &detail, &cause) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("mbsSessAuthData", detail);
    CHECK_STR("MANDATORY_IE_MISSING", cause);

    /* extGroupId and mbsSessionIdList are mandatory in MbsSessAuthData */
    CHECK(check_data("{\"afId\":\"af-1\",\"mbsSessAuthData\":{\"mbsSessionIdList\":{\"5mbsSessionIds\":[" TMGI1 "]}}}", 0,
                &detail, &cause) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("mbsSessAuthData.extGroupId", detail);
    CHECK_STR("MANDATORY_IE_MISSING", cause);
    CHECK(check_data("{\"afId\":\"af-1\",\"mbsSessAuthData\":{\"extGroupId\":\"" GROUP1 "\"}}", 0, &detail, &cause) ==
            OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("mbsSessAuthData.mbsSessionIdList", detail);
    CHECK_STR("MANDATORY_IE_MISSING", cause);

    /* the Nudm_ParameterProvision service names the group by the pattern of its ExtGroupId; the NEF has no rule to make one of another */
    CHECK(check_data("{\"afId\":\"af-1\",\"mbsSessAuthData\":{\"extGroupId\":\"g1@example.com\",\"mbsSessionIdList\":"
                "{\"5mbsSessionIds\":[" TMGI1 "]}}}", 0, &detail, &cause) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("mbsSessAuthData.extGroupId", detail);
    CHECK_STR("MANDATORY_IE_INCORRECT", cause);

    /* 5mbsSessionIds: 1..N MbsSessionId, each with a tmgi or an ssm */
    CHECK(check_data("{\"afId\":\"af-1\",\"mbsSessAuthData\":{\"extGroupId\":\"" GROUP1 "\",\"mbsSessionIdList\":"
                "{\"5mbsSessionIds\":[]}}}", 0, &detail, &cause) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("mbsSessAuthData.mbsSessionIdList.5mbsSessionIds", detail);
    CHECK(check_data("{\"afId\":\"af-1\",\"mbsSessAuthData\":{\"extGroupId\":\"" GROUP1 "\",\"mbsSessionIdList\":"
                "{\"5mbsSessionIds\":[{\"nid\":\"000000000AB\"}]}}}", 0, &detail, &cause) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("MANDATORY_IE_INCORRECT", cause);
    CHECK(check_data("{\"afId\":\"af-1\",\"mbsSessAuthData\":{\"extGroupId\":\"" GROUP1 "\",\"mbsSessionIdList\":"
                "{\"5mbsSessionIds\":[" SSM1 "]}}}", 0, &detail, &cause) == 0);

    /* gpsisList: a map of one or more GPSI */
    CHECK(check_data("{\"afId\":\"af-1\",\"mbsSessAuthData\":{\"extGroupId\":\"" GROUP1 "\",\"gpsisList\":{},\"mbsSessionIdList\":"
                "{\"5mbsSessionIds\":[" TMGI1 "]}}}", 0, &detail, &cause) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("mbsSessAuthData.gpsisList", detail);
    CHECK(check_data("{\"afId\":\"af-1\",\"mbsSessAuthData\":{\"extGroupId\":\"" GROUP1 "\",\"gpsisList\":{\"a\":7},\"mbsSessionIdList\":"
                "{\"5mbsSessionIds\":[" TMGI1 "]}}}", 0, &detail, &cause) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("MANDATORY_IE_INCORRECT", cause);
    CHECK(check_data("{\"afId\":\"af-1\",\"mbsSessAuthData\":{\"extGroupId\":\"" GROUP1 "\",\"gpsisList\":[\"" U1 "\"],\"mbsSessionIdList\":"
                "{\"5mbsSessionIds\":[" TMGI1 "]}}}", 0, &detail, &cause) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
}

/*
 * The MBS Session Assistance information is provisioned with the feature 5MBS2.
 * TS 29.522 V19.7.0 clause 4.4.29.4.3: “within the "suppFeat" attribute, the features supported by the AF, which shall include the support of the "5MBS2" feature.”
 * TS 29.522 V19.7.0 clause 5.20.5.2.9: “Contains one or several MBS Session Assistance information data set(s) for one or several MBS Session(s).”
 * TS 29.503 V19.7.0 clause 6.5.6.2.27: “The IE shall be present to contain a list of UEs eligible for MBS Session assistance for the MBS session except for the case when all UEs in the external group are eligible for MBS Session assistance.”
 */
static void test_check_assistance(void)
{
    const char *detail = NULL, *cause = NULL;

    CHECK(check_data(DOC_ASSIST, NEF_SESSION_FEAT_5MBS2, &detail, &cause) == 0);
    CHECK(check_data(DOC_BOTH, NEF_SESSION_FEAT_5MBS2, &detail, &cause) == 0);

    /* the AF names the feature or it does not provision assistance information */
    CHECK(check_data(DOC_ASSIST, 0, &detail, &cause) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("suppFeat", detail);
    CHECK_STR("MANDATORY_IE_INCORRECT", cause);

    /* mbsSessAssistData is mandatory and has one or more MbsAssistanceInfo, each with an mbsSessionId (tmgi or ssm) */
    CHECK(check_data("{\"afId\":\"af-1\",\"mbsSessAssistInfo\":{}}", NEF_SESSION_FEAT_5MBS2, &detail, &cause) ==
            OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("mbsSessAssistInfo.mbsSessAssistData", detail);
    CHECK_STR("MANDATORY_IE_MISSING", cause);
    CHECK(check_data("{\"afId\":\"af-1\",\"mbsSessAssistInfo\":{\"mbsSessAssistData\":[]}}", NEF_SESSION_FEAT_5MBS2, &detail,
                &cause) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("MANDATORY_IE_INCORRECT", cause);
    CHECK(check_data("{\"afId\":\"af-1\",\"mbsSessAssistInfo\":{\"mbsSessAssistData\":[{\"assistanceInfo\":[\"" U1 "\"]}]}}",
                NEF_SESSION_FEAT_5MBS2, &detail, &cause) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("mbsSessAssistInfo.mbsSessAssistData.mbsSessionId", detail);
    CHECK_STR("MANDATORY_IE_MISSING", cause);
    CHECK(check_data("{\"afId\":\"af-1\",\"mbsSessAssistInfo\":{\"mbsSessAssistData\":[{\"mbsSessionId\":{},\"assistanceInfo\":[\""
                U1 "\"]}]}}", NEF_SESSION_FEAT_5MBS2, &detail, &cause) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("MANDATORY_IE_INCORRECT", cause);

    /* assistanceInfo is a list of one or more GPSI; without it every UE of the group is eligible, so the group has to be named */
    CHECK(check_data("{\"afId\":\"af-1\",\"mbsSessAssistInfo\":{\"mbsSessAssistData\":[{\"mbsSessionId\":" TMGI1
                ",\"assistanceInfo\":[]}]}}", NEF_SESSION_FEAT_5MBS2, &detail, &cause) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("mbsSessAssistInfo.mbsSessAssistData.assistanceInfo", detail);
    CHECK(check_data("{\"afId\":\"af-1\",\"mbsSessAssistInfo\":{\"mbsSessAssistData\":[" ASSIST_ALL "]}}", NEF_SESSION_FEAT_5MBS2,
                &detail, &cause) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("mbsSessAssistInfo.mbsSessAssistData.assistanceInfo", detail);
    CHECK_STR("MANDATORY_IE_MISSING", cause);
    CHECK(check_data("{\"afId\":\"af-1\",\"mbsSessAuthData\":" AUTH_DATA_NO_LIST ",\"mbsSessAssistInfo\":{\"mbsSessAssistData\":["
                ASSIST_ALL "]}}", NEF_SESSION_FEAT_5MBS2, &detail, &cause) == 0);
}

/* What the NEF keeps is the data of the AF without what it does not serve, and the AF gets it back with the features negotiated */
static void test_8069eb4e7f8d_stored_and_representation(void)
{
    cJSON *doc = J("{\"afId\":\"af-1\",\"mtcProviderId\":\"p1\",\"mbsSessAuthData\":" AUTH_DATA_NO_LIST ",\"suppFeat\":\"7\",\"other\":1}");
    char *stored = nef_pp_stored(doc);

    /* the MTC provider belongs to the feature enNB1 of the API, which the NEF does not support */
    CHECK_JSON("{\"afId\":\"af-1\",\"mbsSessAuthData\":" AUTH_DATA_NO_LIST "}", ogs_strdup(stored));
    CHECK_JSON("{\"afId\":\"af-1\",\"mbsSessAuthData\":" AUTH_DATA_NO_LIST ",\"suppFeat\":\"1\"}", nef_pp_af_data(stored, 1, true));
    CHECK_JSON("{\"afId\":\"af-1\",\"mbsSessAuthData\":" AUTH_DATA_NO_LIST "}", nef_pp_af_data(stored, 1, false));
    CHECK_JSON("{\"afId\":\"af-1\",\"mbsSessAuthData\":" AUTH_DATA_NO_LIST ",\"suppFeat\":\"0\"}", nef_pp_af_data(stored, 0, true));
    CHECK(nef_pp_af_data(NULL, 0, false) == NULL);
    ogs_free(stored);
    cJSON_Delete(doc);
}

/*
 * A PATCH modifies the resource with an MbsPpDataPatch, a JSON Merge Patch of the two provisioned data.
 * TS 29.522 V19.7.0 clause 5.20.2.7.3.3: “Represents the requested modifications to the Individual MBS Parameters Provisioning resource.”
 * TS 29.522 V19.7.0 clause 5.20.5.2.8: “Contains the updated MBS Session Authorization data that the AF requests to provision.”
 */
static void test_patch(void)
{
    const char *detail = NULL, *cause = NULL;
    char *stored = stored_of(DOC_BOTH), *merged = NULL;
    cJSON *patch = NULL;

    CHECK(check_patch("{}", &detail, &cause) == 0);
    CHECK(check_patch("{\"mbsSessAuthData\":null,\"mbsSessAssistInfo\":null}", &detail, &cause) == 0);
    CHECK(check_patch("{\"mbsSessAuthData\":{\"mbsSessionIdList\":{\"5mbsSessionIds\":[" TMGI2 "]}}}", &detail, &cause) == 0);
    CHECK(check_patch("[]", &detail, &cause) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("MANDATORY_IE_INCORRECT", cause);
    CHECK(check_patch("{\"mbsSessAuthData\":\"x\"}", &detail, &cause) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("mbsSessAuthData", detail);
    CHECK(check_patch("{\"mbsSessAssistInfo\":[]}", &detail, &cause) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("mbsSessAssistInfo", detail);

    /* the sessions are replaced, the group and the members stay; the other attributes are not the patch's */
    patch = J("{\"mbsSessAuthData\":{\"mbsSessionIdList\":{\"5mbsSessionIds\":[" TMGI2 "]}},\"afId\":\"af-2\"}");
    merged = nef_pp_apply_patch(stored, patch);
    CHECK_JSON("{\"afId\":\"af-1\",\"mbsSessAuthData\":{\"extGroupId\":\"" GROUP1 "\",\"gpsisList\":{\"a\":\"" U1 "\",\"b\":\"" U2
            "\"},\"mbsSessionIdList\":{\"5mbsSessionIds\":[" TMGI2 "]}},\"mbsSessAssistInfo\":{\"mbsSessAssistData\":[" ASSIST_LIST ","
            ASSIST_ALL "]}}", merged);
    cJSON_Delete(patch);

    /* null removes, and a member of the map of the GPSIs is removed alone */
    patch = J("{\"mbsSessAssistInfo\":null,\"mbsSessAuthData\":{\"gpsisList\":{\"a\":null}}}");
    merged = nef_pp_apply_patch(stored, patch);
    CHECK_JSON("{\"afId\":\"af-1\",\"mbsSessAuthData\":{\"extGroupId\":\"" GROUP1 "\",\"gpsisList\":{\"b\":\"" U2
            "\"},\"mbsSessionIdList\":{\"5mbsSessionIds\":[" TMGI1 "]}}}", merged);
    cJSON_Delete(patch);

    CHECK(nef_pp_apply_patch("not json", NULL) == NULL);
    ogs_free(stored);
}

/*
 * The creation of the provisioning of a group: the members first when the AF gave them, then the sessions the group may join.
 * TS 29.522 V19.7.0 clause 5.20.5.2.7: “This attribute shall be present only if the multicast MBS group has not yet been created or the list of its member(s) needs to be updated.”
 * TS 29.503 V19.7.0 clause 5.6.2.3.4: “The NF service consumer sends a PUT request to the resource .../mbs-group-membership/{extGroupId}, to create a 5G MBS Group as present in the message body.”
 * TS 29.503 V19.7.0 clause 6.5.3.2.2: “If representing a group of UEs, this parameter shall contain the External GroupId.”
 */
static void test_6a0406dc6333_plan_creation(void)
{
    const char *auth = "{\"5mbsAuthorizationInfo\":{\"5mbsSessionIds\":[" TMGI1 "]}}";
    char *expected = NULL;

    expected = ogs_msprintf("[{\"g\":\"" GROUP1 "\",\"m\":[\"" U1 "\",\"" U2 "\"]},{\"u\":\"" GROUP1 "\",\"p\":%s}]", auth);
    CHECK_JSON(expected, steps_of(plan_of(NEF_PP_METHOD_CREATE, NULL, DOC_AUTH, true)));
    ogs_free(expected);

    /* without the members the group exists already */
    expected = ogs_msprintf("[{\"u\":\"" GROUP1 "\",\"p\":%s}]", auth);
    CHECK_JSON(expected, steps_of(plan_of(NEF_PP_METHOD_CREATE, NULL, DOC_AUTH_NO_LIST, false)));
    ogs_free(expected);

    /* a plan names its method, the data it leads to and the AF */
    {
        char *plan = plan_of(NEF_PP_METHOD_CREATE, NULL, DOC_AUTH_NO_LIST, false), *stored = stored_of(DOC_AUTH_NO_LIST);
        char *new_text = nef_pp_plan_new(plan);
        cJSON *doc = J(plan);

        CHECK_STR("POST", nef_pp_plan_method(plan));
        CHECK_STR("af-1", cJSON_GetObjectItemCaseSensitive(doc, "af")->valuestring);
        CHECK_JSON(stored, new_text);
        CHECK(nef_pp_plan_method("not json") == NULL);
        cJSON_Delete(doc);
        ogs_free(stored);
        ogs_free(plan);
    }
}

/*
 * The assistance information goes to the UEs of its list as the UDM names them, or to the external group when all of it is eligible.
 * TS 29.503 V19.7.0 clause 6.5.6.2.2: “Before the mbsAssistanceInfo for a MBS session can be provisioned using the external group id, an external group shall be selected by the AF/NEF.”
 * TS 29.522 V19.7.0 clause 4.4.29.4.3: “the NEF shall trigger the Nudm_ParameterProvision service API of the UDM to request the provisioning of the received MBS Session Assistance information.”
 */
static void test_8160386e19db_plan_assistance(void)
{
    char *expected = NULL;

    /* with no group named, one request per UE of the list */
    expected = ogs_msprintf("[{\"u\":\"" U1 "\",\"p\":{\"mbsAssistanceInfo\":{\"mbsSessionId\":" TMGI1 ",\"assistanceInfo\":[\"" U1
            "\"]}}},{\"u\":\"" U2 "\",\"p\":{\"mbsAssistanceInfo\":{\"mbsSessionId\":" TMGI1 ",\"assistanceInfo\":[\"" U2 "\"]}}}]");
    CHECK_JSON(expected, steps_of(plan_of(NEF_PP_METHOD_CREATE, NULL, DOC_ASSIST, false)));
    ogs_free(expected);

    /* with the group, one request per data set to the group; all of the group, when there is no list */
    expected = ogs_msprintf("[{\"g\":\"" GROUP1 "\",\"m\":[\"" U1 "\",\"" U2 "\"]},{\"u\":\"" GROUP1
            "\",\"p\":{\"5mbsAuthorizationInfo\":{\"5mbsSessionIds\":[" TMGI1 "]}}},{\"u\":\"" GROUP1
            "\",\"p\":{\"mbsAssistanceInfo\":" ASSIST_LIST "}},{\"u\":\"" GROUP1 "\",\"p\":{\"mbsAssistanceInfo\":" ASSIST_ALL "}}]");
    CHECK_JSON(expected, steps_of(plan_of(NEF_PP_METHOD_CREATE, NULL, DOC_BOTH, true)));
    ogs_free(expected);
}

/*
 * An update asks the UDM for what changed; a deletion for the removal of what the AF provisioned.
 * TS 29.522 V19.7.0 clause 4.4.29.4.2: “After authorizing the request, the NEF shall interact with the UDM via the the Nudm_ParameterProvision service API to request the provisioning of the received updated MBS Session Authorization information.”
 * TS 29.522 V19.7.0 clause 4.4.29.4.2: “After authorizing the request, the NEF shall interact with the UDM via the the Nudm_ParameterProvision service API to request to update accordingly the MBS Session Authorization information.”
 */
static void test_8160386e19db_plan_update(void)
{
    const char *doc_new_sessions = "{\"afId\":\"af-1\",\"mbsSessAuthData\":{\"extGroupId\":\"" GROUP1 "\",\"mbsSessionIdList\":"
            "{\"5mbsSessionIds\":[" TMGI2 "]}}}";
    const char *doc_group2 = "{\"afId\":\"af-1\",\"mbsSessAuthData\":{\"extGroupId\":\"" GROUP2 "\",\"mbsSessionIdList\":"
            "{\"5mbsSessionIds\":[" TMGI1 "]}}}";
    const char *doc_one_assist = "{\"afId\":\"af-1\",\"mbsSessAuthData\":" AUTH_DATA_NO_LIST ",\"mbsSessAssistInfo\":"
            "{\"mbsSessAssistData\":[" ASSIST_ALL "]},\"suppFeat\":\"1\"}";
    char *expected = NULL;

    /* the sessions of the group change: that alone is sent */
    CHECK_JSON("[{\"u\":\"" GROUP1 "\",\"p\":{\"5mbsAuthorizationInfo\":{\"5mbsSessionIds\":[" TMGI2 "]}}}]",
            steps_of(plan_of(NEF_PP_METHOD_MODIFY, DOC_AUTH_NO_LIST, doc_new_sessions, false)));

    /* the members are sent when the request carries them, even when the sessions do not change */
    CHECK_JSON("[{\"g\":\"" GROUP1 "\",\"m\":[\"" U1 "\",\"" U2 "\"]}]",
            steps_of(plan_of(NEF_PP_METHOD_REPLACE, DOC_AUTH_NO_LIST, DOC_AUTH, true)));

    /* a PUT that changes nothing sends nothing */
    CHECK_JSON("[]", steps_of(plan_of(NEF_PP_METHOD_REPLACE, DOC_AUTH_NO_LIST, DOC_AUTH_NO_LIST, false)));
    CHECK_JSON("[]", steps_of(plan_of(NEF_PP_METHOD_REPLACE, DOC_BOTH, DOC_BOTH, false)));

    /* an addition of the assistance information, and its removal */
    CHECK_JSON("[{\"u\":\"" GROUP1 "\",\"p\":{\"mbsAssistanceInfo\":" ASSIST_ALL "}}]",
            steps_of(plan_of(NEF_PP_METHOD_MODIFY, DOC_AUTH_NO_LIST, doc_one_assist, false)));
    CHECK_JSON("[{\"u\":\"" GROUP1 "\",\"p\":{\"mbsAssistanceInfo\":null}}]",
            steps_of(plan_of(NEF_PP_METHOD_MODIFY, doc_one_assist, DOC_AUTH_NO_LIST, false)));
    /* a data set with a list is removed from the UEs of the list; the one that stays is left alone */
    expected = ogs_msprintf("[{\"u\":\"" U1 "\",\"p\":{\"mbsAssistanceInfo\":null}},{\"u\":\"" U2 "\",\"p\":{\"mbsAssistanceInfo\":null}}]");
    CHECK_JSON(expected, steps_of(plan_of(NEF_PP_METHOD_MODIFY, DOC_BOTH, doc_one_assist, false)));
    ogs_free(expected);

    /* another group: the authorization leaves the old one and goes to the new */
    CHECK_JSON("[{\"u\":\"" GROUP1 "\",\"p\":{\"5mbsAuthorizationInfo\":null}},{\"u\":\"" GROUP2
            "\",\"p\":{\"5mbsAuthorizationInfo\":{\"5mbsSessionIds\":[" TMGI1 "]}}}]",
            steps_of(plan_of(NEF_PP_METHOD_REPLACE, DOC_AUTH_NO_LIST, doc_group2, false)));

    /* a deletion removes the authorization and the assistance information; the group stays */
    CHECK_JSON("[]", steps_of(plan_of(NEF_PP_METHOD_DELETE, "{\"afId\":\"af-1\"}", NULL, false)));
    expected = ogs_msprintf("[{\"u\":\"" GROUP1 "\",\"p\":{\"5mbsAuthorizationInfo\":null}},{\"u\":\"" U1
            "\",\"p\":{\"mbsAssistanceInfo\":null}},{\"u\":\"" U2 "\",\"p\":{\"mbsAssistanceInfo\":null}},{\"u\":\"" GROUP1
            "\",\"p\":{\"mbsAssistanceInfo\":null}}]");
    CHECK_JSON(expected, steps_of(plan_of(NEF_PP_METHOD_DELETE, DOC_BOTH, NULL, false)));
    ogs_free(expected);
    {
        char *plan = plan_of(NEF_PP_METHOD_DELETE, DOC_AUTH_NO_LIST, NULL, false);

        CHECK_STR("DELETE", nef_pp_plan_method(plan));
        CHECK(nef_pp_plan_new(plan) == NULL);
        ogs_free(plan);
    }

    CHECK(nef_pp_plan("PUT", NULL, NULL, false) == NULL);
    CHECK(nef_pp_plan("GET", NULL, "{\"afId\":\"af-1\"}", false) == NULL);
}

/*
 * A GET of the collection returns the provisionings the NEF manages; a GET of one of them returns that one.
 * TS 29.522 V19.7.0 clause 5.20.2.6.3.1: “This method enables an AF to request to retrieve all the MBS Parameters Provisionings resources managed by the NEF.”
 * TS 29.522 V19.7.0 clause 5.20.2.6.3.1: “Successful case. All the Individual MBS Parameters Provisionings resources managed by the NEF are returned.”
 * TS 29.522 V19.7.0 clause 5.20.2.7.3.1: “This method enables an AF to request to retrieve an existing Individual MBS Parameters Provisioning resource managed by the NEF.”
 * TS 29.522 V19.7.0 clause 5.20.2.7.3.1: “Successful case. The requested Individual MBS Parameters Provisioning resource is successfully returned.”
 */
static void test_collection(void)
{
    char *stored = stored_of(DOC_AUTH_NO_LIST);
    nef_res_t *one = NULL, *creating = NULL;

    /* none managed: the collection is empty, which is a collection all the same */
    CHECK_JSON("[]", nef_pp_collection());

    one = nef_res_add(NEF_RES_MBS_PP, NULL, NULL);
    ogs_assert(one);
    nef_res_set_body(one, stored);
    one->supp_feat = NEF_SESSION_FEAT_5MBS2;
    one->supp_feat_given = true;
    /* a provisioning that is being created has nothing provisioned yet and is not returned */
    creating = nef_res_add(NEF_RES_MBS_PP, NULL, NULL);
    ogs_assert(creating);

    CHECK_JSON("[{\"afId\":\"af-1\",\"mbsSessAuthData\":" AUTH_DATA_NO_LIST ",\"suppFeat\":\"1\"}]", nef_pp_collection());
    {
        char *data = nef_pp_af_data(one->body, one->supp_feat, one->supp_feat_given);
        cJSON *doc = J(data), *array = NULL;
        char *text = nef_pp_collection();

        array = J(text);
        CHECK(cJSON_GetArraySize(array) == 1 && cJSON_Compare(cJSON_GetArrayItem(array, 0), doc, 1));
        cJSON_Delete(array);
        cJSON_Delete(doc);
        ogs_free(text);
        ogs_free(data);
    }

    nef_res_remove(creating);
    nef_res_remove(one);
    CHECK_JSON("[]", nef_pp_collection());
    ogs_free(stored);
}

/* One request of the plan: its method, path components, media type, body and the AF it names */
static nef_pp_action_e step(const char *plan, unsigned *cursor, int status, nef_pp_request_t *request)
{
    nef_pp_request_clear(request);
    return nef_pp_step(plan, cursor, status, request);
}

/*
 * The members of the group are created at the UDM when it has none, else modified; then the sessions are provisioned in the pp-data.
 * TS 29.503 V19.7.0 clause 5.6.2.5.4: “The NF service consumer sends a GET request to the resource .../mbs-group-membership/{extGroupId}, to get the 5G MBS Group identified by the external group id.”
 * TS 29.503 V19.7.0 clause 5.6.2.2.6: “The NF service consumer sends a PATCH request to the resource that represents a 5G MBS Group.”
 * TS 29.503 V19.7.0 clause 5.6.2.5.4: “If the external group id does not exist in the UDM, HTTP status code "404 Not Found" shall be returned including additional error information in the response body (in the "ProblemDetails" element).”
 * TS 29.503 V19.7.0 clause 6.5.3.2.3.1: “Identifies the originating AF, for Parameter Provisioning authorization.”
 * TS 29.503 V19.7.0 clause 6.5.3.2.3.1: “Upon success, an empty response body shall be returned.”
 */
static void test_steps(void)
{
    char *plan = plan_of(NEF_PP_METHOD_CREATE, NULL, DOC_AUTH, true);
    nef_pp_request_t request;
    unsigned cursor = 0;

    memset(&request, 0, sizeof(request));

    /* the group is looked up */
    CHECK(step(plan, &cursor, 0, &request) == NEF_PP_SEND);
    CHECK_STR("GET", request.method);
    CHECK_STR("mbs-group-membership", request.resource);
    CHECK_STR(GROUP1, request.res_id);
    CHECK(request.body == NULL && request.content_type == NULL && request.af_instance_id == NULL);

    /* it is not there: it is created with its members and the AF that provisions it */
    CHECK(step(plan, &cursor, OGS_SBI_HTTP_STATUS_NOT_FOUND, &request) == NEF_PP_SEND);
    CHECK_STR("PUT", request.method);
    CHECK_STR("mbs-group-membership", request.resource);
    CHECK_STR(GROUP1, request.res_id);
    CHECK_STR("application/json", request.content_type);
    CHECK_JSON("{\"multicastGroupMemb\":[\"" U1 "\",\"" U2 "\"],\"afInstanceId\":\"af-1\"}", ogs_strdup(request.body));

    /* then the pp-data of the group, as a JSON Merge Patch, naming the AF */
    CHECK(step(plan, &cursor, OGS_SBI_HTTP_STATUS_CREATED, &request) == NEF_PP_SEND);
    CHECK_STR("PATCH", request.method);
    CHECK_STR(GROUP1, request.resource);
    CHECK_STR("pp-data", request.res_id);
    CHECK_STR("application/merge-patch+json", request.content_type);
    CHECK_STR("af-1", request.af_instance_id);
    CHECK_JSON("{\"5mbsAuthorizationInfo\":{\"5mbsSessionIds\":[" TMGI1 "]}}", ogs_strdup(request.body));

    CHECK(step(plan, &cursor, OGS_SBI_HTTP_STATUS_NO_CONTENT, &request) == NEF_PP_DONE);

    /* the group is there: its members are modified (the list replaces the one of the UDM) */
    cursor = 0;
    CHECK(step(plan, &cursor, 0, &request) == NEF_PP_SEND);
    CHECK(step(plan, &cursor, OGS_SBI_HTTP_STATUS_OK, &request) == NEF_PP_SEND);
    CHECK_STR("PATCH", request.method);
    CHECK_STR(GROUP1, request.res_id);
    CHECK_STR("application/merge-patch+json", request.content_type);
    CHECK(request.af_instance_id == NULL);
    CHECK_JSON("{\"multicastGroupMemb\":[\"" U1 "\",\"" U2 "\"],\"afInstanceId\":\"af-1\"}", ogs_strdup(request.body));
    CHECK(step(plan, &cursor, OGS_SBI_HTTP_STATUS_NO_CONTENT, &request) == NEF_PP_SEND);
    CHECK_STR("pp-data", request.res_id);

    /* the answer of the UDM that ends the plan: the AF is not allowed, or the UDM fails */
    cursor = 0;
    CHECK(step(plan, &cursor, 0, &request) == NEF_PP_SEND);
    CHECK(step(plan, &cursor, OGS_SBI_HTTP_STATUS_FORBIDDEN, &request) == NEF_PP_FAIL);
    cursor = 0;
    CHECK(step(plan, &cursor, 0, &request) == NEF_PP_SEND);
    CHECK(step(plan, &cursor, OGS_SBI_HTTP_STATUS_NOT_FOUND, &request) == NEF_PP_SEND);
    CHECK(step(plan, &cursor, OGS_SBI_HTTP_STATUS_FORBIDDEN, &request) == NEF_PP_FAIL);
    cursor = 0;
    CHECK(step(plan, &cursor, 0, &request) == NEF_PP_SEND);
    CHECK(step(plan, &cursor, OGS_SBI_HTTP_STATUS_NOT_FOUND, &request) == NEF_PP_SEND);
    CHECK(step(plan, &cursor, OGS_SBI_HTTP_STATUS_CREATED, &request) == NEF_PP_SEND);
    CHECK(step(plan, &cursor, OGS_SBI_HTTP_STATUS_NOT_FOUND, &request) == NEF_PP_FAIL);
    cursor = 0;
    CHECK(step(plan, &cursor, 0, &request) == NEF_PP_SEND);
    CHECK(step(plan, &cursor, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, &request) == NEF_PP_FAIL);
    nef_pp_request_clear(&request);
    ogs_free(plan);

    /* a plan without steps is done at once */
    plan = plan_of(NEF_PP_METHOD_REPLACE, DOC_AUTH_NO_LIST, DOC_AUTH_NO_LIST, false);
    cursor = 0;
    CHECK(step(plan, &cursor, 0, &request) == NEF_PP_DONE);
    ogs_free(plan);

    /* the assistance information of a UE: the pp-data of that UE */
    plan = plan_of(NEF_PP_METHOD_CREATE, NULL, DOC_ASSIST, false);
    cursor = 0;
    CHECK(step(plan, &cursor, 0, &request) == NEF_PP_SEND);
    CHECK_STR("PATCH", request.method);
    CHECK_STR(U1, request.resource);
    CHECK_STR("pp-data", request.res_id);
    CHECK_STR("af-1", request.af_instance_id);
    CHECK(step(plan, &cursor, OGS_SBI_HTTP_STATUS_NO_CONTENT, &request) == NEF_PP_SEND);
    CHECK_STR(U2, request.resource);
    CHECK(step(plan, &cursor, OGS_SBI_HTTP_STATUS_NO_CONTENT, &request) == NEF_PP_DONE);
    nef_pp_request_clear(&request);
    ogs_free(plan);
}

int main(void)
{
    char dir[] = "/tmp/nef-pp-test-XXXXXX";
    char path[96];
    FILE *fp;
    const char *argv[] = { "nef", "-c", path, NULL };

    if (!mkdtemp(dir))
        return 2;
    snprintf(path, sizeof(path), "%s/nef.yaml", dir);
    fp = fopen(path, "w");
    if (!fp)
        return 2;
    fputs("logger:\n  level: error\nglobal:\n  max:\n    ue: 1024\nnef:\n  sbi:\n    server:\n      - address: 127.0.0.16\n"
          "        port: 7777\n    client:\n      nrf:\n        - uri: http://127.0.0.10:7777\n", fp);
    fclose(fp);

    if (ogs_app_initialize(NULL, path, argv) != OGS_OK)
        return 2;
    unlink(path);
    rmdir(dir);
    if (ogs_app_parse_local_conf("nef") != OGS_OK)
        return 2;
    ogs_sbi_context_init(OpenAPI_nf_type_NEF);
    nef_context_init();
    if (ogs_sbi_context_parse_config("nef", "nrf", "scp") != OGS_OK || nef_context_parse_config() != OGS_OK)
        return 2;

    test_route();
    test_b28920a65491_b29e297d37c3_check_authorization();
    test_check_assistance();
    test_8069eb4e7f8d_stored_and_representation();
    test_patch();
    test_collection();
    test_6a0406dc6333_plan_creation();
    test_8160386e19db_plan_assistance();
    test_8160386e19db_plan_update();
    test_steps();

    nef_context_final();
    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
