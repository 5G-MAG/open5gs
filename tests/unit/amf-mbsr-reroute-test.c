/*
 * Unit tests of the Initial AMF side of the Registration with AMF re-allocation for an MBSR (a mobile IAB-MT): the
 * RegistrationContextContainer and the N1MessageNotification that carry the Registration Request to the target AMF, with the
 * MBSR node indication set from what the 5G-AN said.
 *
 * Case of board 84 (card 526): 690f7f6aa07d (shall), TS 29.518 clause 6.1.6.2.20, attribute mbsrNodeInd. The builders are
 * checked on their JSON; the decision to reroute (the answer of the NSSF) and the sending of the notification are not part
 * of this case.
 *
 * Self-contained (its own main): `meson test amf-mbsr-reroute`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "namf-reroute.h"
#include "metrics.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

static const char *test_config =
    "logger:\n"
    "  level: error\n"
    "global:\n"
    "  max:\n"
    "    ue: 64\n"
    "amf:\n"
    "  sbi:\n"
    "    server:\n"
    "      - address: 127.0.0.5\n"
    "        port: 7777\n"
    "    client:\n"
    "      nrf:\n"
    "        - uri: http://127.0.0.201:7777\n"
    "  ngap:\n"
    "    server:\n"
    "      - address: 127.0.0.5\n"
    "  guami:\n"
    "    - plmn_id:\n"
    "        mcc: 999\n"
    "        mnc: 70\n"
    "      amf_id:\n"
    "        region: 2\n"
    "        set: 1\n"
    "  tai:\n"
    "    - plmn_id:\n"
    "        mcc: 999\n"
    "        mnc: 70\n"
    "      tac: 1\n"
    "  plmn_support:\n"
    "    - plmn_id:\n"
    "        mcc: 999\n"
    "        mnc: 70\n"
    "      s_nssai:\n"
    "        - sst: 1\n"
    "  security:\n"
    "    integrity_order : [ NIA2, NIA1, NIA0 ]\n"
    "    ciphering_order : [ NEA0, NEA1, NEA2 ]\n"
    "  network_name:\n"
    "    full: Open5GS\n"
    "    short: Next\n"
    "  amf_name: open5gs-amf-test\n"
    "  time:\n"
    "    t3512:\n"
    "      value: 540\n";

static int amf_context_setup(void)
{
    const char *tmp = getenv("TMPDIR");
    char dir[256];
    char path[300];
    FILE *fp;
    const char *argv[] = { "amf-mbsr-reroute", "-c", path, NULL };

    snprintf(dir, sizeof(dir), "%s/amf-mbsr-reroute-test-XXXXXX", tmp && *tmp ? tmp : ".");
    if (!mkdtemp(dir)) return OGS_ERROR;
    snprintf(path, sizeof(path), "%s/amf.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return OGS_ERROR;
    fputs(test_config, fp);
    fclose(fp);

    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) return OGS_ERROR;
    unlink(path);
    rmdir(dir);

    if (ogs_app_parse_local_conf("amf") != OGS_OK) return OGS_ERROR;
    amf_metrics_init();
    ogs_sbi_context_init(OpenAPI_nf_type_AMF);
    amf_context_init();
    if (ogs_sbi_context_parse_config("amf", "nrf", "scp") != OGS_OK) return OGS_ERROR;
    if (amf_context_parse_config() != OGS_OK) return OGS_ERROR;
    return OGS_OK;
}

/* An NG-RAN node connected to the AMF, with its own association */
static amf_gnb_t *add_gnb(uint32_t gnb_id, uint16_t port)
{
    ogs_sockaddr_t *addr = ogs_calloc(1, sizeof(*addr));
    amf_gnb_t *gnb;

    addr->ogs_sa_family = AF_INET;
    addr->ogs_sin_port = htobe16(port);
    gnb = amf_gnb_add(ogs_sock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP), addr);
    ogs_assert(gnb);
    gnb->max_num_of_ostreams = 2;
    ogs_plmn_id_build(&gnb->plmn_id, 999, 70, 2);
    CHECK(amf_gnb_set_gnb_id(gnb, gnb_id, 22) == OGS_OK);
    /* the gNB ID bit string of the NG SETUP REQUEST: its 22 bits start at the first bit of the first byte */
    gnb->gnb_id_buf[0] = (gnb_id << 10) >> 24;
    gnb->gnb_id_buf[1] = (gnb_id << 10) >> 16;
    gnb->gnb_id_buf[2] = (gnb_id << 10) >> 8;
    gnb->gnb_id_buf[3] = (gnb_id << 10);
    gnb->gnb_id_bit_length = 22;
    return gnb;
}

/* The UE of an NG-RAN node that is (or is not) an MBSR, with the location of its Initial UE Message */
static ran_ue_t *add_ue(amf_gnb_t *gnb, uint64_t ran_ue_ngap_id, bool mobile_iab_node)
{
    ran_ue_t *ran_ue = ran_ue_add(gnb, ran_ue_ngap_id);

    ogs_assert(ran_ue);
    ran_ue->mobile_iab_node = mobile_iab_node;
    ogs_plmn_id_build(&ran_ue->saved.nr_tai.plmn_id, 999, 70, 2);
    ran_ue->saved.nr_tai.tac.v = 1;
    ogs_plmn_id_build(&ran_ue->saved.nr_cgi.plmn_id, 999, 70, 2);
    ran_ue->saved.nr_cgi.cell_id = 0x1234;
    return ran_ue;
}

static OpenAPI_ue_context_t *new_ue_context(const char *supi)
{
    OpenAPI_ue_context_t *ue_context = ogs_calloc(1, sizeof(*ue_context));

    ogs_assert(ue_context);
    ue_context->supi = ogs_strdup(supi);
    return ue_context;
}

static cJSON *item(cJSON *json, const char *name)
{
    return json ? cJSON_GetObjectItemCaseSensitive(json, name) : NULL;
}

/* The M and C attributes of the container that the Initial AMF knows, in the JSON that goes on the wire */
static void check_mandatory(cJSON *json, uint64_t ran_ue_ngap_id, const char *gnb_value)
{
    cJSON *an_type = item(json, "anType"), *n2_ap_id = item(json, "anN2ApId"), *ran_node_id = item(json, "ranNodeId");
    cJSON *amf_name = item(json, "initialAmfName"), *location = item(json, "userLocation");
    cJSON *ue_context = item(json, "ueContext"), *ipv4 = item(json, "anN2IPv4Addr");

    CHECK(cJSON_IsString(an_type) && !strcmp(an_type->valuestring, "3GPP_ACCESS"));
    CHECK(cJSON_IsNumber(n2_ap_id) && (uint64_t)n2_ap_id->valuedouble == ran_ue_ngap_id);
    CHECK(item(ran_node_id, "gNbId") != NULL);
    CHECK(cJSON_IsString(item(item(ran_node_id, "gNbId"), "gNBValue")) &&
            !strcmp(item(item(ran_node_id, "gNbId"), "gNBValue")->valuestring, gnb_value));
    CHECK(cJSON_IsString(amf_name) && !strcmp(amf_name->valuestring, "open5gs-amf-test"));
    CHECK(item(location, "nrLocation") != NULL);
    CHECK(item(item(location, "nrLocation"), "tai") != NULL);
    CHECK(item(item(location, "nrLocation"), "ncgi") != NULL);
    CHECK(cJSON_IsString(item(ue_context, "supi")));
    CHECK(cJSON_IsString(ipv4));
}

/* TS 29.518 V19.8.0 clause 6.1.6.2.20: “This IE shall contain the MBSR Node Indication, if received from the 5G-AN.”
 *
 * TS 29.518 V19.8.0 clause 6.1.6.2.20: “This IE shall be absent when mbsrNodeInd exists and is set to true.” */
static void test_690f7f6aa07d_initial_amf_sets_mbsr_node_ind_for_an_mbsr(void)
{
    amf_gnb_t *gnb = add_gnb(0x100, 4301);
    ran_ue_t *ran_ue = add_ue(gnb, 5, true);
    OpenAPI_registration_context_container_t *container;
    cJSON *json;

    container = amf_namf_comm_build_registration_context_container(ran_ue, new_ue_context("imsi-999700000000101"));
    CHECK(container != NULL);
    if (!container)
        return;
    json = OpenAPI_registration_context_container_convertToJSON(container);
    CHECK(json != NULL);
    if (json) {
        CHECK(cJSON_IsTrue(item(json, "mbsrNodeInd")));
        CHECK(item(json, "iabNodeInd") == NULL);
        check_mandatory(json, 5, "000100");
        cJSON_Delete(json);
    }
    OpenAPI_registration_context_container_free(container);
}

/* TS 29.518 V19.8.0 clause 6.1.6.2.20: “When present, it shall be set as follows: - true: 5G-AN is an MBSR Node. - false
 * (default): 5G-AN is not an MBSR Node.”: a 5G-AN that did not say it is an MBSR is not given the indication as true */
static void test_690f7f6aa07d_initial_amf_does_not_set_mbsr_node_ind_for_another_ran_node(void)
{
    amf_gnb_t *gnb = add_gnb(0x200, 4302);
    ran_ue_t *ran_ue = add_ue(gnb, 6, false);
    OpenAPI_registration_context_container_t *container;
    cJSON *json;

    container = amf_namf_comm_build_registration_context_container(ran_ue, new_ue_context("imsi-999700000000102"));
    CHECK(container != NULL);
    if (!container)
        return;
    json = OpenAPI_registration_context_container_convertToJSON(container);
    CHECK(json != NULL);
    if (json) {
        CHECK(!cJSON_IsTrue(item(json, "mbsrNodeInd")));
        CHECK(item(json, "iabNodeInd") == NULL);
        check_mandatory(json, 6, "000200");
        cJSON_Delete(json);
    }
    OpenAPI_registration_context_container_free(container);

    /* the UeContext is mandatory: without it there is no container */
    CHECK(amf_namf_comm_build_registration_context_container(ran_ue, NULL) == NULL);
}

/* TS 29.518 V19.8.0 clause 6.1.6.2.16: registrationCtxtContainer: “If the N1 message notified is of type 5GMM (i.e. during
 * Registration with AMF re-allocation procedure), the NF Service Producer (e.g. AMF) shall include this IE, if available.” */
static void test_690f7f6aa07d_n1_message_notification_carries_the_container_of_an_mbsr(void)
{
    amf_gnb_t *gnb = add_gnb(0x300, 4303);
    ran_ue_t *ran_ue = add_ue(gnb, 7, true);
    OpenAPI_n1_message_notification_t *notification;
    cJSON *json, *n1_container, *container;

    notification = amf_namf_comm_build_n1_message_notification(ran_ue, new_ue_context("imsi-999700000000103"), "n1Msg");
    CHECK(notification != NULL);
    if (!notification)
        return;
    json = OpenAPI_n1_message_notification_convertToJSON(notification);
    CHECK(json != NULL);
    if (json) {
        n1_container = item(json, "n1MessageContainer");
        container = item(json, "registrationCtxtContainer");
        CHECK(cJSON_IsString(item(n1_container, "n1MessageClass")) &&
                !strcmp(item(n1_container, "n1MessageClass")->valuestring, "5GMM"));
        CHECK(cJSON_IsString(item(item(n1_container, "n1MessageContent"), "contentId")) &&
                !strcmp(item(item(n1_container, "n1MessageContent"), "contentId")->valuestring, "n1Msg"));
        CHECK(item(json, "n1NotifySubscriptionId") == NULL);
        CHECK(container != NULL);
        CHECK(cJSON_IsTrue(item(container, "mbsrNodeInd")));
        CHECK(item(container, "iabNodeInd") == NULL);
        cJSON_Delete(json);
    }
    OpenAPI_n1_message_notification_free(notification);
}

int main(void)
{
    if (amf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the AMF context\n");
        return 2;
    }

    test_690f7f6aa07d_initial_amf_sets_mbsr_node_ind_for_an_mbsr();
    test_690f7f6aa07d_initial_amf_does_not_set_mbsr_node_ind_for_another_ran_node();
    test_690f7f6aa07d_n1_message_notification_carries_the_container_of_an_mbsr();

    amf_context_final();
    ogs_sbi_context_final();
    amf_metrics_final();
    ogs_app_terminate();

    printf("amf-mbsr-reroute: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
