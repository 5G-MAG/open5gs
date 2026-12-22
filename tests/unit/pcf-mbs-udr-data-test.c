/*
 * Unit tests of the MBS Session policy control data of the UDR at the PCF (src/pcf/mbs-policy.c): the key of the UDR
 * resource and the policy authorization within what the data allows. They need no peer; tests/unit/udr-mbs-policy-test.c
 * is the UDR side of the retrieval.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test pcf-mbs-udr-data`. A test carries the
 * board case id of the sentence it checks in its name.
 */

#include <unistd.h>
#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "mbs-policy.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

#define CHECK_INT(expected, actual) do { \
    long e_ = (long)(expected), a_ = (long)(actual); \
    checks++; \
    if (e_ != a_) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: expected %ld got %ld\n", __FILE__, __LINE__, e_, a_); \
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

#define SSM "{\"ssm\":{\"sourceIpAddr\":{\"ipv4Addr\":\"10.0.0.1\"},\"destIpAddr\":{\"ipv4Addr\":\"232.1.1.1\"}}}"
#define TMGI "{\"tmgi\":{\"mbsServiceId\":\"000002\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}"
#define FLOW "\"mbsFlowDescs\":[\"permit out 17 from 10.0.0.1 to 232.1.1.1 5004\"]"
#define AUDIO_COMP(num, bw) \
    "\"" #num "\":{\"mbsMedCompNum\":" #num "," FLOW ",\"mbsMediaInfo\":{\"mbsMedType\":\"AUDIO\",\"maxReqMbsBwDl\":\"" bw "\"}}"
#define SERV_INFO(comps) "\"mbsServInfo\":{\"mbsMediaComps\":{" comps "}}"

static cJSON *json_or_die(const char *json)
{
    cJSON *item = cJSON_Parse(json);

    if (!item) {
        fprintf(stderr, "bad test JSON: %s\n", json);
        exit(2);
    }
    return item;
}

static OpenAPI_mbs_session_id_t *session_id(const char *json)
{
    cJSON *item = json_or_die(json);
    OpenAPI_mbs_session_id_t *data = OpenAPI_mbs_session_id_parseFromJSON(item);

    cJSON_Delete(item);
    if (!data) {
        fprintf(stderr, "test JSON is not an MbsSessionId: %s\n", json);
        exit(2);
    }
    return data;
}

static OpenAPI_mbs_policy_ctxt_data_t *policy_ctxt(const char *json)
{
    cJSON *item = json_or_die(json);
    OpenAPI_mbs_policy_ctxt_data_t *data = OpenAPI_mbs_policy_ctxt_data_parseFromJSON(item);

    cJSON_Delete(item);
    if (!data) {
        fprintf(stderr, "test JSON is not an MbsPolicyCtxtData: %s\n", json);
        exit(2);
    }
    return data;
}

static OpenAPI_mbs_app_session_ctxt_t *app_ctxt(const char *json)
{
    cJSON *item = json_or_die(json);
    OpenAPI_mbs_app_session_ctxt_t *data = OpenAPI_mbs_app_session_ctxt_parseFromJSON(item);

    cJSON_Delete(item);
    if (!data) {
        fprintf(stderr, "test JSON is not an MbsAppSessionCtxt: %s\n", json);
        exit(2);
    }
    return data;
}

static OpenAPI_mbs_sess_pol_ctrl_data_t *udr_data(const char *json)
{
    cJSON *item = json_or_die(json);
    OpenAPI_mbs_sess_pol_ctrl_data_t *data = OpenAPI_mbs_sess_pol_ctrl_data_parseFromJSON(item);

    cJSON_Delete(item);
    if (!data) {
        fprintf(stderr, "test JSON is not an MbsSessPolCtrlData: %s\n", json);
        exit(2);
    }
    return data;
}

static OpenAPI_mbs_service_info_t *service_info(const char *json)
{
    cJSON *item = json_or_die(json);
    OpenAPI_mbs_service_info_t *data = OpenAPI_mbs_service_info_parseFromJSON(item);

    cJSON_Delete(item);
    if (!data) {
        fprintf(stderr, "test JSON is not an MbsServiceInfo: %s\n", json);
        exit(2);
    }
    return data;
}

/* The policy authorization of a service information with the data of the UDR; the result of the authorization */
static pcf_mbs_result_e authorize(const char *info_json, const char *udr_json)
{
    OpenAPI_mbs_service_info_t *info = service_info(info_json);
    OpenAPI_mbs_sess_pol_ctrl_data_t *udr = udr_json ? udr_data(udr_json) : NULL;
    OpenAPI_mbs_policy_decision_t *decision = NULL;
    cJSON *acceptable = NULL;
    pcf_mbs_result_e result = pcf_mbs_policy_authorize_with(info, udr, NULL, &decision, &acceptable);

    if (decision) OpenAPI_mbs_policy_decision_free(decision);
    if (acceptable) cJSON_Delete(acceptable);
    OpenAPI_mbs_service_info_free(info);
    if (udr) OpenAPI_mbs_sess_pol_ctrl_data_free(udr);
    return result;
}

/*
 * TS 29.513 V19.7.0 clause 5.7.2: “5. The PCF may retrieve MBS Session policy control data for the MBS session from the UDR. It invokes for this purpose the Nudr_DataRepository_Query service operation by sending an HTTP GET request to the "MBSSessionPolicyControlData" resource as specified in 3GPP TS 29.519 [12].” (case ff04451cc307)
 * TS 29.519 V19.9.0 Table 5.2.16.2-1: “polSessionId | MbsSessPolDataId | Represents the identifier of the MBS Session Policy Control Data.” (case 0aba2bb561be)
 */
static void test_udr_key_ff04451cc307(void)
{
    OpenAPI_mbs_session_id_t *ssm = session_id(SSM), *tmgi = session_id(TMGI);
    char *key;

    /* the identifier of the data is an MbsSessPolDataId: the SSM of the session, as it is on the wire */
    key = pcf_mbs_udr_key(ssm, NULL, 0);
    CHECK(key != NULL);
    if (key) CHECK_STR("{\"mbsSessionId\":" SSM "}", key);
    ogs_free(key);

    /* the afAppId of the service information is the other way to name the data */
    key = pcf_mbs_udr_key(ssm, "video-app", 1);
    CHECK(key != NULL);
    if (key) CHECK_STR("{\"afAppId\":\"video-app\"}", key);
    ogs_free(key);

    /* what is not named by an SSM is not looked up by the SSM, and an empty afAppId names nothing */
    CHECK(pcf_mbs_udr_key(tmgi, NULL, 0) == NULL);
    CHECK(pcf_mbs_udr_key(ssm, NULL, 1) == NULL);
    CHECK(pcf_mbs_udr_key(ssm, "", 1) == NULL);
    CHECK(pcf_mbs_udr_key(NULL, NULL, 0) == NULL);

    OpenAPI_mbs_session_id_free(ssm);
    OpenAPI_mbs_session_id_free(tmgi);
}

/*
 * TS 29.537 V19.4.0 clause 5.2.2.2.2: “- the PCF shall then perform MBS policy authorization based on the received MBS Service Information, the operator policies that are pre-configured at the PCF and the MBS Session policy control data retrieved from the UDR, if any;” (case ee7638a3f1a9)
 * TS 29.537 V19.4.0 clause 5.3.2.2.2: “- the PCF shall perform MBS policy authorization based on the MBS Service Information received from the NF service consumer and the operator policies that are pre-configured at the PCF and/or the MBS Session policy control data retrieved from the UDR. Then:” (case 76a4f9a18651)
 * TS 29.537 V19.4.0 clause 5.3.2.3.2: “- the PCF shall perform MBS policy authorization based on the requested modifications to the MBS Service Information received from the NF service consumer and the operator policies that are pre-configured at the PCF and/or the MBS session policy control data retrieved from the UDR. Then:” (case fc0ed4ec6de9)
 * TS 29.519 V19.9.0 Table 5.4.2.31-1: “5qis | array(5Qi) | O | 1..N | Contains the list of allowed 5QI(s) for an MBS PCC rule of the MBS Session. |” (case ba9af3a486ed)
 * TS 29.519 V19.9.0 Table 5.4.2.31-1: “maxMbsSessionAmbr | BitRate | O | 0..1 | Contains the maximum MBS Session-AMBR for all non-GBR QoS flows of an MBS session in the downlink. |” (case 9d60d18e2abd)
 * TS 29.519 V19.9.0 Table 5.4.2.31-1: “maxGbr | BitRate | O | 0..1 | Contains the maximum aggregated bitrate that can be provided across all the GBR QoS Flows for an MBS session in the downlink. |” (case 4b74a1ac9de8)
 */
static void test_udr_data_authorization_ee7638a3f1a9(void)
{
    const char *ambr = "{\"mbsMediaComps\":{" AUDIO_COMP(1, "1 Mbps") "},\"mbsSessionAmbr\":\"8 Mbps\"}";

    /* without data of the UDR, the operator policies alone decide */
    CHECK_INT(PCF_MBS_OK, authorize("{\"mbsMediaComps\":{" AUDIO_COMP(1, "1 Mbps") "}}", NULL));

    /* the 5QIs allowed: the audio component is derived with 5QI 1 */
    CHECK_INT(PCF_MBS_OK, authorize("{\"mbsMediaComps\":{" AUDIO_COMP(1, "1 Mbps") "}}", "{\"5qis\":[1,2]}"));
    CHECK_INT(PCF_MBS_SERVICE_INFO_NOT_AUTHORIZED, authorize("{\"mbsMediaComps\":{" AUDIO_COMP(1, "1 Mbps") "}}", "{\"5qis\":[2,4]}"));

    /* the maximum aggregated GBR: the sum of the guaranteed bit rates of the GBR QoS flows */
    CHECK_INT(PCF_MBS_OK, authorize("{\"mbsMediaComps\":{" AUDIO_COMP(1, "1 Mbps") "}}", "{\"maxGbr\":\"2 Mbps\"}"));
    CHECK_INT(PCF_MBS_OK, authorize("{\"mbsMediaComps\":{" AUDIO_COMP(1, "1 Mbps") "," AUDIO_COMP(2, "1 Mbps") "}}",
            "{\"maxGbr\":\"2 Mbps\"}"));
    CHECK_INT(PCF_MBS_SERVICE_INFO_NOT_AUTHORIZED,
            authorize("{\"mbsMediaComps\":{" AUDIO_COMP(1, "1500 Kbps") "," AUDIO_COMP(2, "1500 Kbps") "}}", "{\"maxGbr\":\"2 Mbps\"}"));

    /* the maximum MBS Session-AMBR: what the request asks above it is not authorized, and within it is */
    CHECK_INT(PCF_MBS_SERVICE_INFO_NOT_AUTHORIZED, authorize(ambr, "{\"maxMbsSessionAmbr\":\"4 Mbps\"}"));
    CHECK_INT(PCF_MBS_OK, authorize(ambr, "{\"maxMbsSessionAmbr\":\"8 Mbps\"}"));
    CHECK_INT(PCF_MBS_OK, authorize(ambr, NULL));
}

/*
 * TS 29.537 V19.4.0 clause 5.2.2.2.2: “- if MBS Service Information is provided but is not authorized, the PCF shall reject the request with an HTTP "403 Forbidden" status code including the MbsExtProblemDetails data structure that shall contain:” (case 403 not authorized)
 */
static void test_udr_data_in_the_operations_ee7638a3f1a9(void)
{
    pcf_mbs_answer_t answer;
    OpenAPI_mbs_app_session_ctxt_t *ctx;
    OpenAPI_mbs_sess_pol_ctrl_data_t *udr;
    char *id;

    /* Create of a context within the data: 201 */
    udr = udr_data("{\"maxGbr\":\"2 Mbps\"}");
    ctx = app_ctxt("{\"mbsSessionId\":" SSM "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}");
    memset(&answer, 0, sizeof(answer));
    pcf_mbs_appctx_create_with(ctx, udr, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_CREATED, answer.status);
    id = answer.appctx ? ogs_strdup(answer.appctx->id) : NULL;
    CHECK(id != NULL);
    pcf_mbs_answer_clear(&answer);
    OpenAPI_mbs_app_session_ctxt_free(ctx);

    /* Update of it above the data: 403, and the context keeps what it had */
    if (id) {
        OpenAPI_mbs_app_session_ctxt_patch_t *patch;
        cJSON *item = json_or_die("{" SERV_INFO(AUDIO_COMP(1, "3 Mbps")) "}");

        patch = OpenAPI_mbs_app_session_ctxt_patch_parseFromJSON(item);
        cJSON_Delete(item);
        CHECK(patch != NULL);
        if (patch) {
            memset(&answer, 0, sizeof(answer));
            pcf_mbs_appctx_update_with(id, patch, udr, &answer);
            CHECK_INT(OGS_SBI_HTTP_STATUS_FORBIDDEN, answer.status);
            if (answer.cause) CHECK_STR("MBS_SERVICE_INFO_NOT_AUTHORIZED", answer.cause);
            pcf_mbs_answer_clear(&answer);
            OpenAPI_mbs_app_session_ctxt_patch_free(patch);
        }
        memset(&answer, 0, sizeof(answer));
        pcf_mbs_appctx_delete(id, &answer);
        pcf_mbs_answer_clear(&answer);
        ogs_free(id);
    }
    OpenAPI_mbs_sess_pol_ctrl_data_free(udr);

    /* Create above the data: 403 and no context */
    udr = udr_data("{\"maxGbr\":\"500 Kbps\"}");
    ctx = app_ctxt("{\"mbsSessionId\":" SSM "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}");
    memset(&answer, 0, sizeof(answer));
    pcf_mbs_appctx_create_with(ctx, udr, &answer);
    CHECK_INT(OGS_SBI_HTTP_STATUS_FORBIDDEN, answer.status);
    CHECK(answer.appctx == NULL);
    pcf_mbs_answer_clear(&answer);
    OpenAPI_mbs_app_session_ctxt_free(ctx);

    /* the same for an MBS Policy Association created by the MB-SMF with service information */
    {
        OpenAPI_mbs_policy_ctxt_data_t *request = policy_ctxt("{\"mbsSessionId\":" SSM "," SERV_INFO(AUDIO_COMP(1, "1 Mbps")) "}");

        memset(&answer, 0, sizeof(answer));
        pcf_mbs_policy_create_with(request, udr, &answer);
        CHECK_INT(OGS_SBI_HTTP_STATUS_FORBIDDEN, answer.status);
        CHECK(answer.policy == NULL);
        pcf_mbs_answer_clear(&answer);
        OpenAPI_mbs_policy_ctxt_data_free(request);
    }
    OpenAPI_mbs_sess_pol_ctrl_data_free(udr);
}

int main(void)
{
    char dir[] = "/tmp/pcf-mbs-udr-data-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "pcf-mbs-udr-data", "-c", path, NULL };

    if (!mkdtemp(dir)) return 2;
    snprintf(path, sizeof(path), "%s/pcf.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return 2;
    fputs("logger:\n  level: error\n", fp);
    fclose(fp);
    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) {
        fprintf(stderr, "FAIL: cannot initialise the application\n");
        return 2;
    }
    unlink(path);
    rmdir(dir);

    pcf_mbs_policy_init();
    ogs_log_install_domain(&__ogs_sbi_domain, "sbi", OGS_LOG_ERROR);
    ogs_sbi_message_init(32, 32);

    test_udr_key_ff04451cc307();
    test_udr_data_authorization_ee7638a3f1a9();
    test_udr_data_in_the_operations_ee7638a3f1a9();

    ogs_sbi_message_final();
    pcf_mbs_policy_final();
    printf("pcf-mbs-udr-data: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
