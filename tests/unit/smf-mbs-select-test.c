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

#include "smf-mbs-harness.h"
#include "mbs-upf.h"
#include "mbs-restore.h"

#define CONFIG_TAI(tac) "        - plmn_id:\n            mcc: 001\n            mnc: 01\n          tac: \"" tac "\"\n"
#define TAI_1 CONFIG_TAI("000001")
#define TAI_2 CONFIG_TAI("000002")
#define TAI_3 CONFIG_TAI("000003")

static const char *test_config =
    "logger:\n  level: fatal\n"
    "global:\n  max:\n    ue: 16\n    mbs:\n      mbs_sessions: 8\n"
    "smf:\n"
    "  sbi:\n    server:\n      - address: 127.0.0.4\n        port: 7777\n"
    "    client:\n      nrf:\n        - uri: http://127.0.0.10:7777\n"
    "  pfcp:\n    server:\n      - address: 127.0.0.4\n    client:\n      upf:\n        - address: 127.0.0.7\n"
    "        - address: 127.0.0.8\n        - address: 127.0.0.9\n        - address: 127.0.0.10\n"
    "  gtpc:\n    server:\n      - address: 127.0.0.4\n"
    "  gtpu:\n    server:\n      - address: 127.0.0.4\n"
    "  session:\n    - subnet: 10.45.0.0/16\n      gateway: 10.45.0.1\n"
    "  dns:\n    - 8.8.8.8\n"
    "  serving:\n    - plmn_id:\n        mcc: 999\n        mnc: 70\n"
    "  info:\n    - s_nssai:\n        - sst: 1\n          dnn:\n            - internet\n"
    "  mbUpf:\n"
    "    - address: 127.0.0.7\n      taiList:\n" TAI_1
    "    - address: 127.0.0.8\n      taiList:\n" TAI_1 TAI_2 "      s_nssai:\n        - sst: 2\n          sd: 000002\n"
    "    - address: 127.0.0.9\n      dnn:\n        - mbs\n      s_nssai:\n        - sst: 1\n";

#define MBS_SESSIONS "/nmbsmf-mbssession/v1/mbs-sessions"
#define DISCOVERY "/nnrf-disc/v1/nf-instances"
#define CONTEXTS "/namf-mbs-bc/v1/mbs-contexts"

#define PLMN "\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}"
#define TAI(tac) "{" PLMN ",\"tac\":\"" tac "\"}"
#define AREA(tais) "{\"taiList\":[" tais "]}"

#define AMF_ID(n) "00000000-aaaa-41ed-8000-00000000000" n
#define AMF(n, tais) AMF_OF_SET(n, "00" n, tais)
#define AMF_OF_SET(n, set, tais) "{\"nfInstanceId\":\"" AMF_ID(n) "\",\"nfType\":\"AMF\",\"nfStatus\":\"REGISTERED\"," \
    "\"ipv4Addresses\":[\"127.0.1." n "\"],\"amfInfo\":{\"amfRegionId\":\"02\",\"amfSetId\":\"" set "\",\"guamiList\":[{" \
    PLMN ",\"amfId\":\"02004" n "\"}],\"taiList\":[" tais "]},\"nfServiceList\":{\"b\":{\"serviceInstanceId\":\"b\"," \
    "\"serviceName\":\"namf-mbs-bc\",\"versions\":[{\"apiVersionInUri\":\"v1\",\"apiFullVersion\":\"1.0.0\"}]," \
    "\"scheme\":\"http\",\"nfServiceStatus\":\"REGISTERED\",\"ipEndPoints\":[{\"ipv4Address\":\"127.0.1." n "\"," \
    "\"port\":7777}]}}}"
#define SEARCH_RESULT(amfs) "{\"validityPeriod\":3600,\"nfInstances\":[" amfs "]}"
#define AMF_CONTEXTS(n) "127.0.1." n ":7777" CONTEXTS

static char session_uri[128];
static char service_id[8];

/* Asks for an MBS session; returns the last octet of the address of the MB-UPF that it goes to, 0 for none */
static int create_session(const char *service_type, const char *rest)
{
    char body[1024];
    int upf = 0;
    cJSON *json = NULL;

    ogs_snprintf(body, sizeof(body), "{\"mbsSession\":{\"serviceType\":\"%s\",\"tmgiAllocReq\":true,\"mbsServInfo\":{"
            "\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9}}}}%s}}", service_type, rest);
    receive_request("POST", MBS_SESSIONS, body, NULL);
    if (num_of_pfcp_sent == 1)
        upf = be32toh(pfcp_sent[0].node->config_addr->sin.sin_addr.s_addr) & 0xff;
    mb_upf_accept_all();
    session_uri[0] = 0;
    if (answer.status == OGS_SBI_HTTP_STATUS_CREATED && answer.location) {
        ogs_cpystrn(session_uri, strstr(answer.location, MBS_SESSIONS), sizeof(session_uri));
        json = answer_json();
        ogs_cpystrn(service_id, jpath(json, "mbsSession.mbsSessionId.tmgi.mbsServiceId")->valuestring, sizeof(service_id));
        cJSON_Delete(json);
    }
    return upf;
}

static void release_session(void)
{
    receive_request("DELETE", session_uri, NULL, NULL);
    mb_upf_accept_all();
    forget_sent();
}

static int upf_of(const char *service_type, const char *rest)
{
    int upf = create_session(service_type, rest);

    if (session_uri[0])
        release_session();
    return upf;
}

/* TS 23.247 V19.3.0 clause 7.1.3: "the service area is taken into consideration for MB-UPF selection" */
static void test_mb_upf_selection(void)
{
    ogs_pfcp_node_t *node = NULL;
    int first, i;

#define SLICE(sst, sd) ",\"snssai\":{\"sst\":" sst sd "}"
    /* .7: TAC 1; .8: TAC 1 and 2, S-NSSAI 2/000002; .9: DNN mbs, S-NSSAI 1; .10 is not in smf.mbUpf */
    CHECK(upf_of("MULTICAST", ",\"mbsServiceArea\":" AREA(TAI("000001")) SLICE("3", "")) == 7);
    CHECK(upf_of("MULTICAST", ",\"mbsServiceArea\":" AREA(TAI("000001") "," TAI("000002")) SLICE("2", ",\"sd\":\"000002\"")) == 8);
    CHECK(upf_of("MULTICAST", ",\"mbsServiceArea\":" AREA(TAI("000002")) SLICE("1", "")) == 9);
    CHECK(upf_of("MULTICAST", ",\"mbsServiceArea\":" AREA(TAI("000003")) SLICE("1", "") ",\"dnn\":\"mbs\"") == 9);
    CHECK(upf_of("MULTICAST", ",\"mbsServiceArea\":" AREA(TAI("000003")) SLICE("1", "") ",\"dnn\":\"internet\"") == 0);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);
    CHECK(upf_of("MULTICAST", ",\"mbsServiceArea\":" AREA(TAI("000001") "," TAI("000002")) SLICE("2", "")) == 0);

    /* by turns between those that suit */
    first = upf_of("MULTICAST", ",\"mbsServiceArea\":" AREA(TAI("000001")) SLICE("1", ""));
    CHECK(first == 7 || first == 9);
    CHECK(upf_of("MULTICAST", ",\"mbsServiceArea\":" AREA(TAI("000001")) SLICE("1", "")) == (first == 7 ? 9 : 7));

    /* the one that is not associated is left out */
    node = ogs_list_first(&ogs_pfcp_self()->pfcp_peer_list);
    node->sm.state = (ogs_fsm_handler_t)smf_pfcp_state_will_associate;
    for (i = 0; i < 3; i++)
        CHECK(upf_of("MULTICAST", ",\"mbsServiceArea\":" AREA(TAI("000001")) SLICE("1", "")) == 9);
    node->sm.state = (ogs_fsm_handler_t)smf_pfcp_state_associated;
}

static const char *context_of(const char *ref, const char *amf)
{
    static char location[128];

    ogs_snprintf(location, sizeof(location), "http://127.0.1.%s:7777" CONTEXTS "/%s", amf, ref);
    return location;
}

/* The answer 201 Created of the AMF to its ContextCreate */
static void amf_accepts(const char *amf, const char *ref)
{
    char body[256], uri[64];
    sent_request_t *request = NULL;

    ogs_snprintf(uri, sizeof(uri), "127.0.1.%s:7777" CONTEXTS, amf);
    request = find_sent("POST", uri);
    CHECK(request != NULL);
    if (!request)
        return;
    ogs_snprintf(body, sizeof(body), "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"999\","
            "\"mnc\":\"70\"}}}}", service_id);
    answer_sent(request, OGS_SBI_HTTP_STATUS_CREATED, context_of(ref, amf), body);
}

static bool create_goes_to(const char *amf)
{
    char uri[64];

    ogs_snprintf(uri, sizeof(uri), "127.0.1.%s:7777" CONTEXTS, amf);
    return find_sent("POST", uri) != NULL;
}

static void amfs_found(const char *search_result)
{
    sent_request_t *request = find_sent("GET", DISCOVERY);

    CHECK(request && strstr(request->uri, "target-nf-type=AMF") && strstr(request->uri, "namf-mbs-bc"));
    if (request)
        answer_sent(request, OGS_SBI_HTTP_STATUS_OK, NULL, search_result);
}

/* TS 23.247 V19.3.0 clause 7.3.1 step 2: the selected AMFs are asked in parallel */
static void test_amf_selection(void)
{
    static const char all[] = SEARCH_RESULT(AMF("1", TAI("000001")) "," AMF("2", TAI("000002") "," TAI("000003")) ","
            AMF("3", TAI("000003")));

#define BROADCAST_AREA(tais) ",\"mbsServiceArea\":" AREA(tais) ",\"snssai\":{\"sst\":1}"
    forget_sent();
    CHECK(create_session("BROADCAST", BROADCAST_AREA(TAI("000001") "," TAI("000002") "," TAI("000003"))) == 9);
    CHECK(find_sent("POST", CONTEXTS) == NULL);
    amfs_found(all);
    CHECK(create_goes_to("1") && create_goes_to("2") && !create_goes_to("3"));
    amf_accepts("1", "11");
    amf_accepts("2", "22");
    CHECK(find_sent("GET", DISCOVERY) == NULL);

    /* TS 23.247 V19.3.0 clause 7.3.3 step 2: the area leaves TAC 1: its AMF releases, the other one updates */
    forget_sent();
    CHECK(receive_request("PATCH", session_uri, "[{\"op\":\"replace\",\"path\":\"/mbsServiceArea\",\"value\":"
                AREA(TAI("000003")) "}]", OGS_SBI_CONTENT_PATCH_TYPE) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(find_sent("DELETE", AMF_CONTEXTS("1") "/11") != NULL && find_sent("POST", AMF_CONTEXTS("2") "/22") != NULL);
    CHECK(find_sent("POST", AMF_CONTEXTS("1")) == NULL && find_sent("GET", DISCOVERY) == NULL);
    answer_sent(find_sent("DELETE", AMF_CONTEXTS("1") "/11"), OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);
    answer_sent(find_sent("POST", AMF_CONTEXTS("2") "/22"), OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);

    /* and goes back to it: that AMF gets a context again */
    forget_sent();
    CHECK(receive_request("PATCH", session_uri, "[{\"op\":\"replace\",\"path\":\"/mbsServiceArea\",\"value\":"
                AREA(TAI("000003") "," TAI("000001")) "}]", OGS_SBI_CONTENT_PATCH_TYPE) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(find_sent("POST", AMF_CONTEXTS("2") "/22") != NULL);
    amfs_found(all);
    CHECK(create_goes_to("1") && !create_goes_to("3"));
    amf_accepts("1", "12");
    forget_sent();

    /* the release reaches both */
    receive_request("DELETE", session_uri, NULL, NULL);
    CHECK(find_sent("DELETE", AMF_CONTEXTS("1") "/12") != NULL && find_sent("DELETE", AMF_CONTEXTS("2") "/22") != NULL);
    mb_upf_accept_all();
    forget_sent();
}

static void patch_area(const char *area)
{
    char body[512];

    ogs_snprintf(body, sizeof(body), "[{\"op\":\"replace\",\"path\":\"/mbsServiceArea\",\"value\":%s}]", area);
    CHECK(receive_request("PATCH", session_uri, body, OGS_SBI_CONTENT_PATCH_TYPE) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
}

/* TS 23.247 V19.3.0 clause 7.3.3 step 2 and clause 7.3.2 step 3: the changes and the release that an AMF misses while it has not
 * answered its ContextCreate reach it then */
static void test_amf_that_answers_late(void)
{
    static const char all[] = SEARCH_RESULT(AMF("1", TAI("000001")) "," AMF("2", TAI("000002") "," TAI("000003")));
    sent_request_t *request = NULL;
    ogs_pfcp_node_t *node = ogs_list_first(&ogs_pfcp_self()->pfcp_peer_list);
    int i;

    /* it stays, and the area has got a TAI of another one; the MB-UPF is the same, .9 */
    forget_sent();
    node->sm.state = (ogs_fsm_handler_t)smf_pfcp_state_will_associate;
    create_session("BROADCAST", BROADCAST_AREA(TAI("000001")));
    amfs_found(all);
    patch_area(AREA(TAI("000001") "," TAI("000002")));
    CHECK(find_sent("POST", "/update") == NULL && !create_goes_to("2"));
    amf_accepts("1", "14");
    request = find_sent("POST", AMF_CONTEXTS("1") "/14/update");
    CHECK(request && strstr(request->body, "000002"));
    amfs_found(all);
    CHECK(create_goes_to("2") && find_sent("DELETE", CONTEXTS) == NULL);

    /* the other one is not needed when it answers */
    patch_area(AREA(TAI("000001")));
    CHECK(find_sent("DELETE", CONTEXTS) == NULL);
    amf_accepts("2", "24");
    CHECK(find_sent("DELETE", AMF_CONTEXTS("2") "/24") != NULL && find_sent("POST", AMF_CONTEXTS("2")) == NULL);
    CHECK(find_sent("DELETE", AMF_CONTEXTS("1")) == NULL);
    release_session();
    node->sm.state = (ogs_fsm_handler_t)smf_pfcp_state_associated;

    /* the MBS session is being released, or has been, when it answers */
    for (i = 0; i < 2; i++) {
        create_session("BROADCAST", BROADCAST_AREA(TAI("000001")));
        amfs_found(all);
        receive_request("DELETE", session_uri, NULL, NULL);
        CHECK(find_sent("DELETE", CONTEXTS) == NULL);
        if (i)
            mb_upf_accept_all();
        amf_accepts("1", "15");
        CHECK(find_sent("DELETE", AMF_CONTEXTS("1") "/15") != NULL);
        mb_upf_accept_all();
        forget_sent();
    }
}

/* TS 23.247 V19.3.0 clause 7.3.3 step 2: the area leaves the TAI of an AMF and has it again before the AMF answers its
 * ContextRelease, or fails, or does not answer: it gets a context again */
static void test_amf_that_is_needed_again(void)
{
    static const char all[] = SEARCH_RESULT(AMF("1", TAI("000001")) "," AMF("2", TAI("000002") "," TAI("000003")));
    sent_request_t *request = NULL;
    int i;

    for (i = 0; i < 3; i++) {
        forget_sent();
        create_session("BROADCAST", BROADCAST_AREA(TAI("000001") "," TAI("000002")));
        amfs_found(all);
        amf_accepts("1", "16");
        amf_accepts("2", "26");
        patch_area(AREA(TAI("000002")));
        request = find_sent("DELETE", AMF_CONTEXTS("1") "/16");
        patch_area(AREA(TAI("000001") "," TAI("000002")));
        while (find_sent("GET", DISCOVERY))
            amfs_found(all);
        CHECK(request && !create_goes_to("1"));
        if (!request)
            continue;
        if (i == 1)
            time_out_sent(request);
        else if (i == 2)
            smf_mbs_amf_instance_lost(AMF_ID("1"));
        else
            answer_sent(request, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);
        amfs_found(all);
        CHECK(create_goes_to("1"));
        amf_accepts("1", "17");
        release_session();
    }
}

/* A context that is being released does not go to another AMF of the AMF set when its AMF fails */
static void test_leaving_amf_that_fails(void)
{
    static const char all[] = SEARCH_RESULT(AMF("1", TAI("000001")) "," AMF("2", TAI("000002") "," TAI("000003")) ","
            AMF_OF_SET("5", "001", TAI("000001")));
    const char *amf = NULL;

    forget_sent();
    create_session("BROADCAST", BROADCAST_AREA(TAI("000001") "," TAI("000002")));
    amfs_found(all);
    amf = create_goes_to("1") ? "1" : "5";
    amf_accepts(amf, "18");
    amf_accepts("2", "28");
    patch_area(AREA(TAI("000002")));
    CHECK(find_sent("DELETE", CONTEXTS "/18") != NULL);
    forget_sent();
    smf_mbs_amf_instance_lost(strcmp(amf, "1") ? AMF_ID("5") : AMF_ID("1"));
    CHECK(num_of_sent == 0);
    release_session();
}

/* A TAI that no AMF serves waits for one to register */
static void test_amf_that_registers_later(void)
{
    static const char notification[] = "{\"event\":\"NF_REGISTERED\",\"nfInstanceUri\":\"http://127.0.0.10:7777/nnrf-nfm/v1/"
        "nf-instances/" AMF_ID("4") "\",\"nfProfile\":" AMF("4", TAI("000004")) "}";

    CHECK(create_session("BROADCAST", BROADCAST_AREA(TAI("000001") "," TAI("000004"))) == 9);
    amfs_found(SEARCH_RESULT(AMF("1", TAI("000001"))));
    CHECK(create_goes_to("1") && !create_goes_to("2") && !create_goes_to("3"));
    amf_accepts("1", "13");
    CHECK(find_sent("GET", DISCOVERY) == NULL);
    receive_request("POST", "/nnrf-nfm/v1/nf-status-notify", notification, NULL);
    amfs_found(SEARCH_RESULT(AMF("4", TAI("000004"))));
    CHECK(create_goes_to("4") && !create_goes_to("1"));
    amf_accepts("4", "41");
    release_session();
}

int main(void)
{
    if (smf_test_setup(test_config) != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_mb_upf_selection();
    test_amf_selection();
    test_amf_that_answers_late();
    test_amf_that_is_needed_again();
    test_amf_that_registers_later();
    test_leaving_amf_that_fails();

    printf("smf-mbs-select: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
