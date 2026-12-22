/*
 * Unit test of the DISTRIBUTION SETUP REQUEST handling of the AMF (src/amf/ngap-handler.c, nmbsmf-build.c): the MBS
 * Distribution Setup Request Transfer that the NG-RAN node sends is relayed as the N2 MBS Session Management Container
 * of the Nmbsmf_MBSSession_ContextUpdate request to the MB-SMF.
 *
 * Case of board 84: 100700fd9314 (card 454, shall: the n2MbsSmInfo of the ContextUpdate request, for the setup).
 *
 * Self-contained (its own main): `meson test amf-mbs-distribution-setup`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "ngap-build.h"
#include "ngap-handler.h"
#include "nmbsmf-build.h"
#include "sbi-path.h"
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
    char dir[] = "/tmp/amf-mbs-distribution-setup-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "amf-mbs-distribution-setup", "-c", path, NULL };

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


static ogs_tmgi_t make_tmgi(const char *service_id)
{
    ogs_tmgi_t tmgi;

    memset(&tmgi, 0, sizeof(tmgi));
    tmgi.mbs_service_id = (char *)service_id;
    ogs_plmn_id_build(&tmgi.plmn_id, 999, 70, 2);
    return tmgi;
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
    ogs_plmn_id_build(&gnb->plmn_id, 999, 70, 2);
    gnb->gnb_id = gnb_id;
    gnb->gnb_id_bit_length = 22;
    gnb->gnb_id_buf[0] = (gnb_id << 2) >> 16;
    gnb->gnb_id_buf[1] = (gnb_id << 2) >> 8;
    gnb->gnb_id_buf[2] = (gnb_id << 2);
    return gnb;
}

/* The ContextUpdate requests to the MB-SMF are caught by wrapping their sending (ld --wrap) */
static amf_mbs_multicast_gnb_context_t *updated[4];
static int num_updated;

int __wrap_amf_mbs_multicast_gnb_context_sbi_discover_and_send(
        OpenAPI_service_name_e service_name, ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(void *context, void *data), amf_mbs_multicast_gnb_context_t *mc_ctx, void *data);

int __wrap_amf_mbs_multicast_gnb_context_sbi_discover_and_send(
        OpenAPI_service_name_e service_name, ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(void *context, void *data), amf_mbs_multicast_gnb_context_t *mc_ctx, void *data)
{
    CHECK(service_name == OpenAPI_service_name_nmbsmf_mbssession);
    CHECK(build == amf_nmbsmf_mbs_session_build_context_update);
    if (num_updated < (int)OGS_ARRAY_SIZE(updated))
        updated[num_updated++] = mc_ctx;
    return OGS_OK;
}

/* The MBS Distribution Setup Request Transfer of the node, opaque to the AMF */
static const uint8_t setup_transfer[] = { 0x00, 0x01, 0x02, 0x03, 0x0a };

/* A DISTRIBUTION SETUP REQUEST of the NG-RAN node \p gnb as the AMF receives it: encoded and decoded, then handed to the
 * handler of the NGAP state machine */
static void receive_distribution_setup_request(
        amf_gnb_t *gnb, const ogs_tmgi_t *tmgi, bool has_area, uint16_t area, bool has_transfer)
{
    ogs_ngap_message_t pdu, decoded;
    NGAP_InitiatingMessage_t *initiating;
    NGAP_DistributionSetupRequest_t *request;
    NGAP_DistributionSetupRequestIEs_t *ie;
    NGAP_MBS_SessionID_t *session_id;
    ogs_pkbuf_t *pkbuf;

    memset(&pdu, 0, sizeof(pdu));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = ogs_calloc(1, sizeof(NGAP_InitiatingMessage_t));
    initiating = pdu.choice.initiatingMessage;
    initiating->procedureCode = NGAP_ProcedureCode_id_DistributionSetup;
    initiating->criticality = NGAP_Criticality_reject;
    initiating->value.present = NGAP_InitiatingMessage__value_PR_DistributionSetupRequest;
    request = ogs_calloc(1, sizeof(*request));
    initiating->value.choice.DistributionSetupRequest = request;
    request->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_DistributionSetupRequest);

    ie = ogs_calloc(1, sizeof(*ie));
    ASN_SEQUENCE_ADD(request->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_MBS_SessionID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_DistributionSetupRequestIEs__value_PR_MBS_SessionID;
    session_id = ogs_calloc(1, sizeof(*session_id));
    ie->value.choice.MBS_SessionID = session_id;
    ogs_ngap_5gs_tmgi_to_ASN((ogs_tmgi_t *)tmgi, &session_id->tMGI);

    if (has_area) {
        ie = ogs_calloc(1, sizeof(*ie));
        ASN_SEQUENCE_ADD(request->protocolIEs, ie);
        ie->id = NGAP_ProtocolIE_ID_id_MBS_AreaSessionID;
        ie->criticality = NGAP_Criticality_reject;
        ie->value.present = NGAP_DistributionSetupRequestIEs__value_PR_MBS_AreaSessionID;
        ie->value.choice.MBS_AreaSessionID = ogs_calloc(1, sizeof(NGAP_MBS_AreaSessionID_t));
        *ie->value.choice.MBS_AreaSessionID = area;
    }

    if (has_transfer) {
        ie = ogs_calloc(1, sizeof(*ie));
        ASN_SEQUENCE_ADD(request->protocolIEs, ie);
        ie->id = NGAP_ProtocolIE_ID_id_MBS_DistributionSetupRequestTransfer;
        ie->criticality = NGAP_Criticality_reject;
        ie->value.present =
            NGAP_DistributionSetupRequestIEs__value_PR_OCTET_STRING_CONTAINING_MBS_DistributionSetupRequestTransfer_;
        ogs_asn_buffer_to_OCTET_STRING((void *)setup_transfer, sizeof(setup_transfer),
                &ie->value.choice.OCTET_STRING_CONTAINING_MBS_DistributionSetupRequestTransfer_);
    }

    pkbuf = ogs_ngap_encode(&pdu);
    CHECK(pkbuf != NULL);
    if (!pkbuf)
        return;
    memset(&decoded, 0, sizeof(decoded));
    CHECK(ogs_ngap_decode(&decoded, pkbuf) == OGS_OK);
    ogs_pkbuf_free(pkbuf);

    ngap_handle_distribution_setup_request(gnb, &decoded);
    ogs_ngap_free(&decoded);
}

static bool body_has(const ogs_sbi_request_t *request, const void *bytes, size_t len)
{
    return request && request->http.content && memmem(request->http.content, request->http.content_length, bytes, len);
}

/* TS 29.532 V19.3.0 clause 5.3.2.5.1: "if the NF Service Consumer is the AMF: - RAN Node ID; - N2 MBS Session Management
 * Container (see MBS Distribution Setup Request Transfer IE and MBS Distribution Release Request Transfer IE specified in
 * clauses 9.3.5.7 and 9.3.5.10 of 3GPP TS 38.413 [20]), if an N2 MBS Session Management Container has been received from
 * the NG-RAN;". TS 23.247 V19.3.0 clause 7.2.1.4: "It invokes Nmbsmf_MBSSession_ContextUpdate request (MBS Session
 * ID, [Area Session ID], N2 SM information, NG-RAN Node ID) to the MB-SMF." */
static void test_100700fd9314_setup_container_is_relayed_to_the_mb_smf(void)
{
    ogs_tmgi_t t1 = make_tmgi("000001");
    amf_gnb_t *a = add_gnb(0x100, 3001), *b = add_gnb(0x200, 3002);
    amf_mbs_multicast_gnb_context_t *ctx;
    ogs_sbi_nf_instance_t *instance;
    ogs_sbi_request_t *request;

    ogs_local_conf()->time.message.duration = ogs_time_from_sec(10);
    instance = ogs_sbi_nf_instance_add();
    ogs_sbi_nf_instance_set_id(instance, (char *)"11111111-2222-3333-4444-555555555555");
    instance->nf_type = OpenAPI_nf_type_AMF;
    ogs_sbi_self()->nf_instance = instance;
    num_updated = 0;

    /* the node sends the container: the ContextUpdate request carries it, with its type */
    receive_distribution_setup_request(a, &t1, false, 0, true);
    CHECK(num_updated == 1);
    ctx = num_updated ? updated[0] : NULL;
    CHECK(ctx != NULL);
    if (ctx) {
        request = amf_nmbsmf_mbs_session_build_context_update(ctx, NULL);
        CHECK(request && request->http.content);
        CHECK(body_has(request, "MBS_DIS_SETUP_REQ", 17));
        CHECK(body_has(request, setup_transfer, sizeof(setup_transfer)));
        /* the RAN Node ID is still there, and a setup has no leave indication */
        CHECK(body_has(request, "ranNodeId", 9));
        CHECK(!body_has(request, "leaveInd", 8));
        if (request) ogs_sbi_request_free(request);
    }

    /* no container from the node: the request carries none */
    receive_distribution_setup_request(b, &t1, false, 0, false);
    CHECK(num_updated == 2);
    ctx = num_updated > 1 ? updated[1] : NULL;
    CHECK(ctx != NULL);
    if (ctx) {
        request = amf_nmbsmf_mbs_session_build_context_update(ctx, NULL);
        CHECK(request && request->http.content);
        CHECK(!body_has(request, "n2MbsSmInfo", 11));
        if (request) ogs_sbi_request_free(request);
    }

    amf_mbs_multicast_gnb_context_remove(updated[0]);
    amf_mbs_multicast_gnb_context_remove(updated[1]);
    ogs_sbi_nf_instance_remove(instance);
    ogs_sbi_self()->nf_instance = NULL;
    amf_gnb_remove(a);
    amf_gnb_remove(b);
}

int main(void)
{
    if (amf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the AMF context\n");
        return 2;
    }

    test_100700fd9314_setup_container_is_relayed_to_the_mb_smf();

    amf_context_final();
    ogs_sbi_context_final();
    amf_metrics_final();
    ogs_app_terminate();

    printf("amf-mbs-distribution-setup: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
