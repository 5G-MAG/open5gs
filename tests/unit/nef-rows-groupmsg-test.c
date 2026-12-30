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
 * a52413774498, b4f1a50667a9 and c429af59afab; the row 625f06dc9bed of card 474 has its own tests.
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

/* A delivery whose start time has come: the MBSF establishes its distribution sessions at once */
#define AF_REQUEST_STARTED "{\"afId\":\"af-1\",\"extGroupId\":\"extgid-1@example.com\",\"payload\":\"aGVsbG8=\"," \
    "\"mbsServArea\":" AREA_TAI ",\"startTime\":\"2020-01-01T10:00:00Z\",\"endTime\":\"2030-01-01T11:00:00Z\"," \
    "\"notifUri\":\"" AF_URI "\"}"
#define ING_ANSWER_INACTIVE "{\"mbsIngSessionId\":\"ing-1\",\"mbsUserServId\":\"us-1\",\"mbsDisSessInfos\":{\"NEF_GROUP_MSG\":" \
    "{\"mbsDistSessionId\":\"dist-1\",\"mbsDistSessState\":\"INACTIVE\"}}}"
#define STATUS_NOTIF(event) "{\"mbsIngSessionId\":\"ing-1\",\"eventNotifs\":[{\"statusEvent\":\"" event "\"}]}"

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

static void test_a0ec0c9deec4_the_delivery_is_deleted_and_answered_204(void)
{
    nef_res_t *res = NULL;

    gm_reset();
    res = gm_create(AF_REQUEST);
    gm_request(OGS_SBI_HTTP_METHOD_DELETE, res ? res->res_id : "x", NULL);
    gm_answer(204, NULL, NULL);
    gm_answer(204, NULL, NULL);
    CHECK_INT(204, sent.status);
    /* the resource no longer exists */
    gm_request(OGS_SBI_HTTP_METHOD_GET, res ? "gone" : "x", NULL);
    CHECK_INT(404, sent.status);
    gm_reset();
}

static void test_52e9c3a0884b_the_delete_response_is_204_when_the_mbsf_succeeded(void)
{
    nef_res_t *res = NULL;

    gm_reset();
    res = gm_create(AF_REQUEST);
    gm_request(OGS_SBI_HTTP_METHOD_DELETE, res ? res->res_id : "x", NULL);
    gm_answer(204, NULL, NULL);
    CHECK_INT(0, sent.answers);
    gm_answer(204, NULL, NULL);
    CHECK_INT(1, sent.answers);
    CHECK_INT(204, sent.status);

    /* a refusal of the MBSF is the answer of the NEF instead, and the delivery stays */
    res = gm_create(AF_REQUEST);
    gm_request(OGS_SBI_HTTP_METHOD_DELETE, res ? res->res_id : "x", NULL);
    gm_answer(500, NULL, "{\"title\":\"failure\",\"status\":500}");
    CHECK_INT(500, sent.status);
    CHECK_INT(1, nef_res_count(NEF_RES_GROUP_MSG));
    gm_reset();
}

/*
 * TS 29.522 V19.7.0 clause 5.29.2.3.3.2: “This method enables an AF to request the modification of an existing "Individual MBS Group Message Delivery" resource at the NEF.”
 * TS 29.522 V19.7.0 clause 4.4.29.7.3: “Upon success and/or reception of a successful response from the MBSF confirming that the requested modifications were successfully performed, the NEF shall”
 * The modification is relayed to the MBSF as the modification of the ingest session; when the MBSF has done it the NEF answers the
 * AF with 200 and the updated representation of the delivery, one of the two successful answers the clause allows (the other is 204).
 */
static void test_e87cede6ca17_the_modification_is_relayed_to_the_mbsf(void)
{
    nef_res_t *res = NULL;

    gm_reset();
    res = gm_create(AF_REQUEST);
    CHECK(res != NULL);
    rows_clear_out();
    gm_request(OGS_SBI_HTTP_METHOD_PATCH, res ? res->res_id : "x", "{\"endTime\":\"2030-01-01T12:00:00Z\"}");
    CHECK_INT(1, out.requests);
    CHECK_STR(OGS_SBI_HTTP_METHOD_PATCH, out.method);
    CHECK_STR("nmbsf-mbs-ud-ingest", out.service_name);
    CHECK_STR("sessions", out.res0);
    CHECK_STR("ing-1", out.res1);
    CHECK_STR("application/merge-patch+json", out.content_type);
    CHECK_HAS(out.body, "2030-01-01T12:00:00Z");
    CHECK_INT(0, sent.answers);
    gm_reset();
}

static void test_3eac62dea15c_the_updated_representation_is_the_answer_to_the_modification(void)
{
    nef_res_t *res = NULL;

    gm_reset();
    res = gm_create(AF_REQUEST);
    gm_request(OGS_SBI_HTTP_METHOD_PATCH, res ? res->res_id : "x", "{\"endTime\":\"2030-01-01T12:00:00Z\"}");
    gm_answer(200, NULL, ING_ANSWER);
    CHECK_INT(1, sent.answers);
    CHECK_INT(200, sent.status);
    CHECK_STR("2030-01-01T12:00:00Z", rows_json_string(sent.body, "endTime"));
    CHECK_STR("2030-01-01T10:00:00Z", rows_json_string(sent.body, "startTime"));
    CHECK_STR("extgid-1@example.com", rows_json_string(sent.body, "extGroupId"));
    /* what the AF modified is what a later retrieval returns */
    gm_request(OGS_SBI_HTTP_METHOD_GET, res ? res->res_id : "x", NULL);
    CHECK_STR("2030-01-01T12:00:00Z", rows_json_string(sent.body, "endTime"));
    gm_reset();
}

static void test_8bdf22edeced_a_successful_modification_is_answered_with_a_success_the_clause_allows(void)
{
    nef_res_t *res = NULL;

    gm_reset();
    res = gm_create(AF_REQUEST);
    gm_request(OGS_SBI_HTTP_METHOD_PATCH, res ? res->res_id : "x", "{\"notifUri\":\"http://127.77.0.97:9/m\"}");
    /* the NEF changes the notification URI itself: nothing is asked of the MBSF, and the AF is answered at once */
    CHECK(sent.status == 200 || sent.status == 204);
    CHECK_INT(1, sent.answers);
    if (sent.status == 200)
        CHECK_STR("http://127.77.0.97:9/m", rows_json_string(sent.body, "notifUri"));
    gm_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.7.3: “- if the AF provides an updated MBS Service Area and it is in the form of geographical area(s) or civic address(es), the NEF shall translate this information into a list of TAI(s) and/or a list of cell ID(s) before sending the updated MBS Service Area information as part of MBS User Data Ingest Session modification towards the MBSF.”
 * TS 23.247 V19.3.0 clause 7.5.2: “2. The NEF checks authorization of AF. If geographical area information or civic address information was provided by the AF as MBS service area, the NEF translates the MBS service area to Cell ID list or TAI list.”
 * An updated MBS service area given as civic addresses is translated to TAIs and cells before the MBSF gets it in the modification
 * of the ingest session.
 */
static void test_24f7b5161840_the_updated_service_area_is_translated_before_the_mbsf_gets_it(void)
{
    nef_res_t *res = NULL;

    gm_reset();
    res = gm_create(AF_REQUEST);
    rows_clear_out();
    gm_request(OGS_SBI_HTTP_METHOD_PATCH, res ? res->res_id : "x", "{\"mbsServArea\":" AREA_CIVIC "}");
    CHECK_INT(1, out.requests);
    CHECK_STR(OGS_SBI_HTTP_METHOD_PATCH, out.method);
    CHECK_HAS(out.body, "\"tgtServAreas\"");
    CHECK_HAS(out.body, "\"taiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}]");
    CHECK_LACKS(out.body, "civicAddressList");

    /* an AF that the NEF does not serve cannot modify the delivery */
    check_other_af_is_refused(OGS_SBI_HTTP_METHOD_PATCH, res ? res->res_id : "x", "{\"mbsServArea\":" AREA_CIVIC "}");
    gm_reset();
}

static void test_c429af59afab_the_modified_service_area_is_translated_and_the_areas_without_mbs_are_relayed(void)
{
    nef_res_t *res = NULL;

    gm_reset();
    res = gm_create(AF_REQUEST);
    gm_request(OGS_SBI_HTTP_METHOD_PATCH, res ? res->res_id : "x", "{\"mbsServArea\":{\"taiList\":["
            "{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"},{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},"
            "\"tac\":\"000002\"}]}}");
    CHECK_HAS(out.body, "000002");
    /* the MBSF retained the first TAI only: the other is told to the AF as the area without MBS */
    gm_answer(200, NULL, "{\"redMbsServAreaInfo\":{\"NEF_GROUP_MSG\":{\"reducedMbsServArea\":{\"taiList\":["
            "{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}]}}}}");
    CHECK_INT(200, sent.status);
    CHECK_HAS(sent.body, "\"servAreaWithoutMbs\"");
    CHECK_HAS(sent.body, "000002");

    /* the NEF checks the AF of the modification before it translates the area */
    gm_reset();
    res = gm_create(AF_REQUEST);
    check_other_af_is_refused(OGS_SBI_HTTP_METHOD_PATCH, res ? res->res_id : "x", "{\"mbsServArea\":" AREA_CIVIC "}");
    gm_reset();
}

/*
 * TS 23.247 V19.3.0 clause 7.5.2: “For MBS service area update, step 7 and step 8 are executed”
 * The answer to the modification of the service area includes the area where MBS is not supported, as servAreaWithoutMbs, and
 * nothing of it when the MBSF retained all of the area.
 */
static void test_56c49187b5b3_the_update_answer_may_name_the_area_where_mbs_is_not_supported(void)
{
    nef_res_t *res = NULL;
    const char *change = "{\"mbsServArea\":{\"taiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"},"
        "{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000002\"}]}}";

    gm_reset();
    res = gm_create(AF_REQUEST);
    gm_request(OGS_SBI_HTTP_METHOD_PATCH, res ? res->res_id : "x", change);
    gm_answer(200, NULL, "{\"redMbsServAreaInfo\":{\"NEF_GROUP_MSG\":{\"reducedMbsServArea\":{\"taiList\":["
            "{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}]}}}}");
    CHECK_INT(200, sent.status);
    CHECK_HAS(sent.body, "servAreaWithoutMbs");

    gm_request(OGS_SBI_HTTP_METHOD_PATCH, res ? res->res_id : "x", change);
    gm_answer(200, NULL, ING_ANSWER);
    CHECK_INT(200, sent.status);
    CHECK_LACKS(sent.body, "servAreaWithoutMbs");
    gm_reset();
}

/*
 * TS 29.522 V19.7.0 clause 4.4.29.7.5: “This procedure is used by the NEF to notify a previously subscribed AF of the status of the previously submitted MBS Group Message Delivery (see also clause 7.5.1 of 3GPP TS 23.247 [53]).”
 * TS 29.522 V19.7.0 clause 5.29.4.2.1: “This notification is used by the NEF to report the status of an MBS Group Message Delivery to a previously subscribed AF.”
 * TS 29.522 V19.7.0 clause 4.4.29.7.5: “In order to notify an AF of the status of a previously submitted MBS Group Message Delivery, the NEF shall invoke the Nnef_MBSGroupMsgDelivery_StatusNotify”
 * The MBSF notifies the end of the ingest session (or a failure of it): the NEF takes the notification (204) and posts the
 * MbsGroupMsgDelStatusNotif (delStatus, TS29522_MBSGroupMsgDelivery.yaml) to the notification URI that the AF gave, by HTTP POST;
 * the same status is told to the AF once.
 */
static void test_13a7e87e79ee_the_status_of_the_delivery_is_notified_to_the_subscribed_af(void)
{
    nef_res_t *res = NULL;

    gm_reset();
    res = gm_create(AF_REQUEST);
    CHECK(res != NULL);
    rows_clear_peer();
    rows_notification(nef_groupmsg_handle_notification, NEF_CALLBACK_RESOURCE_GROUP_STATUS, res ? res->res_id : "x",
            "{\"mbsIngSessionId\":\"ing-1\",\"eventNotifs\":[{\"statusEvent\":\"USER_DATA_ING_SESS_TERMINATED\"}]}");
    CHECK_INT(204, sent.status);
    CHECK_INT(1, peer.requests);
    CHECK_STR(OGS_SBI_HTTP_METHOD_POST, peer.method);
    CHECK_STR(AF_URI, peer.uri);
    CHECK_STR("application/json", peer.content_type);
    CHECK_JSON("{\"delStatus\":true}", peer.body);

    /* the same status is not told twice */
    rows_notification(nef_groupmsg_handle_notification, NEF_CALLBACK_RESOURCE_GROUP_STATUS, res ? res->res_id : "x",
            "{\"mbsIngSessionId\":\"ing-1\",\"eventNotifs\":[{\"statusEvent\":\"USER_DATA_ING_SESS_TERMINATED\"}]}");
    CHECK_INT(204, sent.status);
    CHECK_INT(1, peer.requests);
    gm_reset();
}

static void test_8c4939527d03_the_nef_reports_a_failed_delivery_to_the_subscribed_af(void)
{
    nef_res_t *res = NULL;

    gm_reset();
    res = gm_create(AF_REQUEST);
    rows_clear_peer();
    rows_notification(nef_groupmsg_handle_notification, NEF_CALLBACK_RESOURCE_GROUP_STATUS, res ? res->res_id : "x",
            "{\"mbsIngSessionId\":\"ing-1\",\"eventNotifs\":[{\"statusEvent\":\"DATA_INGEST_FAILURE\"}]}");
    CHECK_INT(204, sent.status);
    CHECK_INT(1, peer.requests);
    CHECK_JSON("{\"delStatus\":false}", peer.body);

    /* a delivery the NEF does not hold is not notified to anybody */
    rows_clear_peer();
    rows_notification(nef_groupmsg_handle_notification, NEF_CALLBACK_RESOURCE_GROUP_STATUS, "unknown",
            "{\"mbsIngSessionId\":\"ing-1\",\"eventNotifs\":[{\"statusEvent\":\"DATA_INGEST_FAILURE\"}]}");
    CHECK_INT(404, sent.status);
    CHECK_INT(0, peer.requests);
    gm_reset();
}

static void test_49e78693afc2_the_notification_is_a_post_with_the_status_to_the_notification_uri(void)
{
    nef_res_t *res = NULL;

    gm_reset();
    res = gm_create(AF_REQUEST);
    /* an event that is no end and no failure tells nothing of the delivery status */
    rows_clear_peer();
    rows_notification(nef_groupmsg_handle_notification, NEF_CALLBACK_RESOURCE_GROUP_STATUS, res ? res->res_id : "x",
            "{\"mbsIngSessionId\":\"ing-1\",\"eventNotifs\":[{\"statusEvent\":\"DIST_SESS_ESTABLISHED\"}]}");
    CHECK_INT(0, peer.requests);
    rows_notification(nef_groupmsg_handle_notification, NEF_CALLBACK_RESOURCE_GROUP_STATUS, res ? res->res_id : "x",
            "{\"mbsIngSessionId\":\"ing-1\",\"eventNotifs\":[{\"statusEvent\":\"SESSION_TERMINATED\"}]}");
    CHECK_INT(1, peer.requests);
    CHECK_STR(OGS_SBI_HTTP_METHOD_POST, peer.method);
    CHECK_STR(AF_URI, peer.uri);
    CHECK_STR("application/json", peer.content_type);
    CHECK_HAS(peer.body, "delStatus");
    gm_reset();
}

/*
 * TS 23.247 V19.3.0 clause 7.5.1: “11. The NEF performs the User Data Ingestion towards the MBSTF as specified in TS 26.502 [18]. The NEF may push the file to the MBSTF or let MBSTF pull the file from the NEF.”
 * The NEF may push the file to the MBSTF or let the MBSTF pull it from the NEF: the NEF that is configured to pull names its own
 * object server in the ingest session (objAcqMethod PULL, objIngUri) and serves the payload, the one that pushes names objAcqMethod
 * PUSH and puts the object at the MBSTF with HTTP PUT.
 */
static void test_422a5755dc26_the_nef_lets_the_mbstf_pull_the_file_or_pushes_it(void)
{
    nef_res_t *res = NULL;

    gm_reset();
    rows_clear_out();
    gm_request(OGS_SBI_HTTP_METHOD_POST, NULL, AF_REQUEST);
    res = out.res;
    gm_answer(201, US_URI, "{\"mbsUserServId\":\"us-1\"}");
    CHECK_HAS(out.body, "\"objAcqMethod\":\"PULL\"");
    CHECK_HAS(out.body, "\"objIngUri\":\"http://127.77.0.17:7778/nnef-object/v1/\"");
    gm_answer(201, ING_URI, ING_ANSWER);
    gm_answer(201, SUB_URI, NULL);
    CHECK_INT(201, sent.status);
    gm_reset();

    /* the NEF pushes: the ingest session says PUSH, the MBSF gives the base URI, and the NEF puts the file there */
    nef_self()->group_msg.push_objects = true;
    rows_clear_out();
    rows_clear_peer();
    gm_request(OGS_SBI_HTTP_METHOD_POST, NULL, AF_REQUEST);
    res = out.res;
    gm_answer(201, US_URI, "{\"mbsUserServId\":\"us-1\"}");
    CHECK_HAS(out.body, "\"objAcqMethod\":\"PUSH\"");
    CHECK_LACKS(out.body, "objIngUri");
    gm_answer(201, ING_URI, "{\"mbsIngSessionId\":\"ing-1\",\"mbsUserServId\":\"us-1\",\"mbsDisSessInfos\":{\"NEF_GROUP_MSG\":"
            "{\"mbsDistSessionId\":\"dist-1\",\"objDistrInfo\":{\"operatingMode\":\"SINGLE\",\"objAcqMethod\":\"PUSH\","
            "\"objIngUri\":\"http://127.77.0.18:9000/ingest/\"}}}}");
    CHECK_INT(1, peer.requests);
    CHECK_STR(OGS_SBI_HTTP_METHOD_PUT, peer.method);
    CHECK_HAS(peer.uri, "http://127.77.0.18:9000/ingest/");
    CHECK_STR("hello", peer.body);
    CHECK(res != NULL);
    gm_reset();
}

/* The delivery of \p body is created up to the MBSF having answered the subscription, with the distribution session INACTIVE */
static nef_res_t *gm_create_inactive(const char *body)
{
    nef_res_t *res = NULL;

    rows_clear_out();
    gm_request(OGS_SBI_HTTP_METHOD_POST, NULL, body);
    res = out.res;
    gm_answer(201, US_URI, "{\"mbsUserServId\":\"us-1\"}");
    gm_answer(201, ING_URI, ING_ANSWER_INACTIVE);
    gm_answer(201, SUB_URI, NULL);
    return res;
}

/*
 * Case 625f06dc9bed: the Create response has the announcement of the MBS User Service for a delivery that starts now.
 * TS 23.247 V19.3.0 clause 7.5.1: “8. If the MBSF performs the service announcement, it initiates the MBS User Service Announcement as specified in TS 26.502 [18]. The application may receive the appropriate information through the MBS-6 API from the MBS Client (see TS 26.502 [18]). The NEF may receive the service announcement information via Nmbsf_MBSUserDataIngestSession_StatusNotify callback service operation (see TS 26.502 [18]).”
 * TS 23.247 V19.3.0 clause 7.5.1: “9. The NEF sends Nnef_MBSGroupMsgDelivery_Create Response (Group Message Correlation ID, Acceptance Status, Cause) to the AF. The Acceptance Status indicates whether the group message delivery request is accepted or not. If not, the Cause is included indicating the appropriate failure reason. If the AF performs the service announcement, the NEF includes in the Group Message Response the service announcement information which contains information such as Session Description parameters (e.g. TMGI) and the object meta data as specified in TS 26.502 [18]. The NEF may further include the area where MBS is not supported within the MBS service area in the Nnef_MBSGroupMsgDelivery_Create response to the AF.”
 * TS 29.522 V19.7.0 clause 5.29.5.2.3: “This attribute shall be present in the response to an MBS Group Message Delivery Creation request and may be present in the response to an MBS Group Message Delivery Modification request.”
 * TS 29.580 V19.6.0 clause 6.2.6.2.2: “This attribute may be present only in an HTTP PUT/PATCH response to an MBS User Data Ingest Session update/modification request and only if all the constituent MBS Distribution Session(s) are in the "ESTABLISHED" or "ACTIVE" state and the "PASSED_BACK" MBS User Service Announcement mode is provisioned within the MBS User Service Announcement mode(s) supported by the parent MBS User Service instance identified by the "mbsUserServId" attribute.”
 * TS 26.502 V19.6.0 clause 4.6.1: “2. Shortly before the provisioned start date–time of the parent MBS User Data Ingest Session (or immediately if the start date–time is in the past at the point of provisioning) the MBS Distribution Session shall transition into the ESTABLISHED state.”
 * The start time of the delivery has come, and the MBSF answers the creation of the ingest session with the distribution session
 * INACTIVE: the NEF does not answer the AF yet. The MBSF notifies USER_DATA_ING_SESS_STARTED (the status subscription asks for it);
 * the NEF asks the MBSF for the announcement with a modification of the ingest session that changes nothing, and the AF has its 201
 * with the announcement the MBSF returned to that.
 */
static void test_625f06dc9bed_the_creation_of_a_delivery_that_starts_now_waits_for_the_mbsf_and_has_the_announcement(void)
{
    nef_res_t *res = NULL;
    cJSON *doc = NULL, *anmt = NULL;

    gm_reset();
    res = gm_create_inactive(AF_REQUEST_STARTED);
    CHECK(res != NULL);
    /* the subscription asks for the event of the establishment */
    CHECK_INT(0, sent.answers);
    rows_clear_out();
    rows_notification(nef_groupmsg_handle_notification, NEF_CALLBACK_RESOURCE_GROUP_STATUS, res ? res->res_id : "x",
            STATUS_NOTIF("USER_DATA_ING_SESS_STARTED"));
    CHECK_INT(204, sent.status);
    CHECK_INT(1, sent.answers);
    CHECK_INT(1, out.requests);
    CHECK_STR(OGS_SBI_HTTP_METHOD_PATCH, out.method);
    CHECK_HAS(out.body, "\"actPeriods\"");
    CHECK_HAS(out.body, "2020-01-01T10:00:00Z");

    gm_answer(200, NULL, "{\"mbsUserServId\":\"us-1\",\"mbsUserServiceAnmt\":{\"name\":\"announced\"}}");
    CHECK_INT(1, sent.answers);
    CHECK_INT(201, sent.status);
    doc = sent.body ? cJSON_Parse(sent.body) : NULL;
    CHECK(doc != NULL);
    anmt = cJSON_GetObjectItemCaseSensitive(doc, "mbsUserServAnmt");
    CHECK(cJSON_IsObject(anmt));
    CHECK_STR("announced", cJSON_GetObjectItemCaseSensitive(anmt, "name") ? cJSON_GetObjectItemCaseSensitive(anmt, "name")->valuestring : NULL);
    cJSON_Delete(doc);
    gm_reset();
}

/*
 * Case 625f06dc9bed (TS 26.502 V19.6.0 clause 4.6.1, quoted above): a delivery that starts later is established by the MBSF shortly
 * before its start, which the answer to the AF cannot wait for: the AF is answered at once, the start time it gave is the
 * one the MBSF has, and the announcement is not in that answer.
 */
static void test_625f06dc9bed_the_creation_of_a_delivery_that_starts_later_does_not_wait(void)
{
    nef_res_t *res = NULL;
    cJSON *doc = NULL;

    gm_reset();
    res = gm_create_inactive(AF_REQUEST);
    CHECK(res != NULL);
    CHECK_INT(1, sent.answers);
    CHECK_INT(201, sent.status);
    doc = sent.body ? cJSON_Parse(sent.body) : NULL;
    CHECK(doc != NULL && cJSON_GetObjectItemCaseSensitive(doc, "mbsUserServAnmt") == NULL);
    cJSON_Delete(doc);
    gm_reset();
}

/*
 * Case 625f06dc9bed (TS 29.522 V19.7.0 clause 4.4.29.7.2: “Upon success and/or reception of a successful response from the MBSF, the NEF shall send a Nnef_MBSGroupMsgDelivery_Create response to the AF with an HTTP "201 Created" status code and the response body including the representation of the created "Individual MBS Group Message Delivery" resource within the MbsGroupMsgDel data structure.”):
 * the MBSF has not established the delivery when the wait is over (the specifications give no time for it): the AF has its 201
 * without the announcement, and the delivery stays.
 */
static void test_625f06dc9bed_the_wait_for_the_mbsf_ends_with_the_creation_answered_without_the_announcement(void)
{
    nef_res_t *res = NULL;
    cJSON *doc = NULL;

    gm_reset();
    res = gm_create_inactive(AF_REQUEST_STARTED);
    CHECK(res != NULL);
    CHECK_INT(0, sent.answers);
    if (res)
        nef_groupmsg_announcement_wait_over(res);
    CHECK_INT(1, sent.answers);
    CHECK_INT(201, sent.status);
    doc = sent.body ? cJSON_Parse(sent.body) : NULL;
    CHECK(doc != NULL && cJSON_GetObjectItemCaseSensitive(doc, "mbsUserServAnmt") == NULL);
    cJSON_Delete(doc);
    CHECK(nef_res_find(NEF_RES_GROUP_MSG, res ? res->res_id : "x") != NULL);
    /* a second end of the wait changes nothing */
    if (res)
        nef_groupmsg_announcement_wait_over(res);
    CHECK_INT(1, sent.answers);
    gm_reset();
}

/*
 * Case 625f06dc9bed (TS 26.502 V19.6.0 clause 5.3: “17. The MBSF invokes the Nmbsf_MBSUserDataIngestSession_StatusNotify callback service operation at reference point Nmb10 (or Nmb5+N33, if invoked via the NEF) to inform the MBS Application Provider of the (un)successful establishment of all MBS Distribution Sessions of the parent MBS User Data Ingest Session using either the User Data Ingest Session established event or User data ingest failure event, as appropriate.”):
 * while the NEF waits, the MBSF's notification is taken (204, the delivery is not unknown to it); an event that says nothing of the
 * establishment leaves the AF waiting, and one that tells the delivery failed ends the wait: the AF has its 201 without the
 * announcement and is told the failed status.
 */
static void test_625f06dc9bed_a_notification_during_the_wait_is_taken_and_a_failure_ends_it(void)
{
    nef_res_t *res = NULL;

    gm_reset();
    res = gm_create_inactive(AF_REQUEST_STARTED);
    CHECK_INT(0, sent.answers);
    rows_clear_out();
    rows_notification(nef_groupmsg_handle_notification, NEF_CALLBACK_RESOURCE_GROUP_STATUS, res ? res->res_id : "x",
            STATUS_NOTIF("DIST_SESS_STARTING"));
    CHECK_INT(204, sent.status);
    CHECK_INT(1, sent.answers);
    CHECK_INT(0, out.requests);

    rows_clear_peer();
    rows_notification(nef_groupmsg_handle_notification, NEF_CALLBACK_RESOURCE_GROUP_STATUS, res ? res->res_id : "x",
            STATUS_NOTIF("DATA_INGEST_FAILURE"));
    /* the answer to the MBSF and the one to the AF */
    CHECK_INT(2, sent.answers);
    CHECK_INT(201, sent.status);
    CHECK_LACKS(sent.body, "mbsUserServAnmt");
    CHECK_INT(1, peer.requests);
    CHECK_JSON("{\"delStatus\":false}", peer.body);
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
    test_a0ec0c9deec4_the_delivery_is_deleted_and_answered_204();
    test_52e9c3a0884b_the_delete_response_is_204_when_the_mbsf_succeeded();
    test_e87cede6ca17_the_modification_is_relayed_to_the_mbsf();
    test_3eac62dea15c_the_updated_representation_is_the_answer_to_the_modification();
    test_8bdf22edeced_a_successful_modification_is_answered_with_a_success_the_clause_allows();
    test_24f7b5161840_the_updated_service_area_is_translated_before_the_mbsf_gets_it();
    test_c429af59afab_the_modified_service_area_is_translated_and_the_areas_without_mbs_are_relayed();
    test_56c49187b5b3_the_update_answer_may_name_the_area_where_mbs_is_not_supported();
    test_13a7e87e79ee_the_status_of_the_delivery_is_notified_to_the_subscribed_af();
    test_8c4939527d03_the_nef_reports_a_failed_delivery_to_the_subscribed_af();
    test_49e78693afc2_the_notification_is_a_post_with_the_status_to_the_notification_uri();
    test_422a5755dc26_the_nef_lets_the_mbstf_pull_the_file_or_pushes_it();
    test_625f06dc9bed_the_creation_of_a_delivery_that_starts_now_waits_for_the_mbsf_and_has_the_announcement();
    test_625f06dc9bed_the_creation_of_a_delivery_that_starts_later_does_not_wait();
    test_625f06dc9bed_the_wait_for_the_mbsf_ends_with_the_creation_answered_without_the_announcement();
    test_625f06dc9bed_a_notification_during_the_wait_is_taken_and_a_failure_ends_it();

    rows_teardown();
    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
