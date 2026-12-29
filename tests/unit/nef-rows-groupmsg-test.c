/*
 * Unit test of the Nnef_MBSGroupMsgDelivery API of the NEF (TS 29.522 V19.7.0, clauses 4.4.29.7 and 5.29), by its entry points: the
 * request of the AF goes to nef_groupmsg_handle_request(), the answers of the MBSF to nef_groupmsg_handle_response(), the
 * notification of the MBSF to nef_groupmsg_handle_notification(); what the NEF asks of the MBSF, what it answers the AF and what it
 * posts to the notification URI of the AF is what the test reads.
 * Self-contained (its own main, the harness of nef-rows-harness.c): `meson test nef-rows-groupmsg`.
 *
 * Cases of board 84 (function NEF, cards 463 and 474): 1d075ee50fa0, 21be2f03050a, 4d53c3327ec4, 517f2fe5cb1e, 6dc2b10d6ac8,
 * 9de6cb17d464, a0ec0c9deec4, cfcc528174e4, e87cede6ca17, 0966b8fd186f, 13a7e87e79ee, 1a4d499ba608, 24f7b5161840, 3eac62dea15c,
 * 422a5755dc26, 49e78693afc2, 4f3fb308b8d2, 52e9c3a0884b, 56c49187b5b3, 5a918da29009, 8bdf22edeced, 8c4939527d03, 9e4a3b143a5d,
 * a52413774498, b4f1a50667a9 and c429af59afab.
 */

#include "nef-rows-harness.h"
#include "nnef-groupmsg.h"
#include "nnef-area.h"

#define AREA_TAI "{\"taiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}]}"
#define AREA_CIVIC "{\"civicAddressList\":[{\"country\":\"CH\",\"A1\":\"GE\"}]}"
#define AF_URI "http://127.77.0.98:9/n"

#define AF_REQUEST_OF(af, area) "{\"afId\":\"" af "\",\"extGroupId\":\"extgid-1@example.com\",\"payload\":\"aGVsbG8=\"," \
    "\"mbsServArea\":" area ",\"startTime\":\"2030-01-01T10:00:00Z\",\"endTime\":\"2030-01-01T11:00:00Z\",\"notifUri\":\"" AF_URI "\"}"
#define AF_REQUEST AF_REQUEST_OF("af-1", AREA_TAI)

#define US_URI      "http://mbsf.test/nmbsf-mbs-us/v1/mbs-user-services/us-1"
#define ING_URI     "http://mbsf.test/nmbsf-mbs-ud-ingest/v1/sessions/ing-1"
#define SUB_URI     "http://mbsf.test/nmbsf-mbs-ud-ingest/v1/status-subscriptions/sub-1"
#define ING_ANSWER  "{\"mbsIngSessionId\":\"ing-1\",\"mbsUserServId\":\"us-1\",\"mbsDisSessInfos\":{\"NEF_GROUP_MSG\":" \
    "{\"mbsDistSessionId\":\"dist-1\"}}}"

static void gm_request(const char *method, const char *id, const char *body)
{
    rows_af_request(nef_groupmsg_handle_request, NEF_API_NAME_MBS_GROUP_MSG, method, NEF_RESOURCE_NAME_DELIVERIES, id, NULL, body);
}

static void gm_answer(int status, const char *location, const char *body)
{
    rows_producer_answers_last(nef_groupmsg_handle_response, status, location, body);
}

static void gm_reset(void)
{
    rows_clear();
    rows_af_clear();
    nef_res_remove_all();
    nef_self()->group_msg.push_objects = false;
}

/* The delivery of \p body is created up to the MBSF having answered everything; the resource of the NEF is returned */
static nef_res_t *gm_create(const char *body)
{
    nef_res_t *res = NULL;

    rows_clear_out();
    gm_request(OGS_SBI_HTTP_METHOD_POST, NULL, body);
    res = out.res;
    gm_answer(201, US_URI, "{\"mbsUserServId\":\"us-1\"}");
    gm_answer(201, ING_URI, ING_ANSWER);
    gm_answer(201, SUB_URI, NULL);
    return res;
}

/* The NEF serves one AF that is not the AF of the delivery: the request is refused with 403 and the MBSF is asked nothing */
static void check_other_af_is_refused(const char *method, const char *id, const char *body)
{
    rows_clear_out();
    CHECK(nef_af_add("af-9"));
    gm_request(method, id, body);
    CHECK_INT(403, sent.status);
    CHECK_STR("AF not authorized", sent.title);
    CHECK_INT(0, out.requests);
    rows_af_clear();
}

static char *delivery_uri(nef_res_t *res)
{
    return ogs_msprintf("http://nef.test/%s/v1/%s/%s", NEF_API_NAME_MBS_GROUP_MSG, NEF_RESOURCE_NAME_DELIVERIES, res->res_id);
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.7.2: “Upon success and/or reception of a successful response from the MBSF, the NEF shall send a Nnef_MBSGroupMsgDelivery_Create response to the AF with an HTTP "201 Created" status code and the response body including the representation of the created "Individual MBS Group Message Delivery" resource within the MbsGroupMsgDel data structure.”
 * The MBSF has provisioned the delivery (user service, ingest session, status subscription): the NEF answers the AF 201 with the
 * Location of the resource it created and the MbsGroupMsgDel of it (TS29522_MBSGroupMsgDelivery.yaml: extGroupId, payload,
 * mbsServArea, startTime, endTime and notifUri are required), without the attributes only the NEF sets.
 */
static void test_0966b8fd186f_the_creation_is_answered_201_with_the_representation_and_the_location(void)
{
    nef_res_t *res = NULL;
    char *uri = NULL;
    cJSON *doc = NULL;

    gm_reset();
    rows_clear_out();
    gm_request(OGS_SBI_HTTP_METHOD_POST, NULL, AF_REQUEST);
    res = out.res;
    CHECK(res != NULL);
    /* the AF waits until the MBSF has done its part */
    CHECK_INT(0, sent.answers);
    gm_answer(201, US_URI, "{\"mbsUserServId\":\"us-1\"}");
    CHECK_INT(0, sent.answers);
    gm_answer(201, ING_URI, ING_ANSWER);
    CHECK_INT(0, sent.answers);
    gm_answer(201, SUB_URI, NULL);
    CHECK_INT(1, sent.answers);
    CHECK_INT(201, sent.status);
    uri = res ? delivery_uri(res) : NULL;
    CHECK_STR(uri ? uri : "", sent.location);
    doc = sent.body ? cJSON_Parse(sent.body) : NULL;
    CHECK(doc != NULL);
    CHECK_STR("extgid-1@example.com", rows_json_string(sent.body, "extGroupId"));
    CHECK_STR("aGVsbG8=", rows_json_string(sent.body, "payload"));
    CHECK_STR("2030-01-01T10:00:00Z", rows_json_string(sent.body, "startTime"));
    CHECK_STR("2030-01-01T11:00:00Z", rows_json_string(sent.body, "endTime"));
    CHECK_STR(AF_URI, rows_json_string(sent.body, "notifUri"));
    CHECK(cJSON_GetObjectItemCaseSensitive(doc, "mbsServArea") != NULL);
    CHECK(cJSON_GetObjectItemCaseSensitive(doc, "delStatus") == NULL);
    cJSON_Delete(doc);
    if (uri)
        ogs_free(uri);
    gm_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.7.2: “- if the AF provides the MBS Service Area in the form of geographical area(s) or civic address(es), the NEF shall translate this information into a list of TAI(s) and/or a list of cell ID(s) before sending the MBS Service Area information as part of MBS User Data Ingest Session provisioning towards the MBSF.”
 * The NEF triggers the provisioning of the MBSF with the Object Distribution Method: the MBS User Service first (a broadcast service
 * of the configured class and the external service identifier of the group), then the ingest session of the object (distrMethod OBJECT,
 * a single operating mode), whose target service area is the one the AF gave.
 */
static void test_a52413774498_the_nef_provisions_the_mbsf_with_the_object_distribution_method(void)
{
    gm_reset();
    rows_clear_out();
    gm_request(OGS_SBI_HTTP_METHOD_POST, NULL, AF_REQUEST);
    CHECK_INT(1, out.requests);
    CHECK_STR(OGS_SBI_HTTP_METHOD_POST, out.method);
    CHECK_STR("nmbsf-mbs-us", out.service_name);
    CHECK_STR("mbs-user-services", out.res0);
    CHECK_STR("BROADCAST", rows_json_string(out.body, "servType"));
    CHECK_STR("urn:example:class", rows_json_string(out.body, "servClass"));
    CHECK_HAS(out.body, "urn:example:group:extgid-1@example.com");

    gm_answer(201, US_URI, "{\"mbsUserServId\":\"us-1\"}");
    CHECK_INT(2, out.requests);
    CHECK_STR(OGS_SBI_HTTP_METHOD_POST, out.method);
    CHECK_STR("nmbsf-mbs-ud-ingest", out.service_name);
    CHECK_STR("sessions", out.res0);
    CHECK_STR("us-1", rows_json_string(out.body, "mbsUserServId"));
    CHECK_HAS(out.body, "\"distrMethod\":\"OBJECT\"");
    CHECK_HAS(out.body, "\"operatingMode\":\"SINGLE\"");
    CHECK_HAS(out.body, "\"tgtServAreas\":{\"taiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}]}");
    CHECK_HAS(out.body, "2030-01-01T10:00:00Z");
    CHECK_HAS(out.body, "2030-01-01T11:00:00Z");

    /* an AF that the NEF does not serve gets nothing provisioned */
    gm_reset();
    check_other_af_is_refused(OGS_SBI_HTTP_METHOD_POST, NULL, AF_REQUEST);
    gm_reset();
}

/*
 * TS 23.247 V19.3.0 clause 7.5.1: “2. The NEF checks authorization of the AF. If geographical area information or civic address information was provided by the AF as MBS service area, the NEF translates the MBS service area to Cell ID list or TAI list.”
 * An MBS service area given as civic addresses is translated to the TAIs and cells of the table of the NEF before the MBSF gets it
 * (what the AF gave is never in the ingest session), and the NEF refuses an area its table does not cover.
 */
static void test_5a918da29009_the_nef_translates_the_service_area_to_cells_and_tais(void)
{
    gm_reset();
    rows_clear_out();
    gm_request(OGS_SBI_HTTP_METHOD_POST, NULL, AF_REQUEST_OF("af-1", AREA_CIVIC));
    gm_answer(201, US_URI, "{\"mbsUserServId\":\"us-1\"}");
    CHECK_INT(2, out.requests);
    CHECK_STR("sessions", out.res0);
    CHECK_HAS(out.body, "\"taiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}]");
    CHECK_HAS(out.body, "\"ncgiList\"");
    CHECK_LACKS(out.body, "civicAddressList");
    gm_reset();

    /* an area that no table entry covers is one the core network does not support */
    rows_clear_out();
    gm_request(OGS_SBI_HTTP_METHOD_POST, NULL, AF_REQUEST_OF("af-1", "{\"civicAddressList\":[{\"country\":\"FR\"}]}"));
    CHECK_INT(403, sent.status);
    CHECK_STR("MBS_SERVICE_AREA_NOT_SUPPORTED", sent.cause);
    CHECK_INT(0, out.requests);

    /* the NEF checks the AF first: an AF it does not serve is refused with the area untouched */
    gm_reset();
    check_other_af_is_refused(OGS_SBI_HTTP_METHOD_POST, NULL, AF_REQUEST_OF("af-1", AREA_CIVIC));
    gm_reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.29.2.2.3.1: “Successful case. All the active MBS Group Message Deliveries managed by the NEF shall be returned.”
 * TS 29.522 V19.7.0 clause 5.29.2.2.3.1: “This method allows an AF to retrieve all the active MBS Group Message Deliveries managed by the NEF”
 * TS 29.522 V19.7.0 clause 5.29.2.2.3.1: “All the active MBS Group Message Deliveries managed by the NEF shall be returned.”
 * The GET of the collection answers 200 with the array of the deliveries that are active (provisioned at the MBSF) for the AF; a
 * delivery that is still being created is not in it, nor one of an AF that this NEF does not authorize.
 * TS29522_MBSGroupMsgDelivery.yaml: the 200 of the collection is an array of MbsGroupMsgDel.
 */
static void test_4d53c3327ec4_1a4d499ba608_4f3fb308b8d2_the_collection_has_the_active_deliveries(void)
{
    nef_res_t *first = NULL, *second = NULL;
    cJSON *doc = NULL;

    gm_reset();
    first = gm_create(AF_REQUEST_OF("af-1", AREA_TAI));
    second = gm_create(AF_REQUEST_OF("af-2", AREA_TAI));
    CHECK(first && second && first != second);

    /* a third is being created: it is no active delivery yet */
    rows_clear_out();
    gm_request(OGS_SBI_HTTP_METHOD_POST, NULL, AF_REQUEST_OF("af-1", AREA_TAI));
    CHECK_INT(1, out.requests);

    gm_request(OGS_SBI_HTTP_METHOD_GET, NULL, NULL);
    CHECK_INT(200, sent.status);
    doc = sent.body ? cJSON_Parse(sent.body) : NULL;
    CHECK(cJSON_IsArray(doc));
    CHECK_INT(2, cJSON_GetArraySize(doc));
    cJSON_Delete(doc);

    /* the NEF serves one AF: the delivery of the other is not managed for it */
    CHECK(nef_af_add("af-1"));
    gm_request(OGS_SBI_HTTP_METHOD_GET, NULL, NULL);
    CHECK_INT(200, sent.status);
    doc = sent.body ? cJSON_Parse(sent.body) : NULL;
    CHECK_INT(1, cJSON_GetArraySize(doc));
    CHECK_LACKS(sent.body, "\"afId\"");
    cJSON_Delete(doc);
    gm_reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.29.2.2.3.1: “If there are no active MBS Group Message Delivery(ies) available at the NEF, an empty array shall be returned.”
 * With no active delivery the collection is answered with an empty array, 200.
 */
static void test_6dc2b10d6ac8_with_no_active_delivery_the_collection_is_an_empty_array(void)
{
    gm_reset();
    gm_request(OGS_SBI_HTTP_METHOD_GET, NULL, NULL);
    CHECK_INT(200, sent.status);
    CHECK_STR("[]", sent.body);
    CHECK_INT(0, out.requests);

    /* a delivery that has not been provisioned yet is none either */
    gm_request(OGS_SBI_HTTP_METHOD_POST, NULL, AF_REQUEST);
    gm_request(OGS_SBI_HTTP_METHOD_GET, NULL, NULL);
    CHECK_INT(200, sent.status);
    CHECK_STR("[]", sent.body);
    gm_reset();
}

static void test_9de6cb17d464_an_empty_array_is_returned_when_no_delivery_is_available(void)
{
    nef_res_t *res = NULL;

    gm_reset();
    res = gm_create(AF_REQUEST);
    CHECK(res != NULL);
    gm_request(OGS_SBI_HTTP_METHOD_DELETE, res ? res->res_id : "x", NULL);
    gm_answer(204, NULL, NULL);
    gm_answer(204, NULL, NULL);
    CHECK_INT(204, sent.status);
    gm_request(OGS_SBI_HTTP_METHOD_GET, NULL, NULL);
    CHECK_INT(200, sent.status);
    CHECK_STR("[]", sent.body);
    gm_reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.29.2.2.3.1: “This method shall support the URI query parameters specified in table 5.29.2.2.3.1-1.”
 * Table 5.29.2.2.3.1-1 of the GET of the collection lists no URI query parameter: the method is answered without any.
 */
static void test_9e4a3b143a5d_the_get_of_the_collection_takes_no_query_parameter(void)
{
    gm_reset();
    gm_create(AF_REQUEST);
    gm_request(OGS_SBI_HTTP_METHOD_GET, NULL, NULL);
    CHECK_INT(200, sent.status);
    CHECK_HAS(sent.body, "extgid-1@example.com");
    gm_reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.29.2.3.3.1: “This method allows an AF to retrieve an existing "Individual MBS Group Message Delivery" resource at the NEF.”
 * TS 29.522 V19.7.0 clause 5.29.2.3.3.1: “Successful case. The requested "Individual MBS Group Message Delivery" resource is successfully returned.”
 * TS 29.522 V19.7.0 clause 5.29.2.3.2: “Contains the identifier of the "Individual MBS Group Message Delivery" resource assigned by the NEF.”
 * The GET of an individual delivery answers 200 with its representation; the resource is the one whose identifier the NEF assigned
 * and put at the end of the Location of its creation ({msgDeliveryId}); an identifier the NEF did not assign is 404.
 */
static void test_21be2f03050a_the_individual_delivery_is_retrieved_by_its_identifier(void)
{
    nef_res_t *res = NULL;
    char *uri = NULL;

    gm_reset();
    res = gm_create(AF_REQUEST);
    CHECK(res != NULL);
    uri = res ? delivery_uri(res) : NULL;
    CHECK_STR(uri ? uri : "", sent.location);
    /* the identifier is the last segment of the Location */
    CHECK(sent.location && res && strlen(sent.location) > strlen(res->res_id) &&
            !strcmp(sent.location + strlen(sent.location) - strlen(res->res_id), res->res_id));

    gm_request(OGS_SBI_HTTP_METHOD_GET, res ? res->res_id : "x", NULL);
    CHECK_INT(200, sent.status);
    CHECK_STR("extgid-1@example.com", rows_json_string(sent.body, "extGroupId"));
    CHECK_STR(AF_URI, rows_json_string(sent.body, "notifUri"));
    CHECK_INT(3, out.requests);

    gm_request(OGS_SBI_HTTP_METHOD_GET, "no-such-delivery", NULL);
    CHECK_INT(404, sent.status);
    if (uri)
        ogs_free(uri);
    gm_reset();
}

static void test_1d075ee50fa0_the_requested_delivery_is_returned_with_200(void)
{
    nef_res_t *res = NULL;

    gm_reset();
    res = gm_create(AF_REQUEST);
    gm_request(OGS_SBI_HTTP_METHOD_GET, res ? res->res_id : "x", NULL);
    CHECK_INT(200, sent.status);
    CHECK_STR("application/json", sent.content_type);
    CHECK_STR("extgid-1@example.com", rows_json_string(sent.body, "extGroupId"));
    gm_reset();
}

static void test_517f2fe5cb1e_the_message_delivery_identifier_is_the_one_of_the_resource(void)
{
    nef_res_t *a = NULL, *b = NULL;

    gm_reset();
    a = gm_create(AF_REQUEST);
    b = gm_create(AF_REQUEST_OF("af-1", AREA_CIVIC));
    CHECK(a && b && strcmp(a->res_id, b->res_id) != 0);
    /* the representation of one is not the one of the other */
    gm_request(OGS_SBI_HTTP_METHOD_GET, a ? a->res_id : "x", NULL);
    CHECK_HAS(sent.body, "\"taiList\"");
    CHECK_LACKS(sent.body, "civicAddressList");
    gm_request(OGS_SBI_HTTP_METHOD_GET, b ? b->res_id : "x", NULL);
    CHECK_HAS(sent.body, "civicAddressList");
    gm_reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.29.2.3.3.3: “This method enables an AF to request the deletion of an existing "Individual MBS Group Message Delivery" resource at the NEF.”
 * TS 29.522 V19.7.0 clause 4.4.29.7.4: “If the AF is authorized, the NEF may further interact with the MBSF to request the deletion of the associated MBS User Service and MBS User Data Ingest Session instances as specified in 3GPP TS 29.580 [66] (see also 3GPP TS 26.502 [65]).”
 * TS 29.522 V19.7.0 clause 5.29.2.3.3.3: “Successful response. The "Individual MBS Group Message Delivery" resource is successfully deleted.”
 * TS 29.522 V19.7.0 clause 4.4.29.7.4: “Upon success and/or reception of a successful response from the MBSF, the NEF shall send a Nnef_MBSGroupMsgDelivery_Delete response to the AF with an HTTP "204 No Content" status code.”
 * The deletion of a delivery is relayed to the MBSF: the ingest session first, then the MBS User Service it belongs to; when both are
 * deleted the NEF answers the AF 204 and the delivery is gone.
 */
static void test_cfcc528174e4_the_deletion_of_a_delivery_deletes_what_the_mbsf_holds(void)
{
    nef_res_t *res = NULL;

    gm_reset();
    res = gm_create(AF_REQUEST);
    CHECK(res != NULL);

    gm_request(OGS_SBI_HTTP_METHOD_DELETE, res ? res->res_id : "x", NULL);
    CHECK_INT(0, sent.answers);
    CHECK_STR(OGS_SBI_HTTP_METHOD_DELETE, out.method);
    CHECK_STR("nmbsf-mbs-ud-ingest", out.service_name);
    CHECK_STR("sessions", out.res0);
    CHECK_STR("ing-1", out.res1);

    gm_answer(204, NULL, NULL);
    CHECK_INT(0, sent.answers);
    CHECK_STR(OGS_SBI_HTTP_METHOD_DELETE, out.method);
    CHECK_STR("nmbsf-mbs-us", out.service_name);
    CHECK_STR("mbs-user-services", out.res0);
    CHECK_STR("us-1", out.res1);

    gm_answer(204, NULL, NULL);
    CHECK_INT(1, sent.answers);
    CHECK_INT(204, sent.status);
    CHECK(sent.body == NULL);
    CHECK_INT(0, nef_res_count(NEF_RES_GROUP_MSG));
    gm_reset();
}

static void test_b4f1a50667a9_the_nef_deletes_the_user_service_and_the_ingest_session_at_the_mbsf(void)
{
    nef_res_t *res = NULL;

    gm_reset();
    res = gm_create(AF_REQUEST);
    gm_request(OGS_SBI_HTTP_METHOD_DELETE, res ? res->res_id : "x", NULL);
    CHECK_STR("sessions", out.res0);
    gm_answer(204, NULL, NULL);
    CHECK_STR("mbs-user-services", out.res0);
    /* the MBSF no longer has the user service: what is gone is not a failure of the deletion */
    gm_answer(404, NULL, NULL);
    CHECK_INT(204, sent.status);

    /* an AF that the NEF does not serve cannot have the delivery deleted: the MBSF holds it still */
    gm_reset();
    res = gm_create(AF_REQUEST);
    check_other_af_is_refused(OGS_SBI_HTTP_METHOD_DELETE, res ? res->res_id : "x", NULL);
    CHECK_INT(1, nef_res_count(NEF_RES_GROUP_MSG));
    gm_reset();
}

int main(void)
{
    if (rows_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the NEF context\n");
        return 2;
    }

    test_0966b8fd186f_the_creation_is_answered_201_with_the_representation_and_the_location();
    test_a52413774498_the_nef_provisions_the_mbsf_with_the_object_distribution_method();
    test_5a918da29009_the_nef_translates_the_service_area_to_cells_and_tais();
    test_4d53c3327ec4_1a4d499ba608_4f3fb308b8d2_the_collection_has_the_active_deliveries();
    test_6dc2b10d6ac8_with_no_active_delivery_the_collection_is_an_empty_array();
    test_9de6cb17d464_an_empty_array_is_returned_when_no_delivery_is_available();
    test_9e4a3b143a5d_the_get_of_the_collection_takes_no_query_parameter();
    test_21be2f03050a_the_individual_delivery_is_retrieved_by_its_identifier();
    test_1d075ee50fa0_the_requested_delivery_is_returned_with_200();
    test_517f2fe5cb1e_the_message_delivery_identifier_is_the_one_of_the_resource();
    test_cfcc528174e4_the_deletion_of_a_delivery_deletes_what_the_mbsf_holds();
    test_b4f1a50667a9_the_nef_deletes_the_user_service_and_the_ingest_session_at_the_mbsf();

    rows_teardown();
    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
