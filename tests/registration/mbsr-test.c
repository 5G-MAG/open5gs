/*
 * Copyright (C) 2019-2025 by Sukchan Lee <acetcom@gmail.com>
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

/* The address of the UDR in configs/sample.yaml */
#define UDR_URL "http://127.0.0.20:7777"

static size_t collect(void *ptr, size_t size, size_t nmemb, void *userdata)
{
    ogs_pkbuf_t *body = userdata;

    if (ogs_pkbuf_tailroom(body) < (int)(size * nmemb))
        return 0;
    ogs_pkbuf_put_data(body, ptr, size * nmemb);
    return size * nmemb;
}

/* The mbsrOperationAllowed that the UDR gives for a subscriber whose document has \p json, or NULL */
static cJSON *udr_mbsr_operation_allowed(abts_case *tc, const char *json, const char *query)
{
    ogs_nas_5gs_mobile_identity_suci_t suci;
    test_ue_t *test_ue = NULL;
    bson_t *doc = NULL, *sub = NULL;
    bson_error_t error;
    CURL *curl = NULL;
    struct curl_slist *headers = NULL;
    ogs_pkbuf_t *body = ogs_pkbuf_alloc(NULL, OGS_HUGE_LEN);
    char *text = NULL, *authorization = NULL, url[256];
    long status = 0;
    cJSON *am_data = NULL, *mbsr = NULL;

    ogs_assert(body);
    memset(&suci, 0, sizeof(suci));
    suci.h.supi_format = OGS_NAS_5GS_SUPI_FORMAT_IMSI;
    suci.h.type = OGS_NAS_5GS_MOBILE_IDENTITY_SUCI;
    suci.routing_indicator2 = suci.routing_indicator3 = suci.routing_indicator4 = 0xf;
    suci.protection_scheme_id = OGS_PROTECTION_SCHEME_NULL;
    test_ue = test_ue_add_by_suci(&suci, "0000203290");
    ogs_assert(test_ue);
    test_ue->k_string = "465b5ce8b199b49faa5f0a2ee238a6bc";
    test_ue->opc_string = "e8ed289deba952e4283b54e88e6183ca";

    doc = test_db_new_simple(test_ue);
    ogs_assert(doc);
    if (json) {
        sub = bson_new_from_json((const uint8_t *)json, -1, &error);
        ogs_assert(sub);
        ogs_assert(BSON_APPEND_DOCUMENT(doc, "mbsr_operation_allowed", sub));
        bson_destroy(sub);
    }
    ABTS_INT_EQUAL(tc, OGS_OK, test_db_insert_ue(test_ue, doc));

    ogs_snprintf(url, sizeof(url), UDR_URL "/nudr-dr/v1/subscription-data/imsi-%s/99970/provisioned-data/am-data%s",
            test_ue->imsi, query);
    curl = curl_easy_init();
    ogs_assert(curl);
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_HTTP_VERSION, (long)CURL_HTTP_VERSION_2_PRIOR_KNOWLEDGE);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, collect);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, body);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);
    authorization = test_oauth2_header(url);
    if (authorization) {
        headers = curl_slist_append(headers, authorization);
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        ogs_free(authorization);
    }
    ABTS_INT_EQUAL(tc, CURLE_OK, curl_easy_perform(curl));
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_cleanup(curl);
    curl_slist_free_all(headers);
    ABTS_INT_EQUAL(tc, 200, (int)status);

    text = ogs_strndup((char *)body->data, body->len);
    ogs_pkbuf_free(body);
    am_data = cJSON_Parse(text);
    ogs_free(text);
    ABTS_PTR_NOTNULL(tc, am_data);
    if (!query[0])
        ABTS_PTR_NOTNULL(tc, cJSON_GetObjectItem(am_data, "subscribedUeAmbr"));
    mbsr = cJSON_DetachItemFromObject(am_data, "mbsrOperationAllowed");
    cJSON_Delete(am_data);

    ABTS_INT_EQUAL(tc, OGS_OK, test_db_remove_ue(test_ue));
    test_ue_remove(test_ue);

    return mbsr;
}

/* TS 29.503 V19.7.0 table 6.1.6.2.4-1: "mbsrOperationAllowed" of the Access and Mobility Subscription Data */
static void test1_func(abts_case *tc, void *data)
{
    static const char json[] = "{\"mbsrOperationAllowedInd\":true,"
        "\"mbsrLocationInfo\":{\"mbsrLocation\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}]}}";
    cJSON *mbsr = udr_mbsr_operation_allowed(tc, json, ""), *expected = cJSON_Parse(json);

    ABTS_TRUE(tc, cJSON_Compare(expected, mbsr, true));
    cJSON_Delete(mbsr);
    mbsr = udr_mbsr_operation_allowed(tc, json, "?fields=mbsrOperationAllowed");
    ABTS_TRUE(tc, cJSON_Compare(expected, mbsr, true));
    cJSON_Delete(mbsr);
    cJSON_Delete(expected);

    mbsr = udr_mbsr_operation_allowed(tc, json, "?fields=nssai");
    ABTS_PTR_EQUAL(tc, NULL, mbsr);
}

/* Without it, or with one that cannot be read, the rest of the data is given all the same */
static void test2_func(abts_case *tc, void *data)
{
    ABTS_PTR_EQUAL(tc, NULL, udr_mbsr_operation_allowed(tc, NULL, ""));
    ABTS_PTR_EQUAL(tc, NULL, udr_mbsr_operation_allowed(tc, "{\"mbsrOperationAllowedInd\":7}", ""));
}

abts_suite *test_mbsr(abts_suite *suite)
{
    suite = ADD_SUITE(suite)

    abts_run_test(suite, test1_func, NULL);
    abts_run_test(suite, test2_func, NULL);

    return suite;
}
