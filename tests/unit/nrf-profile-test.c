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

/* What the NRF does with the changes of the NFs: the backup of an AMF that is gone, and the notifications of a new profile */

#include "context.h"
#include "nrf-sm.h"
#include "bounded.h"
#include "sbi-peer.h"

/* === The other NFs === */

static struct {
    int num;
    char event[32];
    char recovery_time[64];
} notified;

/* The last one of the subscription to a service */
static struct {
    int num;
    char condition_event[32];
    int num_of_service;
} notified_of_service;

/* The authorization attributes in all the notifications */
static int num_of_allowed;

/* The last one to each of these, by the last digit of the port, and the attributes that it has */
static struct {
    int num;
    char profile[1024], complete_profile[1024];
} notified_to[4];

bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb, ogs_sbi_request_t *request, void *data);
bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb, ogs_sbi_request_t *request, void *data)
{
    cJSON *body = cJSON_Parse(request->http.content);
    const char *recovery_time = ogs_sbi_json_get_string(ogs_sbi_json_get(body, "nfProfile"), "recoveryTime");

    notified.num++;
    snprintf(notified.event, sizeof(notified.event), "%s", ogs_sbi_json_get_string(body, "event"));
    snprintf(notified.recovery_time, sizeof(notified.recovery_time), "%s", recovery_time ? recovery_time : "");
    if (strstr(request->http.content, "\"allowed"))
        num_of_allowed++;
    if (strstr(request->h.uri, ":777")) {
        int i = strstr(request->h.uri, ":777")[4] - '0';

        if (i >= 0 && i < OGS_ARRAY_SIZE(notified_to)) {
            char *text = cJSON_PrintUnformatted(ogs_sbi_json_get(body, "nfProfile"));
            char *complete = cJSON_PrintUnformatted(ogs_sbi_json_get(body, "completeNfProfile"));

            notified_to[i].num++;
            snprintf(notified_to[i].profile, sizeof(notified_to[i].profile), "%s", text ? text : "");
            snprintf(notified_to[i].complete_profile, sizeof(notified_to[i].complete_profile), "%s", complete ? complete : "");
            cJSON_free(text);
            cJSON_free(complete);
        }
    }
    if (ogs_sbi_json_get(ogs_sbi_json_get(ogs_sbi_json_get(body, "subscriptionContext"), "subscrCond"), "serviceName")) {
        const char *condition_event = ogs_sbi_json_get_string(body, "conditionEvent");

        notified_of_service.num++;
        snprintf(notified_of_service.condition_event, sizeof(notified_of_service.condition_event), "%s", condition_event ? condition_event : "");
        notified_of_service.num_of_service = cJSON_GetArraySize(ogs_sbi_json_get(ogs_sbi_json_get(body, "nfProfile"), "nfServices"));
    }
    cJSON_Delete(body);
    return true;
}

#define AMF_ID "00000000-aaaa-41ed-8000-00000000000"
#define GUAMI(number) "{\"plmnId\":{\"mcc\":\"234\",\"mnc\":\"15\"},\"amfId\":\"00000" number "\"}"

static int put(char digit, const char *attributes)
{
    char *path = ogs_msprintf("nnrf-nfm/v1/nf-instances/" AMF_ID "%c", digit);
    char *body = ogs_msprintf("{\"nfInstanceId\":\"" AMF_ID "%c\",\"nfType\":\"AMF\",\"nfStatus\":\"REGISTERED\","
            "\"ipv4Addresses\":[\"127.0.0.5\"],%s}", digit, attributes);

    request("PUT", path, body);
    ogs_free(path);
    ogs_free(body);
    return answer.status;
}

static void register_amf(char digit, const char *guami, const char *backup)
{
    char *attributes = ogs_msprintf("\"amfInfo\":{\"amfRegionId\":\"00\",\"amfSetId\":\"000\",\"guamiList\":[%s]%s%s}", guami, *backup ? "," : "", backup);

    CHECK(put(digit, attributes) == 201);
    ogs_free(attributes);
}

static void de_register(char digit)
{
    char *path = ogs_msprintf("nnrf-nfm/v1/nf-instances/" AMF_ID "%c", digit);

    request("DELETE", path, NULL);
    CHECK(answer.status == 204);
    ogs_free(path);
}

static void lose(char digit)
{
    nrf_event_t *e = nrf_event_new(OGS_EVENT_SBI_TIMER);
    ogs_fsm_t sm;
    char id[] = AMF_ID "?";

    id[strlen(id) - 1] = digit;
    memset(&sm, 0, sizeof(sm));
    e->h.timer_id = NRF_TIMER_NF_INSTANCE_NO_HEARTBEAT;
    e->nf_instance = ogs_sbi_nf_instance_find(id);
    CHECK(e->nf_instance);
    if (e->nf_instance)
        nrf_state_operational(&sm, e);
    ogs_event_free(e);
}

/* The AMFs for a parameter, by the last digit of their identifiers */
static const char *found_by(const char *name, const char *value)
{
    static char ids[8];
    char *query = ogs_msprintf("target-nf-type=AMF&requester-nf-type=SMF&%s=%s", name, value);
    const cJSON *profile = NULL;
    size_t num = 0;

    request_with_query("GET", "nnrf-disc/v1/nf-instances", query, NULL, NULL);
    ogs_free(query);
    CHECK(answer.status == 200);
    memset(ids, 0, sizeof(ids));
    cJSON_ArrayForEach(profile, ogs_sbi_json_get(answer.body, "nfInstances")) {
        const char *id = ogs_sbi_json_get_string(profile, "nfInstanceId");

        if (id && num < sizeof(ids) - 1)
            ids[num++] = id[strlen(id) - 1];
    }
    return ids;
}

static const char *found(const char *guami)
{
    return found_by("guami", guami);
}

static int patch(char digit, const char *body)
{
    char *path = ogs_msprintf("nnrf-nfm/v1/nf-instances/" AMF_ID "%c", digit);

    request_with_query("PATCH", path, NULL, OGS_SBI_CONTENT_PATCH_TYPE, body);
    ogs_free(path);
    return answer.status;
}

/* === Tests === */

/* The example of TS 29.510 V19.8.0 clause 6.1.6.2.11: AMF-A is 1, AMF-B 2 and AMF-C 3 */
static void test_backup_amf(void)
{
    register_amf('1', GUAMI("1"), "\"backupInfoAmfFailure\":[" GUAMI("3") "]");
    register_amf('2', GUAMI("2"), "\"backupInfoAmfRemoval\":[" GUAMI("3") "]");
    register_amf('3', GUAMI("3"), "");

    CHECK(!strcmp(found(GUAMI("3")), "3"));
    lose('3');
    CHECK(!strcmp(found(GUAMI("3")), "1"));
    {
        const cJSON *info = ogs_sbi_json_get(cJSON_GetArrayItem(ogs_sbi_json_get(answer.body, "nfInstances"), 0), "amfInfo");

        CHECK(cJSON_GetArraySize(ogs_sbi_json_get(info, "backupInfoAmfFailure")) == 1 && !ogs_sbi_json_get(info, "backupInfoAmfRemoval"));
    }

    register_amf('3', GUAMI("3"), "");
    CHECK(!strcmp(found(GUAMI("3")), "3"));
    de_register('3');
    CHECK(!strcmp(found(GUAMI("3")), "2"));

    /* It is there again, and fails now */
    register_amf('3', GUAMI("3"), "");
    lose('3');
    CHECK(!strcmp(found(GUAMI("3")), "1"));

    /* Nobody is its backup */
    CHECK(!strcmp(found(GUAMI("4")), ""));
    de_register('2');
    CHECK(!strcmp(found(GUAMI("2")), ""));
    de_register('1');
}

/* TS 29.510 V19.8.0 clause 6.1.6.2.2: “The NRF shall notify NFs subscribed to receiving notifications of changes of the NF profile, if the NF
 * recoveryTime or the nfStatus is changed.” */
static void test_new_recovery_time(void)
{
#define STARTED(time) "\"recoveryTime\":\"2026-01-01T00:00:" time "Z\""
    request("POST", "nnrf-nfm/v1/subscriptions", "{\"nfStatusNotificationUri\":\"http://127.0.0.4:7777/nnrf-nfm/v1/nf-status-notify\","
            "\"reqNfInstanceId\":\"00000000-bbbb-41ed-8000-000000000001\",\"reqNfType\":\"SMF\",\"subscrCond\":{\"nfType\":\"AMF\"}}");
    CHECK(answer.status == 201);

    memset(&notified, 0, sizeof(notified));
    CHECK(put('1', STARTED("01")) == 201);
    CHECK(notified.num == 1 && !strcmp(notified.event, "NF_REGISTERED") && !strcmp(notified.recovery_time, "2026-01-01T00:00:01.000000Z"));

    /* The same profile, with another load */
    CHECK(put('1', STARTED("01") ",\"load\":7,\"loadTimeStamp\":\"2026-01-01T00:00:02Z\"") == 200 && notified.num == 1);

    CHECK(put('1', STARTED("30")) == 200 && notified.num == 2);
    CHECK(!strcmp(notified.event, "NF_PROFILE_CHANGED") && !strcmp(notified.recovery_time, "2026-01-01T00:00:30.000000Z"));

    request_with_query("PATCH", "nnrf-nfm/v1/nf-instances/" AMF_ID "1", NULL, OGS_SBI_CONTENT_PATCH_TYPE,
            "[{\"op\":\"replace\",\"path\":\"/recoveryTime\",\"value\":\"2026-01-01T00:00:45Z\"}]");
    CHECK(answer.status == 204 && notified.num == 3 && !strcmp(notified.recovery_time, "2026-01-01T00:00:45.000000Z"));
    de_register('1');
}

static bool heartbeat_of_a_nested_profile(void)
{
    char *attributes = ogs_msprintf("\"customInfo\":%s", nested(60));

    CHECK(put('1', attributes) == 201);
    request_with_query("PATCH", "nnrf-nfm/v1/nf-instances/" AMF_ID "1", NULL, OGS_SBI_CONTENT_PATCH_TYPE,
            "[{\"op\":\"replace\",\"path\":\"/nfStatus\",\"value\":\"REGISTERED\"}]");
    CHECK(answer.status == 204);
    CHECK(put('1', attributes) == 200);
    return !failures;
}

static bool copies_in_a_profile(void)
{
    char *patch = copies_into_itself("/customInfo", 40), *many;
    int i;

    CHECK(put('1', "\"customInfo\":{\"a\":1}") == 201);
    request_with_query("PATCH", "nnrf-nfm/v1/nf-instances/" AMF_ID "1", NULL, OGS_SBI_CONTENT_PATCH_TYPE, patch);
    CHECK(answer.status == 409);
    ogs_free(patch);
    request("GET", "nnrf-nfm/v1/nf-instances/" AMF_ID "1", NULL);
    CHECK(answer.status == 200);

    /* one operation over the limit */
    many = ogs_strdup("[");
    for (i = 0; i <= OGS_SBI_MAX_NUM_OF_PATCH_ITEM; i++)
        many = ogs_mstrcatf(many, "%s{\"op\":\"test\",\"path\":\"/nfStatus\",\"value\":\"REGISTERED\"}", i ? "," : "");
    many = ogs_mstrcatf(many, "]");
    request_with_query("PATCH", "nnrf-nfm/v1/nf-instances/" AMF_ID "1", NULL, OGS_SBI_CONTENT_PATCH_TYPE, many);
    CHECK(answer.status == 409);
    ogs_free(many);
    return !failures;
}

static bool is_notified_of_service(int num, const char *condition_event, int num_of_service)
{
    return notified_of_service.num == num && !strcmp(notified_of_service.condition_event, condition_event) &&
        notified_of_service.num_of_service == num_of_service;
}

/* TS 29.510 V19.8.0 clause 5.2.2.6.2: “the NRF shall send notification to subscribing NF Service Consumer(s) to those NFs no longer matching the subscription conditions” */
static void test_condition_event(void)
{
#define OF(id, name, more) "{\"serviceInstanceId\":\"" id "\",\"serviceName\":\"" name "\",\"scheme\":\"http\",\"nfServiceStatus\":\"REGISTERED\"," \
    "\"versions\":[{\"apiVersionInUri\":\"v1\",\"apiFullVersion\":\"1.0.0\"}]" more "}"
#define SMF_ONLY ",\"allowedNfTypes\":[\"SMF\"]"
#define NEF_ONLY ",\"allowedNfTypes\":[\"NEF\"]"
#define SERVICES(list) "\"nfServices\":[" list "]"
#define SET_SERVICES(list) "[{\"op\":\"replace\",\"path\":\"/nfServices\",\"value\":[" list "]}]"
    request("POST", "nnrf-nfm/v1/subscriptions", "{\"nfStatusNotificationUri\":\"http://127.0.0.4:7777/nnrf-nfm/v1/nf-status-notify\","
            "\"reqNfInstanceId\":\"00000000-bbbb-41ed-8000-000000000001\",\"reqNfType\":\"SMF\",\"subscrCond\":{\"serviceName\":\"namf-comm\"}}");
    CHECK(answer.status == 201);
    num_of_allowed = 0;

    CHECK(put('1', "\"allowedNfTypes\":[\"SMF\"],\"allowedNssais\":[{\"sst\":1}]," SERVICES(OF("c", "namf-comm", SMF_ONLY) "," OF("e", "namf-evts", ""))) == 201);
    CHECK(is_notified_of_service(1, "", 1));
    CHECK(patch('1', "[{\"op\":\"add\",\"path\":\"/capacity\",\"value\":7}]") == 204 && is_notified_of_service(2, "", 1));

    /* the service goes away, and then it is there again */
    CHECK(patch('1', SET_SERVICES(OF("e", "namf-evts", ""))) == 204 && is_notified_of_service(3, "NF_REMOVED", 0));
    CHECK(patch('1', "[{\"op\":\"add\",\"path\":\"/capacity\",\"value\":8}]") == 204 && notified_of_service.num == 3);
    CHECK(put('1', SERVICES(OF("c", "namf-comm", ""))) == 200 && is_notified_of_service(4, "NF_ADDED", 1));

    /* the consumer stops being authorized */
    CHECK(patch('1', SET_SERVICES(OF("c", "namf-comm", NEF_ONLY))) == 204 && notified_of_service.num == 5);
    CHECK(!strcmp(notified_of_service.condition_event, "NF_REMOVED"));

    CHECK(num_of_allowed == 0);
    de_register('1');
    CHECK(notified_of_service.num == 5);
}

#define SCP_ID "00000000-cccc-41ed-8000-000000000001"

static void subscribe_to_complete(const char *port, const char *type, const char *id, const char *more)
{
    char *body = ogs_msprintf("{\"nfStatusNotificationUri\":\"http://127.0.0.4:777%s/nnrf-nfm/v1/nf-status-notify\",\"reqNfInstanceId\":\"%s\","
            "\"reqNfType\":\"%s\",\"subscrCond\":{\"nfType\":\"AMF\"}%s}", port, id, type, more);

    request("POST", "nnrf-nfm/v1/subscriptions", body);
    CHECK(answer.status == 201 && !ogs_sbi_json_get(answer.body, "completeProfileSubscription"));
    CHECK(ogs_sbi_json_get_string(answer.body, "nrfSupportedFeatures") &&
            strtoul(ogs_sbi_json_get_string(answer.body, "nrfSupportedFeatures"), NULL, 16) & 0x10);
    ogs_free(body);
}

/* TS 29.510 V19.8.0 table 6.1.6.2.17-1: “This IE, if present, should contain the complete set of attributes (including, e.g. the "allowedXXX" attributes of the NFProfile or NFService data types).” */
static void test_complete_profile(void)
{
#define COMPLETE ",\"completeProfileSubscription\":true"
#define TWO_TYPES "\"allowedNfTypes\":[\"SCP\",\"SMF\"]"
#define OF_DOMAIN ",\"allowedNfDomains\":[\"a.example\"],\"interPlmnFqdn\":\"b.example\""
    request("PUT", "nnrf-nfm/v1/nf-instances/" SCP_ID, "{\"nfInstanceId\":\"" SCP_ID "\",\"nfType\":\"SCP\",\"nfStatus\":\"REGISTERED\","
            "\"ipv4Addresses\":[\"127.0.0.6\"]}");
    CHECK(answer.status == 201);
    subscribe_to_complete("0", "SCP", SCP_ID, COMPLETE);
    subscribe_to_complete("1", "SCP", SCP_ID, "");
    /* neither an NF of another type nor one that only says that it is an SCP */
    subscribe_to_complete("2", "SMF", "00000000-bbbb-41ed-8000-000000000001", COMPLETE);
    subscribe_to_complete("3", "SCP", "00000000-dddd-41ed-8000-000000000001", COMPLETE);
    memset(notified_to, 0, sizeof(notified_to));

    CHECK(put('1', TWO_TYPES "," SERVICES(OF("c", "namf-comm", SMF_ONLY OF_DOMAIN))) == 201);
    CHECK(strstr(notified_to[0].complete_profile, TWO_TYPES) && strstr(notified_to[0].complete_profile, "\"allowedNfTypes\":[\"SMF\"]"));
    /* also what this NRF does not check, but not what the subscriber does not support */
    CHECK(strstr(notified_to[0].complete_profile, "\"allowedNfDomains\":[\"a.example\"]") && !strstr(notified_to[0].complete_profile, "interPlmnFqdn"));
    CHECK(notified_to[0].profile[0] && !strstr(notified_to[0].profile, "\"allowed"));
    CHECK(notified_to[1].num == 1 && notified_to[1].profile[0] && !strstr(notified_to[1].profile, "\"allowed") && !notified_to[1].complete_profile[0]);
    CHECK(notified_to[2].num == 1 && notified_to[2].profile[0] && !strstr(notified_to[2].profile, "\"allowed") && !notified_to[2].complete_profile[0]);
    CHECK(notified_to[3].num == 1 && notified_to[3].profile[0] && !strstr(notified_to[3].profile, "\"allowed") && !notified_to[3].complete_profile[0]);

    /* one and only one of them in a change */
    CHECK(patch('1', SET_SERVICES(OF("c", "namf-comm", NEF_ONLY))) == 204 && notified_to[0].num == 2 && notified_to[1].num == 2);
    CHECK(strstr(notified_to[0].complete_profile, "\"allowedNfTypes\":[\"NEF\"]") && !notified_to[0].profile[0]);
    CHECK(notified_to[1].profile[0] && !notified_to[1].complete_profile[0]);

    /* the SCP stops being authorized, and starts */
    CHECK(patch('1', "[{\"op\":\"replace\",\"path\":\"/allowedNfTypes\",\"value\":[\"SMF\"]}]") == 204 && notified_to[0].num == 3);
    CHECK(notified_to[0].profile[0] && !notified_to[0].complete_profile[0]);
    CHECK(patch('1', "[{\"op\":\"remove\",\"path\":\"/allowedNfTypes\"}]") == 204 && notified_to[0].num == 4);
    CHECK(notified_to[0].profile[0] && !notified_to[0].complete_profile[0]);
    de_register('1');
    CHECK(notified_to[0].num == 5 && !notified_to[0].profile[0] && !notified_to[0].complete_profile[0]);
}

/* A profile that is refused leaves the NF instance as it was */
static void test_refused_profile(void)
{
#define TAI(tac) "{\"plmnId\":{\"mcc\":\"234\",\"mnc\":\"15\"},\"tac\":\"" tac "\"}"
#define AMF_INFO(tais) "{\"amfRegionId\":\"00\",\"amfSetId\":\"000\",\"guamiList\":[" GUAMI("1") "],\"taiList\":[" tais "]}"
#define FOUR TAI("000001") "," TAI("000001") "," TAI("000001") "," TAI("000001")
#define MANY FOUR "," FOUR "," FOUR "," FOUR "," TAI("000001")
    CHECK(put('1', "\"amfInfo\":" AMF_INFO(TAI("000001"))) == 201);
    CHECK(!strcmp(found_by("tai", TAI("000001")), "1") && !strcmp(found_by("tai", TAI("000002")), ""));

    request("POST", "nnrf-nfm/v1/nf-instances/" AMF_ID "1", NULL);
    CHECK(answer.status == 405 && !strcmp(answer.allow, "GET, PUT, PATCH, DELETE"));

    CHECK(patch('1', "[{\"op\":\"replace\",\"path\":\"/amfInfo\",\"value\":" AMF_INFO(MANY) "}]") == 400);
    CHECK(!strcmp(found_by("tai", TAI("000001")), "1") && !strcmp(found_by("tai", TAI("000002")), ""));
    CHECK(put('1', "\"amfInfo\":" AMF_INFO(MANY)) == 400);
    CHECK(!strcmp(found_by("tai", TAI("000001")), "1") && !strcmp(found_by("tai", TAI("000002")), ""));

    /* without any address */
    CHECK(patch('1', "[{\"op\":\"remove\",\"path\":\"/ipv4Addresses\"}]") == 400);
    CHECK(!strcmp(found_by("tai", TAI("000001")), "1"));
    CHECK(cJSON_GetArraySize(ogs_sbi_json_get(cJSON_GetArrayItem(ogs_sbi_json_get(answer.body, "nfInstances"), 0), "ipv4Addresses")) == 1);
    de_register('1');
}

static void test_nested_profile(void)
{
    CHECK(is_bounded(copies_in_a_profile));
    CHECK(is_bounded(heartbeat_of_a_nested_profile));
}

int main(void)
{
    static const char config[] =
        "logger:\n  level: fatal\nglobal:\n  max:\n    ue: 64\n"
        "nrf:\n  serving:\n    - plmn_id:\n        mcc: 234\n        mnc: 15\n"
        "  sbi:\n    server:\n      - address: 127.0.0.10\n        port: 7777\n";

    if (configure("nrf", config) != OGS_OK) {
        fprintf(stderr, "cannot read the configuration\n");
        return 1;
    }
    ogs_log_install_domain(&__nrf_log_domain, "nrf", OGS_LOG_FATAL);
    ogs_sbi_context_init(OpenAPI_nf_type_NRF);
    nrf_context_init();
    ogs_assert(ogs_sbi_context_parse_config("nrf", NULL, "scp") == OGS_OK);
    peer_init("127.0.0.10", (ogs_fsm_handler_t)nrf_state_operational);

    test_backup_amf();
    test_new_recovery_time();
    test_condition_event();
    test_complete_profile();
    test_refused_profile();
    test_nested_profile();

    printf("%s: %d checks, %d failures\n", failures ? "FAILED" : "OK", checks, failures);
    return failures ? 1 : 0;
}
