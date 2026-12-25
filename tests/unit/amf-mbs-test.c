/*
 * Unit tests of the AMF (src/amf) for the Namf_MBSBroadcast messages that carry N2 MBS Session Management
 * containers (ContextCreate and ContextUpdate responses, ContextStatusNotify requests). They need neither a peer
 * nor a running AMF: the functions take their input as arguments.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test amf-mbs`.
 */

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "namf-build.h"
#include "namf-handler.h"
#include "ngap-build.h"
#include "sbi-path.h"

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

/* the content of a built request, for substring checks */
static const char *body_of(ogs_sbi_request_t *request)
{
    return request->http.content ? request->http.content : "";
}

/* amf_gnb_t is large: on the heap */
static amf_gnb_t *make_gnb(uint32_t gnb_id, uint8_t bit_length)
{
    amf_gnb_t *gnb = ogs_calloc(1, sizeof(*gnb));

    ogs_plmn_id_build(&gnb->plmn_id, 999, 70, 2);
    gnb->gnb_id = gnb_id;
    gnb->gnb_id_bit_length = bit_length;
    /* the gNB ID as the bit string of NG Setup carries it: left aligned in three octets */
    gnb->gnb_id_buf[0] = (gnb_id << (24 - bit_length)) >> 16;
    gnb->gnb_id_buf[1] = (gnb_id << (24 - bit_length)) >> 8;
    gnb->gnb_id_buf[2] = (gnb_id << (24 - bit_length));
    return gnb;
}

/* TS 29.518 V19.8.0 clause 6.6.6.3.3, table 6.6.6.3.3-1: MbsNgapIeType has the values "MBS_SES_ACT_REQ", "MBS_SES_DEACT_REQ" and
 * "MBS_SES_UPD_REQ", and table 6.6.6.2.4-1: "ngapIeType | MbsNgapIeType | M | 1". The n2MbsSmInfo of an MbsN2MessageTransferReqData
 * is read and written with these values. */
static void test_066c39e2240c_n2_message_transfer_ngap_ie_type(void)
{
    static const struct {
        const char *text;
        OpenAPI_mbs_ngap_ie_type_e value;
    } types[] = {
        { "MBS_SES_ACT_REQ", OpenAPI_mbs_ngap_ie_type_MBS_SES_ACT_REQ },
        { "MBS_SES_DEACT_REQ", OpenAPI_mbs_ngap_ie_type_MBS_SES_DEACT_REQ },
        { "MBS_SES_UPD_REQ", OpenAPI_mbs_ngap_ie_type_MBS_SES_UPD_REQ },
    };
    size_t i;

    for (i = 0; i < OGS_ARRAY_SIZE(types); i++) {
        char text[512];
        cJSON *json, *back, *info;
        OpenAPI_mbs_n2_message_transfer_req_data_t *request;

        snprintf(text, sizeof(text),
                "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}},"
                "\"n2MbsSmInfo\":{\"ngapIeType\":\"%s\",\"ngapData\":{\"contentId\":\"c\"}}}", types[i].text);
        json = cJSON_Parse(text);
        request = json ? OpenAPI_mbs_n2_message_transfer_req_data_parseFromJSON(json) : NULL;
        if (json) cJSON_Delete(json);
        CHECK(request != NULL && request->n2_mbs_sm_info != NULL);
        if (!request || !request->n2_mbs_sm_info)
            continue;
        CHECK(request->n2_mbs_sm_info->ngap_ie_type == types[i].value);
        back = OpenAPI_mbs_n2_message_transfer_req_data_convertToJSON(request);
        info = back ? cJSON_GetObjectItemCaseSensitive(back, "n2MbsSmInfo") : NULL;
        CHECK(info != NULL);
        CHECK(info && cJSON_GetObjectItemCaseSensitive(info, "ngapIeType") &&
                strcmp(cJSON_GetObjectItemCaseSensitive(info, "ngapIeType")->valuestring, types[i].text) == 0);
        if (back) cJSON_Delete(back);
        OpenAPI_mbs_n2_message_transfer_req_data_free(request);
    }
}

/* TS 29.518 V19.8.0 clause 6.6.5.2.3.1: the notification is a POST to the {notifyUri} with the Notification as its body, and table
 * 6.6.6.2.5-1: mbsSessionId (M), areaSessionId (C), failureList (M, 1..N), notifyCorrelationId (C); table 6.6.6.2.6-1: ranId (M),
 * ranFailureCause (C), ranFailureIndication (C). The message layer builds it and reads it back on the path of the callback
 * resource the MB-SMF gives. */
static void test_mbs_comm_notification_message(void)
{
    ogs_sbi_message_t message, parsed;
    ogs_sbi_request_t *request;
    OpenAPI_notification_t notification;
    OpenAPI_list_t *failure_list = OpenAPI_list_create();
    OpenAPI_tmgi_t *tmgi;
    OpenAPI_global_ran_node_id_t *ran_id;
    cJSON *json;

    json = cJSON_Parse("{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"gNbId\":{\"bitLength\":22,\"gNBValue\":\"000100\"}}");
    ran_id = OpenAPI_global_ran_node_id_parseFromJSON(json);
    cJSON_Delete(json);
    CHECK(ran_id != NULL);
    OpenAPI_list_add(failure_list, OpenAPI_ran_failure_create(ran_id, OpenAPI_ng_ap_cause_create(0, 3),
                OpenAPI_ran_failure_indication_NULL));
    tmgi = OpenAPI_tmgi_create(ogs_strdup("000001"), OpenAPI_plmn_id_create(ogs_strdup("999"), ogs_strdup("70")));

    memset(&notification, 0, sizeof(notification));
    notification.mbs_session_id = OpenAPI_mbs_session_id_create(tmgi, NULL, NULL);
    notification.is_area_session_id = true;
    notification.area_session_id = 5;
    notification.failure_list = failure_list;
    notification.notify_correlation_id = (char *)"corr-1";

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.h.uri = (char *)"http://127.0.0.30:9999/namf-mbs-comm/v1/mbs-comm-notify";
    message.MbsCommNotification = &notification;
    request = ogs_sbi_build_request(&message);
    CHECK(request != NULL && request->http.content != NULL);

    if (request) {
        /* the path the MB-SMF's server receives it on */
        ogs_free(request->h.uri);
        request->h.uri = ogs_strdup("/namf-mbs-comm/v1/mbs-comm-notify");
        memset(&parsed, 0, sizeof(parsed));
        CHECK(ogs_sbi_parse_request(&parsed, request) == OGS_OK);
        CHECK(parsed.h.service.name && strcmp(parsed.h.service.name, "namf-mbs-comm") == 0);
        CHECK(parsed.h.resource.component[0] && strcmp(parsed.h.resource.component[0], "mbs-comm-notify") == 0);
        CHECK(parsed.MbsCommNotification != NULL);
        if (parsed.MbsCommNotification) {
            OpenAPI_notification_t *got = parsed.MbsCommNotification;
            OpenAPI_ran_failure_t *failure = got->failure_list && got->failure_list->count == 1 ? got->failure_list->first->data : NULL;

            CHECK(got->mbs_session_id && got->mbs_session_id->tmgi &&
                    strcmp(got->mbs_session_id->tmgi->mbs_service_id, "000001") == 0);
            CHECK(got->is_area_session_id && got->area_session_id == 5);
            CHECK(got->notify_correlation_id && strcmp(got->notify_correlation_id, "corr-1") == 0);
            CHECK(failure != NULL && failure->ran_id && failure->ran_id->g_nb_id &&
                    strcmp(failure->ran_id->g_nb_id->g_nb_value, "000100") == 0);
            CHECK(failure && failure->ran_failure_cause && failure->ran_failure_cause->group == 0 &&
                    failure->ran_failure_cause->value == 3);
            CHECK(failure && failure->ran_failure_indication == OpenAPI_ran_failure_indication_NULL);
        }
        ogs_sbi_message_free(&parsed);
        ogs_sbi_request_free(request);
    }

    OpenAPI_mbs_session_id_free(notification.mbs_session_id);
    {
        OpenAPI_lnode_t *node = NULL;

        OpenAPI_list_for_each(failure_list, node)
            OpenAPI_ran_failure_free(node->data);
        OpenAPI_list_free(failure_list);
    }
}

/* TS 29.518 V18.14.0 cl. 5.6.2.5: "for each N2 MBS Session Management container sent towards the MB-SMF, the AMF
 * shall insert the identifier of the NG-RAN node that generated it in the corresponding entry of the
 * n2MbsSmInfoList attribute." */
static void test_n2_info_list(void)
{
    static const uint8_t t1[] = { 0x0a, 0x0b }, t2[] = { 0x0c };
    amf_gnb_t *gnb1 = make_gnb(0x100, 22), *gnb2 = make_gnb(0x200, 22);
    ogs_list_t infos;
    ogs_sbi_message_t message;
    OpenAPI_list_t *list;
    OpenAPI_n2_mbs_sm_info_t *e0, *e1;

    ogs_list_init(&infos);
    ogs_list_add(&infos, amf_mbs_n2_info_create(gnb1, OpenAPI_ngap_ie_type_MBS_SES_RSP, t1, sizeof(t1)));
    ogs_list_add(&infos, amf_mbs_n2_info_create(gnb2, OpenAPI_ngap_ie_type_MBS_SES_FAIL, t2, sizeof(t2)));
    CHECK(ogs_list_count(&infos) == 2);

    memset(&message, 0, sizeof(message));
    list = amf_namf_build_n2_mbs_sm_info_list(&message, &infos);
    CHECK(list != NULL);
    CHECK(message.num_of_part == 2);
    if (list && list->count == 2 && message.num_of_part == 2) {
        e0 = list->first->data;
        e1 = list->first->next->data;

        CHECK(e0->ngap_ie_type == OpenAPI_ngap_ie_type_MBS_SES_RSP);
        CHECK(e1->ngap_ie_type == OpenAPI_ngap_ie_type_MBS_SES_FAIL);

        /* each container references its own binary part */
        CHECK_STR(message.part[0].content_id, e0->ngap_data->content_id);
        CHECK_STR(message.part[1].content_id, e1->ngap_data->content_id);
        CHECK(strcmp(message.part[0].content_id, message.part[1].content_id) != 0);
        CHECK(message.part[0].pkbuf->len == 2 && message.part[0].pkbuf->data[1] == 0x0b);
        CHECK(message.part[1].pkbuf->len == 1 && message.part[1].pkbuf->data[0] == 0x0c);

        /* the identity of the node that generated it */
        CHECK(e0->ran_id && e0->ran_id->g_nb_id);
        if (e0->ran_id && e0->ran_id->g_nb_id) {
            CHECK(e0->ran_id->g_nb_id->bit_length == 22);
            CHECK_STR("000100", e0->ran_id->g_nb_id->g_nb_value);
            CHECK_STR("999", e0->ran_id->plmn_id->mcc);
            CHECK_STR("70", e0->ran_id->plmn_id->mnc);
        }
        CHECK(e1->ran_id && e1->ran_id->g_nb_id);
        if (e1->ran_id && e1->ran_id->g_nb_id)
            CHECK_STR("000200", e1->ran_id->g_nb_id->g_nb_value);
    }

    amf_namf_free_n2_mbs_sm_info_list(list);
    amf_mbs_n2_info_remove_all(&infos);
    CHECK(ogs_list_count(&infos) == 0);
    ogs_free(gnb1);
    ogs_free(gnb2);
}

/* TS 29.518 V18.14.0 table 6.5.6.2.7-1 (N2MbsSmInfo): "ranId | GlobalRanNodeId | M | 1 | This IE shall indicate the Global
 * RAN ID of the gNB that generated the N2 MBS Session Management related information, or of the gNB towards which the
 * N2 MBS Session Management related information is to be sent.", and TS29518_Namf_MBSBroadcast.yaml of that version:
 * "ranId:" under N2MbsSmInfo, "$ref: 'TS29571_CommonData.yaml#/components/schemas/GlobalRanNodeId'". The member name in
 * the JSON is ranId (not the randId of the Release 17 schema). */
static void test_n2_mbs_sm_info_ran_id_key(void)
{
    static const uint8_t t1[] = { 0x0a };
    amf_gnb_t *gnb = make_gnb(0x100, 22);
    ogs_list_t infos;
    ogs_sbi_message_t message;
    OpenAPI_list_t *list;
    OpenAPI_n2_mbs_sm_info_t *info = NULL;
    cJSON *json, *back;
    OpenAPI_n2_mbs_sm_info_t *parsed;

    ogs_list_init(&infos);
    ogs_list_add(&infos, amf_mbs_n2_info_create(gnb, OpenAPI_ngap_ie_type_MBS_SES_RSP, t1, sizeof(t1)));
    memset(&message, 0, sizeof(message));
    list = amf_namf_build_n2_mbs_sm_info_list(&message, &infos);
    CHECK(list && list->count == 1);
    if (list && list->count == 1) {
        info = list->first->data;
        json = OpenAPI_n2_mbs_sm_info_convertToJSON(info);
        CHECK(json != NULL);
        if (json) {
            back = cJSON_GetObjectItemCaseSensitive(json, "ranId");
            CHECK(back != NULL);
            CHECK(cJSON_GetObjectItemCaseSensitive(json, "randId") == NULL);
            CHECK(back && cJSON_GetObjectItemCaseSensitive(back, "gNbId") != NULL);
            cJSON_Delete(json);
        }
    }

    /* a body with ranId gives the identity; one with the old name gives none */
    json = cJSON_Parse("{\"ngapIeType\":\"MBS_SES_RSP\",\"ngapData\":{\"contentId\":\"c\"},"
            "\"ranId\":{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},"
            "\"gNbId\":{\"bitLength\":22,\"gNBValue\":\"000100\"}}}");
    parsed = OpenAPI_n2_mbs_sm_info_parseFromJSON(json);
    cJSON_Delete(json);
    CHECK(parsed && parsed->ran_id && parsed->ran_id->g_nb_id);
    if (parsed && parsed->ran_id && parsed->ran_id->g_nb_id) {
        CHECK_STR("000100", parsed->ran_id->g_nb_id->g_nb_value);
        CHECK(amf_namf_ran_id_is_gnb(gnb, parsed->ran_id));
    }
    if (parsed) OpenAPI_n2_mbs_sm_info_free(parsed);

    json = cJSON_Parse("{\"ngapIeType\":\"MBS_SES_RSP\",\"ngapData\":{\"contentId\":\"c\"},"
            "\"randId\":{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},"
            "\"gNbId\":{\"bitLength\":22,\"gNBValue\":\"000100\"}}}");
    parsed = OpenAPI_n2_mbs_sm_info_parseFromJSON(json);
    cJSON_Delete(json);
    CHECK(parsed && parsed->ran_id == NULL);
    if (parsed) OpenAPI_n2_mbs_sm_info_free(parsed);

    amf_namf_free_n2_mbs_sm_info_list(list);
    amf_mbs_n2_info_remove_all(&infos);
    ogs_free(gnb);
}

/* TS 29.571 V18.12.0 clause 5.4.4.29, GNbId.gNBValue: "A 30 bit value "382A3F47" indicates a gNB ID with value
 * 0x382A3F47" and "A 22 bit value "2A3F47" indicates a gNB ID with value 0x2A3F47": the value is right aligned, the
 * padding 0 in the most significant digit; its digits are hexadecimal of either case. */
static void test_gnb_value_is_right_aligned(void)
{
    amf_gnb_t *gnb22 = make_gnb(0x2A3F47, 22);
    amf_gnb_t *gnb30 = ogs_calloc(1, sizeof(*gnb30));
    ogs_list_t infos;
    ogs_sbi_message_t message;
    OpenAPI_list_t *list;
    OpenAPI_n2_mbs_sm_info_t *info;
    OpenAPI_global_ran_node_id_t ran_id;
    OpenAPI_gnb_id_t gnb_id;
    OpenAPI_plmn_id_t plmn;
    char value[] = "2a3f47";

    /* the 30 bit gNB ID 0x382A3F47 as a bit string: four octets, two unused bits */
    ogs_plmn_id_build(&gnb30->plmn_id, 999, 70, 2);
    gnb30->gnb_id_bit_length = 30;
    gnb30->gnb_id_buf[0] = ((0x382A3F47U << 2) >> 24) & 0xff;
    gnb30->gnb_id_buf[1] = ((0x382A3F47U << 2) >> 16) & 0xff;
    gnb30->gnb_id_buf[2] = ((0x382A3F47U << 2) >> 8) & 0xff;
    gnb30->gnb_id_buf[3] = (0x382A3F47U << 2) & 0xff;

    ogs_list_init(&infos);
    ogs_list_add(&infos, amf_mbs_n2_info_create(gnb22, OpenAPI_ngap_ie_type_MBS_SES_RSP, (const uint8_t *)"a", 1));
    ogs_list_add(&infos, amf_mbs_n2_info_create(gnb30, OpenAPI_ngap_ie_type_MBS_SES_RSP, (const uint8_t *)"b", 1));
    memset(&message, 0, sizeof(message));
    list = amf_namf_build_n2_mbs_sm_info_list(&message, &infos);
    CHECK(list && list->count == 2);
    if (list && list->count == 2) {
        info = list->first->data;
        CHECK(info->ran_id && info->ran_id->g_nb_id);
        if (info->ran_id && info->ran_id->g_nb_id)
            CHECK_STR("2A3F47", info->ran_id->g_nb_id->g_nb_value);
        info = list->first->next->data;
        CHECK(info->ran_id && info->ran_id->g_nb_id);
        if (info->ran_id && info->ran_id->g_nb_id)
            CHECK_STR("382A3F47", info->ran_id->g_nb_id->g_nb_value);
    }

    /* the ranId of a ranIdList names the gNB by that value, in either case, and by no other */
    memset(&ran_id, 0, sizeof(ran_id));
    memset(&gnb_id, 0, sizeof(gnb_id));
    memset(&plmn, 0, sizeof(plmn));
    plmn.mcc = (char *)"999";
    plmn.mnc = (char *)"70";
    ran_id.plmn_id = &plmn;
    ran_id.g_nb_id = &gnb_id;
    gnb_id.bit_length = 22;
    gnb_id.g_nb_value = value;
    CHECK(amf_namf_ran_id_is_gnb(gnb22, &ran_id));
    gnb_id.g_nb_value = (char *)"2A3F47";
    CHECK(amf_namf_ran_id_is_gnb(gnb22, &ran_id));
    gnb_id.g_nb_value = (char *)"A8FD1C"; /* the same bits left aligned: not the gNB ID */
    CHECK(!amf_namf_ran_id_is_gnb(gnb22, &ran_id));
    gnb_id.g_nb_value = (char *)"2A3F47";
    gnb_id.bit_length = 24;
    CHECK(!amf_namf_ran_id_is_gnb(gnb22, &ran_id));

    amf_namf_free_n2_mbs_sm_info_list(list);
    amf_mbs_n2_info_remove_all(&infos);
    ogs_free(gnb22);
    ogs_free(gnb30);
}

/* TS 29.518 V18.14.0 Table 6.5.6.2.4-1: n2MbsSmInfoList is "array(N2MbsSmInfo)", cardinality "1..10" (the numbers below are
 * the table's, not the constant's). 1, 8, 9 and 10 containers are all carried, each by a part of its own that its entry
 * names; an 11th is not carried and is reported (the callers split their list before, amf_mbs_n2_info_split()). */
static void test_bcf097f1c605_n2_info_list_limit(void)
{
    static const uint8_t t[] = { 1 };
    static const int sizes[] = { 1, 8, 9, 10, 11 };
    amf_gnb_t *gnb = make_gnb(0x100, 22);
    size_t s;

    CHECK(OGS_SBI_MAX_NUM_OF_N2_MBS_SM_INFO == 10);

    for (s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
        int want = sizes[s] > 10 ? 10 : sizes[s];
        ogs_list_t infos;
        ogs_sbi_message_t message;
        OpenAPI_list_t *list;
        OpenAPI_lnode_t *node;
        int i, j;

        ogs_list_init(&infos);
        for (i = 0; i < sizes[s]; i++)
            ogs_list_add(&infos, amf_mbs_n2_info_create(gnb, OpenAPI_ngap_ie_type_MBS_SES_RSP, t, sizeof(t)));

        memset(&message, 0, sizeof(message));
        list = amf_namf_build_n2_mbs_sm_info_list(&message, &infos);
        CHECK(list != NULL && list->count == want);
        CHECK(message.num_of_part == want);

        if (list && list->count == want && message.num_of_part == want) {
            i = 0;
            OpenAPI_list_for_each(list, node) {
                OpenAPI_n2_mbs_sm_info_t *info = node->data;

                /* the entry names its own part, and no other entry names it */
                CHECK(info->ngap_data && info->ngap_data->content_id &&
                        strcmp(info->ngap_data->content_id, message.part[i].content_id) == 0);
                for (j = 0; j < i; j++)
                    CHECK(strcmp(message.part[j].content_id, message.part[i].content_id) != 0);
                i++;
            }
        }

        amf_namf_free_n2_mbs_sm_info_list(list);
        amf_mbs_n2_info_remove_all(&infos);
    }

    /* nothing to carry: no list, no part */
    {
        ogs_list_t infos;
        ogs_sbi_message_t message;

        ogs_list_init(&infos);
        memset(&message, 0, sizeof(message));
        CHECK(amf_namf_build_n2_mbs_sm_info_list(&message, &infos) == NULL);
        CHECK(message.num_of_part == 0);
    }
    ogs_free(gnb);
}

/* The containers of a ContextCreate or ContextUpdate response are the first ten; the others follow in notifications. */
static void test_n2_info_split(void)
{
    static const uint8_t t[] = { 1 };
    static const int sizes[] = { 1, 10, 11, 25 };
    amf_gnb_t *gnb = make_gnb(0x100, 22);
    size_t s;

    for (s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
        ogs_list_t infos, rest;
        amf_mbs_n2_info_t *first = NULL, *n2_info = NULL;
        int i, want_rest = sizes[s] > 10 ? sizes[s] - 10 : 0;

        ogs_list_init(&infos);
        ogs_list_init(&rest);
        for (i = 0; i < sizes[s]; i++) {
            n2_info = amf_mbs_n2_info_create(gnb, OpenAPI_ngap_ie_type_MBS_SES_RSP, t, sizeof(t));
            ogs_list_add(&infos, n2_info);
            if (i == 10)
                first = n2_info;
        }

        amf_mbs_n2_info_split(&infos, &rest, 10);
        CHECK(ogs_list_count(&infos) == (sizes[s] > 10 ? 10 : sizes[s]));
        CHECK(ogs_list_count(&rest) == want_rest);
        /* the order is kept: the 11th container is the first of the rest */
        CHECK(first == NULL || ogs_list_first(&rest) == first);

        amf_mbs_n2_info_remove_all(&infos);
        amf_mbs_n2_info_remove_all(&rest);
    }
    ogs_free(gnb);
}

/* The response of the MB-SMF to a Broadcast Session Transport Request carries up to 10 containers (TS 29.518 V18.14.0
 * Table 6.5.6.2.10-1, cardinality "1..10"): 1, 8, 9 and 10 of them cross the SBI (one JSON part and as many binary parts)
 * and each is answered; more than 10 is refused, not cut to ten. */
static ogs_sbi_response_t *notify_response_with_containers(int n, ogs_pkbuf_t **transfers)
{
    ogs_tmgi_t tmgi;
    ogs_sbi_message_t sendmsg;
    OpenAPI_context_status_notification_response_t body;
    OpenAPI_list_t *list = OpenAPI_list_create();
    ogs_sbi_response_t *response;
    OpenAPI_lnode_t *node;
    static char ids[12][16];
    int i;

    memset(&tmgi, 0, sizeof(tmgi));
    tmgi.mbs_service_id = (char *)"000001";
    ogs_plmn_id_build(&tmgi.plmn_id, 999, 70, 2);

    memset(&sendmsg, 0, sizeof(sendmsg));
    memset(&body, 0, sizeof(body));
    body.mbs_session_id = amf_namf_build_mbs_session_id(&tmgi, NULL);
    for (i = 0; i < n; i++) {
        snprintf(ids[i], sizeof(ids[i]), "ngap-%d", i);
        transfers[i] = ogs_pkbuf_alloc(NULL, 2);
        ogs_pkbuf_put_data(transfers[i], "\x0a\x0b", 2);
        OpenAPI_list_add(list, OpenAPI_n2_mbs_sm_info_create(OpenAPI_ngap_ie_type_BC_TRA_RSP,
                    OpenAPI_ref_to_binary_data_create(ogs_strdup(ids[i])), NULL));
        /* the parts of a message are at most OGS_SBI_MAX_NUM_OF_PART, the JSON root not among them here */
        if (sendmsg.num_of_part < OGS_SBI_MAX_NUM_OF_PART) {
            sendmsg.part[sendmsg.num_of_part].pkbuf = transfers[i];
            sendmsg.part[sendmsg.num_of_part].content_id = ids[i];
            sendmsg.part[sendmsg.num_of_part].content_type = (char *)OGS_SBI_CONTENT_NGAP_TYPE;
            sendmsg.num_of_part++;
        }
    }
    body.n2_mbs_sm_info_list = list;
    sendmsg.ContextStatusNotificationResponse = &body;
    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_OK);

    OpenAPI_list_for_each(list, node)
        OpenAPI_n2_mbs_sm_info_free(node->data);
    OpenAPI_list_free(list);
    OpenAPI_mbs_session_id_free(body.mbs_session_id);
    return response;
}

static void test_transport_answers_up_to_ten(void)
{
    static const int sizes[] = { 1, 8, 9, 10 };
    amf_gnb_t *gnb = make_gnb(0x100, 22);
    ogs_tmgi_t tmgi;
    size_t s;

    memset(&tmgi, 0, sizeof(tmgi));
    tmgi.mbs_service_id = (char *)"000001";
    ogs_plmn_id_build(&tmgi.plmn_id, 999, 70, 2);

    for (s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
        ogs_pkbuf_t *transfers[10], *out[OGS_SBI_MAX_NUM_OF_N2_MBS_SM_INFO];
        ogs_sbi_response_t *response = notify_response_with_containers(sizes[s], transfers);
        ogs_sbi_message_t message;
        int i, n;

        CHECK(response != NULL);
        if (!response)
            continue;
        response->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_POST);

        memset(&message, 0, sizeof(message));
        CHECK(amf_sbi_parse_context_status_notify_response(&message, response) == OGS_OK);
        CHECK(message.ContextStatusNotificationResponse &&
                message.ContextStatusNotificationResponse->n2_mbs_sm_info_list &&
                message.ContextStatusNotificationResponse->n2_mbs_sm_info_list->count == sizes[s]);
        CHECK(message.num_of_part == sizes[s]);

        memset(out, 0, sizeof(out));
        n = amf_namf_mbs_transport_answers(gnb, &tmgi, NULL, &message, out, OGS_ARRAY_SIZE(out));
        CHECK(n == sizes[s]);
        for (i = 0; i < n; i++)
            ogs_pkbuf_free(out[i]);

        ogs_sbi_message_free(&message);
        ogs_sbi_response_free(response);
        for (i = 0; i < sizes[s]; i++)
            ogs_pkbuf_free(transfers[i]);
    }
    ogs_free(gnb);
}

/* A multipart message with more parts than a message holds (the JSON part and 10 containers) is refused as a whole, and
 * a list of more than 10 containers is refused, never cut to the first ten. */
static void test_more_than_ten_containers_refused(void)
{
    amf_gnb_t *gnb = make_gnb(0x100, 22);
    ogs_tmgi_t tmgi;
    ogs_sbi_response_t *response;
    ogs_sbi_message_t message;
    char *content;
    size_t cap = 8192;
    int len, i;

    memset(&tmgi, 0, sizeof(tmgi));
    tmgi.mbs_service_id = (char *)"000001";
    ogs_plmn_id_build(&tmgi.plmn_id, 999, 70, 2);

    /* 11 containers, as a peer that does not keep to the cardinality would send: the 12 parts do not fit */
    content = ogs_malloc(cap);
    len = snprintf(content, cap, "--B\r\nContent-Type: application/json\r\n\r\n"
            "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}}}");
    for (i = 0; i < 11; i++)
        len += snprintf(content + len, cap - len, "\r\n--B\r\nContent-Id: ngap-%d\r\nContent-Type: %s\r\n\r\nab",
                i, OGS_SBI_CONTENT_NGAP_TYPE);
    len += snprintf(content + len, cap - len, "\r\n--B--\r\n");

    response = ogs_sbi_response_new();
    response->status = OGS_SBI_HTTP_STATUS_OK;
    response->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_POST);
    response->h.uri = ogs_strdup("http://127.0.0.9:9999/notify");
    ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE,
            "multipart/related; type=\"application/json\"; boundary=\"B\"");
    response->http.content = content;
    response->http.content_length = len;

    memset(&message, 0, sizeof(message));
    CHECK(amf_sbi_parse_context_status_notify_response(&message, response) == OGS_ERROR);
    ogs_sbi_message_free(&message);
    ogs_sbi_response_free(response);

    /* a list of 11 entries that all arrived (the JSON only, no binary parts): no answer, the caller sends the failure */
    {
        OpenAPI_context_status_notification_response_t *rsp = NULL;
        OpenAPI_list_t *entries = OpenAPI_list_create();
        ogs_pkbuf_t *out[OGS_SBI_MAX_NUM_OF_N2_MBS_SM_INFO + 1];

        for (i = 0; i < 11; i++)
            OpenAPI_list_add(entries, OpenAPI_n2_mbs_sm_info_create(OpenAPI_ngap_ie_type_BC_TRA_RSP,
                        OpenAPI_ref_to_binary_data_create(ogs_strdup("absent")), NULL));
        rsp = OpenAPI_context_status_notification_response_create(
                amf_namf_build_mbs_session_id(&tmgi, NULL), false, 0, entries);
        memset(&message, 0, sizeof(message));
        message.ContextStatusNotificationResponse = rsp;
        CHECK(amf_namf_mbs_transport_answers(gnb, &tmgi, NULL, &message, out, OGS_ARRAY_SIZE(out)) == 0);
        OpenAPI_context_status_notification_response_free(rsp);
    }
    ogs_free(gnb);
}

static amf_mbs_context_t make_context(void)
{
    amf_mbs_context_t ctx;

    memset(&ctx, 0, sizeof(ctx));
    ctx.tmgi.mbs_service_id = (char *)"000001";
    ogs_plmn_id_build(&ctx.tmgi.plmn_id, 999, 70, 2);
    ctx.notify_uri = (char *)"http://127.0.0.30:9999/notify";
    return ctx;
}

/* TS 29.518 V18.14.0 clause 6.5.2.4: "The multipart message shall include a "type" parameter (see IETF RFC 2387 [9])
 * specifying the media type of the root body part, i.e. "application/json"." */
static void test_multipart_names_the_type_of_its_root_part(void)
{
    amf_gnb_t *gnb = make_gnb(0x100, 22);
    amf_mbs_context_t ctx = make_context();
    ogs_list_t infos;
    ogs_sbi_request_t *request;
    const char *content_type;

    ogs_list_init(&infos);
    ogs_list_add(&infos, amf_mbs_n2_info_create(gnb, OpenAPI_ngap_ie_type_MBS_SES_RSP, (const uint8_t *)"a", 1));

    request = amf_namf_build_mbs_broadcast_context_status_notify(&ctx, &infos, OpenAPI_operation_status_NULL, false, NULL);
    CHECK(request != NULL);
    if (request) {
        content_type = ogs_sbi_header_get(request->http.headers, OGS_SBI_CONTENT_TYPE);
        CHECK(content_type != NULL);
        if (content_type) {
            CHECK(strncmp(content_type, "multipart/related", 17) == 0);
            CHECK(strstr(content_type, "type=\"application/json\"") != NULL);
            CHECK(strstr(content_type, "boundary=") != NULL);
        }
        ogs_sbi_request_free(request);
    }
    amf_mbs_n2_info_remove_all(&infos);
    ogs_free(gnb);
}

/* TS 29.518 V18.14.0 Table 6.5.6.2.4-1: areaSessionId "shall be present if this is a Location dependent broadcast
 * MBS service", operationStatus "shall be present and indicate the completion of the MBS session start or update
 * operation ... a response has been received from all NG-RANs." */
static void test_3a11dca8b688_7018a0c03b25_status_notify(void)
{
    static const uint8_t t[] = { 0x0a, 0x0b };
    amf_gnb_t *gnb = make_gnb(0x100, 22);
    amf_mbs_context_t ctx = make_context();
    ogs_list_t infos;
    ogs_sbi_request_t *request;

    ogs_list_init(&infos);

    /* location independent, nothing to carry, no status: only the session ID */
    request = amf_namf_build_mbs_broadcast_context_status_notify(&ctx, &infos, OpenAPI_operation_status_NULL, false, NULL);
    CHECK(request != NULL);
    if (request) {
        CHECK_STR("http://127.0.0.30:9999/notify", request->h.uri);
        CHECK(strstr(body_of(request), "\"mbsServiceId\":\"000001\"") != NULL);
        CHECK(strstr(body_of(request), "areaSessionId") == NULL);
        CHECK(strstr(body_of(request), "operationStatus") == NULL);
        CHECK(strstr(body_of(request), "n2MbsSmInfoList") == NULL);
        CHECK(strstr(body_of(request), "releasedInd") == NULL);
        ogs_sbi_request_free(request);
    }

    /* TS 29.518 V18.14.0 Table 6.5.6.2.4-1 releasedInd: present and "true" only when asked */
    request = amf_namf_build_mbs_broadcast_context_status_notify(
            &ctx, &infos, OpenAPI_operation_status_NULL, true, NULL);
    CHECK(request != NULL);
    if (request) {
        CHECK(strstr(body_of(request), "\"releasedInd\":true") != NULL);
        CHECK(strstr(body_of(request), "\"mbsServiceId\":\"000001\"") != NULL);
        ogs_sbi_request_free(request);
    }

    /* TS 29.518 V18.14.0 cl. 5.6.2.5: an NG-RAN that asked for the release is reported as an NG_RAN_EVENT with an
     * ngranFailureEvent NG_RAN_REQUIRED_RELEASE, with the gNB ID (Table 6.5.6.2.9-1: ngranId M) */
    request = amf_namf_build_mbs_broadcast_context_status_notify(
            &ctx, &infos, OpenAPI_operation_status_NULL, false, gnb);
    CHECK(request != NULL);
    if (request) {
        CHECK(strstr(body_of(request), "\"opEventType\":\"NG_RAN_EVENT\"") != NULL);
        CHECK(strstr(body_of(request), "\"ngranFailureIndication\":\"NG_RAN_REQUIRED_RELEASE\"") != NULL);
        CHECK(strstr(body_of(request), "\"gNBValue\":\"000100\"") != NULL);
        CHECK(strstr(body_of(request), "\"bitLength\":22") != NULL);
        CHECK(strstr(body_of(request), "releasedInd") == NULL);
        ogs_sbi_request_free(request);
    }

    /* no gNB ID known: no event rather than an event without its mandatory identity */
    {
        amf_gnb_t *unknown = make_gnb(0, 0);

        request = amf_namf_build_mbs_broadcast_context_status_notify(
                &ctx, &infos, OpenAPI_operation_status_NULL, false, unknown);
        CHECK(request != NULL);
        if (request) {
            CHECK(strstr(body_of(request), "operationEvents") == NULL);
            ogs_sbi_request_free(request);
        }
        ogs_free(unknown);
    }

    /* location dependent, one container, update complete */
    ctx.location_dependent = true;
    ctx.area_session_id = 13;
    ogs_list_add(&infos, amf_mbs_n2_info_create(gnb, OpenAPI_ngap_ie_type_MBS_SES_FAIL, t, sizeof(t)));
    request = amf_namf_build_mbs_broadcast_context_status_notify(
            &ctx, &infos, OpenAPI_operation_status_MBS_SESSION_UPDATE_COMPLETE, false, NULL);
    CHECK(request != NULL);
    if (request) {
        CHECK(strstr(body_of(request), "\"areaSessionId\":13") != NULL);
        CHECK(strstr(body_of(request), "\"operationStatus\":\"MBS_SESSION_UPDATE_COMPLETE\"") != NULL);
        CHECK(strstr(body_of(request), "\"ngapIeType\":\"MBS_SES_FAIL\"") != NULL);
        CHECK(strstr(body_of(request), "\"gNBValue\":\"000100\"") != NULL);
        CHECK(strstr(body_of(request), "Content-Id: ngap-sm-0") != NULL);
        ogs_sbi_request_free(request);
    }
    amf_mbs_n2_info_remove_all(&infos);

    /* the request has no target without the consumer's notifyUri */
    ctx.notify_uri = NULL;
    CHECK(amf_namf_build_mbs_broadcast_context_status_notify(
                &ctx, &infos, OpenAPI_operation_status_NULL, false, NULL) == NULL);
    ogs_free(gnb);
}

/*
 * TS 29.518 V19.8.0 clause 5.6.2.3: "In both 2a and 2b cases, upon receipt of subsequent responses from other NG-RANs after sending the 200 OK response or the 204 No Content response, if additional information (e.g. MBS Session Setup or Modification Response Transfer IE MBS Session Setup or Modification Failure Transfer IE or MBS Session Release Response Transfer IE in TS 38.413 [12]) needs to be transferred to the MB-SMF, the AMF shall transfer such information by sending one or more Namf_MBSBroadcast_ContextStatusNotify requests to the MB-SMF. A Namf_MBSBroadcast_ContextStatusNotify request may include a list of N2 MBS Session Management containers received from different NG-RANs. When the AMF receives the response from all NG-RANs, the AMF shall include an indication of the completion of the operation in the Namf_MBSBroadcast_ContextStatusNotify request."
 *
 * Acceptance criterion: the ContextStatusNotify request that the AMF sends for the responses that come after the 200 OK or the 204
 * No Content carries a list of N2 MBS Session Management containers received from different NG-RANs (one entry for each, with the
 * identifier of the NG-RAN that generated it and its own binary part), and, when the AMF has the response from all NG-RANs, the
 * indication of the completion of the operation.
 * Case dc295f65e4f0.
 */
static void test_dc295f65e4f0_the_late_responses_of_the_ng_rans_go_in_one_status_notify_with_the_completion(void)
{
    static const uint8_t t[] = { 0x0a, 0x0b };
    amf_gnb_t *first = make_gnb(0x100, 22);
    amf_gnb_t *second = make_gnb(0x200, 22);
    amf_mbs_context_t ctx = make_context();
    ogs_list_t infos;
    ogs_sbi_request_t *request;

    ogs_list_init(&infos);
    ogs_list_add(&infos, amf_mbs_n2_info_create(first, OpenAPI_ngap_ie_type_MBS_SES_RSP, t, sizeof(t)));
    ogs_list_add(&infos, amf_mbs_n2_info_create(second, OpenAPI_ngap_ie_type_MBS_SES_FAIL, t, sizeof(t)));

    request = amf_namf_build_mbs_broadcast_context_status_notify(
            &ctx, &infos, OpenAPI_operation_status_MBS_SESSION_START_COMPLETE, false, NULL);
    CHECK(request != NULL);
    if (request) {
        const char *body = body_of(request);
        const char *one = strstr(body, "\"gNBValue\":\"000100\"");
        const char *other = strstr(body, "\"gNBValue\":\"000200\"");

        /* the notification is a POST to the notification URI of the consumer */
        CHECK_STR("POST", request->h.method);
        CHECK_STR("http://127.0.0.30:9999/notify", request->h.uri);
        /* the containers of the two NG-RANs, each as the entry of its own, in the order they came */
        CHECK(one != NULL && other != NULL && one < other);
        CHECK(strstr(body, "\"ngapIeType\":\"MBS_SES_RSP\"") != NULL);
        CHECK(strstr(body, "\"ngapIeType\":\"MBS_SES_FAIL\"") != NULL);
        CHECK(strstr(body, "Content-Id: ngap-sm-0") != NULL);
        CHECK(strstr(body, "Content-Id: ngap-sm-1") != NULL);
        /* the response of all NG-RANs is in: the completion of the operation is indicated */
        CHECK(strstr(body, "\"operationStatus\":\"MBS_SESSION_START_COMPLETE\"") != NULL);
        ogs_sbi_request_free(request);
    }
    amf_mbs_n2_info_remove_all(&infos);

    /* while a response is still to come, no completion is indicated */
    ogs_list_init(&infos);
    ogs_list_add(&infos, amf_mbs_n2_info_create(first, OpenAPI_ngap_ie_type_MBS_SES_RSP, t, sizeof(t)));
    request = amf_namf_build_mbs_broadcast_context_status_notify(
            &ctx, &infos, OpenAPI_operation_status_NULL, false, NULL);
    CHECK(request != NULL);
    if (request) {
        CHECK(strstr(body_of(request), "operationStatus") == NULL);
        CHECK(strstr(body_of(request), "\"gNBValue\":\"000100\"") != NULL);
        ogs_sbi_request_free(request);
    }
    amf_mbs_n2_info_remove_all(&infos);

    ogs_free(first);
    ogs_free(second);
}

/* Decodes an NGAP PDU built by the AMF; returns false when it does not decode. */
static bool decode_pdu(ogs_pkbuf_t *pkbuf, ogs_ngap_message_t *pdu)
{
    memset(pdu, 0, sizeof(*pdu));
    return pkbuf && ogs_ngap_decode(pdu, pkbuf) == OGS_OK;
}

/* TS 38.413 V18.8.0 clauses 9.2.16.11 and 9.2.16.12: BROADCAST SESSION TRANSPORT RESPONSE (MBS Session ID M, Broadcast
 * Transport Response Transfer M; successful outcome of the procedure of clause 8.17.5) and BROADCAST SESSION TRANSPORT
 * FAILURE (MBS Session ID M, Broadcast Transport Failure Transfer M, Cause M; unsuccessful outcome). */
static void test_transport_messages(void)
{
    static const uint8_t transfer[] = { 0x00, 0x01, 0x02 };
    amf_mbs_context_t ctx = make_context();
    ogs_ngap_message_t pdu;
    ogs_pkbuf_t *buf;
    int i, found;

    buf = ngap_build_broadcast_session_transport_response(&ctx.tmgi, NULL, transfer, sizeof(transfer));
    CHECK(decode_pdu(buf, &pdu));
    if (buf && pdu.present == NGAP_NGAP_PDU_PR_successfulOutcome) {
        NGAP_SuccessfulOutcome_t *outcome = pdu.choice.successfulOutcome;
        NGAP_BroadcastSessionTransportResponse_t *rsp;

        CHECK(outcome->procedureCode == NGAP_ProcedureCode_id_BroadcastSessionTransport);
        CHECK(outcome->value.present == NGAP_SuccessfulOutcome__value_PR_BroadcastSessionTransportResponse);
        rsp = outcome->value.choice.BroadcastSessionTransportResponse;
        found = 0;
        for (i = 0; i < OGS_ASN_LIST_COUNT(rsp->protocolIEs); i++) {
            NGAP_BroadcastSessionTransportResponseIEs_t *ie = OGS_ASN_LIST_GET(rsp->protocolIEs, i);

            if (ie->id == NGAP_ProtocolIE_ID_id_MBS_SessionID && ie->criticality == NGAP_Criticality_reject)
                found |= 1;
            if (ie->id == NGAP_ProtocolIE_ID_id_BroadcastTransportResponseTransfer &&
                    ie->criticality == NGAP_Criticality_reject &&
                    ie->value.choice.OCTET_STRING_CONTAINING_BroadcastTransportResponseTransfer_.size ==
                        sizeof(transfer))
                found |= 2;
        }
        CHECK(found == 3 && OGS_ASN_LIST_COUNT(rsp->protocolIEs) == 2);
    } else
        CHECK(0);
    if (buf) ogs_ngap_free(&pdu);
    if (buf) ogs_pkbuf_free(buf);

    buf = ngap_build_broadcast_session_transport_failure(&ctx.tmgi, NULL, transfer, sizeof(transfer),
            NGAP_Cause_PR_radioNetwork, NGAP_CauseRadioNetwork_unknown_MBS_Session_ID);
    CHECK(decode_pdu(buf, &pdu));
    if (buf && pdu.present == NGAP_NGAP_PDU_PR_unsuccessfulOutcome) {
        NGAP_UnsuccessfulOutcome_t *outcome = pdu.choice.unsuccessfulOutcome;
        NGAP_BroadcastSessionTransportFailure_t *failure;

        CHECK(outcome->procedureCode == NGAP_ProcedureCode_id_BroadcastSessionTransport);
        CHECK(outcome->value.present == NGAP_UnsuccessfulOutcome__value_PR_BroadcastSessionTransportFailure);
        failure = outcome->value.choice.BroadcastSessionTransportFailure;
        found = 0;
        for (i = 0; i < OGS_ASN_LIST_COUNT(failure->protocolIEs); i++) {
            NGAP_BroadcastSessionTransportFailureIEs_t *ie = OGS_ASN_LIST_GET(failure->protocolIEs, i);

            if (ie->id == NGAP_ProtocolIE_ID_id_MBS_SessionID)
                found |= 1;
            if (ie->id == NGAP_ProtocolIE_ID_id_BroadcastTransportFailureTransfer &&
                    ie->criticality == NGAP_Criticality_ignore)
                found |= 2;
            if (ie->id == NGAP_ProtocolIE_ID_id_Cause && ie->criticality == NGAP_Criticality_ignore &&
                    ie->value.choice.Cause->present == NGAP_Cause_PR_radioNetwork &&
                    ie->value.choice.Cause->choice.radioNetwork == NGAP_CauseRadioNetwork_unknown_MBS_Session_ID)
                found |= 4;
        }
        CHECK(found == 7 && OGS_ASN_LIST_COUNT(failure->protocolIEs) == 3);
    } else
        CHECK(0);
    if (buf) ogs_ngap_free(&pdu);
    if (buf) ogs_pkbuf_free(buf);

    /* the Failure Transfer the AMF builds itself decodes, with its Cause */
    buf = ngap_build_broadcast_transport_failure_transfer(&ctx.tmgi, NULL, NGAP_Cause_PR_transport,
            NGAP_CauseTransport_transport_resource_unavailable);
    CHECK(buf != NULL);
    if (buf) {
        NGAP_BroadcastTransportFailureTransfer_t ft;

        memset(&ft, 0, sizeof(ft));
        CHECK(ogs_asn_decode(&asn_DEF_NGAP_BroadcastTransportFailureTransfer, &ft, sizeof(ft), buf) == OGS_OK);
        CHECK(ft.cause->present == NGAP_Cause_PR_transport &&
                ft.cause->choice.transport == NGAP_CauseTransport_transport_resource_unavailable);
        ogs_asn_free(&asn_DEF_NGAP_BroadcastTransportFailureTransfer, &ft);
        ogs_pkbuf_free(buf);
    }
}

/* The Broadcast Session Transport Request Transfer goes to the MB-SMF as a container of the ContextStatusNotify of
 * TS 29.518 V18.14.0 clause 5.6.2.5 with the identity of the NG-RAN node, and the answers of the MB-SMF come back as
 * NGAP messages for that node: "the MB-SMF shall return a "200 OK" with the ContextStatusNotificationResponse
 * containing one or more N2 MBS Session Management containers encapsulating a Broadcast Session Transport Response
 * Transfer IE or a Broadcast Session Transport Failure Transfer IE." */
static void test_transport_relay(void)
{
    static const uint8_t request_transfer[] = { 0x01, 0x02, 0x03, 0x04 };
    amf_gnb_t *gnb = make_gnb(0x100, 22), *other = make_gnb(0x200, 22);
    amf_mbs_context_t ctx = make_context();
    ogs_list_t infos;
    ogs_sbi_request_t *request;
    ogs_sbi_message_t message;
    ogs_pkbuf_t *rsp_transfer, *fail_transfer, *garbage, *out[8];
    cJSON *json;
    int n, i;
    ogs_ngap_message_t pdu;

    /* the notification */
    ogs_list_init(&infos);
    ogs_list_add(&infos, amf_mbs_n2_info_create(gnb, OpenAPI_ngap_ie_type_BC_TRA_REQ, request_transfer,
                sizeof(request_transfer)));
    request = amf_namf_build_mbs_broadcast_context_status_notify(&ctx, &infos, OpenAPI_operation_status_NULL, false,
            NULL);
    CHECK(request != NULL);
    if (request) {
        CHECK(strstr(body_of(request), "\"ngapIeType\":\"BC_TRA_REQ\"") != NULL);
        CHECK(strstr(body_of(request), "\"gNBValue\":\"000100\"") != NULL);
        ogs_sbi_request_free(request);
    }
    amf_mbs_n2_info_remove_all(&infos);

    /* the answer */
    rsp_transfer = ogs_pkbuf_alloc(NULL, 2);
    ogs_pkbuf_put_data(rsp_transfer, "\x0a\x0b", 2);
    fail_transfer = ngap_build_broadcast_transport_failure_transfer(&ctx.tmgi, NULL, NGAP_Cause_PR_radioNetwork,
            NGAP_CauseRadioNetwork_unspecified);
    garbage = ogs_pkbuf_alloc(NULL, 3);
    ogs_pkbuf_put_data(garbage, "\xff\xff\xff", 3);

    /* the entries are set up directly: they name the NG-RAN node by its GlobalRanNodeId, whichever member name the
     * JSON of the model gives it */
    memset(&message, 0, sizeof(message));
    {
        OpenAPI_context_status_notification_response_t *rsp = NULL;
        OpenAPI_list_t *entries = OpenAPI_list_create();
        static const struct { OpenAPI_ngap_ie_type_e type; const char *content_id; const char *gnb_value; } e[] = {
            { OpenAPI_ngap_ie_type_BC_TRA_RSP, "rsp", "000100" },
            { OpenAPI_ngap_ie_type_BC_TRA_FAIL, "fail", NULL },
            { OpenAPI_ngap_ie_type_BC_TRA_RSP, "rsp", "000200" },
            { OpenAPI_ngap_ie_type_BC_TRA_FAIL, "garbage", NULL },
            { OpenAPI_ngap_ie_type_BC_TRA_RSP, "absent", NULL },
            { OpenAPI_ngap_ie_type_MBS_SES_RSP, "rsp", NULL },
        };

        for (i = 0; i < (int)OGS_ARRAY_SIZE(e); i++) {
            OpenAPI_global_ran_node_id_t *ran = NULL;

            if (e[i].gnb_value) {
                char text[200];

                snprintf(text, sizeof(text), "{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},"
                        "\"gNbId\":{\"bitLength\":22,\"gNBValue\":\"%s\"}}", e[i].gnb_value);
                json = cJSON_Parse(text);
                ran = OpenAPI_global_ran_node_id_parseFromJSON(json);
                cJSON_Delete(json);
            }
            OpenAPI_list_add(entries, OpenAPI_n2_mbs_sm_info_create(e[i].type,
                        OpenAPI_ref_to_binary_data_create(ogs_strdup((char *)e[i].content_id)), ran));
        }
        rsp = OpenAPI_context_status_notification_response_create(
                amf_namf_build_mbs_session_id(&ctx.tmgi, NULL), false, 0, entries);
        message.ContextStatusNotificationResponse = rsp;
    }
    CHECK(message.ContextStatusNotificationResponse != NULL);
    message.part[0].pkbuf = rsp_transfer;
    message.part[0].content_id = (char *)"rsp";
    message.part[1].pkbuf = fail_transfer;
    message.part[1].content_id = (char *)"fail";
    message.part[2].pkbuf = garbage;
    message.part[2].content_id = (char *)"garbage";
    message.num_of_part = 3;

    memset(out, 0, sizeof(out));
    n = amf_namf_mbs_transport_answers(gnb, &ctx.tmgi, NULL, &message, out, 8);
    /* the response of this node, and the failure that has no ranId: the entry of another node, the undecodable
     * failure, the absent part and the container of another type give none */
    CHECK(n == 2);
    if (n == 2) {
        CHECK(decode_pdu(out[0], &pdu) && pdu.present == NGAP_NGAP_PDU_PR_successfulOutcome);
        ogs_ngap_free(&pdu);
        CHECK(decode_pdu(out[1], &pdu) && pdu.present == NGAP_NGAP_PDU_PR_unsuccessfulOutcome);
        if (pdu.present == NGAP_NGAP_PDU_PR_unsuccessfulOutcome) {
            NGAP_BroadcastSessionTransportFailure_t *failure =
                &pdu.choice.unsuccessfulOutcome->value.choice.BroadcastSessionTransportFailure;

            /* the Cause is the one of the MB-SMF's Failure Transfer */
            for (i = 0; i < OGS_ASN_LIST_COUNT(failure->protocolIEs); i++) {
                NGAP_BroadcastSessionTransportFailureIEs_t *ie = OGS_ASN_LIST_GET(failure->protocolIEs, i);

                if (ie->id == NGAP_ProtocolIE_ID_id_Cause)
                    CHECK(ie->value.choice.Cause->present == NGAP_Cause_PR_radioNetwork &&
                            ie->value.choice.Cause->choice.radioNetwork == NGAP_CauseRadioNetwork_unspecified);
            }
        }
        ogs_ngap_free(&pdu);
    }
    for (i = 0; i < n; i++)
        ogs_pkbuf_free(out[i]);

    /* the other node gets its own entry; a bound that is too small leaves the rest out */
    n = amf_namf_mbs_transport_answers(other, &ctx.tmgi, NULL, &message, out, 8);
    CHECK(n == 2);
    for (i = 0; i < n; i++)
        ogs_pkbuf_free(out[i]);
    n = amf_namf_mbs_transport_answers(gnb, &ctx.tmgi, NULL, &message, out, 1);
    CHECK(n == 1);
    for (i = 0; i < n; i++)
        ogs_pkbuf_free(out[i]);

    /* no response content: no answer (the caller then sends the failure) */
    OpenAPI_context_status_notification_response_free(message.ContextStatusNotificationResponse);
    message.ContextStatusNotificationResponse = NULL;
    CHECK(amf_namf_mbs_transport_answers(gnb, &ctx.tmgi, NULL, &message, out, 8) == 0);

    ogs_pkbuf_free(rsp_transfer);
    ogs_pkbuf_free(fail_transfer);
    ogs_pkbuf_free(garbage);
    ogs_free(gnb);
    ogs_free(other);
}

/* TS 23.527 V18.6.0 cl. 8.3.2.2 step 1: "The AMF stores the last N2 MBS SM container (i.e. MBS Session Setup or
 * Modification Request Transfer IE defined in 3GPP TS 38.413 [11]) received from the MB-SMF during the establishment of
 * the broadcast MBS session or during a broadcast MBS session update." */
static void test_store_n2_container(void)
{
    static const uint8_t first[] = { 0x01, 0x02, 0x03 }, second[] = { 0x09 };
    amf_mbs_context_t ctx = make_context();
    ogs_pkbuf_t *a = ogs_pkbuf_alloc(NULL, sizeof(first)), *b = ogs_pkbuf_alloc(NULL, sizeof(second));

    ogs_pkbuf_put_data(a, first, sizeof(first));
    ogs_pkbuf_put_data(b, second, sizeof(second));

    CHECK(ctx.n2_mbs_sm_request == NULL);
    CHECK(amf_mbs_context_store_n2_container(&ctx, a));
    CHECK(ctx.n2_mbs_sm_request != NULL && ctx.n2_mbs_sm_request != a);
    CHECK(ctx.n2_mbs_sm_request && ctx.n2_mbs_sm_request->len == 3 && ctx.n2_mbs_sm_request->data[2] == 0x03);

    /* the later container replaces the earlier one, and the copy does not depend on the source */
    ogs_pkbuf_free(a);
    CHECK(ctx.n2_mbs_sm_request->data[0] == 0x01);
    CHECK(amf_mbs_context_store_n2_container(&ctx, b));
    CHECK(ctx.n2_mbs_sm_request && ctx.n2_mbs_sm_request->len == 1 && ctx.n2_mbs_sm_request->data[0] == 0x09);

    ogs_pkbuf_free(ctx.n2_mbs_sm_request);
    ogs_pkbuf_free(b);
}

/* The GlobalRanNodeId item of a gNB, as a ranIdList carries it */
static OpenAPI_global_ran_node_id_t *ran_id_of(const char *gnb_value, int bit_length)
{
    ogs_plmn_id_t plmn;

    ogs_plmn_id_build(&plmn, 999, 70, 2);
    return OpenAPI_global_ran_node_id_create(ogs_sbi_build_plmn_id(&plmn), NULL,
            OpenAPI_gnb_id_create(bit_length, ogs_strdup(gnb_value)), NULL, NULL, NULL, NULL, NULL);
}

static void free_ran_id_list(OpenAPI_list_t *list)
{
    OpenAPI_lnode_t *node = NULL;

    OpenAPI_list_for_each(list, node)
        OpenAPI_global_ran_node_id_free(node->data);
    OpenAPI_list_free(list);
}

static void free_involved(amf_mbs_context_t *ctx)
{
    amf_mbs_gnb_t *involved = NULL, *next = NULL;

    ogs_list_for_each_safe(&ctx->involved_gnb_list, next, involved) {
        ogs_list_remove(&ctx->involved_gnb_list, involved);
        amf_mbs_gnb_forget_requests(involved);
        ogs_free(involved);
    }
}

/* TS 29.518 V18.14.0 cl. 5.6.2.3: "During a broadcast MBS session restoration procedure for an NG-RAN failure with
 * restart, the MB-SMF may include one or more ranIds attibutes to request the AMF to setup the Broadcast MBS session in a
 * list of NG-RANs as identified by the NG-RAN ID(s), as specified in clause 8.3.2.3 of TS 23.527" and TS 23.527 V18.6.0
 * cl. 8.3.2.3 step 7: "The AMF sends the N2 MBS Session Setup Request message to the NG-RAN node(s) including the MBS
 * Session Setup or Modification Request Transfer IE." */
static void test_update_action_ran_id_list(void)
{
    amf_gnb_t *gnb1 = make_gnb(0x100, 22), *gnb2 = make_gnb(0x200, 22), *down = make_gnb(0x300, 22);
    amf_mbs_context_t ctx = make_context();
    amf_mbs_update_plan_t plan;
    OpenAPI_list_t *list = OpenAPI_list_create();

    ogs_list_init(&ctx.involved_gnb_list);
    gnb1->id = 1; gnb2->id = 2; down->id = 3;
    gnb1->state.ng_setup_success = true;
    gnb2->state.ng_setup_success = true;

    /* no ranIdList: every node that takes the session is modified; one that has not completed NG Setup is not reached */
    memset(&plan, 0, sizeof(plan));
    CHECK(amf_namf_mbs_update_action(&ctx, gnb1, &plan) == AMF_MBS_UPDATE_MODIFY);
    CHECK(amf_namf_mbs_update_action(&ctx, gnb2, &plan) == AMF_MBS_UPDATE_MODIFY);
    CHECK(amf_namf_mbs_update_action(&ctx, down, &plan) == AMF_MBS_UPDATE_SKIP);

    /* a node that released the session at its own request has nothing to modify */
    amf_mbs_context_involve_gnb(&ctx, gnb2);
    amf_mbs_context_find_involved_gnb(&ctx, gnb2)->release_required = true;
    CHECK(amf_namf_mbs_update_action(&ctx, gnb2, &plan) == AMF_MBS_UPDATE_SKIP);

    /* ranIdList [gNB 0x200]: that node gets a Setup (whatever it released before), no other node gets anything */
    OpenAPI_list_add(list, ran_id_of("000200", 22));
    plan.ran_id_list = list;
    CHECK(amf_namf_mbs_update_action(&ctx, gnb2, &plan) == AMF_MBS_UPDATE_SETUP);
    CHECK(amf_namf_mbs_update_action(&ctx, gnb1, &plan) == AMF_MBS_UPDATE_SKIP);
    CHECK(amf_namf_mbs_update_action(&ctx, down, &plan) == AMF_MBS_UPDATE_SKIP);

    /* n2MbsInfoChangeInd true: a listed node is modified if it holds the session, and set up if not */
    plan.n2_info_changed = true;
    CHECK(amf_namf_mbs_update_action(&ctx, gnb2, &plan) == AMF_MBS_UPDATE_SETUP);
    amf_mbs_context_find_involved_gnb(&ctx, gnb2)->release_required = false;
    CHECK(amf_namf_mbs_update_action(&ctx, gnb2, &plan) == AMF_MBS_UPDATE_MODIFY);
    CHECK(amf_namf_mbs_update_action(&ctx, gnb1, &plan) == AMF_MBS_UPDATE_SKIP);
    plan.n2_info_changed = false;
    CHECK(amf_namf_mbs_update_action(&ctx, gnb2, &plan) == AMF_MBS_UPDATE_SETUP);

    /* noNgapSignallingInd true: no NGAP message to any node, with or without a ranIdList */
    plan.no_ngap_signalling = true;
    CHECK(amf_namf_mbs_update_action(&ctx, gnb2, &plan) == AMF_MBS_UPDATE_SKIP);
    plan.ran_id_list = NULL;
    CHECK(amf_namf_mbs_update_action(&ctx, gnb1, &plan) == AMF_MBS_UPDATE_SKIP);
    plan.no_ngap_signalling = false;
    plan.ran_id_list = list;

    /* a listed node that is not connected is not reached */
    gnb2->state.ng_setup_success = false;
    CHECK(amf_namf_mbs_update_action(&ctx, gnb2, &plan) == AMF_MBS_UPDATE_SKIP);

    free_ran_id_list(list);
    free_involved(&ctx);
    ogs_free(gnb1);
    ogs_free(gnb2);
    ogs_free(down);
}

/* TS 29.518 V18.14.0 Table 6.5.6.2.5-1 (ContextUpdateReqData): "noNgapSignallingInd | boolean | O | 0..1", and
 * TS29518_Namf_MBSBroadcast.yaml of that version: "noNgapSignallingInd:" "type: boolean" "enum: - true". The member is the
 * JSON boolean true, not the string "true". */
static void test_context_update_req_data_no_ngap_signalling_ind(void)
{
    cJSON *json = NULL;
    OpenAPI_context_update_req_data_t *parsed = NULL;
    cJSON *back = NULL;
    char *text = NULL;

    json = cJSON_Parse("{\"noNgapSignallingInd\":true}");
    parsed = OpenAPI_context_update_req_data_parseFromJSON(json);
    cJSON_Delete(json);
    CHECK(parsed != NULL);
    if (parsed) {
        CHECK(parsed->is_no_ngap_signalling_ind && parsed->no_ngap_signalling_ind);

        json = OpenAPI_context_update_req_data_convertToJSON(parsed);
        CHECK(json != NULL);
        if (json) {
            back = cJSON_GetObjectItemCaseSensitive(json, "noNgapSignallingInd");
            CHECK(back != NULL && cJSON_IsTrue(back));
            cJSON_Delete(json);
        }
        OpenAPI_context_update_req_data_free(parsed);
    }

    /* absent: not set, and not written */
    json = cJSON_Parse("{}");
    parsed = OpenAPI_context_update_req_data_parseFromJSON(json);
    cJSON_Delete(json);
    CHECK(parsed != NULL);
    if (parsed) {
        CHECK(!parsed->is_no_ngap_signalling_ind);
        json = OpenAPI_context_update_req_data_convertToJSON(parsed);
        text = json ? cJSON_PrintUnformatted(json) : NULL;
        CHECK(text != NULL && strstr(text, "noNgapSignallingInd") == NULL);
        if (text) ogs_free(text);
        if (json) cJSON_Delete(json);
        OpenAPI_context_update_req_data_free(parsed);
    }

    /* the old, string, form is not a boolean */
    json = cJSON_Parse("{\"noNgapSignallingInd\":\"true\"}");
    parsed = OpenAPI_context_update_req_data_parseFromJSON(json);
    cJSON_Delete(json);
    CHECK(parsed == NULL);
    if (parsed) OpenAPI_context_update_req_data_free(parsed);
}

/* A service area of TAIs of PLMN 999/70 with the given TACs (up to 4) */
static ogs_mbs_service_area_t *area_of(int n, const uint32_t *tacs)
{
    ogs_mbs_service_area_t *area = ogs_calloc(1, sizeof(*area));
    int i;

    area->tai_list = ogs_calloc(1, sizeof(*area->tai_list));
    ogs_list_init(area->tai_list);
    for (i = 0; i < n; i++) {
        ogs_tai_t *tai = ogs_calloc(1, sizeof(*tai));

        ogs_plmn_id_build(&tai->plmn_id, 999, 70, 2);
        tai->tac = ogs_msprintf("%06x", tacs[i]);
        ogs_list_add(area->tai_list, tai);
    }
    return area;
}

/* a gNB that completed NG Setup and serves the given TACs of PLMN 999/70 */
static void gnb_serves(amf_gnb_t *gnb, int n, const uint32_t *tacs)
{
    int i;

    gnb->state.ng_setup_success = true;
    gnb->num_of_supported_ta_list = n;
    for (i = 0; i < n; i++) {
        gnb->supported_ta_list[i].tac.v = tacs[i];
        gnb->supported_ta_list[i].num_of_bplmn_list = 1;
        ogs_plmn_id_build(&gnb->supported_ta_list[i].bplmn_list[0].plmn_id, 999, 70, 2);
    }
}

/* A service area of cells only: one NCGI TAI per given TAC (PLMN 999/70), each with one cell */
static ogs_mbs_service_area_t *area_of_cells(int n, const uint32_t *tacs)
{
    ogs_mbs_service_area_t *area = ogs_calloc(1, sizeof(*area));
    int i;

    area->ncgi_tai_list = ogs_calloc(1, sizeof(*area->ncgi_tai_list));
    ogs_list_init(area->ncgi_tai_list);
    for (i = 0; i < n; i++) {
        ogs_ncgi_tai_t *nt = ogs_calloc(1, sizeof(*nt));
        ogs_ncgi_t *cell = ogs_calloc(1, sizeof(*cell));

        ogs_plmn_id_build(&nt->tai.plmn_id, 999, 70, 2);
        nt->tai.tac = ogs_msprintf("%06x", tacs[i]);
        ogs_plmn_id_build(&cell->plmn_id, 999, 70, 2);
        cell->nr_cell_id = ogs_msprintf("%09x", 0x1000 + i);
        ogs_list_init(&nt->cell_list);
        ogs_list_add(&nt->cell_list, cell);
        ogs_list_add(area->ncgi_tai_list, nt);
    }
    return area;
}

/* TS 23.247 V19.3.0 clause 6.21 NOTE 2: "the AMF also selects NG-RAN nodes in the same manner [by TAIs]. (Cell IDs are
 * provided together with related TAIs to enable this selection)." A service area of cells only is narrowed by the TAIs
 * that come with the cells, in the choice of the nodes and in what an update does at a node. */
static void test_ncgi_tai_selects_nodes(void)
{
    static const uint32_t t1[] = { 1 }, t2[] = { 2 }, t12[] = { 1, 2 };
    amf_gnb_t *a = make_gnb(0x100, 22), *b = make_gnb(0x200, 22), *c = make_gnb(0x300, 22);
    amf_mbs_context_t ctx = make_context();
    amf_mbs_update_plan_t plan;
    ogs_mbs_service_area_t *old_area = area_of_cells(1, t1), *new_area = area_of_cells(2, t12);

    ogs_list_init(&ctx.involved_gnb_list);
    a->id = 1; b->id = 2; c->id = 3;
    gnb_serves(a, 1, t1);
    gnb_serves(b, 1, t2);
    gnb_serves(c, 1, t2);

    /* cells of TAC 1 only: the node that serves TAC 2 only does not take the session, the node that serves TAC 1 does */
    ctx.mbs_service_area = old_area;
    memset(&plan, 0, sizeof(plan));
    plan.old_area = old_area;
    CHECK(amf_namf_mbs_update_action(&ctx, a, &plan) == AMF_MBS_UPDATE_MODIFY);
    CHECK(amf_namf_mbs_update_action(&ctx, b, &plan) == AMF_MBS_UPDATE_SKIP);

    /* cells of TAC 1 and 2 after an update: the node that serves TAC 2 enters (setup), the node of TAC 1 is modified */
    ctx.mbs_service_area = new_area;
    CHECK(amf_namf_mbs_update_action(&ctx, a, &plan) == AMF_MBS_UPDATE_MODIFY);
    CHECK(amf_namf_mbs_update_action(&ctx, b, &plan) == AMF_MBS_UPDATE_SETUP);

    ctx.mbs_service_area = NULL;
    ogs_mbs_service_area_free(new_area);
    ogs_mbs_service_area_free(old_area);
    ogs_free(a);
    ogs_free(b);
    ogs_free(c);
}

/* TS 23.247 V18.8.0 cl. 7.3.3 step 3: "Depending on the change of the MBS service area, the AMF may send MBS Session
 * Resource Setup to some NG-RANs in new MBS service area (see clause 7.3.1)" */
static void test_update_action_enters_area(void)
{
    static const uint32_t t1[] = { 1 }, t2[] = { 2 }, t12[] = { 1, 2 };
    amf_gnb_t *a = make_gnb(0x100, 22), *b = make_gnb(0x200, 22), *c = make_gnb(0x300, 22);
    amf_mbs_context_t ctx = make_context();
    amf_mbs_update_plan_t plan;
    ogs_mbs_service_area_t *old_area = area_of(1, t1), *new_area = area_of(2, t12);

    ogs_list_init(&ctx.involved_gnb_list);
    a->id = 1; b->id = 2; c->id = 3;
    gnb_serves(a, 1, t1);
    gnb_serves(b, 1, t2);
    gnb_serves(c, 2, t12);

    /* {1} to {1,2}: only a node that serves 2 and did not serve 1 enters, whatever n2MbsInfoChangeInd says */
    ctx.mbs_service_area = new_area;
    memset(&plan, 0, sizeof(plan));
    plan.old_area = old_area;
    CHECK(amf_namf_mbs_update_action(&ctx, a, &plan) == AMF_MBS_UPDATE_MODIFY);
    CHECK(amf_namf_mbs_update_action(&ctx, b, &plan) == AMF_MBS_UPDATE_SETUP);
    CHECK(amf_namf_mbs_update_action(&ctx, c, &plan) == AMF_MBS_UPDATE_MODIFY);
    plan.n2_info_unchanged = true;
    CHECK(amf_namf_mbs_update_action(&ctx, b, &plan) == AMF_MBS_UPDATE_SETUP);

    /* an update that does not change the area: nobody enters */
    plan.old_area = new_area;
    plan.n2_info_unchanged = false;
    CHECK(amf_namf_mbs_update_action(&ctx, b, &plan) == AMF_MBS_UPDATE_MODIFY);

    /* an old area that cannot be told by TAI (none): nobody is taken to enter */
    plan.old_area = NULL;
    CHECK(amf_namf_mbs_update_action(&ctx, b, &plan) == AMF_MBS_UPDATE_MODIFY);

    ctx.mbs_service_area = NULL;
    ogs_mbs_service_area_free(new_area);
    ogs_mbs_service_area_free(old_area);
    ogs_free(a);
    ogs_free(b);
    ogs_free(c);
}

/* TS 23.247 V18.8.0 cl. 7.3.3 step 3: "the AMF may send MBS Session Resource Setup to some NG-RANs in new MBS service
 * area (see clause 7.3.1) and MBS Session Resource Release to some other NG-RANs in old MBS service area." */
static void test_update_action_leaves_area(void)
{
    static const uint32_t t1[] = { 1 }, t2[] = { 2 }, t12[] = { 1, 2 };
    amf_gnb_t *a = make_gnb(0x100, 22), *b = make_gnb(0x200, 22), *c = make_gnb(0x300, 22);
    amf_mbs_context_t ctx = make_context();
    amf_mbs_update_plan_t plan;
    ogs_mbs_service_area_t *old_area = area_of(2, t12), *new_area = area_of(1, t1);
    amf_mbs_gnb_t *rec;

    ogs_list_init(&ctx.involved_gnb_list);
    a->id = 1; b->id = 2; c->id = 3;
    gnb_serves(a, 1, t1);
    gnb_serves(b, 1, t2);
    gnb_serves(c, 2, t12);
    amf_mbs_context_involve_gnb(&ctx, a);
    amf_mbs_context_involve_gnb(&ctx, b);
    amf_mbs_context_involve_gnb(&ctx, c);

    /* {1,2} to {1}: the node that served 2 only leaves, the others stay */
    ctx.mbs_service_area = new_area;
    memset(&plan, 0, sizeof(plan));
    plan.old_area = old_area;
    CHECK(amf_namf_mbs_update_action(&ctx, a, &plan) == AMF_MBS_UPDATE_MODIFY);
    CHECK(amf_namf_mbs_update_action(&ctx, b, &plan) == AMF_MBS_UPDATE_RELEASE);
    CHECK(amf_namf_mbs_update_action(&ctx, c, &plan) == AMF_MBS_UPDATE_MODIFY);
    plan.n2_info_unchanged = true;
    CHECK(amf_namf_mbs_update_action(&ctx, b, &plan) == AMF_MBS_UPDATE_RELEASE);

    /* a node that does not hold the session has nothing to release: it never got it, it failed its Setup, it asked for the
     * release, or it has been released already */
    plan.n2_info_unchanged = false;
    rec = amf_mbs_context_find_involved_gnb(&ctx, b);
    rec->setup_failed = true;
    CHECK(amf_namf_mbs_update_action(&ctx, b, &plan) == AMF_MBS_UPDATE_SKIP);
    rec->setup_failed = false;
    rec->release_required = true;
    CHECK(amf_namf_mbs_update_action(&ctx, b, &plan) == AMF_MBS_UPDATE_SKIP);
    rec->release_required = false;
    rec->area_released = true;
    CHECK(amf_namf_mbs_update_action(&ctx, b, &plan) == AMF_MBS_UPDATE_SKIP);
    ogs_list_remove(&ctx.involved_gnb_list, rec);
    ogs_free(rec);
    CHECK(amf_namf_mbs_update_action(&ctx, b, &plan) == AMF_MBS_UPDATE_SKIP);

    /* an update that does not change the area releases nobody */
    plan.old_area = new_area;
    rec = amf_mbs_context_find_involved_gnb(&ctx, c);
    CHECK(rec != NULL);
    CHECK(amf_namf_mbs_update_action(&ctx, c, &plan) == AMF_MBS_UPDATE_MODIFY);

    free_involved(&ctx);
    ctx.mbs_service_area = NULL;
    ogs_mbs_service_area_free(new_area);
    ogs_mbs_service_area_free(old_area);
    ogs_free(a);
    ogs_free(b);
    ogs_free(c);
}

/* TS 29.518 V18.14.0 cl. 5.6.2.3: "If the n2MbsInfoChangeInd IE is present in the request and set to "false", the AMF
 * does not need to contact NG-RAN nodes unaffected by the MBS service area change." */
static void test_update_action_info_unchanged(void)
{
    static const uint32_t t1[] = { 1 }, t2[] = { 2 }, t12[] = { 1, 2 };
    amf_gnb_t *a = make_gnb(0x100, 22), *b = make_gnb(0x200, 22), *c = make_gnb(0x300, 22);
    amf_mbs_context_t ctx = make_context();
    amf_mbs_update_plan_t plan;
    ogs_mbs_service_area_t *old_area = area_of(1, t1), *new_area = area_of(2, t12);

    ogs_list_init(&ctx.involved_gnb_list);
    a->id = 1; b->id = 2; c->id = 3;
    gnb_serves(a, 1, t1);
    gnb_serves(b, 1, t2);
    gnb_serves(c, 2, t12);

    /* the service area grows from {1} to {1,2}; the container is unchanged */
    ctx.mbs_service_area = new_area;
    memset(&plan, 0, sizeof(plan));
    plan.old_area = old_area;
    plan.n2_info_unchanged = true;
    CHECK(amf_namf_mbs_update_action(&ctx, a, &plan) == AMF_MBS_UPDATE_UNAFFECTED);  /* serves 1 only: not in the difference */
    CHECK(amf_namf_mbs_update_action(&ctx, b, &plan) == AMF_MBS_UPDATE_SETUP);       /* serves 2: enters the area */
    CHECK(amf_namf_mbs_update_action(&ctx, c, &plan) == AMF_MBS_UPDATE_MODIFY);      /* served 1 before: holds the session */

    /* the indication true, or absent: every node that takes the session is contacted */
    plan.n2_info_unchanged = false;
    CHECK(amf_namf_mbs_update_action(&ctx, a, &plan) == AMF_MBS_UPDATE_MODIFY);

    /* no change of the area at all: nobody is affected */
    plan.n2_info_unchanged = true;
    plan.old_area = new_area;
    CHECK(amf_namf_mbs_update_action(&ctx, a, &plan) == AMF_MBS_UPDATE_UNAFFECTED);
    CHECK(amf_namf_mbs_update_action(&ctx, c, &plan) == AMF_MBS_UPDATE_UNAFFECTED);

    /* an area that cannot be told by TAI (no TAI list): every node that takes the session is affected */
    ctx.mbs_service_area = ogs_calloc(1, sizeof(*ctx.mbs_service_area));
    plan.old_area = old_area;
    CHECK(amf_namf_mbs_update_action(&ctx, a, &plan) == AMF_MBS_UPDATE_MODIFY);
    ogs_free(ctx.mbs_service_area);

    ctx.mbs_service_area = NULL;
    ogs_mbs_service_area_free(new_area);
    ogs_mbs_service_area_free(old_area);
    ogs_free(a);
    ogs_free(b);
    ogs_free(c);
}

/* TS 29.518 V19.8.0 clause 5.6.2.3: the nodes "unaffected by the MBS service area change" need not be contacted. One that
 * serves a tracking area of which the area gets or loses cells, or that is taken whole or in part, is affected. */
static void test_update_action_cells_change_within_a_tai(void)
{
    static const uint32_t t1[] = { 1 }, t2[] = { 2 }, t12[] = { 1, 2 };
    amf_gnb_t *a = make_gnb(0x100, 22), *b = make_gnb(0x200, 22);
    amf_mbs_context_t ctx = make_context();
    amf_mbs_update_plan_t plan;
    ogs_mbs_service_area_t *one = area_of_cells(2, t12), *two = area_of_cells(2, t12), *whole = area_of(1, t1);
    ogs_ncgi_tai_t *of_tac_1 = ogs_list_first(two->ncgi_tai_list);
    ogs_ncgi_t *cell = ogs_calloc(1, sizeof(*cell));

    ogs_plmn_id_build(&cell->plmn_id, 999, 70, 2);
    cell->nr_cell_id = ogs_strdup("0004000ff");
    ogs_list_add(&of_tac_1->cell_list, cell);

    ogs_list_init(&ctx.involved_gnb_list);
    a->id = 1; b->id = 2;
    gnb_serves(a, 1, t1);
    gnb_serves(b, 1, t2);
    memset(&plan, 0, sizeof(plan));
    plan.n2_info_unchanged = true;

    /* TAC 1 gets a cell more, then loses it; TAC 2 stays */
    plan.old_area = one;
    ctx.mbs_service_area = two;
    CHECK(amf_namf_mbs_update_action(&ctx, a, &plan) == AMF_MBS_UPDATE_MODIFY);
    CHECK(amf_namf_mbs_update_action(&ctx, b, &plan) == AMF_MBS_UPDATE_UNAFFECTED);
    plan.old_area = two;
    ctx.mbs_service_area = one;
    CHECK(amf_namf_mbs_update_action(&ctx, a, &plan) == AMF_MBS_UPDATE_MODIFY);
    CHECK(amf_namf_mbs_update_action(&ctx, b, &plan) == AMF_MBS_UPDATE_UNAFFECTED);

    /* some cells of TAC 1 and then the whole of it */
    ctx.mbs_service_area = whole;
    CHECK(amf_namf_mbs_update_action(&ctx, a, &plan) == AMF_MBS_UPDATE_MODIFY);

    /* the same cells */
    plan.old_area = two;
    ctx.mbs_service_area = two;
    CHECK(amf_namf_mbs_update_action(&ctx, a, &plan) == AMF_MBS_UPDATE_UNAFFECTED);

    ogs_mbs_service_area_free(one);
    ogs_mbs_service_area_free(two);
    ogs_mbs_service_area_free(whole);
    ogs_free(a);
    ogs_free(b);
}

/* TS 23.527 V18.6.0 cl. 8.3.2.2 step 3: "The AMF detects that the NG-RAN has restarted (e.g. upon receiving NG Setup
 * Request message) and that it serves at least one TAI or one cell being part of the MBS service area of an existing MBS
 * session". The gNB that connects anew is the one the session was sent to when its Global RAN Node ID is the same. */
static void test_gnb_record_ran_id(void)
{
    amf_gnb_t *gnb = make_gnb(0x100, 22), *other = make_gnb(0x200, 22), *longer = make_gnb(0x100, 24);
    amf_gnb_t *again = make_gnb(0x100, 22);
    amf_mbs_context_t ctx = make_context();
    amf_mbs_gnb_t *rec;

    ogs_list_init(&ctx.involved_gnb_list);
    gnb->id = 1;
    amf_mbs_context_involve_gnb(&ctx, gnb);
    rec = amf_mbs_context_find_involved_gnb(&ctx, gnb);
    CHECK(rec != NULL);
    if (rec) {
        /* the record keeps the Global RAN Node ID: the same gNB connected anew (another id) matches, others do not */
        CHECK(amf_mbs_gnb_has_ran_id(rec, again));
        CHECK(!amf_mbs_gnb_has_ran_id(rec, other));
        CHECK(!amf_mbs_gnb_has_ran_id(rec, longer));
        ogs_plmn_id_build(&again->plmn_id, 999, 71, 2);
        CHECK(!amf_mbs_gnb_has_ran_id(rec, again));
    }

    free_involved(&ctx);
    ogs_free(gnb);
    ogs_free(other);
    ogs_free(longer);
    ogs_free(again);
}

/* TS 29.518 V18.14.0 cl. 5.6.2.5: "attempt to re-establish the MBS session after some operator configurable time in
 * these NG-RANs": one timer of the context serves every NG-RAN that asked for the release, and is armed for the earliest
 * time. */
static void test_earliest_reestablish(void)
{
    amf_gnb_t *a = make_gnb(0x100, 22), *b = make_gnb(0x200, 22), *c = make_gnb(0x300, 22);
    amf_mbs_context_t ctx = make_context();

    ogs_list_init(&ctx.involved_gnb_list);
    a->id = 1; b->id = 2; c->id = 3;
    amf_mbs_context_involve_gnb(&ctx, a);
    amf_mbs_context_involve_gnb(&ctx, b);
    amf_mbs_context_involve_gnb(&ctx, c);

    /* none set: none */
    CHECK(amf_mbs_context_earliest_reestablish(&ctx) == 0);

    amf_mbs_context_find_involved_gnb(&ctx, b)->reestablish_at = 5000;
    CHECK(amf_mbs_context_earliest_reestablish(&ctx) == 5000);
    amf_mbs_context_find_involved_gnb(&ctx, c)->reestablish_at = 3000;
    amf_mbs_context_find_involved_gnb(&ctx, a)->reestablish_at = 9000;
    CHECK(amf_mbs_context_earliest_reestablish(&ctx) == 3000);

    /* one that has been dealt with (cleared) is not the earliest any more */
    amf_mbs_context_find_involved_gnb(&ctx, c)->reestablish_at = 0;
    CHECK(amf_mbs_context_earliest_reestablish(&ctx) == 5000);

    free_involved(&ctx);
    ogs_free(a);
    ogs_free(b);
    ogs_free(c);
}

/* TS 23.527 V18.6.0 cl. 8.3.2.3 step 3: "The AMF sends Namf_MBSBroadcast_ContextStatusNotify Request message to the MB-SMF for
 * each affected MBS session including the MBS Session ID, the NG-RAN ID and an indication of the event, either NG-RAN
 * restart, or NG-RAN failure without restart, or a (new) NG-RAN getting into service to serve a TAI that is part of the MBS
 * session service area."; TS 29.518 V18.14.0 cl. 6.5.6.3.6: "NG_RAN_RESTART_OR_START" "This value indicates that the AMF has
 * detected a (re)start of a NG-RAN." */
static void test_175f9cac3538_status_notify_ngran_event(void)
{
    amf_gnb_t *gnb = make_gnb(0x100, 22);
    amf_mbs_context_t ctx = make_context();
    ogs_list_t infos;
    ogs_sbi_request_t *request;

    ogs_list_init(&infos);

    request = amf_namf_build_mbs_broadcast_context_status_notify_event(&ctx, &infos, OpenAPI_operation_status_NULL, false,
            gnb, OpenAPI_ngran_failure_indication_NG_RAN_RESTART_OR_START);
    CHECK(request != NULL);
    if (request) {
        CHECK(strstr(body_of(request), "\"mbsServiceId\":\"000001\"") != NULL);
        CHECK(strstr(body_of(request), "\"opEventType\":\"NG_RAN_EVENT\"") != NULL);
        CHECK(strstr(body_of(request), "\"ngranFailureIndication\":\"NG_RAN_RESTART_OR_START\"") != NULL);
        CHECK(strstr(body_of(request), "\"gNBValue\":\"000100\"") != NULL);
        CHECK(strstr(body_of(request), "NG_RAN_REQUIRED_RELEASE") == NULL);
        CHECK(strstr(body_of(request), "operationStatus") == NULL);
        ogs_sbi_request_free(request);
    }

    request = amf_namf_build_mbs_broadcast_context_status_notify_event(&ctx, &infos, OpenAPI_operation_status_NULL, false,
            gnb, OpenAPI_ngran_failure_indication_NG_RAN_FAILURE_WITHOUT_RESTART);
    CHECK(request != NULL);
    if (request) {
        CHECK(strstr(body_of(request), "\"ngranFailureIndication\":\"NG_RAN_FAILURE_WITHOUT_RESTART\"") != NULL);
        ogs_sbi_request_free(request);
    }

    /* cl. 6.5.6.3.6: "NG_RAN_NOT_REACHABLE": "the AMF has failed to reach the NG-RAN when sending a NGAP MBS Session
     * Setup/Modification/Release Request message." */
    request = amf_namf_build_mbs_broadcast_context_status_notify_event(&ctx, &infos, OpenAPI_operation_status_NULL, false,
            gnb, OpenAPI_ngran_failure_indication_NG_RAN_NOT_REACHABLE);
    CHECK(request != NULL);
    if (request) {
        CHECK(strstr(body_of(request), "\"opEventType\":\"NG_RAN_EVENT\"") != NULL);
        CHECK(strstr(body_of(request), "\"ngranFailureIndication\":\"NG_RAN_NOT_REACHABLE\"") != NULL);
        CHECK(strstr(body_of(request), "\"gNBValue\":\"000100\"") != NULL);
        ogs_sbi_request_free(request);
    }

    ogs_free(gnb);
}

/* TS 23.527 V18.6.0 cl. 8.3.3: the MB-SMF is told of the "MBS session(s) affected by this failure": the sessions the NG-RAN
 * holds. */
static void test_gnb_holds_session(void)
{
    amf_gnb_t *gnb = make_gnb(0x100, 22);
    amf_mbs_context_t ctx = make_context();
    amf_mbs_gnb_t *rec;

    ogs_list_init(&ctx.involved_gnb_list);
    gnb->id = 1;
    amf_mbs_context_involve_gnb(&ctx, gnb);
    rec = amf_mbs_context_find_involved_gnb(&ctx, gnb);
    CHECK(rec != NULL);
    if (rec) {
        CHECK(amf_mbs_gnb_holds_session(rec));
        rec->setup_failed = true;
        CHECK(!amf_mbs_gnb_holds_session(rec));
        rec->setup_failed = false;
        rec->release_required = true;
        CHECK(!amf_mbs_gnb_holds_session(rec));
        rec->release_required = false;
        rec->area_released = true;
        CHECK(!amf_mbs_gnb_holds_session(rec));
        rec->area_released = false;
        CHECK(amf_mbs_gnb_holds_session(rec));
    }

    free_involved(&ctx);
    ogs_free(gnb);
}

/* An update that is refused must leave the service area as it was (all or none). The area of a request is applied once
 * the request is accepted, and put back when a later step refuses it. */
static void test_area_apply_undo(void)
{
    static const uint32_t t1[] = { 1 }, t2[] = { 2, 3 };
    amf_mbs_context_t ctx = make_context();
    amf_mbs_area_undo_t undo;
    ogs_mbs_service_area_t *old_area = area_of(1, t1), *new_area = area_of(2, t2);

    ctx.mbs_service_area = old_area;
    ctx.location_dependent = false;
    ctx.area_session_id = 0;

    /* applied, then refused: the old area, and the old location dependence, are back; the new area is freed */
    {
        ogs_list_t items;
        amf_mbs_area_item_t *item = ogs_calloc(1, sizeof(*item));

        item->area_session_id = 13;
        ogs_list_init(&items);
        ogs_list_add(&items, item);
        amf_mbs_context_apply_area(&ctx, true, new_area, &items, &undo);
        CHECK(ogs_list_empty(&items));          /* the items moved to the context */
    }
    CHECK(ctx.mbs_service_area == new_area);
    CHECK(ctx.location_dependent && ctx.area_session_id == 13);
    CHECK(ogs_list_count(&ctx.area_items) == 1);
    CHECK(undo.old_area == old_area);
    amf_mbs_context_undo_area(&ctx, &undo);
    CHECK(ctx.mbs_service_area == old_area);
    CHECK(!ctx.location_dependent && ctx.area_session_id == 0);
    CHECK(ogs_list_empty(&ctx.area_items));
    CHECK(!undo.applied);
    /* a second undo does nothing */
    amf_mbs_context_undo_area(&ctx, &undo);
    CHECK(ctx.mbs_service_area == old_area);

    /* applied, then accepted: the new area stays and the old one is freed */
    new_area = area_of(2, t2);
    amf_mbs_context_apply_area(&ctx, true, new_area, NULL, &undo);
    amf_mbs_context_keep_area(&undo);
    CHECK(ctx.mbs_service_area == new_area);
    CHECK(!ctx.location_dependent);
    amf_mbs_context_undo_area(&ctx, &undo);     /* nothing left to undo */
    CHECK(ctx.mbs_service_area == new_area);

    /* a request without an area changes none, and its undo changes none */
    amf_mbs_context_apply_area(&ctx, false, NULL, NULL, &undo);
    CHECK(ctx.mbs_service_area == new_area);
    amf_mbs_context_undo_area(&ctx, &undo);
    CHECK(ctx.mbs_service_area == new_area);

    ogs_mbs_service_area_free(ctx.mbs_service_area);
}

/* NGAP has no identifier of a procedure of the session: an answer of a gNB is for the oldest request of its procedure, and
 * an operation is complete when no gNB has a request of it left. */
static void test_gnb_requests(void)
{
    amf_gnb_t *a = make_gnb(0x100, 22), *b = make_gnb(0x200, 22);
    amf_mbs_context_t ctx = make_context();
    amf_mbs_gnb_t *ra, *rb;
    uint32_t operation = 99;

    ogs_list_init(&ctx.involved_gnb_list);
    a->id = 1; b->id = 2;
    ra = amf_mbs_context_involve_gnb(&ctx, a);
    rb = amf_mbs_context_involve_gnb(&ctx, b);
    CHECK(ra && rb && ra != rb && amf_mbs_context_involve_gnb(&ctx, a) == ra);
    CHECK(!amf_mbs_gnb_take_answer(ra, AMF_MBS_REQUEST_SETUP, &operation) && operation == 99);

    amf_mbs_gnb_add_request(ra, AMF_MBS_REQUEST_SETUP, AMF_MBS_OPERATION_CREATE);
    amf_mbs_gnb_add_request(rb, AMF_MBS_REQUEST_SETUP, AMF_MBS_OPERATION_CREATE);
    amf_mbs_gnb_add_request(ra, AMF_MBS_REQUEST_MODIFICATION, 2);
    amf_mbs_gnb_add_request(ra, AMF_MBS_REQUEST_SETUP, AMF_MBS_OPERATION_RESTORATION);
    amf_mbs_gnb_add_request(ra, AMF_MBS_REQUEST_MODIFICATION, 3);

    CHECK(amf_mbs_gnb_take_answer(ra, AMF_MBS_REQUEST_MODIFICATION, &operation) && operation == 2);
    CHECK(amf_mbs_context_operation_is_complete(&ctx, 2) && !amf_mbs_context_operation_is_complete(&ctx, 3));
    CHECK(amf_mbs_gnb_take_answer(ra, AMF_MBS_REQUEST_SETUP, &operation) && operation == AMF_MBS_OPERATION_CREATE);
    CHECK(!amf_mbs_context_operation_is_complete(&ctx, AMF_MBS_OPERATION_CREATE));
    CHECK(amf_mbs_gnb_take_answer(rb, AMF_MBS_REQUEST_SETUP, &operation) && operation == AMF_MBS_OPERATION_CREATE);
    CHECK(amf_mbs_context_operation_is_complete(&ctx, AMF_MBS_OPERATION_CREATE));
    CHECK(amf_mbs_gnb_take_answer(ra, AMF_MBS_REQUEST_SETUP, &operation) && operation == AMF_MBS_OPERATION_RESTORATION);
    CHECK(!amf_mbs_gnb_take_answer(ra, AMF_MBS_REQUEST_SETUP, &operation));
    amf_mbs_gnb_forget_requests(ra);
    CHECK(amf_mbs_context_operation_is_complete(&ctx, 3));

    free_involved(&ctx);
    ogs_free(a);
    ogs_free(b);
}

/* TS 29.571 R17 TS29571_CommonData.yaml, Tmgi: "mbsServiceId" "pattern: '^[A-Fa-f0-9]{6}$'", "required: - mbsServiceId - plmnId"; a
 * request that carries less must be refused, not end the AMF in an assertion. */
static void test_tmgi_is_valid(void)
{
    OpenAPI_tmgi_t t;
    OpenAPI_plmn_id_t plmn;
    char *id = (char *)"00A1fF", *mcc = (char *)"999", *mnc = (char *)"70";

    memset(&t, 0, sizeof(t));
    memset(&plmn, 0, sizeof(plmn));
    CHECK(!amf_namf_tmgi_is_valid(NULL));
    CHECK(!amf_namf_tmgi_is_valid(&t));
    t.mbs_service_id = id;
    CHECK(!amf_namf_tmgi_is_valid(&t));         /* no PLMN */
    t.plmn_id = &plmn;
    CHECK(!amf_namf_tmgi_is_valid(&t));         /* no MCC, MNC */
    plmn.mcc = mcc;
    plmn.mnc = mnc;
    CHECK(amf_namf_tmgi_is_valid(&t));
    plmn.mnc = (char *)"070";
    CHECK(amf_namf_tmgi_is_valid(&t));
    plmn.mnc = (char *)"7";
    CHECK(!amf_namf_tmgi_is_valid(&t));
    plmn.mnc = mnc;
    plmn.mcc = (char *)"99x";
    CHECK(!amf_namf_tmgi_is_valid(&t));
    plmn.mcc = mcc;
    t.mbs_service_id = (char *)"00A1f";         /* five digits */
    CHECK(!amf_namf_tmgi_is_valid(&t));
    t.mbs_service_id = (char *)"00A1fFF";       /* seven */
    CHECK(!amf_namf_tmgi_is_valid(&t));
    t.mbs_service_id = (char *)"00G1fF";        /* not hexadecimal */
    CHECK(!amf_namf_tmgi_is_valid(&t));
    t.mbs_service_id = id;
    CHECK(amf_namf_tmgi_is_valid(&t));
}

/* TS 29.518 V18.14.0 cl. 5.6.2.5 step 1: "The AMF shall send a POST request targeting the notification URI received from the NF
 * Service Consumer." The answer is the answer of that request whatever the path of the URI is. */
static void test_notify_response_any_uri(void)
{
    static const char *uris[] = {
        "http://127.0.0.9:9999/mbs-status",
        "http://127.0.0.9:9999/nmbsmf-mbs-session/v1/mbs-sessions/17/notify",
        "http://127.0.0.9:9999/namf-mbs-bc/v1/mbs-context-status-notify",
    };
    size_t i;

    for (i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        ogs_sbi_response_t *response = ogs_sbi_response_new();
        ogs_sbi_message_t message;
        const char *body = "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}}}";
        char *uri_before;

        response->status = OGS_SBI_HTTP_STATUS_OK;
        response->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_POST);
        response->h.uri = ogs_strdup(uris[i]);
        uri_before = response->h.uri;
        ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
        response->http.content = ogs_strdup(body);
        response->http.content_length = strlen(body);

        memset(&message, 0, sizeof(message));
        CHECK(amf_sbi_parse_context_status_notify_response(&message, response) == OGS_OK);
        CHECK(message.res_status == OGS_SBI_HTTP_STATUS_OK);
        CHECK(message.ContextStatusNotificationResponse != NULL);
        if (message.ContextStatusNotificationResponse)
            CHECK(message.ContextStatusNotificationResponse->mbs_session_id != NULL);
        CHECK(response->h.uri == uri_before);       /* the response is left as it was */

        ogs_sbi_message_free(&message);
        ogs_sbi_response_free(response);
    }
}

/* TS 38.413 V18.8.0 cl. 9.3.1.209: the MBS Service Area Cell List holds 0..<maxnoofCellsforMBS> NR CGIs (8192): the
 * message that carries the largest legal list is longer than the buffer the encoder used to have (OGS_MAX_SDU_LEN, 32768
 * bytes) and must be encoded, not refused. One cell more is not legal and is refused. */
static ogs_mbs_service_area_t *area_with_cells(int n)
{
    ogs_mbs_service_area_t *area = ogs_calloc(1, sizeof(*area));
    ogs_ncgi_tai_t *ncgi_tai = ogs_calloc(1, sizeof(*ncgi_tai));
    int i;

    area->ncgi_tai_list = ogs_calloc(1, sizeof(*area->ncgi_tai_list));
    ogs_list_init(area->ncgi_tai_list);
    ogs_list_init(&ncgi_tai->cell_list);
    ogs_plmn_id_build(&ncgi_tai->tai.plmn_id, 999, 70, 2);
    ncgi_tai->tai.tac = ogs_strdup("000001");
    ogs_list_add(area->ncgi_tai_list, ncgi_tai);
    for (i = 0; i < n; i++) {
        ogs_ncgi_t *ncgi = ogs_calloc(1, sizeof(*ncgi));

        ogs_plmn_id_build(&ncgi->plmn_id, 999, 70, 2);
        ncgi->nr_cell_id = ogs_msprintf("%09x", 0x100000 + i);
        ogs_list_add(&ncgi_tai->cell_list, ncgi);
    }
    return area;
}

static void test_encode_large_cell_list(void)
{
    amf_mbs_context_t ctx = make_context();
    ogs_pkbuf_t *container = ogs_pkbuf_alloc(NULL, 4), *request;

    ogs_pkbuf_put_data(container, "\x01\x02\x03\x04", 4);

    ctx.mbs_service_area = area_with_cells(8192);
    request = ngap_build_broadcast_session_setup_request(&ctx, container);
    CHECK(request != NULL);
    if (request) {
        CHECK(request->len > 32768);
        ogs_pkbuf_free(request);
    }
    ogs_mbs_service_area_free(ctx.mbs_service_area);

    ctx.mbs_service_area = area_with_cells(8193);
    request = ngap_build_broadcast_session_setup_request(&ctx, container);
    CHECK(request == NULL);
    if (request)
        ogs_pkbuf_free(request);
    ogs_mbs_service_area_free(ctx.mbs_service_area);

    /* a small list is encoded as before */
    ctx.mbs_service_area = area_with_cells(3);
    request = ngap_build_broadcast_session_setup_request(&ctx, container);
    CHECK(request != NULL && request->len < 200);
    if (request)
        ogs_pkbuf_free(request);
    ogs_mbs_service_area_free(ctx.mbs_service_area);

    ogs_pkbuf_free(container);
}

/* The NR NTN Intended Service Areas (TS 38.413 V19.4.0 clauses 9.3.1.209 and 9.3.1.273; TS 29.571 V19.8.0 clause 5.9.4.4):
 * the MBS Service Area Information of the Broadcast Session Setup Request carries them as the extension "MBS Intended
 * Service Area List | O | ... | YES | ignore", each entry the octets that the SBI carries in base64. */
static void area_add_intended(ogs_mbs_service_area_t *area, const char *base64)
{
    ogs_intended_service_area_t *isa = ogs_calloc(1, sizeof(*isa));

    if (!area->intended_area_list) {
        area->intended_area_list = ogs_calloc(1, sizeof(*area->intended_area_list));
        ogs_list_init(area->intended_area_list);
    }
    isa->bytes = ogs_strdup(base64);
    ogs_list_add(area->intended_area_list, isa);
}

static void test_19f0485c30c4_f97dd98a357f_ca1351622984_intended_service_area(void)
{
    amf_mbs_context_t ctx = make_context();
    ogs_pkbuf_t *container = ogs_pkbuf_alloc(NULL, 4), *request;
    ogs_ngap_message_t pdu;
    ogs_mbs_service_area_t *a, *b;

    ogs_pkbuf_put_data(container, "\x01\x02\x03\x04", 4);

    /* two areas: 01020304 and 0506 */
    ctx.mbs_service_area = area_with_cells(2);
    area_add_intended(ctx.mbs_service_area, "AQIDBA==");
    area_add_intended(ctx.mbs_service_area, "BQY=");
    request = ngap_build_broadcast_session_setup_request(&ctx, container);
    CHECK(decode_pdu(request, &pdu));
    if (request && pdu.present == NGAP_NGAP_PDU_PR_initiatingMessage) {
        NGAP_BroadcastSessionSetupRequest_t *r =
            pdu.choice.initiatingMessage->value.choice.BroadcastSessionSetupRequest;
        int i, found = 0;

        for (i = 0; i < OGS_ASN_LIST_COUNT(r->protocolIEs); i++) {
            NGAP_BroadcastSessionSetupRequestIEs_t *ie = OGS_ASN_LIST_GET(r->protocolIEs, i);
            NGAP_MBS_ServiceAreaInformation_t *info;
            NGAP_ProtocolExtensionContainer_14713P201_t *ext;
            NGAP_MBS_ServiceAreaInformation_ExtIEs_t *extIe;
            NGAP_MBS_IntendedServiceAreaList_t *list;

            if (ie->id != NGAP_ProtocolIE_ID_id_MBS_ServiceArea)
                continue;
            CHECK(ie->value.choice.MBS_ServiceArea->present == NGAP_MBS_ServiceArea_PR_locationindependent);
            info = ie->value.choice.MBS_ServiceArea->choice.locationindependent;
            ext = (NGAP_ProtocolExtensionContainer_14713P201_t *)info->iE_Extensions;
            CHECK(ext != NULL && ext->list.count == 1);
            if (!ext || ext->list.count != 1)
                continue;
            extIe = ext->list.array[0];
            CHECK(extIe->id == NGAP_ProtocolIE_ID_id_MBS_IntendedServiceAreaList &&
                    extIe->id == 449 && extIe->criticality == NGAP_Criticality_ignore);
            CHECK(extIe->extensionValue.present ==
                    NGAP_MBS_ServiceAreaInformation_ExtIEs__extensionValue_PR_MBS_IntendedServiceAreaList);
            list = extIe->extensionValue.choice.MBS_IntendedServiceAreaList;
            CHECK(list && list->list.count == 2);
            if (list && list->list.count == 2) {
                CHECK(list->list.array[0]->size == 4 && !memcmp(list->list.array[0]->buf, "\x01\x02\x03\x04", 4));
                CHECK(list->list.array[1]->size == 2 && !memcmp(list->list.array[1]->buf, "\x05\x06", 2));
            }
            found = 1;
        }
        CHECK(found);
    } else
        CHECK(0);
    if (request) {
        ogs_ngap_free(&pdu);
        ogs_pkbuf_free(request);
    }
    ogs_mbs_service_area_free(ctx.mbs_service_area);

    /* an entry that is not base64 is left out; with no entry left there is no extension at all */
    ctx.mbs_service_area = area_with_cells(2);
    area_add_intended(ctx.mbs_service_area, "***");
    request = ngap_build_broadcast_session_setup_request(&ctx, container);
    CHECK(decode_pdu(request, &pdu));
    if (request && pdu.present == NGAP_NGAP_PDU_PR_initiatingMessage) {
        NGAP_BroadcastSessionSetupRequest_t *r =
            pdu.choice.initiatingMessage->value.choice.BroadcastSessionSetupRequest;
        int i;

        for (i = 0; i < OGS_ASN_LIST_COUNT(r->protocolIEs); i++) {
            NGAP_BroadcastSessionSetupRequestIEs_t *ie = OGS_ASN_LIST_GET(r->protocolIEs, i);

            if (ie->id == NGAP_ProtocolIE_ID_id_MBS_ServiceArea)
                CHECK(ie->value.choice.MBS_ServiceArea->choice.locationindependent->iE_Extensions == NULL);
        }
    }
    if (request) {
        ogs_ngap_free(&pdu);
        ogs_pkbuf_free(request);
    }
    ogs_mbs_service_area_free(ctx.mbs_service_area);
    ogs_pkbuf_free(container);

    /* the comparison that decides whether a ContextUpdate changes the area for the NG-RAN */
    a = area_with_cells(1);
    b = area_with_cells(1);
    CHECK(ogs_mbs_service_area_intended_equal(a, b) && ogs_mbs_service_area_intended_equal(NULL, NULL));
    area_add_intended(a, "AQIDBA==");
    CHECK(!ogs_mbs_service_area_intended_equal(a, b) && !ogs_mbs_service_area_intended_equal(b, a));
    area_add_intended(b, "AQIDBA==");
    CHECK(ogs_mbs_service_area_intended_equal(a, b));
    area_add_intended(a, "BQY=");
    area_add_intended(b, "BQU=");
    CHECK(!ogs_mbs_service_area_intended_equal(a, b));
    ogs_mbs_service_area_free(a);
    ogs_mbs_service_area_free(b);
}

/* The Associated Session ID of a Broadcast Session Setup Request. TS 38.413 V18.8.0 cl. 9.2.16.1: the message has
 * "Associated Session ID | O |  | 9.3.1.262 |  | YES | ignore"; cl. 9.3.1.262: "Coded as the AssociatedSessionId IE
 * defined in TS 29.571 [35]. The gNB does not interpret the content of the Associated Session ID IE."; TS 29.518 V18.14.0
 * cl. 5.6.2.2: "The NF Service Consumer may also include the MBS associated session ID to enable NG-RAN to identify the
 * multiple MBS sessions delivering the same content". The IE is in the Setup Request only: the tables of the Modification
 * Request (cl. 9.2.16.4) and of the Release Request have none. */

/* The Setup Request of build_setup() below for a context with no Associated Session ID, as the AMF built it before the IE
 * existed (the demo sends none) */
static const char *setup_without_associated_session_id_hex = "00440040000004012b00070000000199f907009400054000000000012a001c1000020099f907000100000099f907000100001099f9070001000020013b00050401020304";

static char *hex_of(ogs_pkbuf_t *pkbuf)
{
    char *hex = ogs_calloc(1, pkbuf->len * 2 + 1);
    uint32_t i;

    for (i = 0; i < pkbuf->len; i++)
        sprintf(hex + 2 * i, "%02x", ((uint8_t *)pkbuf->data)[i]);
    return hex;
}

/* A Setup Request of a context with three cells and the container 01020304, the Associated Session ID of which is
 * \p id (NULL: none), kept the way the ContextCreate keeps it. Returns NULL when the message cannot be encoded. */
static ogs_pkbuf_t *build_setup(amf_mbs_context_t *ctx, OpenAPI_associated_session_id_t *id)
{
    ogs_pkbuf_t *container = ogs_pkbuf_alloc(NULL, 4), *request;

    ogs_pkbuf_put_data(container, "\x01\x02\x03\x04", 4);
    if (!ctx->mbs_service_area)
        ctx->mbs_service_area = area_with_cells(3);
    CHECK(amf_mbs_context_set_associated_session_id(ctx, id));
    request = ngap_build_broadcast_session_setup_request(ctx, container);
    ogs_pkbuf_free(container);
    return request;
}

/* What a decoded Setup Request holds of the Associated Session ID IE */
typedef struct {
    bool found;
    int count;              /* the IEs of the message */
    long criticality;
    char *octets;           /* a copy of the value, NUL terminated */
    size_t len;
} asid_ie_t;

static asid_ie_t asid_ie_of(ogs_pkbuf_t *request)
{
    asid_ie_t out;
    ogs_ngap_message_t message;
    NGAP_BroadcastSessionSetupRequest_t *r;
    int i;

    memset(&out, 0, sizeof(out));
    memset(&message, 0, sizeof(message));
    CHECK(ogs_ngap_decode(&message, request) == OGS_OK);
    CHECK(message.present == NGAP_NGAP_PDU_PR_initiatingMessage);
    if (message.present == NGAP_NGAP_PDU_PR_initiatingMessage) {
        r = message.choice.initiatingMessage->value.choice.BroadcastSessionSetupRequest;
        out.count = OGS_ASN_LIST_COUNT(r->protocolIEs);
        for (i = 0; i < OGS_ASN_LIST_COUNT(r->protocolIEs); i++) {
            NGAP_BroadcastSessionSetupRequestIEs_t *ie = OGS_ASN_LIST_GET(r->protocolIEs, i);
            OCTET_STRING_t *v;

            if (ie->id != NGAP_ProtocolIE_ID_id_AssociatedSessionID)
                continue;
            CHECK(ie->value.present == NGAP_BroadcastSessionSetupRequestIEs__value_PR_AssociatedSessionID);
            v = ie->value.choice.AssociatedSessionID;
            out.found = true;
            out.criticality = ie->criticality;
            out.len = v->size;
            out.octets = ogs_calloc(1, v->size + 1);
            memcpy(out.octets, v->buf, v->size);
        }
    }
    ogs_ngap_free(&message);
    return out;
}

static OpenAPI_associated_session_id_t *associated_session_id_from_json(const char *text)
{
    cJSON *json = cJSON_Parse(text);
    OpenAPI_associated_session_id_t *id = NULL;

    CHECK(json != NULL);
    if (json) {
        id = OpenAPI_associated_session_id_parseFromJSON(json);
        cJSON_Delete(json);
    }
    CHECK(id != NULL);
    return id;
}

static void test_73ff75ba6233_7eeb97f13286_setup_request_associated_session_id(void)
{
    static const char *ssm_json =
        "{\"sourceIpAddr\":{\"ipv4Addr\":\"10.0.0.1\"},\"destIpAddr\":{\"ipv4Addr\":\"232.1.1.1\"}}";
    amf_mbs_context_t ctx = make_context();
    OpenAPI_associated_session_id_t *id, *none = ogs_calloc(1, sizeof(*none));
    ogs_pkbuf_t *request, *container = ogs_pkbuf_alloc(NULL, 4);
    asid_ie_t ie;
    char *hex, *first, *second, *longer;

    ogs_pkbuf_put_data(container, "\x01\x02\x03\x04", 4);

    /* none (the demo): no IE, and the bytes of the message are the ones it had before the IE existed */
    request = build_setup(&ctx, NULL);
    CHECK(request != NULL);
    if (request) {
        hex = hex_of(request);
        if (getenv("AMF_MBS_TEST_PRINT_GOLDEN"))
            fprintf(stderr, "GOLDEN %s\n", hex);
        CHECK_STR(setup_without_associated_session_id_hex, hex);
        ogs_free(hex);
        ie = asid_ie_of(request);
        CHECK(!ie.found && ie.count == 4);
        ogs_free(ie.octets);
        ogs_pkbuf_free(request);
    }
    CHECK(ctx.associated_session_id == NULL && ctx.associated_session_id_len == 0);

    /* a string: a fifth IE, ignore, holding the JSON text of the value; the message is the one above with the IE after it */
    id = associated_session_id_from_json("\"ssm-232.1.1.1\"");
    request = build_setup(&ctx, id);
    CHECK(request != NULL);
    if (request) {
        ie = asid_ie_of(request);
        CHECK(ie.found && ie.count == 5);
        CHECK(ie.criticality == NGAP_Criticality_ignore);
        CHECK_STR("\"ssm-232.1.1.1\"", ie.octets);
        CHECK(ie.len == strlen("\"ssm-232.1.1.1\""));
        ogs_free(ie.octets);
        ogs_pkbuf_free(request);
    }
    OpenAPI_associated_session_id_free(id);

    /* the restoration of the session in a gNB builds the message again from the same context: the IE is repeated, the bytes
     * are the same */
    first = hex_of(request = ngap_build_broadcast_session_setup_request(&ctx, container));
    ogs_pkbuf_free(request);
    second = hex_of(request = ngap_build_broadcast_session_setup_request(&ctx, container));
    ogs_pkbuf_free(request);
    CHECK_STR(first, second);
    ogs_free(first);
    ogs_free(second);
    request = ngap_build_broadcast_session_setup_request(&ctx, container);
    ie = asid_ie_of(request);
    CHECK(ie.found && ie.count == 5);
    CHECK_STR("\"ssm-232.1.1.1\"", ie.octets);
    ogs_free(ie.octets);
    ogs_pkbuf_free(request);

    /* an SSM (TS 29.571 Ssm): the JSON text of the object, which reads back as the value */
    id = associated_session_id_from_json(ssm_json);
    request = build_setup(&ctx, id);
    CHECK(request != NULL);
    if (request) {
        ie = asid_ie_of(request);
        CHECK(ie.found && ie.count == 5);
        if (ie.octets) {
            cJSON *json = cJSON_Parse(ie.octets);
            OpenAPI_associated_session_id_t *back = json ? OpenAPI_associated_session_id_parseFromJSON(json) : NULL;

            CHECK(back != NULL && back->ssm != NULL && back->string == NULL);
            if (back && back->ssm && back->ssm->source_ip_addr && back->ssm->dest_ip_addr) {
                CHECK_STR("10.0.0.1", back->ssm->source_ip_addr->ipv4_addr);
                CHECK_STR("232.1.1.1", back->ssm->dest_ip_addr->ipv4_addr);
            } else {
                CHECK(false);
            }
            OpenAPI_associated_session_id_free(back);
            cJSON_Delete(json);
        }
        ogs_free(ie.octets);
        ogs_pkbuf_free(request);
    }
    OpenAPI_associated_session_id_free(id);

    /* a value that cannot be coded (neither an SSM nor a string) is refused, and the value held stays whole */
    CHECK(!amf_mbs_context_set_associated_session_id(&ctx, none));
    CHECK(ctx.associated_session_id != NULL && ctx.associated_session_id_len > 0);
    CHECK(strncmp((const char *)ctx.associated_session_id, "{", 1) == 0);
    ogs_free(none);

    /* the empty string is a value: the IE is there, holding its two quotation marks */
    id = associated_session_id_from_json("\"\"");
    request = build_setup(&ctx, id);
    CHECK(request != NULL);
    if (request) {
        ie = asid_ie_of(request);
        CHECK(ie.found && ie.len == 2);
        CHECK_STR("\"\"", ie.octets);
        ogs_free(ie.octets);
        ogs_pkbuf_free(request);
    }
    OpenAPI_associated_session_id_free(id);

    /* the ASN.1 of the IE is "AssociatedSessionID ::= OCTET STRING", with no size bound: a long value is carried whole, not
     * cut (here 70000 characters, over the 16384 of one PER fragment) */
    longer = ogs_malloc(70001);
    memset(longer, 'a', 70000);
    longer[70000] = '\0';
    id = ogs_calloc(1, sizeof(*id));
    id->string = longer;
    request = build_setup(&ctx, id);
    CHECK(request != NULL);
    if (request) {
        ie = asid_ie_of(request);
        CHECK(ie.found && ie.len == 70002);
        CHECK(ie.octets && ie.octets[0] == '"' && ie.octets[70001] == '"' && ie.octets[70000] == 'a');
        ogs_free(ie.octets);
        ogs_pkbuf_free(request);
    }
    OpenAPI_associated_session_id_free(id);

    /* cleared: the message without the IE, as the first one */
    request = build_setup(&ctx, NULL);
    CHECK(request != NULL);
    if (request) {
        hex = hex_of(request);
        CHECK_STR(setup_without_associated_session_id_hex, hex);
        ogs_free(hex);
        ogs_pkbuf_free(request);
    }
    CHECK(ctx.associated_session_id == NULL && ctx.associated_session_id_len == 0);

    ogs_pkbuf_free(container);
    ogs_mbs_service_area_free(ctx.mbs_service_area);
}

/* The attribute of the ContextCreate request (TS 29.518 V18.14.0 table 6.5.6.2.2-1, associatedSessionId) reaches the IE: the
 * JSON body of a request, parsed as the AMF parses it, kept as the ContextCreate handler keeps it, built into the message */
static void test_ac9f05fe3109_a00ffb3c7884_context_create_req_data_associated_session_id(void)
{
    static const char *body_with =
        "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}},"
        "\"mbsServiceArea\":{\"taiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}]},"
        "\"n2MbsSmInfo\":{\"ngapIeType\":\"MBS_SES_REQ\",\"ngapData\":{\"contentId\":\"n2\"}},"
        "\"notifyUri\":\"http://127.0.0.30:9999/notify\",\"snssai\":{\"sst\":1},"
        "\"associatedSessionId\":\"x-1\"}";
    static const char *body_without =
        "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}},"
        "\"mbsServiceArea\":{\"taiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}]},"
        "\"n2MbsSmInfo\":{\"ngapIeType\":\"MBS_SES_REQ\",\"ngapData\":{\"contentId\":\"n2\"}},"
        "\"notifyUri\":\"http://127.0.0.30:9999/notify\",\"snssai\":{\"sst\":1}}";
    const char *bodies[2] = { body_with, body_without };
    int i;

    for (i = 0; i < 2; i++) {
        amf_mbs_context_t ctx = make_context();
        cJSON *json = cJSON_Parse(bodies[i]);
        OpenAPI_context_create_req_data_t *req = json ? OpenAPI_context_create_req_data_parseFromJSON(json) : NULL;
        ogs_pkbuf_t *request;
        asid_ie_t ie;

        CHECK(req != NULL);
        if (req) {
            CHECK((req->associated_session_id != NULL) == (i == 0));
            request = build_setup(&ctx, req->associated_session_id);
            CHECK(request != NULL);
            if (request) {
                ie = asid_ie_of(request);
                CHECK(ie.found == (i == 0));
                CHECK(ie.count == (i == 0 ? 5 : 4));
                if (i == 0)
                    CHECK_STR("\"x-1\"", ie.octets);
                ogs_free(ie.octets);
                ogs_pkbuf_free(request);
            }
            OpenAPI_context_create_req_data_free(req);
        }
        if (json)
            cJSON_Delete(json);
        CHECK(amf_mbs_context_set_associated_session_id(&ctx, NULL));
        ogs_mbs_service_area_free(ctx.mbs_service_area);
    }
}

/* Only the Setup Request has the IE: a context that holds a value sends none in a Modification Request (cl. 9.2.16.4: Message
 * Type, MBS Session ID, MBS Service Area, MBS Session Modification Request Transfer) or a Release Request */
static void test_other_requests_have_no_associated_session_id(void)
{
    amf_mbs_context_t ctx = make_context();
    OpenAPI_associated_session_id_t *id = associated_session_id_from_json("\"x-1\"");
    ogs_pkbuf_t *container = ogs_pkbuf_alloc(NULL, 4), *request;
    ogs_ngap_message_t message;
    int i;

    ogs_pkbuf_put_data(container, "\x01\x02\x03\x04", 4);
    ctx.mbs_service_area = area_with_cells(3);
    CHECK(amf_mbs_context_set_associated_session_id(&ctx, id));
    CHECK(ctx.associated_session_id != NULL);

    request = ngap_build_broadcast_session_modification_request(&ctx, true, container);
    CHECK(request != NULL);
    if (request) {
        memset(&message, 0, sizeof(message));
        CHECK(ogs_ngap_decode(&message, request) == OGS_OK);
        if (message.present == NGAP_NGAP_PDU_PR_initiatingMessage) {
            NGAP_BroadcastSessionModificationRequest_t *r =
                message.choice.initiatingMessage->value.choice.BroadcastSessionModificationRequest;

            CHECK(OGS_ASN_LIST_COUNT(r->protocolIEs) == 3);
            for (i = 0; i < OGS_ASN_LIST_COUNT(r->protocolIEs); i++)
                CHECK(((NGAP_BroadcastSessionModificationRequestIEs_t *)OGS_ASN_LIST_GET(r->protocolIEs, i))->id !=
                        NGAP_ProtocolIE_ID_id_AssociatedSessionID);
        } else {
            CHECK(false);
        }
        ogs_ngap_free(&message);
        ogs_pkbuf_free(request);
    }

    request = ngap_build_broadcast_session_release_request(&ctx);
    CHECK(request != NULL);
    if (request) {
        memset(&message, 0, sizeof(message));
        CHECK(ogs_ngap_decode(&message, request) == OGS_OK);
        if (message.present == NGAP_NGAP_PDU_PR_initiatingMessage) {
            NGAP_BroadcastSessionReleaseRequest_t *r =
                message.choice.initiatingMessage->value.choice.BroadcastSessionReleaseRequest;

            CHECK(OGS_ASN_LIST_COUNT(r->protocolIEs) == 2);
            for (i = 0; i < OGS_ASN_LIST_COUNT(r->protocolIEs); i++)
                CHECK(((NGAP_BroadcastSessionReleaseRequestIEs_t *)OGS_ASN_LIST_GET(r->protocolIEs, i))->id !=
                        NGAP_ProtocolIE_ID_id_AssociatedSessionID);
        } else {
            CHECK(false);
        }
        ogs_ngap_free(&message);
        ogs_pkbuf_free(request);
    }

    CHECK(amf_mbs_context_set_associated_session_id(&ctx, NULL));
    OpenAPI_associated_session_id_free(id);
    ogs_pkbuf_free(container);
    ogs_mbs_service_area_free(ctx.mbs_service_area);
}

/* TS 38.413 V18.8.0 cl. 8.17.3.2: "Upon reception of the BROADCAST SESSION RELEASE RESPONSE message, the AMF shall transfer
 * transparently the Broadcast Session Release Response Transfer IE, if available, to the MB-SMF." Every answer to the
 * release of a ContextRelease is counted: the first answers the consumer, the last ends the context. */
static void test_release_answered(void)
{
    amf_gnb_t *a = make_gnb(0x100, 22), *b = make_gnb(0x200, 22), *c = make_gnb(0x300, 22);
    amf_mbs_context_t ctx = make_context();
    amf_mbs_gnb_t *ra, *rb, *rc;
    bool first, last;

    ogs_list_init(&ctx.involved_gnb_list);
    a->id = 1; b->id = 2; c->id = 3;
    amf_mbs_context_involve_gnb(&ctx, a);
    amf_mbs_context_involve_gnb(&ctx, b);
    amf_mbs_context_involve_gnb(&ctx, c);
    ra = amf_mbs_context_find_involved_gnb(&ctx, a);
    rb = amf_mbs_context_find_involved_gnb(&ctx, b);
    rc = amf_mbs_context_find_involved_gnb(&ctx, c);

    /* the release was sent to a and b only; c was not sent one */
    ctx.release_pending = true;
    ctx.gnb_request_count = 2;
    ctx.gnb_response_count = 0;
    ra->release_sent = true;
    rb->release_sent = true;

    CHECK(!amf_mbs_context_release_answered(&ctx, rc, &first, &last));       /* not one of the answers waited for */
    CHECK(amf_mbs_context_release_answered(&ctx, rb, &first, &last));
    CHECK(first && !last);
    CHECK(!amf_mbs_context_release_answered(&ctx, rb, &first, &last));       /* a second answer of the same gNB */
    CHECK(amf_mbs_context_release_answered(&ctx, ra, &first, &last));
    CHECK(!first && last);

    /* not releasing: nothing counts */
    ctx.release_pending = false;
    ra->release_sent = true;
    CHECK(!amf_mbs_context_release_answered(&ctx, ra, &first, &last));

    free_involved(&ctx);
    ogs_free(a);
    ogs_free(b);
    ogs_free(c);
}

/* TS 29.518 V18.14.0 Table 6.5.6.2.2-1: "mbsServiceAreaInfoList | array(MbsServiceAreaInfo) | C | 1..N | List of MBS service areas
 * and their related Area Session IDs. This IE shall be present if this is a Location dependent broadcast MBS service."; TS 23.247
 * V18.8.0 cl. 6.2.3: "MB-SMF allocates Area Session ID for each MBS services area which is unique within the MBS session." */
static void test_area_info_list_is_valid(void)
{
    OpenAPI_mbs_service_area_info_t infos[3];
    OpenAPI_list_t *list = OpenAPI_list_create();
    int i;

    memset(infos, 0, sizeof(infos));
    CHECK(!amf_namf_area_info_list_is_valid(NULL));
    CHECK(!amf_namf_area_info_list_is_valid(list));        /* none: 1..N */
    for (i = 0; i < 3; i++) {
        infos[i].area_session_id = 10 + i;
        OpenAPI_list_add(list, &infos[i]);
    }
    CHECK(amf_namf_area_info_list_is_valid(list));
    infos[2].area_session_id = 10;                          /* used twice */
    CHECK(!amf_namf_area_info_list_is_valid(list));
    infos[2].area_session_id = 65536;                       /* Uint16 */
    CHECK(!amf_namf_area_info_list_is_valid(list));
    infos[2].area_session_id = -1;
    CHECK(!amf_namf_area_info_list_is_valid(list));
    infos[2].area_session_id = 65535;
    CHECK(amf_namf_area_info_list_is_valid(list));
    OpenAPI_list_free(list);

    /* 256 items are the most the NGAP list takes */
    {
        OpenAPI_mbs_service_area_info_t many[257];

        memset(many, 0, sizeof(many));
        list = OpenAPI_list_create();
        for (i = 0; i < 256; i++) {
            many[i].area_session_id = i;
            OpenAPI_list_add(list, &many[i]);
        }
        CHECK(amf_namf_area_info_list_is_valid(list));
        many[256].area_session_id = 256;
        OpenAPI_list_add(list, &many[256]);
        CHECK(!amf_namf_area_info_list_is_valid(list));
        OpenAPI_list_free(list);
    }
}

/* TS 38.413 cl. 9.3.1.208: the MBS Service Area of a location dependent session is a list of MBS Service Area Information
 * items, each with its MBS Area Session ID; every Area Session ID of the request is sent, with its own area. */
static void test_19f0485c30c4_f97dd98a357f_ca1351622984_ngap_arm_several_areas(void)
{
    static const uint32_t t1[] = { 1 }, t2[] = { 2, 3 }, t3[] = { 4 };
    amf_mbs_context_t ctx = make_context();
    ogs_pkbuf_t *container = ogs_pkbuf_alloc(NULL, 4), *request;
    ogs_ngap_message_t message;
    const uint32_t *tacs[3] = { t1, t2, t3 };
    int counts[3] = { 1, 2, 1 }, ids[3] = { 7, 300, 65535 }, i;

    ogs_pkbuf_put_data(container, "\x01\x02\x03\x04", 4);
    ogs_list_init(&ctx.area_items);
    ctx.location_dependent = true;
    for (i = 0; i < 3; i++) {
        amf_mbs_area_item_t *item = ogs_calloc(1, sizeof(*item));

        item->area_session_id = ids[i];
        item->area = area_of(counts[i], tacs[i]);
        ogs_list_add(&ctx.area_items, item);
    }

    request = ngap_build_broadcast_session_setup_request(&ctx, container);
    CHECK(request != NULL);
    if (request) {
        memset(&message, 0, sizeof(message));
        CHECK(ogs_ngap_decode(&message, request) == OGS_OK);
        if (message.present == NGAP_NGAP_PDU_PR_initiatingMessage) {
            NGAP_BroadcastSessionSetupRequest_t *r =
                message.choice.initiatingMessage->value.choice.BroadcastSessionSetupRequest;
            bool found = false;

            for (i = 0; i < OGS_ASN_LIST_COUNT(r->protocolIEs); i++) {
                NGAP_BroadcastSessionSetupRequestIEs_t *ie = OGS_ASN_LIST_GET(r->protocolIEs, i);

                if (ie->id != NGAP_ProtocolIE_ID_id_MBS_ServiceArea)
                    continue;
                found = true;
                CHECK(ie->value.choice.MBS_ServiceArea->present == NGAP_MBS_ServiceArea_PR_locationdependent);
                if (ie->value.choice.MBS_ServiceArea->present == NGAP_MBS_ServiceArea_PR_locationdependent) {
                    NGAP_MBS_ServiceAreaInformationList_t *l = ie->value.choice.MBS_ServiceArea->choice.locationdependent;

                    CHECK(l->list.count == 3);
                    for (i = 0; i < l->list.count && i < 3; i++) {
                        NGAP_MBS_ServiceAreaInformationItem_t *it = l->list.array[i];

                        CHECK((int)it->mBS_AreaSessionID == ids[i]);
                        CHECK(it->mBS_ServiceAreaInformation->mBS_ServiceAreaTAIList &&
                              it->mBS_ServiceAreaInformation->mBS_ServiceAreaTAIList->list.count == counts[i]);
                    }
                }
                break;
            }
            CHECK(found);
        } else {
            CHECK(false);
        }
        ogs_ngap_free(&message);
        ogs_pkbuf_free(request);
    }

    /* with several Area Session IDs a notification is for one of them: the first by default, the one with the index asked for
     * otherwise (the sender notifies for each; case d2ad3d471538); the TS 29.518 V19.8.0 clause 6.5.6.2.4 areaSessionId (0..1)
     * is always present for a location dependent session */
    {
        ogs_list_t infos;
        ogs_sbi_request_t *notify;

        ogs_list_init(&infos);
        ctx.notify_uri = (char *)"http://127.0.0.30:9999/notify";
        CHECK(amf_namf_mbs_notify_area_count(&ctx) == 3);
        notify = amf_namf_build_mbs_broadcast_context_status_notify(&ctx, &infos, OpenAPI_operation_status_NULL, false, NULL);
        CHECK(notify != NULL);
        if (notify) {
            CHECK(strstr(body_of(notify), "\"areaSessionId\":7") != NULL);
            ogs_sbi_request_free(notify);
        }
        notify = amf_namf_build_mbs_broadcast_context_status_notify_area(&ctx, &infos, OpenAPI_operation_status_NULL, false,
                NULL, OpenAPI_ngran_failure_indication_NG_RAN_REQUIRED_RELEASE, NULL, 1);
        CHECK(notify != NULL);
        if (notify) {
            CHECK(strstr(body_of(notify), "\"areaSessionId\":300") != NULL);
            ogs_sbi_request_free(notify);
        }
    }

    amf_mbs_area_items_free(&ctx.area_items);
    ogs_pkbuf_free(container);
}

/* TS 29.518 V18.14.0 cl. 5.6.2.3: "updated MBS service area, for a Local broadcast MBS session." and "updated list of Area
 * Session ID and related MBS service area, for a Location dependent broadcast MBS session." An update that carries an area
 * replaces the state completely: after a location dependent session, a plain mbsServiceArea makes it location independent
 * with no Area Session ID left; an update that carries none changes nothing. */
static void test_area_apply_replaces_state(void)
{
    static const uint32_t t1[] = { 1 }, t2[] = { 2 };
    amf_mbs_context_t ctx = make_context();
    amf_mbs_area_undo_t undo;
    ogs_list_t items;
    amf_mbs_area_item_t *item = ogs_calloc(1, sizeof(*item));
    ogs_mbs_service_area_t *plain = area_of(1, t2);

    ogs_list_init(&ctx.area_items);
    ogs_list_init(&items);
    item->area_session_id = 5;
    item->area = area_of(1, t1);
    ogs_list_add(&items, item);
    ctx.mbs_service_area = area_of(1, t1);

    /* location dependent */
    amf_mbs_context_apply_area(&ctx, true, area_of(1, t1), &items, &undo);
    amf_mbs_context_keep_area(&undo);
    CHECK(ctx.location_dependent && ogs_list_count(&ctx.area_items) == 1 && ctx.area_session_id == 5);

    /* a request without area: nothing changes */
    amf_mbs_context_apply_area(&ctx, false, NULL, NULL, &undo);
    CHECK(ctx.location_dependent && ogs_list_count(&ctx.area_items) == 1);
    amf_mbs_context_keep_area(&undo);

    /* a plain mbsServiceArea: location independent, no items, the new area */
    amf_mbs_context_apply_area(&ctx, true, plain, NULL, &undo);
    CHECK(!ctx.location_dependent && ogs_list_empty(&ctx.area_items) && ctx.area_session_id == 0);
    CHECK(ctx.mbs_service_area == plain);
    /* refused afterwards: the location dependent state is back */
    amf_mbs_context_undo_area(&ctx, &undo);
    CHECK(ctx.location_dependent && ogs_list_count(&ctx.area_items) == 1 && ctx.area_session_id == 5);
    CHECK(ctx.mbs_service_area != plain);

    /* a plain mbsServiceArea that names nothing: no area, location independent */
    amf_mbs_context_apply_area(&ctx, true, NULL, NULL, &undo);
    CHECK(!ctx.location_dependent && ogs_list_empty(&ctx.area_items) && ctx.mbs_service_area == NULL);
    amf_mbs_context_keep_area(&undo);

    amf_mbs_area_items_free(&ctx.area_items);
}

/* TS 29.518 V18.14.0 Table 6.5.6.2.2-1: "notifyUri | Uri | M | 1 | This IE shall contain the notification URI where to be notified
 * about the status change of the broadcast MBS session context." A URI that cannot be used to send a notification is refused. */
static void test_notify_uri_is_valid(void)
{
    CHECK(amf_namf_notify_uri_is_valid("http://127.0.0.30:9999/notify"));
    CHECK(amf_namf_notify_uri_is_valid("http://[::1]:8080/a/b"));
    CHECK(amf_namf_notify_uri_is_valid("https://127.0.0.1/x"));
    CHECK(!amf_namf_notify_uri_is_valid(NULL));
    CHECK(!amf_namf_notify_uri_is_valid(""));
    CHECK(!amf_namf_notify_uri_is_valid("notauri"));
    CHECK(!amf_namf_notify_uri_is_valid("/just/a/path"));
    CHECK(!amf_namf_notify_uri_is_valid("ftp://127.0.0.1/x"));
}

/* TS 29.518 V18.14.0 Table 6.5.6.2.5-1 gives every attribute of ContextUpdateReqData the P value "O", and cl. 5.6.2.3 step 1
 * lists "Notification URI, if the NF Service Consumer wishes to modify the notification URI where to be notified about the
 * status change of the broadcast MBS session context" among what the request may contain: a request with the notifyUri
 * alone is one for the AMF to change it, and has nothing for an NG-RAN node. */
static void test_context_update_req_kind(void)
{
    /* service area, N2 MBS SM information, notifyUri */
    CHECK(amf_namf_mbs_update_req_kind(false, false, true) == AMF_MBS_UPDATE_REQ_NOTIFY_URI_ONLY);
    CHECK(amf_namf_mbs_update_req_kind(false, false, false) == AMF_MBS_UPDATE_REQ_EMPTY);
    CHECK(amf_namf_mbs_update_req_kind(true, false, false) == AMF_MBS_UPDATE_REQ_NG_RAN);
    CHECK(amf_namf_mbs_update_req_kind(false, true, false) == AMF_MBS_UPDATE_REQ_NG_RAN);
    CHECK(amf_namf_mbs_update_req_kind(true, true, false) == AMF_MBS_UPDATE_REQ_NG_RAN);
    /* the notifyUri with the others is still an update for NG-RAN nodes */
    CHECK(amf_namf_mbs_update_req_kind(true, false, true) == AMF_MBS_UPDATE_REQ_NG_RAN);
    CHECK(amf_namf_mbs_update_req_kind(false, true, true) == AMF_MBS_UPDATE_REQ_NG_RAN);
    CHECK(amf_namf_mbs_update_req_kind(true, true, true) == AMF_MBS_UPDATE_REQ_NG_RAN);
}

/* TS 38.413 V18.11.0 cl. 9.3.1.208: "maxnoofCellsforMBS ... Value is 8192." and "maxnoofTAIforMBS ... Value is 1024." */
static void test_service_area_bounds(void)
{
    OpenAPI_mbs_service_area_t area;
    OpenAPI_ncgi_tai_t tai_a, tai_b;
    OpenAPI_list_t *tais = OpenAPI_list_create(), *ncgis = OpenAPI_list_create();
    OpenAPI_list_t *cells_a = OpenAPI_list_create(), *cells_b = OpenAPI_list_create();
    OpenAPI_mbs_service_area_info_t info;
    OpenAPI_list_t *infos = OpenAPI_list_create();
    static int dummy;
    int i;

    memset(&area, 0, sizeof(area));
    memset(&tai_a, 0, sizeof(tai_a));
    memset(&tai_b, 0, sizeof(tai_b));
    memset(&info, 0, sizeof(info));
    CHECK(amf_namf_service_area_is_valid(NULL));
    CHECK(amf_namf_service_area_is_valid(&area));

    for (i = 0; i < 1024; i++)
        OpenAPI_list_add(tais, &dummy);
    area.tai_list = tais;
    CHECK(amf_namf_service_area_is_valid(&area));
    OpenAPI_list_add(tais, &dummy);
    CHECK(!amf_namf_service_area_is_valid(&area));
    area.tai_list = NULL;

    /* cells count over all the NcgiTai entries */
    for (i = 0; i < 8000; i++)
        OpenAPI_list_add(cells_a, &dummy);
    for (i = 0; i < 192; i++)
        OpenAPI_list_add(cells_b, &dummy);
    tai_a.cell_list = cells_a;
    tai_b.cell_list = cells_b;
    OpenAPI_list_add(ncgis, &tai_a);
    OpenAPI_list_add(ncgis, &tai_b);
    area.ncgi_list = ncgis;
    CHECK(amf_namf_service_area_is_valid(&area));
    OpenAPI_list_add(cells_b, &dummy);
    CHECK(!amf_namf_service_area_is_valid(&area));

    /* the area of each item of an mbsServiceAreaInfoList is held to it as well */
    info.area_session_id = 1;
    info.mbs_service_area = &area;
    OpenAPI_list_add(infos, &info);
    CHECK(!amf_namf_area_info_list_is_valid(infos));
    OpenAPI_list_free(cells_b);
    cells_b = OpenAPI_list_create();
    tai_b.cell_list = cells_b;
    CHECK(amf_namf_area_info_list_is_valid(infos));

    OpenAPI_list_free(infos);
    OpenAPI_list_free(tais);
    OpenAPI_list_free(ncgis);
    OpenAPI_list_free(cells_a);
    OpenAPI_list_free(cells_b);
}

int main(int argc, const char *argv[])
{
    ogs_pkbuf_config_t config;

    ogs_core_initialize();
    ogs_pkbuf_default_init(&config);
    ogs_pkbuf_default_create(&config);
    ogs_log_install_domain(&__ogs_sbi_domain, "sbi", OGS_LOG_ERROR);
    ogs_log_install_domain(&__amf_log_domain, "amf", OGS_LOG_ERROR);
    ogs_log_install_domain(&__ogs_ngap_domain, "ngap", OGS_LOG_ERROR);
    ogs_sbi_message_init(32, 32);
    /* ogs_sbi_build_request() takes the maximum response time of a request from the configuration */
    ogs_local_conf()->time.message.duration = ogs_time_from_sec(10);

    test_n2_info_list();
    test_066c39e2240c_n2_message_transfer_ngap_ie_type();
    test_mbs_comm_notification_message();
    test_gnb_value_is_right_aligned();
    test_n2_mbs_sm_info_ran_id_key();
    test_bcf097f1c605_n2_info_list_limit();
    test_n2_info_split();
    test_transport_answers_up_to_ten();
    test_more_than_ten_containers_refused();
    test_3a11dca8b688_7018a0c03b25_status_notify();
    test_dc295f65e4f0_the_late_responses_of_the_ng_rans_go_in_one_status_notify_with_the_completion();
    test_multipart_names_the_type_of_its_root_part();
    test_175f9cac3538_status_notify_ngran_event();
    test_transport_messages();
    test_transport_relay();
    test_store_n2_container();
    test_update_action_ran_id_list();
    test_gnb_record_ran_id();
    test_earliest_reestablish();
    test_gnb_holds_session();
    test_area_apply_undo();
    test_service_area_bounds();
    test_notify_uri_is_valid();
    test_context_update_req_kind();
    test_area_apply_replaces_state();
    test_gnb_requests();
    test_tmgi_is_valid();
    test_area_info_list_is_valid();
    test_19f0485c30c4_f97dd98a357f_ca1351622984_ngap_arm_several_areas();
    test_release_answered();
    test_encode_large_cell_list();
    test_73ff75ba6233_7eeb97f13286_setup_request_associated_session_id();
    test_ac9f05fe3109_a00ffb3c7884_context_create_req_data_associated_session_id();
    test_other_requests_have_no_associated_session_id();
    test_19f0485c30c4_f97dd98a357f_ca1351622984_intended_service_area();
    test_notify_response_any_uri();
    test_update_action_enters_area();
    test_ncgi_tai_selects_nodes();
    test_update_action_leaves_area();
    test_update_action_info_unchanged();
    test_update_action_cells_change_within_a_tai();
    test_context_update_req_data_no_ngap_signalling_ind();

    ogs_sbi_message_final();
    ogs_pkbuf_default_destroy();
    ogs_core_terminate();

    printf("amf-mbs: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
