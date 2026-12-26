/*
 * 5G-MAG Reference Tools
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


/* The MBS data of the Nudr_DataRepository service (TS 29.505 and TS 29.519), with a database in memory */
#include "sbi-path.h"
#include "udr-sm.h"

#include "sbi-peer.h"

#define CONFIG \
    "logger:\n" \
    "  level: fatal\n" \
    "global:\n" \
    "  max:\n" \
    "    ue: 64\n" \
    "udr:\n" \
    "  sbi:\n" \
    "    server:\n" \
    "      - address: 127.0.0.20\n" \
    "        port: 7777\n" \
    "    client:\n" \
    "      nrf:\n" \
    "        - uri: http://127.0.0.10:7777\n"

#define UE "nudr-dr/v1/subscription-data/imsi-001010000000001"
#define UE2 "nudr-dr/v1/subscription-data/msisdn-34600000002"
#define GROUPS "nudr-dr/v1/subscription-data/group-data/mbs-group-membership"
#define GROUP_A "extgroupid-a@example.com"
#define GROUP_B "extgroupid-b@example.com"
#define PLMN "\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}"
#define TMGI(__id) "{\"tmgi\":{\"mbsServiceId\":\"" __id "\"," PLMN "}}"
#define SSM "{\"ssm\":{\"sourceIpAddr\":{\"ipv4Addr\":\"10.0.0.1\"},\"destIpAddr\":{\"ipv4Addr\":\"232.1.1.1\"}}}"
#define INTERNAL_A "00000001-001-01-0a"
#define INTERNAL_B "00000001-001-01-0b"
#define PATCH_TYPE "application/json-patch+json"

/* === The database: a map of collections, with the queries and the updates that the UDR uses === */

static cJSON *database;
static bool database_down;

static bool same_or_in(const cJSON *value, const cJSON *condition)
{
    const cJSON *in = cJSON_GetObjectItemCaseSensitive(condition, "$in"), *item = NULL;

    if (cJSON_IsArray(value)) {
        cJSON_ArrayForEach(item, value)
            if (same_or_in(item, condition))
                return true;
        return false;
    }
    if (!in)
        return value && cJSON_Compare(value, condition, 1);
    cJSON_ArrayForEach(item, in)
        if (value && cJSON_Compare(value, item, 1))
            return true;
    return false;
}

static cJSON *next_match(const char *collection, const cJSON *query, const cJSON *previous)
{
    cJSON *document = previous ? previous->next : NULL;
    const cJSON *condition = NULL;

    if (!previous && cJSON_GetObjectItemCaseSensitive(database, collection))
        document = cJSON_GetObjectItemCaseSensitive(database, collection)->child;
    for (; document; document = document->next) {
        bool match = true;

        cJSON_ArrayForEach(condition, query)
            match = match && same_or_in(at(document, condition->string), condition);
        if (match)
            return document;
    }
    return NULL;
}

char *__wrap_ogs_dbi_document_find(const char *collection, const char *query_text);
char *__wrap_ogs_dbi_document_find(const char *collection, const char *query_text)
{
    cJSON *query = cJSON_Parse(query_text), *result = cJSON_CreateArray(), *document = NULL;
    char *text, *copy;

    ogs_assert(cJSON_IsObject(query));
    while ((document = next_match(collection, query, document)))
        cJSON_AddItemToArray(result, cJSON_Duplicate(document, 1));
    text = cJSON_PrintUnformatted(result);
    copy = database_down ? NULL : ogs_strdup(text);
    cJSON_free(text);
    cJSON_Delete(query);
    cJSON_Delete(result);
    return copy;
}

ogs_dbi_result_e __wrap_ogs_dbi_document_insert(const char *collection, const char *text);
ogs_dbi_result_e __wrap_ogs_dbi_document_insert(const char *collection, const char *text)
{
    cJSON *document = cJSON_Parse(text), *query = cJSON_CreateObject();
    bool exists;

    ogs_assert(document);
    cJSON_AddItemToObject(query, "_id", cJSON_Duplicate(at(document, "_id"), 1));
    exists = next_match(collection, query, NULL) != NULL;
    cJSON_Delete(query);
    if (exists || database_down) {
        cJSON_Delete(document);
        return database_down ? OGS_DBI_FAILED : OGS_DBI_EXISTS;
    }
    if (!at(database, collection))
        cJSON_AddArrayToObject(database, collection);
    cJSON_AddItemToArray(at(database, collection), document);
    return OGS_DBI_DONE;
}

ogs_dbi_result_e __wrap_ogs_dbi_document_update(const char *collection, const char *query_text, const char *text);
ogs_dbi_result_e __wrap_ogs_dbi_document_update(const char *collection, const char *query_text, const char *text)
{
    cJSON *query = cJSON_Parse(query_text), *update = cJSON_Parse(text), *document;
    const cJSON *member = NULL;

    ogs_assert(query && at(update, "$set"));
    document = next_match(collection, query, NULL);
    if (document && !database_down)
        cJSON_ArrayForEach(member, at(update, "$set"))
            ogs_sbi_json_set(document, member->string, cJSON_Duplicate(member, 1));
    cJSON_Delete(query);
    cJSON_Delete(update);
    return database_down ? OGS_DBI_FAILED : document ? OGS_DBI_DONE : OGS_DBI_NOT_FOUND;
}

ogs_dbi_result_e __wrap_ogs_dbi_document_delete(const char *collection, const char *query_text);
ogs_dbi_result_e __wrap_ogs_dbi_document_delete(const char *collection, const char *query_text)
{
    cJSON *query = cJSON_Parse(query_text), *document = next_match(collection, query, NULL);

    cJSON_Delete(query);
    if (database_down || !document)
        return database_down ? OGS_DBI_FAILED : OGS_DBI_NOT_FOUND;
    cJSON_Delete(cJSON_DetachItemViaPointer(at(database, collection), document));
    return OGS_DBI_DONE;
}

static void database_set(const char *text)
{
    cJSON_Delete(database);
    database = cJSON_Parse(text);
    ogs_assert(database);
}

/* === Requests === */

static void check_error(int status, const char *cause)
{
    CHECK(answer.status == status);
    CHECK(is_text(answer.body, "cause", cause));
}

static void patch(const char *path, const char *query, const char *body)
{
    request_with_query("PATCH", path, query, PATCH_TYPE, body);
}

static const char *subscribers =
    "{\"subscribers\":["
    "{\"imsi\":\"001010000000001\",\"msisdn\":[\"34600000001\"],\"external_id\":\"one@example.com\",\"mbs_allowed\":true,"
        "\"mbs_allowed_session_id\":[{\"mbs_service_id\":\"000001\",\"mcc\":\"001\",\"mnc\":\"01\"},7," SSM ",{\"mbs_service_id\":\"1\"}]},"
    "{\"imsi\":\"001010000000002\",\"msisdn\":[\"34600000002\"],\"mbs_allowed\":false,"
        "\"mbs_allowed_session_id\":[{\"mbs_service_id\":\"000001\",\"mcc\":\"001\",\"mnc\":\"01\"}]},"
    "{\"imsi\":\"001010000000003\"}]}";

static void test_subscription_data(void)
{
    database_set(subscribers);
    request("GET", UE "/5mbs-data", NULL);
    CHECK(answer.status == 200);
    CHECK(is_json(answer.body, "", "{\"mbsAllowed\":true,\"mbsSessionIdList\":[" TMGI("000001") "," SSM "]}"));
    /* the sessions are given only if the UE may use the service */
    request("GET", UE2 "/5mbs-data", NULL);
    CHECK(answer.status == 200 && is_json(answer.body, "", "{\"mbsAllowed\":false}"));
    request("GET", "nudr-dr/v1/subscription-data/imsi-001010000000003/5mbs-data", NULL);
    CHECK(answer.status == 200 && is_json(answer.body, "", "{\"mbsAllowed\":false}"));
    request("GET", "nudr-dr/v1/subscription-data/imsi-001010000000009/5mbs-data", NULL);
    check_error(404, "USER_NOT_FOUND");
    request("PUT", UE "/5mbs-data", "{}");
    CHECK(answer.status == 405);
    database_down = true;
    request("GET", UE "/5mbs-data", NULL);
    check_error(500, "SYSTEM_FAILURE");
    database_down = false;
}

/* The other data of the subscriber, that is not read as a document */
int __wrap_ogs_dbi_subscription_data(char *supi, ogs_subscription_data_t *subscription_data);
int __wrap_ogs_dbi_subscription_data(char *supi, ogs_subscription_data_t *subscription_data)
{
    subscription_data->ambr.uplink = subscription_data->ambr.downlink = 1000000;
    return OGS_OK;
}

static void test_data_set(void)
{
    database_set(subscribers);
    request_with_query("GET", UE "/00101/provisioned-data", "dataset-names=MBS", NULL, NULL);
    CHECK(answer.status == 200 && is_json(answer.body, "", "{\"mbsSubscriptionData\":{\"mbsAllowed\":true,\"mbsSessionIdList\":["
            TMGI("000001") "," SSM "]}}"));
    database_down = true;
    request_with_query("GET", UE "/00101/provisioned-data", "dataset-names=MBS", NULL, NULL);
    CHECK(answer.status == 200 && !at(answer.body, "mbsSubscriptionData"));
    database_down = false;
}

/* There is no limit in the number of MBS sessions of a subscriber */
static void test_many_sessions(void)
{
    char *text = ogs_strdup("{\"subscribers\":[{\"imsi\":\"001010000000001\",\"mbs_allowed\":true,\"mbs_allowed_session_id\":[");
    int i;

    for (i = 0; i < 100; i++)
        text = ogs_mstrcatf(text, "%s{\"mbs_service_id\":\"%06X\",\"mcc\":\"001\",\"mnc\":\"01\"}", i ? "," : "", i);
    text = ogs_mstrcatf(text, "]}]}");
    database_set(text);
    ogs_free(text);
    request("GET", UE "/5mbs-data", NULL);
    CHECK(cJSON_GetArraySize(at(answer.body, "mbsSessionIdList")) == 100);
    CHECK(is_text(answer.body, "mbsSessionIdList.99.tmgi.mbsServiceId", "000063"));
}

static void test_provisioned_parameters_of_a_ue(void)
{
    database_set(subscribers);
    request("GET", UE "/pp-data", NULL);
    CHECK(answer.status == 200 && is_json(answer.body, "", "{}"));
    patch(UE "/pp-data", NULL, "[{\"op\":\"add\",\"path\":\"/5mbsAuthorizationInfo\",\"value\":{\"5mbsSessionIds\":[" TMGI("000002") ","
            TMGI("000001") "]}},{\"op\":\"add\",\"path\":\"/mbsAssistanceInfo\",\"value\":{\"mbsSessionId\":" TMGI("000002") "}}]");
    CHECK(answer.status == 204 && !answer.body);
    request("GET", UE "/pp-data", NULL);
    CHECK(is_text(answer.body, "5mbsAuthorizationInfo.5mbsSessionIds.0.tmgi.mbsServiceId", "000002"));
    request("GET", UE "/5mbs-data", NULL);
    CHECK(is_json(answer.body, "mbsSessionIdList", "[" TMGI("000001") "," SSM "," TMGI("000002") "]"));
    CHECK(is_json(answer.body, "ueMbsAssistanceInfo", "[" TMGI("000002") "]"));

    /* the assistance for another MBS session is added; for the same one, it is replaced */
    patch(UE "/pp-data", NULL, "[{\"op\":\"add\",\"path\":\"/mbsAssistanceInfo\",\"value\":{\"mbsSessionId\":" SSM
            ",\"assistanceInfo\":[\"msisdn-1\",\"extid-one@example.com\"]}}]");
    request("GET", UE "/5mbs-data", NULL);
    CHECK(is_json(answer.body, "ueMbsAssistanceInfo", "[" TMGI("000002") "," SSM "]"));
    patch(UE "/pp-data", NULL, "[{\"op\":\"replace\",\"path\":\"/mbsAssistanceInfo\",\"value\":{\"mbsSessionId\":" TMGI("000002")
            ",\"assistanceInfo\":[\"msisdn-1\"]}}]");
    request("GET", UE "/5mbs-data", NULL);
    CHECK(is_json(answer.body, "ueMbsAssistanceInfo", "[" SSM "]"));
    patch(UE "/pp-data", NULL, "[{\"op\":\"remove\",\"path\":\"/mbsAssistanceInfo\"},{\"op\":\"add\",\"path\":\"/5mbsAuthorizationInfo\","
            "\"value\":null}]");
    CHECK(answer.status == 204);
    request("GET", UE "/5mbs-data", NULL);
    CHECK(is_json(answer.body, "", "{\"mbsAllowed\":true,\"mbsSessionIdList\":[" TMGI("000001") "," SSM "]}"));
}

static void test_rejected_parameters(void)
{
    database_set(subscribers);
    patch(UE "/pp-data", NULL, "[{\"op\":\"add\",\"path\":\"/5mbsAuthorizationInfo\",\"value\":{\"5mbsSessionIds\":[]}}]");
    check_error(400, "INVALID_MSG_FORMAT");
    patch(UE "/pp-data", NULL, "[{\"op\":\"add\",\"path\":\"/mbsAssistanceInfo\",\"value\":{\"assistanceInfo\":[\"msisdn-1\"]}}]");
    check_error(400, "INVALID_MSG_FORMAT");
    patch(UE "/pp-data", NULL, "[{\"op\":\"add\",\"path\":\"/ecRestriction\",\"value\":{\"$date\":1}}]");
    check_error(400, "INVALID_MSG_FORMAT");
    patch(UE "/pp-data", NULL, "{}");
    check_error(400, "INVALID_MSG_FORMAT");
    request("PATCH", UE "/pp-data", "{}");
    CHECK(answer.status == 415);
    patch("nudr-dr/v1/subscription-data/imsi-001010000000009/pp-data", NULL, "[{\"op\":\"remove\",\"path\":\"/a\"}]");
    check_error(404, "USER_NOT_FOUND");

    /* nothing is done unless the consumer takes the report of what was not */
    #define MIXED "[{\"op\":\"remove\",\"path\":\"/mbsAssistanceInfo\"},{\"op\":\"add\",\"path\":\"/5mbsAuthorizationInfo\"," \
        "\"value\":{\"5mbsSessionIds\":[" TMGI("000005") "]}}]"
    patch(UE "/pp-data", NULL, MIXED);
    check_error(422, "UNPROCESSABLE_REQUEST");
    patch(UE "/pp-data", "supported-features=3", MIXED);
    CHECK(answer.status == 422);
    request("GET", UE "/pp-data", NULL);
    CHECK(is_json(answer.body, "", "{}"));
    patch(UE "/pp-data", "supported-features=40", MIXED);
    CHECK(answer.status == 200 && cJSON_GetArraySize(at(answer.body, "report")) == 1);
    CHECK(is_text(answer.body, "report.0.path", "/mbsAssistanceInfo"));
    request("GET", UE "/pp-data", NULL);
    CHECK(is_json(answer.body, "", "{\"5mbsAuthorizationInfo\":{\"5mbsSessionIds\":[" TMGI("000005") "]}}"));
}

#define MEMBERS_A "\"multicastGroupMemb\":[\"extid-one@example.com\",\"msisdn-34600000002\"],\"afInstanceId\":\"af1\""

static void test_groups(void)
{
    database_set(subscribers);
    request("PUT", GROUPS "/" GROUP_A, "{" MEMBERS_A "}");
    check_error(400, "INVALID_MSG_FORMAT");
    request("PUT", GROUPS "/" GROUP_A, "{\"multicastGroupMemb\":[],\"internalGroupIdentifier\":\"" INTERNAL_A "\"}");
    check_error(400, "INVALID_MSG_FORMAT");
    request("PUT", GROUPS "/" GROUP_A, "{" MEMBERS_A ",\"internalGroupIdentifier\":\"0001-001-01-0a\"}");
    check_error(400, "INVALID_MSG_FORMAT");
    request("PUT", GROUPS "/a@example.com", "{" MEMBERS_A ",\"internalGroupIdentifier\":\"" INTERNAL_A "\"}");
    check_error(404, "GROUP_IDENTIFIER_NOT_FOUND");
    request("PUT", GROUPS "/" GROUP_A, "{" MEMBERS_A ",\"internalGroupIdentifier\":\"" INTERNAL_A "\"}");
    CHECK(answer.status == 201 && is_text(answer.body, "internalGroupIdentifier", INTERNAL_A));
    CHECK(!strncmp(answer.location, "http://127.0.0.20:7777/" GROUPS "/extgroupid-a", strlen("http://127.0.0.20:7777/" GROUPS "/extgroupid-a")));
    request("PUT", GROUPS "/" GROUP_A, "{" MEMBERS_A ",\"internalGroupIdentifier\":\"" INTERNAL_A "\"}");
    CHECK(answer.status == 403);
    request("PUT", GROUPS "/" GROUP_B, "{\"multicastGroupMemb\":[\"msisdn-34600000001\"],\"internalGroupIdentifier\":\"" INTERNAL_B "\"}");
    CHECK(answer.status == 201);

    request("GET", GROUPS "/" GROUP_A, NULL);
    CHECK(answer.status == 200 && is_json(answer.body, "", "{" MEMBERS_A ",\"internalGroupIdentifier\":\"" INTERNAL_A "\"}"));
    request("GET", GROUPS, NULL);
    CHECK(answer.status == 200 && cJSON_GetArraySize(answer.body) == 2);
    request_with_query("GET", GROUPS, "gpsis=msisdn-34600000001,msisdn-9", NULL, NULL);
    CHECK(cJSON_GetArraySize(answer.body) == 1 && cJSON_GetObjectItem(answer.body, GROUP_B));
    request_with_query("GET", GROUPS "/internal", "internal-group-ids=" INTERNAL_A, NULL, NULL);
    CHECK(answer.status == 200 && cJSON_GetArraySize(answer.body) == 1 && cJSON_GetObjectItem(answer.body, GROUP_A));
    request("GET", GROUPS "/internal", NULL);
    check_error(400, "MANDATORY_QUERY_PARAM_MISSING");

    patch(GROUPS "/" GROUP_A, NULL, "[{\"op\":\"remove\",\"path\":\"/multicastGroupMemb/1\"},{\"op\":\"add\",\"path\":"
            "\"/multicastGroupMemb/-\",\"value\":\"msisdn-5\"}]");
    CHECK(answer.status == 204);
    request("GET", GROUPS "/" GROUP_A, NULL);
    CHECK(is_json(answer.body, "multicastGroupMemb", "[\"extid-one@example.com\",\"msisdn-5\"]"));
    patch(GROUPS "/" GROUP_A, NULL, "[{\"op\":\"replace\",\"path\":\"/internalGroupIdentifier\",\"value\":\"" INTERNAL_B "\"}]");
    check_error(403, "MODIFICATION_NOT_ALLOWED");
    patch(GROUPS "/" GROUP_A, NULL, "[{\"op\":\"remove\",\"path\":\"/multicastGroupMemb\"}]");
    check_error(400, "INVALID_MSG_FORMAT");
    patch(GROUPS "/extgroupid-x@example.com", NULL, "[{\"op\":\"remove\",\"path\":\"/a\"}]");
    check_error(404, "GROUP_IDENTIFIER_NOT_FOUND");

    request("DELETE", GROUPS "/" GROUP_A, NULL);
    CHECK(answer.status == 204);
    request("DELETE", GROUPS "/" GROUP_A, NULL);
    check_error(404, "GROUP_IDENTIFIER_NOT_FOUND");
}

static void allowed_sessions(const char *ue, const char *expected)
{
    request("GET", ue, NULL);
    CHECK(answer.status == 200 && is_json(answer.body, "mbsSessionIdList", expected));
}

/* What is provisioned for a group is for the UEs that are in it, whatever other groups the UE is in */
static void test_provisioned_parameters_of_a_group(void)
{
    database_set("{\"subscribers\":[{\"imsi\":\"001010000000001\",\"msisdn\":\"34600000001\",\"mbs_allowed\":true},"
            "{\"imsi\":\"001010000000002\",\"msisdn\":[\"34600000002\"],\"mbs_allowed\":true}]}");
    patch("nudr-dr/v1/subscription-data/" GROUP_A "/pp-data", NULL, "[{\"op\":\"remove\",\"path\":\"/a\"}]");
    check_error(404, "GROUP_IDENTIFIER_NOT_FOUND");
    request("PUT", GROUPS "/" GROUP_A, "{\"multicastGroupMemb\":[\"msisdn-34600000001\",\"msisdn-34600000002\"],"
            "\"internalGroupIdentifier\":\"" INTERNAL_A "\"}");
    request("PUT", GROUPS "/" GROUP_B, "{\"multicastGroupMemb\":[\"msisdn-34600000001\"],\"internalGroupIdentifier\":\"" INTERNAL_B "\"}");
    patch("nudr-dr/v1/subscription-data/" GROUP_A "/pp-data", NULL, "[{\"op\":\"add\",\"path\":\"/5mbsAuthorizationInfo\",\"value\":"
            "{\"5mbsSessionIds\":[" TMGI("00000a") "]}},{\"op\":\"add\",\"path\":\"/mbsAssistanceInfo\",\"value\":{\"mbsSessionId\":"
            TMGI("00000a") ",\"assistanceInfo\":[\"msisdn-34600000002\"]}}]");
    CHECK(answer.status == 204);
    patch("nudr-dr/v1/subscription-data/" GROUP_B "/pp-data", NULL, "[{\"op\":\"add\",\"path\":\"/5mbsAuthorizationInfo\",\"value\":"
            "{\"5mbsSessionIds\":[" TMGI("00000b") "," TMGI("00000A") "]}}]");
    CHECK(answer.status == 204);

    allowed_sessions(UE "/5mbs-data", "[" TMGI("00000a") "," TMGI("00000b") "]");
    CHECK(!at(answer.body, "ueMbsAssistanceInfo"));
    allowed_sessions(UE2 "/5mbs-data", "[" TMGI("00000a") "]");
    CHECK(is_json(answer.body, "ueMbsAssistanceInfo", "[" TMGI("00000a") "]"));

    patch(GROUPS "/" GROUP_A, NULL, "[{\"op\":\"remove\",\"path\":\"/multicastGroupMemb/1\"}]");
    request("GET", UE2 "/5mbs-data", NULL);
    CHECK(is_json(answer.body, "", "{\"mbsAllowed\":true}"));
    request("DELETE", GROUPS "/" GROUP_B, NULL);
    allowed_sessions(UE "/5mbs-data", "[" TMGI("00000a") "]");
}

static void test_who_may_provision(void)
{
    database_set("{\"subscribers\":[{\"imsi\":\"001010000000001\",\"pp_profile_data\":{\"allowedMtcProviders\":{\"ALL\":[{\"afId\":\"af1\"}]}}},"
            "{\"imsi\":\"001010000000002\",\"msisdn\":[\"34600000002\"]}],\"mbs_group_profiles\":[{\"_id\":\"" GROUP_A "\","
            "\"allowed_mbs_infos\":[{\"afId\":\"af1\"}]},{\"_id\":\"ALL\",\"allowed_mbs_infos\":[{\"afId\":\"af0\"}]},"
            "{\"_id\":\"" GROUP_B "\",\"allowed_mbs_infos\":[]}]}");
    request("GET", UE "/pp-profile-data", NULL);
    CHECK(answer.status == 200 && is_json(answer.body, "", "{\"allowedMtcProviders\":{\"ALL\":[{\"afId\":\"af1\"}]}}"));
    request("GET", UE2 "/pp-profile-data", NULL);
    CHECK(answer.status == 200 && is_json(answer.body, "", "{}"));
    request("GET", "nudr-dr/v1/subscription-data/msisdn-1/pp-profile-data", NULL);
    check_error(404, "USER_NOT_FOUND");

    request_with_query("GET", GROUPS "/pp-profile-data", "ext-group-ids=" GROUP_A, NULL, NULL);
    CHECK(answer.status == 200 && cJSON_GetArraySize(at(answer.body, "allowedMbsInfos")) == 2);
    CHECK(is_json(at(answer.body, "allowedMbsInfos.ALL"), "", "[{\"afId\":\"af0\"}]"));
    request("GET", GROUPS "/pp-profile-data", NULL);
    CHECK(cJSON_GetArraySize(at(answer.body, "allowedMbsInfos")) == 3);
    database_set("{}");
    request("GET", GROUPS "/pp-profile-data", NULL);
    CHECK(answer.status == 200 && is_json(answer.body, "", "{}"));
}

static void get_policy(const char *id)
{
    cJSON *item = cJSON_Parse(id);
    char *component = ogs_sbi_json_to_uri_component(item), path[600];

    snprintf(path, sizeof(path), "nudr-dr/v1/policy-data/mbs-session-pol-data/%s", component);
    request("GET", path, NULL);
    ogs_free(component);
    cJSON_Delete(item);
}

static void test_session_policy_data(void)
{
    database_set("{\"mbs_session_policies\":[{\"session\":{\"mbsSessionId\":" TMGI("00000a") "},\"data\":{\"5qis\":[1,2]}},"
            "{\"session\":{\"mbsSessionId\":" SSM "},\"data\":{\"maxGbr\":\"1 Mbps\"}},"
            "{\"session\":{\"afAppId\":\"app\"},\"data\":{\"maxMbsArpLevel\":3}}]}");
    get_policy("{\"mbsSessionId\":" TMGI("00000A") "}");
    CHECK(answer.status == 200 && is_json(answer.body, "", "{\"5qis\":[1,2]}"));
    get_policy("{\"mbsSessionId\":" SSM "}");
    CHECK(answer.status == 200 && is_text(answer.body, "maxGbr", "1 Mbps"));
    get_policy("{\"afAppId\":\"app\"}");
    CHECK(answer.status == 200 && is_value(answer.body, "maxMbsArpLevel", 3));
    get_policy("{\"afAppId\":\"other\"}");
    check_error(404, "DATA_NOT_FOUND");
    get_policy("{\"mbsSessionId\":" TMGI("00000b") "}");
    CHECK(answer.status == 404);
    get_policy("5");
    check_error(404, "RESOURCE_URI_STRUCTURE_NOT_FOUND");
    request("DELETE", "nudr-dr/v1/policy-data/mbs-session-pol-data/%7B%7D", NULL);
    CHECK(answer.status == 405);
}

int main(void)
{
    if (configure("udr", CONFIG) != OGS_OK) {
        fprintf(stderr, "cannot read the configuration\n");
        return 1;
    }
    ogs_sbi_context_init(OpenAPI_nf_type_UDR);
    udr_context_init();
    ogs_assert(ogs_sbi_context_parse_config("udr", "nrf", "scp") == OGS_OK);
    peer_init("127.0.0.20", (ogs_fsm_handler_t)udr_state_operational);

    test_subscription_data();
    test_data_set();
    test_many_sessions();
    test_provisioned_parameters_of_a_ue();
    test_rejected_parameters();
    test_groups();
    test_provisioned_parameters_of_a_group();
    test_who_may_provision();
    test_session_policy_data();

    printf("udr-mbs: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
