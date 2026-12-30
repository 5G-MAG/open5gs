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
#include "mbs-nrf.h"
#include "mbs-restore.h"
#include "mbs-tmgi.h"

static const char *test_config =
    "logger:\n  level: fatal\n"
    "global:\n  max:\n    ue: 16\n    mbs:\n      mbs_sessions: 8\n"
    "smf:\n"
    "  serving:\n    - plmn_id:\n        mcc: 001\n        mnc: 01\n"
    "  sbi:\n    server:\n      - address: 127.0.0.4\n        port: 7777\n"
    "    client:\n      nrf:\n        - uri: http://127.0.0.10:7777\n"
    "  pfcp:\n    server:\n      - address: 127.0.0.4\n    client:\n      upf:\n        - address: 127.0.0.7\n"
    "  gtpc:\n    server:\n      - address: 127.0.0.4\n"
    "  gtpu:\n    server:\n      - address: 127.0.0.4\n"
    "  session:\n    - subnet: 10.45.0.0/16\n      gateway: 10.45.0.1\n"
    "  dns:\n    - 8.8.8.8\n"
    "  mbsContextRetryDelay: 60\n"
    "  mbsServiceArea:\n    taiList:\n"
    "      - plmn_id:\n          mcc: 001\n          mnc: 01\n        tac: \"000001\"\n"
    "      - plmn_id:\n          mcc: 001\n          mnc: 01\n        tac: \"000002\"\n"
    "  mbsInfo:\n    tmgiRange:\n      start: \"000100\"\n      end: \"000104\"\n"
    "    sharedTmgis:\n      - start: \"000102\"\n        end: \"000103\"\n      - start: \"000104\"\n        end: \"000104\"\n"
    "      - start: \"0a0000\"\n        end: \"0a00ff\"\n        plmn_id:\n          mcc: 002\n          mnc: 02\n"
    "    s_nssai:\n      - sst: 1\n        sd: \"000001\"\n        dnn:\n          - mbs\n"
    "  info:\n    - s_nssai:\n        - sst: 1\n          dnn:\n            - internet\n"
    "      tai:\n        - plmn_id:\n            mcc: 001\n            mnc: 01\n          tac: 1\n";

#define NF_INSTANCES "/nnrf-nfm/v1/nf-instances/"
#define MB_SMF (ogs_sbi_self()->collocated_instance)

static char mb_smf_path[128];

/* The keys of the configuration that the SMF does not know */
static int unknown_keys;

void __wrap_ogs_log_printf(ogs_log_level_e level, int id, ogs_err_t err, const char *file, int line, const char *func,
        int content_only, const char *format, ...);
void __wrap_ogs_log_printf(ogs_log_level_e level, int id, ogs_err_t err, const char *file, int line, const char *func,
        int content_only, const char *format, ...)
{
    va_list ap;

    if (!strncmp(format, "unknown key", strlen("unknown key")))
        unknown_keys++;
    va_start(ap, format);
    ogs_log_vprintf(level, id, err, file, line, func, content_only, format, ap);
    va_end(ap);
}

static int num_of_services_with_features(const cJSON *list, const char *name, const char *features)
{
    const cJSON *service = NULL;
    int num = 0;

    cJSON_ArrayForEach(service, list) {
        const char *value = cJSON_GetStringValue(cJSON_GetObjectItem(service, "supportedFeatures"));

        if (!strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(service, "serviceName")), name) &&
                (features ? value && !strcmp(value, features) : !value))
            num++;
    }
    return num;
}

/* Without a slice in smf.info, the default S-NSSAI is the first of smf.mbsInfo, and an MBS session is created with it */
static void test_default_s_nssai_of_mbs_info(void)
{
    ogs_sbi_nf_info_t *nf_info = ogs_list_first(&ogs_sbi_self()->nf_instance->nf_info_list);
    int num_of_slice = nf_info->smf.num_of_slice;

    CHECK(smf_mbs_default_s_nssai() == &nf_info->smf.slice[0].s_nssai);
    nf_info->smf.num_of_slice = 0;
    CHECK(smf_mbs_default_s_nssai()->sst == 1 && smf_mbs_default_s_nssai()->sd.v == 1);
    receive_request("POST", "/nmbsmf-mbssession/v1/mbs-sessions",
            "{\"mbsSession\":{\"tmgiAllocReq\":true,\"serviceType\":\"BROADCAST\",\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":"
            "{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9}}}}}}", NULL);
    mb_upf_accept_all();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED);
    if (answer.location)
        receive_request("DELETE", strstr(answer.location, "/nmbsmf-mbssession"), NULL, NULL);
    mb_upf_accept_all();
    forget_sent();
    CHECK(smf_tmgi_count() == 1);
    smf_tmgi_deallocate(ogs_list_first(&smf_self()->tmgi_list));
    nf_info->smf.num_of_slice = num_of_slice;
}

/* TS 29.510 V19.8.0 table 6.1.6.2.99-1: “the NF service consumer shall trigger a separate discovery procedure using the
 * nfType and nfInstanceId in the CollocatedNfInstance data type” (NOTE 1) */
static void test_mb_smf_is_registered_as_an_nf_of_its_own(void)
{
    ogs_sbi_nf_instance_t *self = ogs_sbi_self()->nf_instance;
    sent_request_t *request = NULL;
    char self_path[128];
    cJSON *json = NULL;

    ogs_sbi_nf_instance_build_default(self);
    smf_mbs_nrf_open();
    CHECK(MB_SMF && strcmp(MB_SMF->id, self->id) != 0);
    ogs_snprintf(self_path, sizeof(self_path), NF_INSTANCES "%s", self->id);
    ogs_snprintf(mb_smf_path, sizeof(mb_smf_path), NF_INSTANCES "%s", MB_SMF->id);

    ogs_sbi_nf_fsm_init(ogs_sbi_self()->nrf_instance);
    request = find_sent("PUT", self_path);
    CHECK(request != NULL);
    json = sent_json(request);
    CHECK(jstr_is(json, "nfType", "SMF"));
    CHECK(jstr_is(json, "collocatedNfInstances.0.nfInstanceId", MB_SMF->id));
    CHECK(jstr_is(json, "collocatedNfInstances.0.nfType", "MB_SMF"));
    cJSON_Delete(json);
    CHECK(find_sent("PUT", mb_smf_path) == NULL);
    answer_sent(request, OGS_SBI_HTTP_STATUS_CREATED, NULL, request->body);

    request = find_sent("PUT", mb_smf_path);
    CHECK(request != NULL);
    json = sent_json(request);
    CHECK(jstr_is(json, "nfType", "MB_SMF"));
    CHECK(jstr_is(json, "collocatedNfInstances.0.nfInstanceId", self->id));
    CHECK(cJSON_GetArraySize(jpath(json, "nfServiceList")) == 2);
    CHECK(num_of_services_with_features(jpath(json, "nfServiceList"), "nmbsmf-mbssession", "3") == 1);
    CHECK(num_of_services_with_features(jpath(json, "nfServiceList"), "nmbsmf-tmgi", NULL) == 1);
    CHECK(jstr_is(json, "mbSmfInfoList.1.tmgiRangeList.1.mbsServiceIdStart", "000100"));
    CHECK(jstr_is(json, "mbSmfInfoList.1.tmgiRangeList.1.mbsServiceIdEnd", "000104"));
    /* TS 23.247 V19.3.0 clause 6.18: “the MB-SMF includes those TMGIs in the NF profile it registers at the NRF” */
    CHECK(jstr_is(json, "mbSmfInfoList.1.tmgiRangeList.2.mbsServiceIdStart", "000102"));
    CHECK(jstr_is(json, "mbSmfInfoList.1.tmgiRangeList.2.mbsServiceIdEnd", "000103"));
    CHECK(jstr_is(json, "mbSmfInfoList.1.tmgiRangeList.2.plmnId.mcc", "001"));
    CHECK(jstr_is(json, "mbSmfInfoList.1.tmgiRangeList.4.mbsServiceIdStart", "0A0000"));
    CHECK(jstr_is(json, "mbSmfInfoList.1.tmgiRangeList.4.plmnId.mnc", "02"));
    CHECK(jnum_is(json, "mbSmfInfoList.1.sNssaiInfoList.1.sNssai.sst", 1));
    CHECK(jstr_is(json, "mbSmfInfoList.1.sNssaiInfoList.1.dnnInfoList.0.dnn", "mbs"));
    CHECK(jstr_is(json, "mbSmfInfoList.1.taiList.0.tac", "000001"));
    CHECK(jpath(json, "mbSmfInfoList.1.mbsSessionList") == NULL);
    cJSON_Delete(json);
    answer_sent(request, OGS_SBI_HTTP_STATUS_CREATED, NULL, request->body);
    forget_sent();
}

static void heartbeat(void)
{
    smf_event_t e;

    memset(&e, 0, sizeof(e));
    e.h.id = OGS_EVENT_SBI_TIMER;
    e.h.timer_id = OGS_TIMER_NF_INSTANCE_HEARTBEAT_INTERVAL;
    e.h.sbi.data = ogs_sbi_self()->nrf_instance;
    smf_state_operational(&smf_test_sm, &e);
}

static void test_mb_smf_heartbeat(void)
{
    sent_request_t *request = NULL;

    heartbeat();
    CHECK(num_of_sent == 2);
    request = find_sent("PATCH", mb_smf_path);
    CHECK(request && strstr(request->body, "/nfStatus"));
    /* TS 29.510 V19.8.0 clause 5.2.2.3.2: “is not found in the list of registered NF Instances in the NRF's database,
     * the NRF shall return "404 Not Found" status code” */
    answer_sent(request, OGS_SBI_HTTP_STATUS_NOT_FOUND, NULL, NULL);
    request = find_sent("PUT", mb_smf_path);
    CHECK(request != NULL);
    answer_sent(request, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, NULL, NULL);
    CHECK(find_sent("PUT", mb_smf_path) == NULL);

    /* not registered: the next heartbeat registers it */
    forget_sent();
    heartbeat();
    request = find_sent("PUT", mb_smf_path);
    CHECK(request != NULL);
    answer_sent(request, OGS_SBI_HTTP_STATUS_CREATED, NULL, request->body);
    forget_sent();
}

static smf_mbs_sess_t *new_session(ogs_tmgi_t *tmgi, const char *service_type, const char *tac)
{
    ogs_mbs_service_area_t *area = NULL;

    if (tac) {
        ogs_tai_t *tai = ogs_calloc(1, sizeof(*tai));

        area = ogs_calloc(1, sizeof(*area));
        area->tai_list = ogs_calloc(1, sizeof(*area->tai_list));
        ogs_plmn_id_build(&tai->plmn_id, 1, 1, 2);
        tai->tac = ogs_strdup(tac);
        ogs_list_add(area->tai_list, tai);
    }
    return smf_mbs_sess_create(tmgi, false, NULL, (char *)service_type, area, NULL, tac != NULL, NULL);
}

/* TS 23.247 V19.3.0 clause 7.1.2: "when a Multicast MBS session is created and the MBS Session ID is not yet included in the
 * MB-SMF profile, the MB-SMF updates its profile towards the NRF with the MB Session ID (i.e. TMGI or source specific IP
 * multicast address)" and "removing the MBS Session ID which is no longer served by the MB-SMF" */
static void test_sessions_served_are_registered(void)
{
    char *expiration = smf_tmgi_gen_expiration_time(60);
    ogs_tmgi_t *a = smf_tmgi_allocate(expiration), *b = smf_tmgi_allocate(expiration);
    smf_mbs_sess_t *sess_a = NULL, *part_1 = NULL, *part_2 = NULL, *broadcast = NULL;
    sent_request_t *request = NULL;
    cJSON *json = NULL;
    char path[64];

    /* allocated in the TMGI range, which has no more but the shared ones */
    CHECK(a && b && smf_tmgi_allocate(expiration) == NULL);
    CHECK(strcmp(a->mbs_service_id, "000100") == 0 || strcmp(a->mbs_service_id, "000101") == 0);

    broadcast = new_session(a, "BROADCAST", NULL);
    smf_mbs_nrf_session_created(broadcast);
    CHECK(num_of_sent == 0);
    smf_mbs_sess_release(broadcast);
    CHECK(num_of_sent == 0);

    sess_a = new_session(a, "MULTICAST", NULL);
    CHECK(num_of_sent == 0);
    smf_mbs_nrf_session_created(sess_a);
    CHECK(num_of_sent == 1);
    request = find_sent("PATCH", mb_smf_path);
    json = sent_json(request);
    CHECK(jstr_is(json, "0.op", "add") && jstr_is(json, "0.path", "/mbSmfInfoList/1/mbsSessionList"));
    ogs_snprintf(path, sizeof(path), "0.value.%d.mbsSessionId.tmgi.mbsServiceId", (int)sess_a->id);
    CHECK(jstr_is(json, path, a->mbs_service_id));
    ogs_snprintf(path, sizeof(path), "0.value.%d.mbsAreaSessions", (int)sess_a->id);
    CHECK(jpath(json, path) == NULL);
    cJSON_Delete(json);
    answer_sent(request, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);
    forget_sent();

    /* the parts of a location dependent session are areas of one entry */
    part_1 = new_session(b, "MULTICAST", "000001");
    smf_mbs_nrf_session_created(part_1);
    forget_sent();
    part_2 = new_session(b, "MULTICAST", "000002");
    smf_mbs_nrf_session_created(part_2);
    CHECK(num_of_sent == 1);
    json = sent_json(find_sent("PATCH", mb_smf_path));
    ogs_snprintf(path, sizeof(path), "/mbSmfInfoList/1/mbsSessionList/%d", (int)part_1->id);
    CHECK(jstr_is(json, "0.op", "add") && jstr_is(json, "0.path", path));
    CHECK(cJSON_GetArraySize(jpath(json, "0.value.mbsAreaSessions")) == 2);
    ogs_snprintf(path, sizeof(path), "0.value.mbsAreaSessions.%d.mbsServiceArea.taiList.0.tac", part_2->area_session_id);
    CHECK(jstr_is(json, path, "000002"));
    cJSON_Delete(json);
    forget_sent();

    smf_mbs_sess_release(sess_a);
    json = sent_json(find_sent("PATCH", mb_smf_path));
    CHECK(cJSON_GetArraySize(json) == 1 && jstr_is(json, "0.op", "remove"));
    cJSON_Delete(json);
    forget_sent();

    smf_mbs_sess_release(part_1);
    smf_mbs_sess_release(part_2);
    json = sent_json(&sent[num_of_sent - 1]);
    CHECK(jstr_is(json, "0.op", "remove") && jstr_is(json, "0.path", "/mbSmfInfoList/1/mbsSessionList"));
    cJSON_Delete(json);
    forget_sent();
    ogs_free(expiration);
}

static int create_with(const char *service_id, const char *mnc, const char *type_and_area)
{
    char body[512];

    ogs_snprintf(body, sizeof(body), "{\"mbsSession\":{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":"
            "\"0%s\",\"mnc\":\"%s\"}}},%s,\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":"
            "{\"5qi\":9}}}}}}", service_id, mnc, mnc, type_and_area);
    receive_request("POST", "/nmbsmf-mbssession/v1/mbs-sessions", body, NULL);
    mb_upf_accept_all();
    return answer.status;
}

#define BROADCAST "\"serviceType\":\"BROADCAST\""
#define PART(tac) BROADCAST ",\"locationDependent\":true,\"mbsServiceArea\":{\"taiList\":[{\"plmnId\":" \
    "{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"" tac "\"}]}"

/* TS 23.247 V19.3.0 clause 6.18: “The MB-SMF should be able to accept MBS session creation with TMGIs without prior allocation of those TMGIs.” */
static void test_tmgis_associated_in_a_shared_ng_ran(void)
{
    static const struct {
        const char *service_id, *mnc, *type_and_area;
        int status;
    } sessions[] = {
        { "000102", "01", BROADCAST, OGS_SBI_HTTP_STATUS_CREATED },
        { "000102", "01", BROADCAST, OGS_SBI_HTTP_STATUS_FORBIDDEN },
        { "000104", "01", PART("000001"), OGS_SBI_HTTP_STATUS_CREATED },
        { "000104", "01", PART("000002"), OGS_SBI_HTTP_STATUS_CREATED },
        { "0A0001", "02", BROADCAST, OGS_SBI_HTTP_STATUS_CREATED },
        { "000103", "01", "\"serviceType\":\"MULTICAST\"", OGS_SBI_HTTP_STATUS_NOT_FOUND },
        { "000103", "02", BROADCAST, OGS_SBI_HTTP_STATUS_NOT_FOUND },
        { "0A0001", "01", BROADCAST, OGS_SBI_HTTP_STATUS_NOT_FOUND },
        { "000105", "01", BROADCAST, OGS_SBI_HTTP_STATUS_NOT_FOUND },
    };
    char uri[OGS_ARRAY_SIZE(sessions)][128];
    int count = smf_tmgi_count();
    unsigned int i;

    memset(uri, 0, sizeof(uri));
    for (i = 0; i < OGS_ARRAY_SIZE(sessions); i++) {
        CHECK(create_with(sessions[i].service_id, sessions[i].mnc, sessions[i].type_and_area) == sessions[i].status);
        if (answer.location)
            ogs_cpystrn(uri[i], strstr(answer.location, "/nmbsmf-mbssession"), sizeof(uri[i]));
    }
    CHECK(smf_tmgi_count() == count + 3);

    /* one goes with its last MBS session, and is used again */
    for (i = 0; i < OGS_ARRAY_SIZE(sessions); i++) {
        if (!uri[i][0])
            continue;
        receive_request("DELETE", uri[i], NULL, NULL);
        mb_upf_accept_all();
    }
    CHECK(smf_tmgi_count() == count);
    CHECK(create_with("000102", "01", BROADCAST) == OGS_SBI_HTTP_STATUS_CREATED);
    if (answer.location)
        receive_request("DELETE", strstr(answer.location, "/nmbsmf-mbssession"), NULL, NULL);
    mb_upf_accept_all();
    forget_sent();
}

static void test_mb_smf_is_deregistered_with_the_smf(void)
{
    ogs_sbi_nf_fsm_fini(ogs_sbi_self()->nrf_instance);
    CHECK(find_sent("DELETE", mb_smf_path) != NULL);
    CHECK(find_sent("DELETE", ogs_sbi_self()->nf_instance->id) != NULL);
    forget_sent();
}

static void test_timers_end_with_the_smf(void)
{
    /* the TMGIs of the tests before are still allocated */
    smf_tmgi_expiry_schedule();
    CHECK(smf_tmgi_expiry_scheduled());
    CHECK(smf_mbs_schedule_context_retry());
    CHECK(smf_mbs_context_retry_scheduled());

    CHECK(smf_self()->mbs_service_area != NULL);
    smf_context_final();
    CHECK(smf_self()->mbs_service_area == NULL);
    CHECK(!smf_tmgi_expiry_scheduled());
    CHECK(!smf_mbs_context_retry_scheduled());
}

int main(void)
{
    if (smf_test_setup(test_config) != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    CHECK(unknown_keys == 0);

    test_default_s_nssai_of_mbs_info();
    test_mb_smf_is_registered_as_an_nf_of_its_own();
    test_mb_smf_heartbeat();
    test_sessions_served_are_registered();
    test_tmgis_associated_in_a_shared_ng_ran();
    test_mb_smf_is_deregistered_with_the_smf();
    test_timers_end_with_the_smf();

    printf("smf-mbs-nrf: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
