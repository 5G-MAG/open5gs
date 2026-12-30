/*
 * Unit test of the MBS Parameters Provisioning of the NEF (TS 29.522 V19.7.0, clauses 4.4.29.4 and 5.20.2.6 and 5.20.2.7), by its
 * entry points: the request of the AF goes to nef_pp_handle_request(), the answers of the UDM to nef_pp_handle_response(); what the
 * NEF asks of the UDM (Nudm_ParameterProvision) and what it answers the AF is what the test reads.
 * Self-contained (its own main, the harness of nef-rows-harness.c): `meson test nef-rows-pp`.
 *
 * Cases of board 84 (function NEF, cards 463 and 847): 602b5fe51a87, 64059b13f908, 462ececb7830, 4d267440d165, 8c49ad5acc09 and
 * 246b28d4be3f.
 */

#include "nef-rows-harness.h"
#include "nnef-pp.h"
#include "nnef-session.h"

#define PLMN "{\"mcc\":\"999\",\"mnc\":\"70\"}"
#define TMGI1 "{\"tmgi\":{\"mbsServiceId\":\"000001\",\"plmnId\":" PLMN "}}"
#define TMGI2 "{\"tmgi\":{\"mbsServiceId\":\"000002\",\"plmnId\":" PLMN "}}"
#define GROUP1 "extgroupid-g1@example.com"
#define AUTH(tmgi) "{\"extGroupId\":\"" GROUP1 "\",\"mbsSessionIdList\":{\"5mbsSessionIds\":[" tmgi "]}}"
#define AF_DATA(af, tmgi) "{\"afId\":\"" af "\",\"mbsSessAuthData\":" AUTH(tmgi) "}"
#define PP_URI "http://nef.test/3gpp-mbs-session/v1/mbs-pp/"

static void pp_req(const char *method, const char *id, const char *body)
{
    rows_af_request(nef_pp_handle_request, NEF_API_NAME_MBS_SESSION, method, NEF_RESOURCE_NAME_MBS_PP, id, NULL, body);
}

static void pp_ans(int status, const char *body)
{
    rows_producer_answers_last(nef_pp_handle_response, status, NULL, body);
}

static void pp_reset(void)
{
    rows_clear();
    rows_af_clear();
    nef_res_remove_all();
}

/* A provisioning of the group with the session 1 by "af-1", provisioned at the UDM; the resource of the NEF is returned */
static nef_res_t *pp_create(void)
{
    nef_res_t *res = NULL;

    rows_clear_out();
    pp_req(OGS_SBI_HTTP_METHOD_POST, NULL, AF_DATA("af-1", TMGI1));
    res = out.res;
    pp_ans(204, NULL);
    rows_clear_out();

    return res;
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.4.3: “Upon success and reception of a successful response from the UDM, as defined in 3GPP TS 29.503 [17], the NEF shall respond to the AF with an HTTP "201 Created"”
 * With the provisioning done at the UDM the NEF answers the AF 201 with the Location of the resource it created and the
 * MbsPpData of the created 'Individual MBS Parameters Provisioning' resource; the AF is not answered before the UDM has.
 */
static void test_64059b13f908_78114ecc2cb2_the_creation_is_answered_201_with_the_location_and_the_representation(void)
{
    nef_res_t *res = NULL;
    char *location = NULL;

    pp_reset();
    rows_clear_out();
    pp_req(OGS_SBI_HTTP_METHOD_POST, NULL, AF_DATA("af-1", TMGI1));
    res = out.res;
    CHECK_INT(1, out.requests);
    CHECK_STR("nudm-pp", out.service_name);
    CHECK_STR(OGS_SBI_HTTP_METHOD_PATCH, out.method);
    CHECK_STR(GROUP1, out.res0);
    CHECK_STR("pp-data", out.res1);
    CHECK_STR(OGS_SBI_CONTENT_MERGE_PATCH_TYPE, out.content_type);
    CHECK_HAS(out.body, "\"5mbsAuthorizationInfo\"");
    CHECK_HAS(out.body, "\"mbsServiceId\":\"000001\"");
    CHECK_HAS(out.query, "af-1");
    CHECK_INT(0, sent.answers);

    pp_ans(204, NULL);
    CHECK_INT(1, sent.answers);
    CHECK_INT(201, sent.status);
    location = res ? ogs_msprintf(PP_URI "%s", res->res_id) : NULL;
    CHECK_STR(location ? location : "", sent.location);
    CHECK_JSON(AF_DATA("af-1", TMGI1), sent.body);
    if (location)
        ogs_free(location);
    pp_reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.20.2.7.3.2: “The Individual MBS Parameters Provisioning resource is successfully updated and a representation of the updated resource is returned in the response body.”
 * When the provisioning is successfully updated (PUT or PATCH) the NEF answers 200 with the representation of the updated
 * 'Individual MBS Parameters Provisioning' resource: what the UDM is asked for is what changed, and the AF gets the data it leads to.
 */
static void test_602b5fe51a87_8d4e811dbff7_9f78eb7c4b49_4437e6925238_2ed33c2c4a43_the_update_is_answered_200_with_the_updated_representation(void)
{
    nef_res_t *res = pp_create();

    pp_req(OGS_SBI_HTTP_METHOD_PUT, res->res_id, AF_DATA("af-1", TMGI2));
    CHECK_INT(1, out.requests);
    CHECK_STR("nudm-pp", out.service_name);
    CHECK_STR(OGS_SBI_HTTP_METHOD_PATCH, out.method);
    CHECK_STR("pp-data", out.res1);
    CHECK_HAS(out.body, "\"mbsServiceId\":\"000002\"");
    CHECK_INT(0, sent.answers);
    pp_ans(204, NULL);
    CHECK_INT(200, sent.status);
    CHECK(sent.location == NULL);
    CHECK_JSON(AF_DATA("af-1", TMGI2), sent.body);

    rows_clear();
    pp_req(OGS_SBI_HTTP_METHOD_PATCH, res->res_id, "{\"mbsSessAuthData\":" AUTH(TMGI1) "}");
    CHECK_INT(1, out.requests);
    CHECK_STR(OGS_SBI_HTTP_METHOD_PATCH, out.method);
    CHECK_HAS(out.body, "\"mbsServiceId\":\"000001\"");
    pp_ans(204, NULL);
    CHECK_INT(200, sent.status);
    CHECK_JSON(AF_DATA("af-1", TMGI1), sent.body);

    /* what is retrieved afterwards is the same representation */
    rows_clear();
    pp_req(OGS_SBI_HTTP_METHOD_GET, res->res_id, NULL);
    CHECK_INT(200, sent.status);
    CHECK_JSON(AF_DATA("af-1", TMGI1), sent.body);
    pp_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.4.2: “Upon success and reception of a successful response from the UDM as defined in 3GPP TS 29.503 [17], the NEF shall respond to the AF with an HTTP "204 No Content" status code.”
 * With the UDM having taken away what the AF provisioned, the NEF answers the deletion 204 with no body, and no longer manages the
 * resource.
 */
static void test_462ececb7830_ace362498751_the_deletion_is_answered_204_when_the_udm_has_removed_the_data(void)
{
    nef_res_t *res = pp_create();
    char *id = ogs_strdup(res->res_id);

    pp_req(OGS_SBI_HTTP_METHOD_DELETE, id, NULL);
    CHECK_INT(1, out.requests);
    CHECK_STR("nudm-pp", out.service_name);
    CHECK_STR(OGS_SBI_HTTP_METHOD_PATCH, out.method);
    CHECK_STR("pp-data", out.res1);
    CHECK_HAS(out.body, "\"5mbsAuthorizationInfo\":null");
    CHECK_INT(0, sent.answers);
    pp_ans(204, NULL);
    CHECK_INT(204, sent.status);
    CHECK(sent.body == NULL);
    CHECK(nef_res_find(NEF_RES_MBS_PP, id) == NULL);

    rows_clear();
    pp_req(OGS_SBI_HTTP_METHOD_GET, id, NULL);
    CHECK_INT(404, sent.status);
    ogs_free(id);
    pp_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.4.3: “On failure and/or if the NEF receives an error response from the UDM, the NEF shall take proper error handling actions, as specified in clause 5.20.7, and respond to the AF with an appropriate error status code.”
 * An error response of the UDM to the creation is answered to the AF with its status code and its ProblemDetails, and the
 * provisioning that failed is not kept: the collection does not hold it.
 */
static void test_4d267440d165_an_error_of_the_udm_on_the_creation_is_answered_to_the_af(void)
{
    nef_res_t *res = NULL;
    char *id = NULL;

    pp_reset();
    rows_clear_out();
    pp_req(OGS_SBI_HTTP_METHOD_POST, NULL, AF_DATA("af-1", TMGI1));
    res = out.res;
    id = res ? ogs_strdup(res->res_id) : NULL;
    pp_ans(403, "{\"status\":403,\"cause\":\"AF_NOT_ALLOWED\",\"detail\":\"the AF may not provision\"}");
    CHECK_INT(403, sent.status);
    CHECK_JSON("{\"status\":403,\"cause\":\"AF_NOT_ALLOWED\",\"detail\":\"the AF may not provision\"}", sent.body);
    CHECK(id && nef_res_find(NEF_RES_MBS_PP, id) == NULL);

    rows_clear();
    pp_req(OGS_SBI_HTTP_METHOD_GET, NULL, NULL);
    CHECK_STR("[]", sent.body);
    if (id)
        ogs_free(id);
    pp_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.4.2: “On failure or if the NEF receives an error response from the UDM, the NEF shall take proper error handling actions, as specified in clause 5.20.7, and respond to the AF with an appropriate error status code.”
 * An error response of the UDM to an update is answered to the AF with its status code (a status without a body becomes a
 * ProblemDetails of that status), and the provisioning keeps what it had.
 */
static void test_8c49ad5acc09_an_error_of_the_udm_on_the_update_is_answered_to_the_af(void)
{
    nef_res_t *res = pp_create();

    pp_req(OGS_SBI_HTTP_METHOD_PUT, res->res_id, AF_DATA("af-1", TMGI2));
    pp_ans(404, "{\"status\":404,\"cause\":\"USER_NOT_FOUND\"}");
    CHECK_INT(404, sent.status);
    CHECK_STR("USER_NOT_FOUND", rows_json_string(sent.body, "cause"));

    rows_clear();
    pp_req(OGS_SBI_HTTP_METHOD_PUT, res->res_id, AF_DATA("af-1", TMGI2));
    pp_ans(500, NULL);
    CHECK_INT(500, sent.status);
    CHECK_STR(OGS_SBI_CONTENT_PROBLEM_TYPE, sent.content_type);
    CHECK_HAS(sent.body, "\"status\":500");

    /* what the AF provisioned before is what the NEF still holds, and the resource accepts the next request */
    rows_clear();
    pp_req(OGS_SBI_HTTP_METHOD_GET, res->res_id, NULL);
    CHECK_INT(200, sent.status);
    CHECK_JSON(AF_DATA("af-1", TMGI1), sent.body);
    pp_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.4.3: “The NEF shall then check whether the AF is authorized to perform this operation or not, as defined in clause 7.2.9a of 3GPP TS 23.247 [53].”
 * The NEF checks whether the AF is authorized: a request whose afId is not among the authorized AFs is refused with 403 and the UDM
 * is not asked; the later requests on the resource are checked for the AF that created it.
 */
static void test_246b28d4be3f_the_af_is_checked_before_the_udm_is_asked(void)
{
    nef_res_t *res = NULL;

    pp_reset();
    CHECK(nef_af_add("af-2"));
    pp_req(OGS_SBI_HTTP_METHOD_POST, NULL, AF_DATA("af-1", TMGI1));
    CHECK_INT(403, sent.status);
    CHECK_INT(0, out.requests);
    {
        char *collection = nef_pp_collection();

        CHECK_STR("[]", collection);
        ogs_free(collection);
    }

    rows_clear();
    CHECK(nef_af_add("af-1"));
    res = pp_create();
    CHECK(res != NULL);

    /* the AF that created the resource is no longer authorized: the later requests on it are refused */
    rows_af_clear();
    CHECK(nef_af_add("af-2"));
    rows_clear();
    pp_req(OGS_SBI_HTTP_METHOD_GET, res->res_id, NULL);
    CHECK_INT(403, sent.status);
    pp_req(OGS_SBI_HTTP_METHOD_DELETE, res->res_id, NULL);
    CHECK_INT(403, sent.status);
    CHECK_INT(0, out.requests);
    pp_reset();
}

int main(void)
{
    if (rows_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the NEF context\n");
        return 2;
    }

    test_64059b13f908_78114ecc2cb2_the_creation_is_answered_201_with_the_location_and_the_representation();
    test_602b5fe51a87_8d4e811dbff7_9f78eb7c4b49_4437e6925238_2ed33c2c4a43_the_update_is_answered_200_with_the_updated_representation();
    test_462ececb7830_ace362498751_the_deletion_is_answered_204_when_the_udm_has_removed_the_data();
    test_4d267440d165_an_error_of_the_udm_on_the_creation_is_answered_to_the_af();
    test_8c49ad5acc09_an_error_of_the_udm_on_the_update_is_answered_to_the_af();
    test_246b28d4be3f_the_af_is_checked_before_the_udm_is_asked();

    rows_teardown();
    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
