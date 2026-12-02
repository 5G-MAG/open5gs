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
    ogs_pkbuf_t *body;
    char *text = NULL;

    body = ogs_pkbuf_alloc(NULL, OGS_HUGE_LEN);
    ogs_assert(body);

    curl = curl_easy_init();
    ogs_assert(curl);
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_HTTP_VERSION, (long)CURL_HTTP_VERSION_2_PRIOR_KNOWLEDGE);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_collect);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, body);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);
    *status = 0;
    if (curl_easy_perform(curl) == CURLE_OK) {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, status);
        text = ogs_strndup((char *)body->data, body->len);
    }
    curl_easy_cleanup(curl);
    ogs_pkbuf_free(body);
    return text;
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

abts_suite *test_qmc(abts_suite *suite)
{
    suite = ADD_SUITE(suite)

    abts_run_test(suite, test1_func, NULL);
    abts_run_test(suite, test2_func, NULL);
    abts_run_test(suite, test3_func, NULL);
    abts_run_test(suite, test4_func, NULL);
    abts_run_test(suite, test5_func, NULL);

    return suite;
}
