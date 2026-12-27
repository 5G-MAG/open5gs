/*
 * Signalling based activation of QoE measurement collection (QMC): the 5GC side.
 *
 * The job of a UE is carried as the attribute qmcConfigInfo of its Access and Mobility Subscription Data
 * (TS 29.503 V19.7.0 table 6.1.6.2.4-1, TS 29.571 V19.8.0 table 5.6.4.7-1). The tests run against the
 * 5GC that the harness starts (NRF, UDR, UDM, AMF, ...) and the MongoDB it uses.
 *
 * NON-STANDARD, test only: the subscriber document of the database has the key "qmc_config_info", a document
 * with the members of QmcConfigInfo. That is how a job is provisioned here, because the interface that
 * gives a job to the UDM (the createMOI of a QMCJob, TS 28.405 V19.4.0 clause 4.6.1.1 step 1) is
 * management plane and not defined by the specifications that are held.
 *
 * Copyright (C) 2026 by 5G-MAG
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

#include "test-common.h"

#include <curl/curl.h>

/* The address of the UDR in configs/sample.yaml (udr: sbi: server: address); HTTP/2 without TLS. */
#define TEST_UDR_URL "http://127.0.0.20:7777"

/* The container of the application layer measurement configuration is an octet string (TS 29.571 V19.8.0
 * table 5.6.4.7-1: "containerForAppLayerMeasConfig | Bytes"); "Bytes" is base64 in JSON. These octets are
 * "QMC" followed by 0x00 0xff 0x80. */
#define TEST_QMC_CONTAINER_BASE64 "UU1DAP+A"
static const uint8_t test_qmc_container[] = { 'Q', 'M', 'C', 0x00, 0xff, 0x80 };

/* The job of a UE: all that TS 29.571 V19.8.0 table 5.6.4.7-1 has, with one list in the area scope
 * (TS 28.405 V19.4.0 clause 5.4: "The area scope parameter in NR is either:"). */
#define TEST_QMC_FULL_JSON \
    "{" \
      "\"qoeReference\":\"999-70-0000a1\"," \
      "\"serviceType\":\"DASH\"," \
      "\"sliceScope\":[{\"sst\":1},{\"sst\":2,\"sd\":\"000001\"}]," \
      "\"areaScope\":{\"tacList\":[\"000001\",\"000002\"]}," \
      "\"qoeCollectionEntityAddress\":{\"ipv4Addr\":\"10.99.0.1\"}," \
      "\"qoeTarget\":{\"supi\":\"imsi-%s\"}," \
      "\"mdtAlignmentInfo\":\"999-70-0102ab-0007\"," \
      "\"availableRanVisibleQoeMetrics\":" \
          "[\"APPLICATION_LAYER_BUFFER_LEVEL_LIST\",\"PLAYOUT_DELAY_FOR_MEDIA_STARTUP\"]," \
      "\"containerForAppLayerMeasConfig\":\"" TEST_QMC_CONTAINER_BASE64 "\"," \
      "\"mbsCommunicationServiceType\":\"BROADCAST\"" \
    "}"

static size_t curl_collect(void *ptr, size_t size, size_t nmemb, void *userdata)
{
    ogs_pkbuf_t *body = userdata;
    size_t n = size * nmemb;

    if (ogs_pkbuf_tailroom(body) < (int)n)
        return 0;
    ogs_pkbuf_put_data(body, ptr, n);
    return n;
}

/* GET url over HTTP/2 with prior knowledge; the body is returned as a string to be freed with ogs_free(). */
static char *http_get(const char *url, long *status)
{
    CURL *curl;
    struct curl_slist *headers = NULL;
    ogs_pkbuf_t *body;
    char *text = NULL, *authorization = test_oauth2_header(url);

    body = ogs_pkbuf_alloc(NULL, OGS_HUGE_LEN);
    ogs_assert(body);

    curl = curl_easy_init();
    ogs_assert(curl);
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_HTTP_VERSION, (long)CURL_HTTP_VERSION_2_PRIOR_KNOWLEDGE);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_collect);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, body);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);
    if (authorization) {
        headers = curl_slist_append(headers, authorization);
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        ogs_free(authorization);
    }
    *status = 0;
    if (curl_easy_perform(curl) == CURLE_OK) {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, status);
        text = ogs_strndup((char *)body->data, body->len);
    }
    curl_easy_cleanup(curl);
    curl_slist_free_all(headers);
    ogs_pkbuf_free(body);
    return text;
}

/* POST a JSON body over HTTP/2 with prior knowledge; the status is returned (0 if the request failed). */
static long http_post_json(const char *url, const char *body)
{
    CURL *curl;
    struct curl_slist *headers = NULL;
    ogs_pkbuf_t *answer;
    long status = 0;

    answer = ogs_pkbuf_alloc(NULL, OGS_HUGE_LEN);
    ogs_assert(answer);
    headers = curl_slist_append(headers, "Content-Type: application/json");

    curl = curl_easy_init();
    ogs_assert(curl);
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_HTTP_VERSION, (long)CURL_HTTP_VERSION_2_PRIOR_KNOWLEDGE);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_collect);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, answer);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);
    if (curl_easy_perform(curl) == CURLE_OK)
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_cleanup(curl);
    curl_slist_free_all(headers);
    ogs_pkbuf_free(answer);
    return status;
}

static test_ue_t *add_test_ue(const char *msin)
{
    ogs_nas_5gs_mobile_identity_suci_t mobile_identity_suci;
    test_ue_t *test_ue;

    memset(&mobile_identity_suci, 0, sizeof(mobile_identity_suci));
    mobile_identity_suci.h.supi_format = OGS_NAS_5GS_SUPI_FORMAT_IMSI;
    mobile_identity_suci.h.type = OGS_NAS_5GS_MOBILE_IDENTITY_SUCI;
    mobile_identity_suci.routing_indicator1 = 0;
    mobile_identity_suci.routing_indicator2 = 0xf;
    mobile_identity_suci.routing_indicator3 = 0xf;
    mobile_identity_suci.routing_indicator4 = 0xf;
    mobile_identity_suci.protection_scheme_id = OGS_PROTECTION_SCHEME_NULL;
    mobile_identity_suci.home_network_pki_value = 0;

    test_ue = test_ue_add_by_suci(&mobile_identity_suci, msin);
    ogs_assert(test_ue);
    test_ue->k_string = "465b5ce8b199b49faa5f0a2ee238a6bc";
    test_ue->opc_string = "e8ed289deba952e4283b54e88e6183ca";
    return test_ue;
}

/* The subscriber document of test_db_new_simple() with the key qmc_config_info set to the given JSON object,
 * or without the key when json is NULL. */
static bson_t *new_subscriber(test_ue_t *test_ue, const char *json)
{
    bson_t *doc = test_db_new_simple(test_ue);
    bson_error_t error;

    ogs_assert(doc);
    if (json) {
        bson_t *sub = bson_new_from_json((const uint8_t *)json, -1, &error);
        ogs_assert(sub);
        ogs_assert(BSON_APPEND_DOCUMENT(doc, "qmc_config_info", sub));
        bson_destroy(sub);
    }
    return doc;
}

/* The Access and Mobility Subscription Data the UDR gives for the UE, parsed; NULL if the answer is not 200 with
 * a body that is that type. The caller frees it with OpenAPI_access_and_mobility_subscription_data_free(). */
static OpenAPI_access_and_mobility_subscription_data_t *udr_am_data(
        abts_case *tc, test_ue_t *test_ue, const char *query)
{
    char url[512];
    long status = 0;
    char *text;
    cJSON *json;
    OpenAPI_access_and_mobility_subscription_data_t *am_data = NULL;

    ogs_snprintf(url, sizeof(url),
            TEST_UDR_URL "/nudr-dr/v1/subscription-data/imsi-%s/%s/provisioned-data/am-data%s",
            test_ue->imsi, "99970", query);
    text = http_get(url, &status);
    ABTS_PTR_NOTNULL(tc, text);
    if (!text)
        return NULL;
    ABTS_INT_EQUAL(tc, 200, (int)status);
    json = cJSON_Parse(text);
    ABTS_PTR_NOTNULL(tc, json);
    if (json) {
        am_data = OpenAPI_access_and_mobility_subscription_data_parseFromJSON(json);
        cJSON_Delete(json);
    }
    ogs_free(text);
    return am_data;
}

/* TS 29.505 V19.6.0 clause 5.2.3.1: "This resource represents the subscribed AccessAndMobilitySubscriptionData
 * for a SUPI for use in a serving PLMN." and TS 29.503 V19.7.0 table 6.1.6.2.4-1: "qmcConfigInfo |
 * QmcConfigInfo | O | 0..1". The job in the subscriber's document is in the data the UDR returns, member by
 * member. */
static void test1_func(abts_case *tc, void *data)
{
    test_ue_t *test_ue = add_test_ue("0000203190");
    char json[2048];
    OpenAPI_access_and_mobility_subscription_data_t *am_data;
    OpenAPI_qmc_config_info_t *qmc;
    OpenAPI_lnode_t *node;
    OpenAPI_snssai_t *snssai;
    uint8_t *octets;
    int len;

    ogs_snprintf(json, sizeof(json), TEST_QMC_FULL_JSON, test_ue->imsi);
    ABTS_INT_EQUAL(tc, OGS_OK, test_db_insert_ue(test_ue, new_subscriber(test_ue, json)));

    am_data = udr_am_data(tc, test_ue, "");
    ABTS_PTR_NOTNULL(tc, am_data);
    if (am_data) {
        /* what the document held before the QMC job is still given */
        ABTS_PTR_NOTNULL(tc, am_data->subscribed_ue_ambr);
        qmc = am_data->qmc_config_info;
        ABTS_PTR_NOTNULL(tc, qmc);
        if (qmc) {
            ABTS_STR_EQUAL(tc, "999-70-0000a1", qmc->qoe_reference);
            ABTS_INT_EQUAL(tc, OpenAPI_qoe_service_type_DASH, qmc->service_type);

            ABTS_PTR_NOTNULL(tc, qmc->slice_scope);
            if (qmc->slice_scope) {
                ABTS_INT_EQUAL(tc, 2, qmc->slice_scope->count);
                node = qmc->slice_scope->first;
                snssai = node->data;
                ABTS_INT_EQUAL(tc, 1, snssai->sst);
                ABTS_PTR_EQUAL(tc, NULL, snssai->sd);
                snssai = node->next->data;
                ABTS_INT_EQUAL(tc, 2, snssai->sst);
                ABTS_STR_EQUAL(tc, "000001", snssai->sd);
            }

            ABTS_PTR_NOTNULL(tc, qmc->area_scope);
            if (qmc->area_scope) {
                ABTS_PTR_EQUAL(tc, NULL, qmc->area_scope->nr_cell_id_list);
                ABTS_PTR_EQUAL(tc, NULL, qmc->area_scope->tai_list);
                ABTS_PTR_EQUAL(tc, NULL, qmc->area_scope->plmn_list);
                ABTS_PTR_NOTNULL(tc, qmc->area_scope->tac_list);
                if (qmc->area_scope->tac_list) {
                    ABTS_INT_EQUAL(tc, 2, qmc->area_scope->tac_list->count);
                    ABTS_STR_EQUAL(tc, "000001", qmc->area_scope->tac_list->first->data);
                    ABTS_STR_EQUAL(tc, "000002", qmc->area_scope->tac_list->first->next->data);
                }
            }

            ABTS_PTR_NOTNULL(tc, qmc->qoe_collection_entity_address);
            if (qmc->qoe_collection_entity_address) {
                ABTS_STR_EQUAL(tc, "10.99.0.1", qmc->qoe_collection_entity_address->ipv4_addr);
                ABTS_PTR_EQUAL(tc, NULL, qmc->qoe_collection_entity_address->ipv6_addr);
            }

            ABTS_PTR_NOTNULL(tc, qmc->qoe_target);
            if (qmc->qoe_target) {
                char supi[64];
                ogs_snprintf(supi, sizeof(supi), "imsi-%s", test_ue->imsi);
                ABTS_STR_EQUAL(tc, supi, qmc->qoe_target->supi);
            }

            ABTS_STR_EQUAL(tc, "999-70-0102ab-0007", qmc->mdt_alignment_info);

            ABTS_PTR_NOTNULL(tc, qmc->available_ran_visible_qoe_metrics);
            if (qmc->available_ran_visible_qoe_metrics) {
                ABTS_INT_EQUAL(tc, 2, qmc->available_ran_visible_qoe_metrics->count);
                ABTS_INT_EQUAL(tc, OpenAPI_available_ran_visible_qoe_metric_APPLICATION_LAYER_BUFFER_LEVEL_LIST,
                        (int)(intptr_t)qmc->available_ran_visible_qoe_metrics->first->data);
                ABTS_INT_EQUAL(tc, OpenAPI_available_ran_visible_qoe_metric_PLAYOUT_DELAY_FOR_MEDIA_STARTUP,
                        (int)(intptr_t)qmc->available_ran_visible_qoe_metrics->first->next->data);
            }

            ABTS_PTR_NOTNULL(tc, qmc->container_for_app_layer_meas_config);
            if (qmc->container_for_app_layer_meas_config) {
                ABTS_STR_EQUAL(tc, TEST_QMC_CONTAINER_BASE64, qmc->container_for_app_layer_meas_config);
                octets = ogs_malloc(ogs_base64_decoded_size(qmc->container_for_app_layer_meas_config));
                len = ogs_base64_decode_to_buffer(octets,
                        ogs_base64_decoded_size(qmc->container_for_app_layer_meas_config),
                        qmc->container_for_app_layer_meas_config);
                ABTS_INT_EQUAL(tc, (int)sizeof(test_qmc_container), len);
                ABTS_TRUE(tc, len == (int)sizeof(test_qmc_container) &&
                        memcmp(octets, test_qmc_container, sizeof(test_qmc_container)) == 0);
                ogs_free(octets);
            }

            ABTS_INT_EQUAL(tc, OpenAPI_mbs_service_type_BROADCAST, qmc->mbs_communication_service_type);
        }
        OpenAPI_access_and_mobility_subscription_data_free(am_data);
    }

    ABTS_INT_EQUAL(tc, OGS_OK, test_db_remove_ue(test_ue));
    test_ue_remove(test_ue);
}

/* A subscriber without a job gets no qmcConfigInfo, and gets what it got before. */
static void test2_func(abts_case *tc, void *data)
{
    test_ue_t *test_ue = add_test_ue("0000203191");
    OpenAPI_access_and_mobility_subscription_data_t *am_data;

    ABTS_INT_EQUAL(tc, OGS_OK, test_db_insert_ue(test_ue, new_subscriber(test_ue, NULL)));

    am_data = udr_am_data(tc, test_ue, "");
    ABTS_PTR_NOTNULL(tc, am_data);
    if (am_data) {
        ABTS_PTR_NOTNULL(tc, am_data->subscribed_ue_ambr);
        ABTS_PTR_EQUAL(tc, NULL, am_data->qmc_config_info);
        OpenAPI_access_and_mobility_subscription_data_free(am_data);
    }

    ABTS_INT_EQUAL(tc, OGS_OK, test_db_remove_ue(test_ue));
    test_ue_remove(test_ue);
}

/* A document that is not a QmcConfigInfo (TS 29.571 V19.8.0 table 5.6.4.7-1: "qoeReference | QoeReference | M |
 * 1"): the UDR still answers with the rest of the data, so that the registration of the UE does not fail for a
 * job that is wrong, and gives no job. The UDR logs the error. */
static void test3_func(abts_case *tc, void *data)
{
    test_ue_t *test_ue = add_test_ue("0000203192");
    OpenAPI_access_and_mobility_subscription_data_t *am_data;

    ABTS_INT_EQUAL(tc, OGS_OK, test_db_insert_ue(test_ue,
                new_subscriber(test_ue, "{\"serviceType\":\"DASH\"}")));

    am_data = udr_am_data(tc, test_ue, "");
    ABTS_PTR_NOTNULL(tc, am_data);
    if (am_data) {
        ABTS_PTR_NOTNULL(tc, am_data->subscribed_ue_ambr);
        ABTS_PTR_EQUAL(tc, NULL, am_data->qmc_config_info);
        OpenAPI_access_and_mobility_subscription_data_free(am_data);
    }

    ABTS_INT_EQUAL(tc, OGS_OK, test_db_remove_ue(test_ue));
    test_ue_remove(test_ue);
}

/* TS 29.505 V19.6.0 table 5.2.3.3.1-1: "fields | array(string) | C | 1..N | When the NF consumer only retrieves a
 * subset of the resource, the "fields " query parameter shall be included. The "fields" query parameter contains
 * the pointers of the attribute(s) to be retrieved." */
static void test4_func(abts_case *tc, void *data)
{
    test_ue_t *test_ue = add_test_ue("0000203193");
    char json[2048];
    OpenAPI_access_and_mobility_subscription_data_t *am_data;

    ogs_snprintf(json, sizeof(json), TEST_QMC_FULL_JSON, test_ue->imsi);
    ABTS_INT_EQUAL(tc, OGS_OK, test_db_insert_ue(test_ue, new_subscriber(test_ue, json)));

    am_data = udr_am_data(tc, test_ue, "?fields=qmcConfigInfo");
    ABTS_PTR_NOTNULL(tc, am_data);
    if (am_data) {
        ABTS_PTR_NOTNULL(tc, am_data->qmc_config_info);
        ABTS_PTR_EQUAL(tc, NULL, am_data->subscribed_ue_ambr);
        OpenAPI_access_and_mobility_subscription_data_free(am_data);
    }

    am_data = udr_am_data(tc, test_ue, "?fields=subscribedUeAmbr");
    ABTS_PTR_NOTNULL(tc, am_data);
    if (am_data) {
        ABTS_PTR_EQUAL(tc, NULL, am_data->qmc_config_info);
        ABTS_PTR_NOTNULL(tc, am_data->subscribed_ue_ambr);
        OpenAPI_access_and_mobility_subscription_data_free(am_data);
    }

    ABTS_INT_EQUAL(tc, OGS_OK, test_db_remove_ue(test_ue));
    test_ue_remove(test_ue);
}

/* TS 29.505 V19.6.0: the same Access and Mobility Subscription Data is part of the ProvisionedDataSets that the
 * UDR gives for the dataset name AM (the UDM asks for it that way when the AMF asks for several data sets). */
static void test5_func(abts_case *tc, void *data)
{
    test_ue_t *test_ue = add_test_ue("0000203194");
    char json[2048], url[512];
    long status = 0;
    char *text;
    cJSON *root;
    OpenAPI_provisioned_data_sets_t *sets = NULL;

    ogs_snprintf(json, sizeof(json), TEST_QMC_FULL_JSON, test_ue->imsi);
    ABTS_INT_EQUAL(tc, OGS_OK, test_db_insert_ue(test_ue, new_subscriber(test_ue, json)));

    ogs_snprintf(url, sizeof(url),
            TEST_UDR_URL "/nudr-dr/v1/subscription-data/imsi-%s/99970/provisioned-data?dataset-names=AM",
            test_ue->imsi);
    text = http_get(url, &status);
    ABTS_PTR_NOTNULL(tc, text);
    ABTS_INT_EQUAL(tc, 200, (int)status);
    if (text) {
        root = cJSON_Parse(text);
        ABTS_PTR_NOTNULL(tc, root);
        if (root) {
            sets = OpenAPI_provisioned_data_sets_parseFromJSON(root);
            cJSON_Delete(root);
        }
        ogs_free(text);
    }
    ABTS_PTR_NOTNULL(tc, sets);
    if (sets) {
        ABTS_PTR_NOTNULL(tc, sets->am_data);
        if (sets->am_data) {
            ABTS_PTR_NOTNULL(tc, sets->am_data->qmc_config_info);
            if (sets->am_data->qmc_config_info)
                ABTS_STR_EQUAL(tc, "999-70-0000a1", sets->am_data->qmc_config_info->qoe_reference);
        }
        OpenAPI_provisioned_data_sets_free(sets);
    }

    ABTS_INT_EQUAL(tc, OGS_OK, test_db_remove_ue(test_ue));
    test_ue_remove(test_ue);
}

/*
 * The AMF gives the job to the NG-RAN node.
 *
 * TS 23.502 V19.9.0 clause 4.2.2.2.2 (General Registration), step 9c: "If QMC Configuration information is
 * available at the AMF, the AMF provides the 5G-AN with QMC Configuration information in the NGAP procedure."
 * and clause 4.2.3.2 (UE Triggered Service Request), step 12: "If the subscription information includes QMC
 * Configuration information, the AMF includes QMC Configuration information in the N2 Request."
 * TS 38.413 V19.4.0 clause 9.2.2.1: the INITIAL CONTEXT SETUP REQUEST has "QMC Configuration Information | O |
 * | 9.3.1.223 | | YES | ignore".
 */

/* What the INITIAL CONTEXT SETUP REQUEST carried as QMC Configuration Information (first item). */
typedef struct qmc_seen_s {
    bool present;               /* the IE is in the message */
    int num_of_items;
    uint8_t qoe_reference[16];
    int qoe_reference_len;
    long service_type;
    int area_present;           /* NGAP_AreaScopeOfQMC_PR_* */
    int num_of_tac;
    uint8_t tac[4][3];
    uint8_t mce_address[20];
    int mce_address_len;        /* octets */
    uint8_t container[64];
    int container_len;
    int num_of_slice;
    uint8_t sst[4];
    int sd_present[4];
    uint8_t sd[4][3];
    uint8_t trace_id[8];
    int trace_id_len;
    bool buffer_level, playout_delay;
    bool comm_service_type_present;
    long comm_service_type;
} qmc_seen_t;

/* The content of a QMC Configuration Information IE (its first item) into \p seen. */
static void qmc_fill(NGAP_QMCConfigInfo_t *info, qmc_seen_t *seen)
{
    NGAP_UEAppLayerMeasInfoItem_t *item;
    NGAP_UEAppLayerMeasConfigInfo_t *config;
    int j;

    seen->present = true;
    seen->num_of_items = info->uEAppLayerMeasInfoList->list.count;
    if (seen->num_of_items < 1)
        return;
    item = info->uEAppLayerMeasInfoList->list.array[0];
    config = item->uEAppLayerMeasConfigInfo;

    seen->qoe_reference_len = config->qoEReference.size;
    memcpy(seen->qoe_reference, config->qoEReference.buf, ogs_min(config->qoEReference.size, 16));
    seen->service_type = config->serviceType;

    if (config->areaScopeOfQMC) {
        seen->area_present = config->areaScopeOfQMC->present;
        if (seen->area_present == NGAP_AreaScopeOfQMC_PR_tABased) {
            NGAP_TAListforQMC_t *list = config->areaScopeOfQMC->choice.tABased->tAListforQMC;
            seen->num_of_tac = ogs_min(list->list.count, 4);
            for (j = 0; j < seen->num_of_tac; j++)
                memcpy(seen->tac[j], list->list.array[j]->buf, 3);
        }
    }

    seen->mce_address_len = config->measCollEntityIPAddress.size;
    memcpy(seen->mce_address, config->measCollEntityIPAddress.buf, ogs_min(config->measCollEntityIPAddress.size, 20));

    if (config->containerForAppLayerMeasConfig) {
        seen->container_len = config->containerForAppLayerMeasConfig->size;
        memcpy(seen->container, config->containerForAppLayerMeasConfig->buf,
                ogs_min(config->containerForAppLayerMeasConfig->size, 64));
    }

    if (config->sliceSupportListQMC) {
        seen->num_of_slice = ogs_min(config->sliceSupportListQMC->list.count, 4);
        for (j = 0; j < seen->num_of_slice; j++) {
            NGAP_S_NSSAI_t *nssai = config->sliceSupportListQMC->list.array[j]->s_NSSAI;
            seen->sst[j] = nssai->sST.buf[0];
            if (nssai->sD) {
                seen->sd_present[j] = 1;
                memcpy(seen->sd[j], nssai->sD->buf, 3);
            }
        }
    }

    if (config->mDT_AlignmentInfo && config->mDT_AlignmentInfo->present == NGAP_MDT_AlignmentInfo_PR_s_basedMDT) {
        seen->trace_id_len = config->mDT_AlignmentInfo->choice.s_basedMDT.size;
        memcpy(seen->trace_id, config->mDT_AlignmentInfo->choice.s_basedMDT.buf,
                ogs_min(config->mDT_AlignmentInfo->choice.s_basedMDT.size, 8));
    }

    if (config->availableRANVisibleQoEMetrics) {
        seen->buffer_level = config->availableRANVisibleQoEMetrics->applicationLayerBufferLevelList != NULL;
        seen->playout_delay = config->availableRANVisibleQoEMetrics->playoutDelayForMediaStartup != NULL;
    }

    if (config->iE_Extensions) {
        NGAP_ProtocolExtensionContainer_14713P438_t *ext = (NGAP_ProtocolExtensionContainer_14713P438_t *)config->iE_Extensions;
        for (j = 0; j < ext->list.count; j++) {
            NGAP_UEAppLayerMeasConfigInfo_ExtIEs_t *ext_ie = ext->list.array[j];
            if (ext_ie->id == NGAP_ProtocolIE_ID_id_MBSCommServiceType) {
                ogs_assert(ext_ie->criticality == NGAP_Criticality_ignore);
                seen->comm_service_type_present = true;
                seen->comm_service_type = *ext_ie->extensionValue.choice.MBSCommServiceType;
            }
        }
    }
}

static void qmc_look(ogs_pkbuf_t *recvbuf, qmc_seen_t *seen)
{
    ogs_pkbuf_t *copy;
    ogs_ngap_message_t message;
    NGAP_InitialContextSetupRequest_t *request;
    int i;

    memset(seen, 0, sizeof(*seen));
    copy = ogs_pkbuf_copy(recvbuf);
    ogs_assert(copy);
    ogs_assert(OGS_OK == ogs_ngap_decode(&message, copy));
    ogs_assert(message.present == NGAP_NGAP_PDU_PR_initiatingMessage);
    ogs_assert(message.choice.initiatingMessage->procedureCode == NGAP_ProcedureCode_id_InitialContextSetup);
    request = message.choice.initiatingMessage->value.choice.InitialContextSetupRequest;

    for (i = 0; i < OGS_ASN_LIST_COUNT(request->protocolIEs); i++) {
        NGAP_InitialContextSetupRequestIEs_t *ie = OGS_ASN_LIST_GET(request->protocolIEs, i);

        if (ie->id != NGAP_ProtocolIE_ID_id_QMCConfigInfo)
            continue;
        ogs_assert(ie->criticality == NGAP_Criticality_ignore);
        qmc_fill(ie->value.choice.QMCConfigInfo, seen);
    }

    ogs_ngap_free(&message);
    ogs_pkbuf_free(copy);
}

/* What a UE CONTEXT MODIFICATION REQUEST carried: the QMC Configuration Information (into \p seen), and the QoE
 * references of the QMC Deactivation (the first into \p deactivated, six octets; \p num_deactivated of them). */
static void qmc_look_modification(ogs_pkbuf_t *recvbuf, qmc_seen_t *seen, uint8_t deactivated[6], int *num_deactivated)
{
    ogs_pkbuf_t *copy;
    ogs_ngap_message_t message;
    NGAP_UEContextModificationRequest_t *request;
    int i;

    memset(seen, 0, sizeof(*seen));
    *num_deactivated = 0;
    copy = ogs_pkbuf_copy(recvbuf);
    ogs_assert(copy);
    ogs_assert(OGS_OK == ogs_ngap_decode(&message, copy));
    ogs_assert(message.present == NGAP_NGAP_PDU_PR_initiatingMessage);
    ogs_assert(message.choice.initiatingMessage->procedureCode == NGAP_ProcedureCode_id_UEContextModification);
    request = message.choice.initiatingMessage->value.choice.UEContextModificationRequest;

    for (i = 0; i < OGS_ASN_LIST_COUNT(request->protocolIEs); i++) {
        NGAP_UEContextModificationRequestIEs_t *ie = OGS_ASN_LIST_GET(request->protocolIEs, i);

        if (ie->id == NGAP_ProtocolIE_ID_id_QMCConfigInfo) {
            ogs_assert(ie->criticality == NGAP_Criticality_ignore);
            qmc_fill(ie->value.choice.QMCConfigInfo, seen);
        } else if (ie->id == NGAP_ProtocolIE_ID_id_QMCDeactivation) {
            NGAP_QoEReferenceList_t *list = ie->value.choice.QMCDeactivation->qoEReferenceList;

            ogs_assert(ie->criticality == NGAP_Criticality_ignore);
            *num_deactivated = list->list.count;
            if (list->list.count > 0 && list->list.array[0]->size == 6)
                memcpy(deactivated, list->list.array[0]->buf, 6);
        }
    }

    ogs_ngap_free(&message);
    ogs_pkbuf_free(copy);
}

/* The job of TEST_QMC_FULL_JSON as the AMF must give it (mapping: TS 28.405 V19.4.0 clause 4.6.1.1 step 3 and
 * TS 38.413 V19.4.0 clause 9.3.1.224). */
static void qmc_check_full_job(abts_case *tc, const qmc_seen_t *seen)
{
    /* QoE reference "999-70-0000a1": MCC and MNC as the PLMN Identity of TS 38.413 clause 9.3.3.5, then the
     * three octets of the QMC ID. NON-STANDARD reading: no clause gives the coding of MCC+MNC in the six octets. */
    static const uint8_t reference[6] = { 0x99, 0xf9, 0x07, 0x00, 0x00, 0xa1 };
    /* Trace reference "999-70-0102ab" and recording session reference "0007": TS 38.413 V19.4.0 clause 9.3.1.224,
     * "NG-RAN Trace ID | M | OCTET STRING (SIZE(8)) | This IE is composed of the following: Trace Reference defined in
     * TS 32.422 [11] (leftmost 6 octets, with PLMN information encoded as in 9.3.3.5), and Trace Recording Session
     * Reference defined in TS 32.422 [11] (last 2 octets)." */
    static const uint8_t trace_id[8] = { 0x99, 0xf9, 0x07, 0x01, 0x02, 0xab, 0x00, 0x07 };

    ABTS_TRUE(tc, seen->present);
    ABTS_INT_EQUAL(tc, 1, seen->num_of_items);
    ABTS_INT_EQUAL(tc, 6, seen->qoe_reference_len);
    ABTS_TRUE(tc, seen->qoe_reference_len == 6 && memcmp(seen->qoe_reference, reference, 6) == 0);
    ABTS_INT_EQUAL(tc, NGAP_ServiceType_streaming, (int)seen->service_type);

    ABTS_INT_EQUAL(tc, NGAP_AreaScopeOfQMC_PR_tABased, seen->area_present);
    ABTS_INT_EQUAL(tc, 2, seen->num_of_tac);
    if (seen->num_of_tac == 2) {
        static const uint8_t tac1[3] = { 0, 0, 1 }, tac2[3] = { 0, 0, 2 };
        ABTS_TRUE(tc, memcmp(seen->tac[0], tac1, 3) == 0);
        ABTS_TRUE(tc, memcmp(seen->tac[1], tac2, 3) == 0);
    }

    /* 10.99.0.1 as a Transport Layer Address of 32 bits */
    ABTS_INT_EQUAL(tc, 4, seen->mce_address_len);
    if (seen->mce_address_len == 4) {
        static const uint8_t address[4] = { 10, 99, 0, 1 };
        ABTS_TRUE(tc, memcmp(seen->mce_address, address, 4) == 0);
    }

    ABTS_INT_EQUAL(tc, (int)sizeof(test_qmc_container), seen->container_len);
    ABTS_TRUE(tc, seen->container_len == (int)sizeof(test_qmc_container) &&
            memcmp(seen->container, test_qmc_container, sizeof(test_qmc_container)) == 0);

    ABTS_INT_EQUAL(tc, 2, seen->num_of_slice);
    if (seen->num_of_slice == 2) {
        static const uint8_t sd[3] = { 0, 0, 1 };
        ABTS_INT_EQUAL(tc, 1, seen->sst[0]);
        ABTS_INT_EQUAL(tc, 0, seen->sd_present[0]);
        ABTS_INT_EQUAL(tc, 2, seen->sst[1]);
        ABTS_INT_EQUAL(tc, 1, seen->sd_present[1]);
        ABTS_TRUE(tc, memcmp(seen->sd[1], sd, 3) == 0);
    }

    ABTS_INT_EQUAL(tc, 8, seen->trace_id_len);
    ABTS_TRUE(tc, seen->trace_id_len == 8 && memcmp(seen->trace_id, trace_id, 8) == 0);

    ABTS_TRUE(tc, seen->buffer_level);
    ABTS_TRUE(tc, seen->playout_delay);

    ABTS_TRUE(tc, seen->comm_service_type_present);
    ABTS_INT_EQUAL(tc, NGAP_MBSCommServiceType_broadcast, (int)seen->comm_service_type);
}

/* The steps of a UE through the gNB simulator, to the receipt of the INITIAL CONTEXT SETUP REQUEST of the
 * registration, which is looked at before the harness consumes it. Registration without a PDU session. */
static void ue_register(abts_case *tc, ogs_socknode_t *ngap, test_ue_t *test_ue, qmc_seen_t *seen)
{
    int rv;
    ogs_pkbuf_t *gmmbuf, *nasbuf, *sendbuf, *recvbuf;

    test_ue->nr_cgi.cell_id = 0x40001;
    test_ue->nas.registration.tsc = 0;
    test_ue->nas.registration.ksi = OGS_NAS_KSI_NO_KEY_IS_AVAILABLE;
    test_ue->nas.registration.follow_on_request = 1;
    test_ue->nas.registration.value = OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL;

    /* Send Registration request */
    gmmbuf = testgmm_build_registration_request(test_ue, NULL, false, false);
    ABTS_PTR_NOTNULL(tc, gmmbuf);
    test_ue->registration_request_param.gmm_capability = 1;
    test_ue->registration_request_param.s1_ue_network_capability = 1;
    test_ue->registration_request_param.requested_nssai = 1;
    test_ue->registration_request_param.last_visited_registered_tai = 1;
    test_ue->registration_request_param.ue_usage_setting = 1;
    nasbuf = testgmm_build_registration_request(test_ue, NULL, false, false);
    ABTS_PTR_NOTNULL(tc, nasbuf);
    sendbuf = testngap_build_initial_ue_message(test_ue, gmmbuf, NGAP_RRCEstablishmentCause_mo_Signalling, false, true);
    ABTS_PTR_NOTNULL(tc, sendbuf);
    rv = testgnb_ngap_send(ngap, sendbuf);
    ABTS_INT_EQUAL(tc, OGS_OK, rv);

    /* Receive Authentication request */
    recvbuf = testgnb_ngap_read(ngap);
    ABTS_PTR_NOTNULL(tc, recvbuf);
    testngap_recv(test_ue, recvbuf);

    /* Send Authentication response */
    gmmbuf = testgmm_build_authentication_response(test_ue);
    ABTS_PTR_NOTNULL(tc, gmmbuf);
    sendbuf = testngap_build_uplink_nas_transport(test_ue, gmmbuf);
    ABTS_PTR_NOTNULL(tc, sendbuf);
    rv = testgnb_ngap_send(ngap, sendbuf);
    ABTS_INT_EQUAL(tc, OGS_OK, rv);

    /* Receive Security mode command */
    recvbuf = testgnb_ngap_read(ngap);
    ABTS_PTR_NOTNULL(tc, recvbuf);
    testngap_recv(test_ue, recvbuf);

    /* Send Security mode complete */
    gmmbuf = testgmm_build_security_mode_complete(test_ue, nasbuf);
    ABTS_PTR_NOTNULL(tc, gmmbuf);
    sendbuf = testngap_build_uplink_nas_transport(test_ue, gmmbuf);
    ABTS_PTR_NOTNULL(tc, sendbuf);
    rv = testgnb_ngap_send(ngap, sendbuf);
    ABTS_INT_EQUAL(tc, OGS_OK, rv);

    /* Receive InitialContextSetupRequest + Registration accept */
    recvbuf = testgnb_ngap_read(ngap);
    ABTS_PTR_NOTNULL(tc, recvbuf);
    qmc_look(recvbuf, seen);
    testngap_recv(test_ue, recvbuf);
    ABTS_INT_EQUAL(tc, NGAP_ProcedureCode_id_InitialContextSetup, test_ue->ngap_procedure_code);

    /* Send UERadioCapabilityInfoIndication */
    sendbuf = testngap_build_ue_radio_capability_info_indication(test_ue);
    ABTS_PTR_NOTNULL(tc, sendbuf);
    rv = testgnb_ngap_send(ngap, sendbuf);
    ABTS_INT_EQUAL(tc, OGS_OK, rv);

    /* Send InitialContextSetupResponse */
    sendbuf = testngap_build_initial_context_setup_response(test_ue, false);
    ABTS_PTR_NOTNULL(tc, sendbuf);
    rv = testgnb_ngap_send(ngap, sendbuf);
    ABTS_INT_EQUAL(tc, OGS_OK, rv);

    /* Send Registration complete */
    gmmbuf = testgmm_build_registration_complete(test_ue);
    ABTS_PTR_NOTNULL(tc, gmmbuf);
    sendbuf = testngap_build_uplink_nas_transport(test_ue, gmmbuf);
    ABTS_PTR_NOTNULL(tc, sendbuf);
    rv = testgnb_ngap_send(ngap, sendbuf);
    ABTS_INT_EQUAL(tc, OGS_OK, rv);

    /* Receive Configuration update command */
    recvbuf = testgnb_ngap_read(ngap);
    ABTS_PTR_NOTNULL(tc, recvbuf);
    testngap_recv(test_ue, recvbuf);
}

static void ue_release(abts_case *tc, ogs_socknode_t *ngap, test_ue_t *test_ue)
{
    int rv;
    ogs_pkbuf_t *sendbuf, *recvbuf;

    /* Send UEContextReleaseRequest */
    sendbuf = testngap_build_ue_context_release_request(test_ue,
            NGAP_Cause_PR_radioNetwork, NGAP_CauseRadioNetwork_user_inactivity, true);
    ABTS_PTR_NOTNULL(tc, sendbuf);
    rv = testgnb_ngap_send(ngap, sendbuf);
    ABTS_INT_EQUAL(tc, OGS_OK, rv);

    /* Receive UEContextReleaseCommand */
    recvbuf = testgnb_ngap_read(ngap);
    ABTS_PTR_NOTNULL(tc, recvbuf);
    testngap_recv(test_ue, recvbuf);
    ABTS_INT_EQUAL(tc, NGAP_ProcedureCode_id_UEContextRelease, test_ue->ngap_procedure_code);

    /* Send UEContextReleaseComplete */
    sendbuf = testngap_build_ue_context_release_complete(test_ue);
    ABTS_PTR_NOTNULL(tc, sendbuf);
    rv = testgnb_ngap_send(ngap, sendbuf);
    ABTS_INT_EQUAL(tc, OGS_OK, rv);
}

/* Service request from CM-IDLE; with_session: the request names the PDU session of the UE (PSI 5), so that the AMF
 * builds the INITIAL CONTEXT SETUP REQUEST with the session in it. */
static void ue_service_request(abts_case *tc, ogs_socknode_t *ngap, test_ue_t *test_ue, test_sess_t *sess,
        qmc_seen_t *seen)
{
    int rv;
    ogs_pkbuf_t *gmmbuf, *nasbuf, *sendbuf, *recvbuf;

    if (sess) {
        test_ue->service_request_param.pdu_session_status = 1;
        test_ue->service_request_param.psimask.pdu_session_status = 1 << sess->psi;
    }
    nasbuf = testgmm_build_service_request(test_ue, OGS_NAS_SERVICE_TYPE_SIGNALLING, NULL, false, false);
    ABTS_PTR_NOTNULL(tc, nasbuf);
    test_ue->service_request_param.pdu_session_status = 0;
    gmmbuf = testgmm_build_service_request(test_ue, OGS_NAS_SERVICE_TYPE_SIGNALLING, nasbuf, true, false);
    ABTS_PTR_NOTNULL(tc, gmmbuf);
    sendbuf = testngap_build_initial_ue_message(test_ue, gmmbuf, NGAP_RRCEstablishmentCause_mo_Signalling, false, true);
    ABTS_PTR_NOTNULL(tc, sendbuf);
    rv = testgnb_ngap_send(ngap, sendbuf);
    ABTS_INT_EQUAL(tc, OGS_OK, rv);

    /* Receive InitialContextSetupRequest + Service accept */
    recvbuf = testgnb_ngap_read(ngap);
    ABTS_PTR_NOTNULL(tc, recvbuf);
    qmc_look(recvbuf, seen);
    testngap_recv(test_ue, recvbuf);
    ABTS_INT_EQUAL(tc, NGAP_ProcedureCode_id_InitialContextSetup, test_ue->ngap_procedure_code);

    /* Send InitialContextSetupResponse */
    sendbuf = testngap_build_initial_context_setup_response(test_ue, sess != NULL);
    ABTS_PTR_NOTNULL(tc, sendbuf);
    rv = testgnb_ngap_send(ngap, sendbuf);
    ABTS_INT_EQUAL(tc, OGS_OK, rv);
}

static void ue_deregister(abts_case *tc, ogs_socknode_t *ngap, test_ue_t *test_ue)
{
    int rv;
    ogs_pkbuf_t *gmmbuf, *sendbuf, *recvbuf;

    /* Send De-registration request */
    gmmbuf = testgmm_build_de_registration_request(test_ue, 1, true, false);
    ABTS_PTR_NOTNULL(tc, gmmbuf);
    sendbuf = testngap_build_initial_ue_message(test_ue, gmmbuf, NGAP_RRCEstablishmentCause_mo_Signalling, true, false);
    ABTS_PTR_NOTNULL(tc, sendbuf);
    rv = testgnb_ngap_send(ngap, sendbuf);
    ABTS_INT_EQUAL(tc, OGS_OK, rv);

    /* Receive UEContextReleaseCommand */
    recvbuf = testgnb_ngap_read(ngap);
    ABTS_PTR_NOTNULL(tc, recvbuf);
    testngap_recv(test_ue, recvbuf);
    ABTS_INT_EQUAL(tc, NGAP_ProcedureCode_id_UEContextRelease, test_ue->ngap_procedure_code);

    /* Send UEContextReleaseComplete */
    sendbuf = testngap_build_ue_context_release_complete(test_ue);
    ABTS_PTR_NOTNULL(tc, sendbuf);
    rv = testgnb_ngap_send(ngap, sendbuf);
    ABTS_INT_EQUAL(tc, OGS_OK, rv);
    ogs_msleep(300);
}

static ogs_socknode_t *gnb_connect(abts_case *tc, test_ue_t *test_ue)
{
    int rv;
    ogs_socknode_t *ngap;
    ogs_pkbuf_t *sendbuf, *recvbuf;

    ngap = testngap_client(1, AF_INET);
    ABTS_PTR_NOTNULL(tc, ngap);
    sendbuf = testngap_build_ng_setup_request(0x4000, 22);
    ABTS_PTR_NOTNULL(tc, sendbuf);
    rv = testgnb_ngap_send(ngap, sendbuf);
    ABTS_INT_EQUAL(tc, OGS_OK, rv);
    recvbuf = testgnb_ngap_read(ngap);
    ABTS_PTR_NOTNULL(tc, recvbuf);
    testngap_recv(test_ue, recvbuf);
    return ngap;
}

/* A job reaches the gNB in the INITIAL CONTEXT SETUP REQUEST of the registration, and again in the one of the
 * service request that brings the UE back from CM-IDLE (the UE of the job may have been configured by another
 * gNB or not at all in between: the AMF gives what the subscription has). */
static void test6_func(abts_case *tc, void *data)
{
    test_ue_t *test_ue = add_test_ue("0000203195");
    ogs_socknode_t *ngap;
    qmc_seen_t seen;
    char json[2048];

    ogs_snprintf(json, sizeof(json), TEST_QMC_FULL_JSON, test_ue->imsi);
    ngap = gnb_connect(tc, test_ue);
    ABTS_INT_EQUAL(tc, OGS_OK, test_db_insert_ue(test_ue, new_subscriber(test_ue, json)));

    ue_register(tc, ngap, test_ue, &seen);
    qmc_check_full_job(tc, &seen);

    ue_release(tc, ngap, test_ue);
    ue_service_request(tc, ngap, test_ue, NULL, &seen);
    qmc_check_full_job(tc, &seen);

    ue_release(tc, ngap, test_ue);
    ue_deregister(tc, ngap, test_ue);
    ABTS_INT_EQUAL(tc, OGS_OK, test_db_remove_ue(test_ue));
    testgnb_ngap_close(ngap);
    test_ue_remove(test_ue);
}

/* The same for the INITIAL CONTEXT SETUP REQUEST that carries the PDU sessions of the UE. */
static void test7_func(abts_case *tc, void *data)
{
    test_ue_t *test_ue = add_test_ue("0000203196");
    ogs_socknode_t *ngap;
    ogs_pkbuf_t *gsmbuf, *gmmbuf, *sendbuf, *recvbuf;
    test_sess_t *sess;
    qmc_seen_t seen;
    char json[2048];
    int rv;

    ogs_snprintf(json, sizeof(json), TEST_QMC_FULL_JSON, test_ue->imsi);
    ngap = gnb_connect(tc, test_ue);
    ABTS_INT_EQUAL(tc, OGS_OK, test_db_insert_ue(test_ue, new_subscriber(test_ue, json)));

    ue_register(tc, ngap, test_ue, &seen);
    qmc_check_full_job(tc, &seen);

    /* PDU session establishment */
    sess = test_sess_add_by_dnn_and_psi(test_ue, "internet", 5);
    ogs_assert(sess);
    sess->ul_nas_transport_param.request_type = OGS_NAS_5GS_REQUEST_TYPE_INITIAL;
    sess->ul_nas_transport_param.dnn = 1;
    sess->ul_nas_transport_param.s_nssai = 0;
    sess->pdu_session_establishment_param.ssc_mode = 1;
    sess->pdu_session_establishment_param.epco = 1;
    gsmbuf = testgsm_build_pdu_session_establishment_request(sess);
    ABTS_PTR_NOTNULL(tc, gsmbuf);
    gmmbuf = testgmm_build_ul_nas_transport(sess, OGS_NAS_PAYLOAD_CONTAINER_N1_SM_INFORMATION, gsmbuf);
    ABTS_PTR_NOTNULL(tc, gmmbuf);
    sendbuf = testngap_build_uplink_nas_transport(test_ue, gmmbuf);
    ABTS_PTR_NOTNULL(tc, sendbuf);
    rv = testgnb_ngap_send(ngap, sendbuf);
    ABTS_INT_EQUAL(tc, OGS_OK, rv);

    recvbuf = testgnb_ngap_read(ngap);
    ABTS_PTR_NOTNULL(tc, recvbuf);
    testngap_recv(test_ue, recvbuf);
    ABTS_INT_EQUAL(tc, NGAP_ProcedureCode_id_PDUSessionResourceSetup, test_ue->ngap_procedure_code);

    sendbuf = testngap_sess_build_pdu_session_resource_setup_response(sess);
    ABTS_PTR_NOTNULL(tc, sendbuf);
    rv = testgnb_ngap_send(ngap, sendbuf);
    ABTS_INT_EQUAL(tc, OGS_OK, rv);
    ogs_msleep(100);

    ue_release(tc, ngap, test_ue);
    ue_service_request(tc, ngap, test_ue, sess, &seen);
    ABTS_INT_EQUAL(tc, 0x2000, test_ue->pdu_session_status);
    qmc_check_full_job(tc, &seen);
    ogs_msleep(100);

    ue_release(tc, ngap, test_ue);
    ue_deregister(tc, ngap, test_ue);
    ABTS_INT_EQUAL(tc, OGS_OK, test_db_remove_ue(test_ue));
    testgnb_ngap_close(ngap);
    test_ue_remove(test_ue);
}

/* A subscriber without a job: no QMC Configuration Information, in the registration or in the service request. */
static void test8_func(abts_case *tc, void *data)
{
    test_ue_t *test_ue = add_test_ue("0000203197");
    ogs_socknode_t *ngap;
    qmc_seen_t seen;

    ngap = gnb_connect(tc, test_ue);
    ABTS_INT_EQUAL(tc, OGS_OK, test_db_insert_ue(test_ue, new_subscriber(test_ue, NULL)));

    ue_register(tc, ngap, test_ue, &seen);
    ABTS_TRUE(tc, !seen.present);

    ue_release(tc, ngap, test_ue);
    ue_service_request(tc, ngap, test_ue, NULL, &seen);
    ABTS_TRUE(tc, !seen.present);

    ue_release(tc, ngap, test_ue);
    ue_deregister(tc, ngap, test_ue);
    ABTS_INT_EQUAL(tc, OGS_OK, test_db_remove_ue(test_ue));
    testgnb_ngap_close(ngap);
    test_ue_remove(test_ue);
}

/* A job that cannot be given: TS 38.413 V19.4.0 clause 9.3.1.224 has "Measurement Collection Entity IP Address | M"
 * and "Service Type | M" while TS 29.571 V19.8.0 table 5.6.4.7-1 has qoeCollectionEntityAddress and serviceType
 * as O. The AMF gives no job (and logs an error) and the registration of the UE completes. */
static void test9_func(abts_case *tc, void *data)
{
    test_ue_t *test_ue = add_test_ue("0000203198");
    ogs_socknode_t *ngap;
    qmc_seen_t seen;

    ngap = gnb_connect(tc, test_ue);
    ABTS_INT_EQUAL(tc, OGS_OK, test_db_insert_ue(test_ue, new_subscriber(test_ue,
                    "{\"qoeReference\":\"999-70-0000a2\",\"serviceType\":\"DASH\"}")));

    ue_register(tc, ngap, test_ue, &seen);
    ABTS_TRUE(tc, !seen.present);
    ue_release(tc, ngap, test_ue);
    ue_deregister(tc, ngap, test_ue);
    ABTS_INT_EQUAL(tc, OGS_OK, test_db_remove_ue(test_ue));
    testgnb_ngap_close(ngap);
    test_ue_remove(test_ue);

    test_ue = add_test_ue("0000203199");
    ngap = gnb_connect(tc, test_ue);
    ABTS_INT_EQUAL(tc, OGS_OK, test_db_insert_ue(test_ue, new_subscriber(test_ue,
                    "{\"qoeReference\":\"999-70-0000a3\",\"qoeCollectionEntityAddress\":{\"ipv4Addr\":\"10.99.0.1\"}}")));

    ue_register(tc, ngap, test_ue, &seen);
    ABTS_TRUE(tc, !seen.present);
    ue_release(tc, ngap, test_ue);
    ue_deregister(tc, ngap, test_ue);
    ABTS_INT_EQUAL(tc, OGS_OK, test_db_remove_ue(test_ue));
    testgnb_ngap_close(ngap);
    test_ue_remove(test_ue);
}

/*
 * A job that changes while the UE is registered.
 *
 * TS 23.502 V19.9.0 clause 4.5.1: "Whenever the user profile is changed for a user in the UDM/UDR and the changes affect
 * the user profile in the AMF, the UDM shall notify these changes to the affected AMF by the means of invoking
 * Nudm_SDM_Notification service operation." TS 28.405 V19.4.0 clause 4.6.1.1 step 3 has the AMF forward the job to the
 * gNB "in message UE Context Modification Request"; TS 38.413 V19.4.0 clause 8.3.4.2: "If the QMC Deactivation IE is
 * included in the UE CONTEXT MODIFICATION REQUEST message, the NG-RAN node shall, if supported, deactivate the QMC
 * configurations therein."
 *
 * The UDM of this tree does not send the notification (nothing here changes a subscriber's data in the database and tells
 * the UDM), so the tests send it to the AMF the way the UDM does: HTTP/2 POST to the callback of the AMF
 * (TS 29.503 V19.7.0 clause 5.2.2.5.2).
 */
#define TEST_AMF_CALLBACK_URL "http://127.0.0.5:7777/namf-callback/v1/imsi-%s/sdmsubscription-notify"

/* A second job, with another reference: "999-70-0000b2", the same collection entity, no area scope. */
#define TEST_QMC_SECOND_JSON \
    "{\"qoeReference\":\"999-70-0000b2\",\"serviceType\":\"DASH\"," \
    "\"qoeCollectionEntityAddress\":{\"ipv4Addr\":\"10.99.0.2\"}," \
    "\"mbsCommunicationServiceType\":\"MULTICAST\"}"

/* Sends one ChangeItem of the AM data of the UE to the AMF; the status of the answer. */
static long notify_am_data(test_ue_t *test_ue, const char *op, const char *path, const char *new_value_json)
{
    char url[256], body[4096];

    ogs_snprintf(url, sizeof(url), TEST_AMF_CALLBACK_URL, test_ue->imsi);
    ogs_snprintf(body, sizeof(body),
            "{\"notifyItems\":[{\"resourceId\":\"imsi-%s/am-data\",\"changes\":[{\"op\":\"%s\",\"path\":\"%s\"%s%s}]}]}",
            test_ue->imsi, op, path, new_value_json ? ",\"newValue\":" : "", new_value_json ? new_value_json : "");
    return http_post_json(url, body);
}

/* The next message of the AMF is a UE CONTEXT MODIFICATION REQUEST: what its QMC IEs hold. */
static void expect_modification(abts_case *tc, ogs_socknode_t *ngap, bool configured, const uint8_t *configured_reference,
        bool deactivated, const uint8_t *deactivated_reference)
{
    ogs_pkbuf_t *recvbuf = testgnb_ngap_read(ngap);
    qmc_seen_t seen;
    uint8_t old[6] = { 0 };
    int num_deactivated = 0;

    ABTS_PTR_NOTNULL(tc, recvbuf);
    if (!recvbuf)
        return;
    qmc_look_modification(recvbuf, &seen, old, &num_deactivated);
    ogs_pkbuf_free(recvbuf);

    if ((configured ? 1 : 0) != (seen.present ? 1 : 0) || (deactivated ? 1 : 0) != num_deactivated)
        fprintf(stderr, "expected modification: configure %d deactivate %d; the message had configure %d, %d deactivations\n",
                configured, deactivated, seen.present, num_deactivated);
    ABTS_INT_EQUAL(tc, configured ? 1 : 0, seen.present ? 1 : 0);
    if (configured && seen.present) {
        ABTS_INT_EQUAL(tc, 6, seen.qoe_reference_len);
        ABTS_TRUE(tc, seen.qoe_reference_len == 6 && memcmp(seen.qoe_reference, configured_reference, 6) == 0);
    }
    ABTS_INT_EQUAL(tc, deactivated ? 1 : 0, num_deactivated);
    if (deactivated && num_deactivated == 1)
        ABTS_TRUE(tc, memcmp(old, deactivated_reference, 6) == 0);
}

/* After a notification that must give nothing to the gNB, the next message is the answer to a release request. */
static void expect_nothing_before_release(abts_case *tc, ogs_socknode_t *ngap, test_ue_t *test_ue)
{
    ue_release(tc, ngap, test_ue);
}

/* A connected UE: the job is replaced (the old one deactivated, the new one given, in one message), removed (only
 * deactivated), added again (only given); the same job again, a change below the attribute, a value that is not a job
 * and a change of other data give nothing. */
static void test10_func(abts_case *tc, void *data)
{
    /* "999-70-0000a1" and "999-70-0000b2" as the AMF codes them (see qmc_check_full_job) */
    static const uint8_t first[6] = { 0x99, 0xf9, 0x07, 0x00, 0x00, 0xa1 };
    static const uint8_t second[6] = { 0x99, 0xf9, 0x07, 0x00, 0x00, 0xb2 };
    test_ue_t *test_ue = add_test_ue("0000203200");
    ogs_socknode_t *ngap;
    qmc_seen_t seen;
    char json[2048];

    ogs_snprintf(json, sizeof(json), TEST_QMC_FULL_JSON, test_ue->imsi);
    ngap = gnb_connect(tc, test_ue);
    ABTS_INT_EQUAL(tc, OGS_OK, test_db_insert_ue(test_ue, new_subscriber(test_ue, json)));
    ue_register(tc, ngap, test_ue, &seen);
    qmc_check_full_job(tc, &seen);

    /* replaced: deactivation of the first and the second in one message */
    ABTS_INT_EQUAL(tc, 204, (int)notify_am_data(test_ue, "REPLACE", "/qmcConfigInfo", TEST_QMC_SECOND_JSON));
    expect_modification(tc, ngap, true, second, true, first);

    /* removed: only the deactivation of the second */
    ABTS_INT_EQUAL(tc, 204, (int)notify_am_data(test_ue, "REMOVE", "/qmcConfigInfo", NULL));
    expect_modification(tc, ngap, false, NULL, true, second);

    /* removed again: nothing to deactivate */
    ABTS_INT_EQUAL(tc, 204, (int)notify_am_data(test_ue, "REMOVE", "/qmcConfigInfo", NULL));

    /* added: only given */
    ABTS_INT_EQUAL(tc, 204, (int)notify_am_data(test_ue, "ADD", "/qmcConfigInfo", TEST_QMC_SECOND_JSON));
    expect_modification(tc, ngap, true, second, false, NULL);

    /* the same job again is no change; a change below the attribute is not applied; the whole data replaced by data that
     * has the same job is no change */
    ABTS_INT_EQUAL(tc, 204, (int)notify_am_data(test_ue, "REPLACE", "/qmcConfigInfo", TEST_QMC_SECOND_JSON));
    ABTS_INT_EQUAL(tc, 204, (int)notify_am_data(test_ue, "REPLACE", "/qmcConfigInfo/serviceType", "\"MTSI\""));
    ABTS_INT_EQUAL(tc, 204, (int)notify_am_data(test_ue, "REPLACE", "", "{\"qmcConfigInfo\":" TEST_QMC_SECOND_JSON "}"));
    /* (a replacement of the whole data makes the AMF send the UE-AMBR to the gNB, as before the QMC job: a UE CONTEXT
     * MODIFICATION REQUEST with no QMC IE) */
    expect_modification(tc, ngap, false, NULL, false, NULL);

    /* a value that is not a job: the AMF refuses the notification and keeps the job */
    ABTS_INT_EQUAL(tc, 400, (int)notify_am_data(test_ue, "REPLACE", "/qmcConfigInfo", "{\"serviceType\":\"DASH\"}"));

    /* the whole data replaced by data without the job: the job is removed, only deactivated. The AMF takes data
     * without subscribedUeAmbr as the end of the limit and tells the gNB first (a UE CONTEXT MODIFICATION REQUEST with
     * no QMC IE: this is how the AMF handled a replacement of the data before the QMC job), the deactivation follows. */
    ABTS_INT_EQUAL(tc, 204, (int)notify_am_data(test_ue, "REPLACE", "", "{\"gpsis\":[\"msisdn-1234\"]}"));
    expect_modification(tc, ngap, false, NULL, false, NULL);
    expect_modification(tc, ngap, false, NULL, true, second);

    /* none of the above left a message behind: the next one is the answer to the release request */
    expect_nothing_before_release(tc, ngap, test_ue);

    ue_deregister(tc, ngap, test_ue);
    ABTS_INT_EQUAL(tc, OGS_OK, test_db_remove_ue(test_ue));
    testgnb_ngap_close(ngap);
    test_ue_remove(test_ue);
}

/* A UE in CM-IDLE: nothing is sent; the job that it has when it connects is the one of the last notification. */
static void test11_func(abts_case *tc, void *data)
{
    test_ue_t *test_ue = add_test_ue("0000203201");
    ogs_socknode_t *ngap;
    qmc_seen_t seen;
    char json[2048];

    ogs_snprintf(json, sizeof(json), TEST_QMC_FULL_JSON, test_ue->imsi);
    ngap = gnb_connect(tc, test_ue);
    ABTS_INT_EQUAL(tc, OGS_OK, test_db_insert_ue(test_ue, new_subscriber(test_ue, json)));
    ue_register(tc, ngap, test_ue, &seen);
    qmc_check_full_job(tc, &seen);
    ue_release(tc, ngap, test_ue);

    ABTS_INT_EQUAL(tc, 204, (int)notify_am_data(test_ue, "REPLACE", "/qmcConfigInfo", TEST_QMC_SECOND_JSON));
    ue_service_request(tc, ngap, test_ue, NULL, &seen);
    ABTS_TRUE(tc, seen.present);
    ABTS_INT_EQUAL(tc, 6, seen.qoe_reference_len);
    ABTS_INT_EQUAL(tc, 0xb2, seen.qoe_reference[5]);
    ABTS_TRUE(tc, seen.comm_service_type_present);
    ABTS_INT_EQUAL(tc, NGAP_MBSCommServiceType_multicast, (int)seen.comm_service_type);
    ue_release(tc, ngap, test_ue);

    ABTS_INT_EQUAL(tc, 204, (int)notify_am_data(test_ue, "REMOVE", "/qmcConfigInfo", NULL));
    ue_service_request(tc, ngap, test_ue, NULL, &seen);
    ABTS_TRUE(tc, !seen.present);
    ue_release(tc, ngap, test_ue);

    ue_deregister(tc, ngap, test_ue);
    ABTS_INT_EQUAL(tc, OGS_OK, test_db_remove_ue(test_ue));
    testgnb_ngap_close(ngap);
    test_ue_remove(test_ue);
}

abts_suite *test_qmc(abts_suite *suite)
{
    suite = ADD_SUITE(suite)

    abts_run_test(suite, test1_func, NULL);
    abts_run_test(suite, test2_func, NULL);
    abts_run_test(suite, test3_func, NULL);
    abts_run_test(suite, test4_func, NULL);
    abts_run_test(suite, test5_func, NULL);
    abts_run_test(suite, test6_func, NULL);
    abts_run_test(suite, test7_func, NULL);
    abts_run_test(suite, test8_func, NULL);
    abts_run_test(suite, test9_func, NULL);
    abts_run_test(suite, test10_func, NULL);
    abts_run_test(suite, test11_func, NULL);

    return suite;
}
