/*
 * Unit test of case 8d4ebd368a00 (the SMF side): the SMF relays the User Plane Node Management Information Container (UMIC) between the PCF and the
 * UPF with the NW-TT. The UMIC that the PCF gives in the SmPolicyDecision (tsnBridgeManCont) goes to the UPF in the TSC Management Information IE of a
 * PFCP Session Modification Request, and the UMIC of the PFCP Session Modification Response goes to the PCF in the SmPolicyUpdateContextData
 * (tsnBridgeManCont, with the policy control request trigger TSN_BRIDGE_INFO), both as they are.
 *
 * TS 29.512 V19.7.0 clause 4.2.3.23: “The SMF always forwards the UMIC to the TSC user plane node functionality of the UPF/NW-TT.”
 * TS 29.512 V19.7.0 clause 4.2.4.23: “The SMF shall transparently forward to the PCF the UMIC encoded within the "tsnBridgeManCont" attribute”
 * TS 29.244 V19.6.0 clause 5.26.3.1: “The SMF may forward NW-TT related UMIC and/or PMIC(s) and/or related port number(s) to the UPF by sending a PFCP Session Modification Request to the UPF including the TSC Management Information IE.”
 *
 * The functions that need a peer are wrapped (ld --wrap): smf_5gc_pfcp_send_umic_request() and smf_sbi_send_smpolicycontrol_umic_report(). Runs on
 * its own with `meson test smf-umic`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-pfcp.h"
#include "ogs-gtp.h"
#include "ogs-sbi.h"
#include "context.h"
#include "metrics.h"
#include "n4-build.h"
#include "npcf-build.h"
#include "pfcp-path.h"
#include "sbi-path.h"
#include "umic.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

static struct {
    int to_upf, to_pcf;
    uint8_t umic[256];
    int len;
    char report[512];
} sent;

int __wrap_smf_5gc_pfcp_send_umic_request(smf_sess_t *sess);
void __wrap_smf_sbi_send_smpolicycontrol_umic_report(smf_sess_t *sess, const char *bridge_man_cont);

int __wrap_smf_5gc_pfcp_send_umic_request(smf_sess_t *sess)
{
    sent.to_upf++;
    sent.len = sess->umic.request_len;
    memcpy(sent.umic, sess->umic.request, sent.len);
    return OGS_OK;
}

void __wrap_smf_sbi_send_smpolicycontrol_umic_report(smf_sess_t *sess, const char *bridge_man_cont)
{
    sent.to_pcf++;
    snprintf(sent.report, sizeof(sent.report), "%s", bridge_man_cont);
}

static const char *test_config =
    "logger:\n"
    "  level: fatal\n"
    "global:\n"
    "  max:\n"
    "    ue: 64\n"
    "smf:\n"
    "  sbi:\n"
    "    server:\n"
    "      - address: 127.0.0.4\n"
    "        port: 7777\n"
    "  pfcp:\n"
    "    server:\n"
    "      - address: 127.0.0.4\n"
    "    client:\n"
    "      upf:\n"
    "        - address: 127.0.0.7\n"
    "  gtpc:\n"
    "    server:\n"
    "      - address: 127.0.0.4\n"
    "  gtpu:\n"
    "    server:\n"
    "      - address: 127.0.0.4\n"
    "  session:\n"
    "    - subnet: 10.45.0.0/16\n"
    "      gateway: 10.45.0.1\n"
    "  dns:\n"
    "    - 8.8.8.8\n";

static int smf_context_setup(void)
{
    char dir[256];
    char path[300];
    FILE *fp;
    const char *argv[] = { "smf-umic", "-c", path, NULL };
    const char *tmp = getenv("TMPDIR");

    snprintf(dir, sizeof(dir), "%s/smf-umic-test-XXXXXX", tmp && *tmp ? tmp : "/tmp");
    if (!mkdtemp(dir)) return OGS_ERROR;
    snprintf(path, sizeof(path), "%s/smf.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return OGS_ERROR;
    fputs(test_config, fp);
    fclose(fp);

    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) return OGS_ERROR;
    unlink(path);
    rmdir(dir);

    if (ogs_app_parse_local_conf("smf") != OGS_OK) return OGS_ERROR;
    smf_metrics_init();
    ogs_gtp_context_init(ogs_app()->pool.nf * OGS_MAX_NUM_OF_GTPU_RESOURCE);
    ogs_pfcp_context_init();
    ogs_sbi_context_init(OpenAPI_nf_type_SMF);
    smf_context_init();
    if (ogs_gtp_context_parse_config("smf", "upf") != OGS_OK) return OGS_ERROR;
    if (ogs_pfcp_context_parse_config("smf", "upf") != OGS_OK) return OGS_ERROR;
    if (ogs_sbi_context_parse_config("smf", "nrf", "scp") != OGS_OK) return OGS_ERROR;
    if (smf_context_parse_config() != OGS_OK) return OGS_ERROR;
    if (ogs_pfcp_ue_pool_generate() != OGS_OK) return OGS_ERROR;
    {
        ogs_socknode_t *node = ogs_list_first(&ogs_pfcp_self()->pfcp_list);
        if (!node) return OGS_ERROR;
        ogs_pfcp_self()->pfcp_addr = node->addr;
    }
    return OGS_OK;
}

static ogs_pfcp_node_t upf_node;
static int ue_counter;

static smf_sess_t *make_session(void)
{
    char supi[32];
    smf_ue_t *ue = NULL;
    smf_sess_t *sess = NULL;

    snprintf(supi, sizeof(supi), "imsi-00101%010d", ++ue_counter);
    ue = smf_ue_add_by_supi(supi);
    ogs_assert(ue);
    sess = smf_sess_add_by_psi(ue, 5);
    ogs_assert(sess);
    sess->session.name = ogs_strdup("internet");
    sess->session.session_type = OGS_PDU_SESSION_TYPE_IPV4;
    sess->upf_n4_seid = 0x1234;
    memset(&upf_node, 0, sizeof(upf_node));
    sess->pfcp_node = &upf_node;
    return sess;
}

/* a UMIC of the TSN AF: bytes with a zero and one above 0x7f, so that nothing takes it for a string */
static const uint8_t UMIC[] = { 0x01, 0x00, 0x03, 0x70, 0x00, 0x04, 0xff, 0x81, 0x00, 0x7c };

static char *umic_base64(void)
{
    char *out = ogs_calloc(1, ogs_base64_encoded_size(sizeof(UMIC)) + 1);

    ogs_assert(out);
    ogs_base64_encode_from_buffer(out, ogs_base64_encoded_size(sizeof(UMIC)) + 1, UMIC, sizeof(UMIC));
    return out;
}

static void test_the_umic_of_the_decision_goes_to_the_upf_as_it_is(void)
{
    smf_sess_t *sess = make_session();
    OpenAPI_sm_policy_decision_t decision;
    OpenAPI_bridge_management_container_t container;
    char *b64 = umic_base64();

    memset(&decision, 0, sizeof(decision));
    memset(&sent, 0, sizeof(sent));
    smf_umic_apply_decision(sess, &decision);               /* no UMIC in the decision: nothing goes */
    CHECK(sent.to_upf == 0);

    memset(&container, 0, sizeof(container));
    container.bridge_man_cont = b64;
    decision.tsn_bridge_man_cont = &container;
    smf_umic_apply_decision(sess, &decision);
    CHECK(sent.to_upf == 1);
    CHECK(sent.len == sizeof(UMIC) && memcmp(sent.umic, UMIC, sizeof(UMIC)) == 0);

    container.bridge_man_cont = (char *)"not base64 !!";    /* a UMIC that is no base64: nothing goes */
    memset(&sent, 0, sizeof(sent));
    smf_umic_apply_decision(sess, &decision);
    CHECK(sent.to_upf == 0);
    ogs_free(b64);
}

static ogs_pfcp_message_t *parsed(ogs_pkbuf_t *pkbuf, uint8_t type)
{
    ogs_pfcp_header_t h;

    if (!pkbuf) return NULL;
    memset(&h, 0, sizeof(h));
    h.version = 1;
    h.seid_presence = 1;
    h.type = type;
    h.length = htobe16(pkbuf->len + OGS_PFCP_HEADER_LEN - 4);
    ogs_pkbuf_push(pkbuf, OGS_PFCP_HEADER_LEN);
    memcpy(pkbuf->data, &h, OGS_PFCP_HEADER_LEN);
    return ogs_pfcp_parse_msg(pkbuf);
}

static void test_the_modification_request_has_the_umic_in_the_tsc_management_information(void)
{
    smf_sess_t *sess = make_session();
    ogs_pfcp_message_t *message;
    ogs_pfcp_xact_t xact;

    memset(&xact, 0, sizeof(xact));
    sess->umic.request = ogs_memdup(UMIC, sizeof(UMIC));
    sess->umic.request_len = sizeof(UMIC);
    message = parsed(smf_n4_build_umic_request(OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE, sess, &xact),
            OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE);
    CHECK(message != NULL);
    if (message) {
        ogs_pfcp_session_modification_request_t *req = &message->pfcp_session_modification_request;

        CHECK(req->tsc_management_information.presence);
        CHECK(req->tsc_management_information.user_plane_node_management_information_container.presence);
        CHECK(req->tsc_management_information.user_plane_node_management_information_container.len == sizeof(UMIC));
        CHECK(memcmp(req->tsc_management_information.user_plane_node_management_information_container.data, UMIC, sizeof(UMIC)) == 0);
        ogs_pfcp_message_free(message);
    }
    ogs_free(sess->umic.request);
    sess->umic.request = NULL;
}

static void test_the_umic_of_the_response_goes_to_the_pcf_when_the_trigger_is_armed(void)
{
    smf_sess_t *sess = make_session();
    ogs_pfcp_tlv_tsc_management_information_ie_within_pfcp_session_modification_response_t tsc;
    char *b64 = umic_base64();

    memset(&tsc, 0, sizeof(tsc));
    tsc.presence = 1;
    tsc.user_plane_node_management_information_container.presence = 1;
    tsc.user_plane_node_management_information_container.data = (void *)UMIC;
    tsc.user_plane_node_management_information_container.len = sizeof(UMIC);

    memset(&sent, 0, sizeof(sent));
    smf_umic_handle_response(sess, &tsc);                   /* TSN_BRIDGE_INFO is not armed by the PCF: nothing goes */
    CHECK(sent.to_pcf == 0);

    sess->policy.tsn_bridge_trigger = true;
    smf_umic_handle_response(sess, &tsc);
    CHECK(sent.to_pcf == 1);
    CHECK(strcmp(sent.report, b64) == 0);

    memset(&tsc, 0, sizeof(tsc));                           /* a response without the UMIC: nothing goes */
    memset(&sent, 0, sizeof(sent));
    smf_umic_handle_response(sess, &tsc);
    CHECK(sent.to_pcf == 0);
    ogs_free(b64);
}

static void test_the_update_to_the_pcf_has_the_trigger_and_the_umic(void)
{
    smf_sess_t *sess = make_session();
    ogs_sbi_request_t *request;
    cJSON *json, *triggers, *cont;
    char *b64 = umic_base64();

    sess->policy_association.resource_uri = ogs_strdup("http://127.0.0.9:7777/npcf-smpolicycontrol/v1/sm-policies/1");
    request = smf_npcf_smpolicycontrol_build_umic_update(sess, ogs_strdup(b64));
    CHECK(request != NULL);
    if (request) {
        json = cJSON_Parse(request->http.content);
        CHECK(json != NULL);
        if (json) {
            triggers = cJSON_GetObjectItem(json, "repPolicyCtrlReqTriggers");
            CHECK(cJSON_IsArray(triggers) && cJSON_GetArraySize(triggers) == 1 &&
                    strcmp(cJSON_GetStringValue(cJSON_GetArrayItem(triggers, 0)), "TSN_BRIDGE_INFO") == 0);
            cont = cJSON_GetObjectItem(json, "tsnBridgeManCont");
            CHECK(cont && strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(cont, "bridgeManCont")), b64) == 0);
            cJSON_Delete(json);
        }
        ogs_sbi_request_free(request);
    }
    ogs_free(b64);
}

int main(void)
{
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_the_umic_of_the_decision_goes_to_the_upf_as_it_is();
    test_the_modification_request_has_the_umic_in_the_tsc_management_information();
    test_the_umic_of_the_response_goes_to_the_pcf_when_the_trigger_is_armed();
    test_the_update_to_the_pcf_has_the_trigger_and_the_umic();

    printf("smf-umic: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
