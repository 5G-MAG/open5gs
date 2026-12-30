/*
 * Unit tests of the user location information that the AMF gives to the LMF for a UE that is served by an MBSR: the
 * Nlmf_Location DetermineLocation request of the AMF carries the Additional ULI that the NG-RAN node gave in the N2 messages,
 * with the mbsrInfo, so that the LMF knows that the serving cell belongs to an MBSR.
 *
 * Case of board 84 (card 777): f50098c91d35 (may), TS 23.501 clause 5.35A.6. The LMF, the procedure that asks for a location
 * (TS 23.273) and the selection of the LMF do not exist in this project: the tests cover the request that the AMF builds, with
 * the content that the clause names. The keeping of the Additional ULI from the N2 messages is covered by amf-additional-uli.
 *
 * Self-contained (its own main): `meson test amf-mbsr-lmf`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "nlmf-build.h"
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
    const char *argv[] = { "amf-mbsr-lmf", "-c", path, NULL };

    snprintf(dir, sizeof(dir), "%s/amf-mbsr-lmf-XXXXXX", tmp ? tmp : "/tmp");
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
    gnb->gnb_id = gnb_id;
    return gnb;
}

#define SERVING_CELL    0x2001
#define ADDITIONAL_CELL 0x777

/* A UE of the SUPI that is served by the cell SERVING_CELL, and by an MBSR if \p additional (its Additional ULI is the cell
 * ADDITIONAL_CELL and the tracking area 7, as the N2 handlers keep it in the location of the UE) */
static amf_ue_t *add_ue(amf_gnb_t *gnb, uint64_t ran_ue_ngap_id, const char *supi, bool additional)
{
    ran_ue_t *ran_ue = ran_ue_add(gnb, ran_ue_ngap_id);
    amf_ue_t *amf_ue;

    ogs_assert(ran_ue);
    ogs_plmn_id_build(&ran_ue->saved.nr_cgi.plmn_id, 999, 70, 2);
    ran_ue->saved.nr_cgi.cell_id = SERVING_CELL;
    ogs_plmn_id_build(&ran_ue->saved.nr_tai.plmn_id, 999, 70, 2);
    ran_ue->saved.nr_tai.tac.v = 1;
    if (additional) {
        ran_ue->saved.additional_uli.present = true;
        ogs_plmn_id_build(&ran_ue->saved.additional_uli.cgi.plmn_id, 999, 70, 2);
        ran_ue->saved.additional_uli.cgi.cell_id = ADDITIONAL_CELL;
        ogs_plmn_id_build(&ran_ue->saved.additional_uli.tai.plmn_id, 999, 70, 2);
        ran_ue->saved.additional_uli.tai.tac.v = 7;
    }
    amf_ue = amf_ue_add(ran_ue);
    ogs_assert(amf_ue);
    amf_ue_associate_ran_ue(amf_ue, ran_ue);
    amf_ue_set_supi(amf_ue, supi);
    return amf_ue;
}

/* The DetermineLocation request of the UE and the JSON of its body (the caller frees both) */
static ogs_sbi_request_t *build_request(amf_ue_t *amf_ue, cJSON **body)
{
    ogs_sbi_request_t *request = amf_nlmf_location_build_determine_location(amf_ue, NULL);

    *body = NULL;
    CHECK(request != NULL);
    if (request && request->http.content)
        *body = cJSON_Parse(request->http.content);
    CHECK(*body != NULL);
    return request;
}

static const char *string_of(const cJSON *object, const char *name)
{
    const cJSON *item = object ? cJSON_GetObjectItemCaseSensitive(object, name) : NULL;

    return cJSON_IsString(item) ? item->valuestring : NULL;
}

/* The nrCellId and the mcc and mnc of an Ncgi object, "-" when it is not there */
static bool ncgi_is(const cJSON *ncgi, const char *mcc, const char *mnc, const char *nr_cell_id)
{
    const cJSON *plmn_id = ncgi ? cJSON_GetObjectItemCaseSensitive(ncgi, "plmnId") : NULL;
    const char *cell = string_of(ncgi, "nrCellId");

    return plmn_id && string_of(plmn_id, "mcc") && !strcmp(string_of(plmn_id, "mcc"), mcc) &&
        string_of(plmn_id, "mnc") && !strcmp(string_of(plmn_id, "mnc"), mnc) && cell && !strcmp(cell, nr_cell_id);
}

/*
 * TS 29.572 V19.7.0 clause 6.1.1: “The <apiName> shall be "nlmf-loc".”
 *
 * TS 29.572 V19.7.0 clause 6.1.1: “The <apiVersion> shall be "v1".”
 *
 * TS 29.572 V19.7.0 clause 5.2.2.2.2: “The NF Service Consumer shall send an HTTP POST request to the resource URI associated
 * with the "determine-location" custom operation.”
 */
static void test_f50098c91d35_the_request_is_the_determine_location_custom_operation_of_nlmf_loc(void)
{
    amf_gnb_t *gnb = add_gnb(0x300, 4201);
    amf_ue_t *amf_ue = add_ue(gnb, 1, "imsi-999700000000001", true);
    ogs_sbi_request_t *request;
    cJSON *body;

    request = build_request(amf_ue, &body);
    if (request) {
        CHECK(!strcmp(request->h.method, OGS_SBI_HTTP_METHOD_POST));
        CHECK(!strcmp(request->h.service.name, "nlmf-loc"));
        CHECK(!strcmp(request->h.api.version, "v1"));
        CHECK(!strcmp(request->h.resource.component[0], "determine-location"));
        CHECK(request->h.resource.component[1] == NULL);
        /* the NRF is asked for an LMF for the service of this API */
        CHECK(ogs_sbi_service_name_to_nf_type(OpenAPI_service_name_nlmf_loc) == OpenAPI_nf_type_LMF);
        ogs_sbi_request_free(request);
    }
    cJSON_Delete(body);
}

/*
 * TS 29.572 V19.7.0 clause 6.1.6.2.2: “Indicates the AMF Instance serving the UE.”
 *
 * TS 29.572 V19.7.0 clause 6.1.6.2.2: “When present, this IE shall indicate the identifier of the NR cell serving the UE or
 * the serving cell identifier of the Primary Cell in the Master RAN Node that is a NR node on Dual Connectivity scenarios.”
 *
 * TS 29.572 V19.7.0 clause 6.1.6.2.2: “When present, it indicates the SUPI of the target UE.”
 */
static void test_f50098c91d35_the_request_names_the_amf_the_supi_and_the_serving_cell(void)
{
    amf_gnb_t *gnb = add_gnb(0x301, 4202);
    amf_ue_t *amf_ue = add_ue(gnb, 1, "imsi-999700000000002", false);
    ogs_sbi_request_t *request;
    cJSON *body;
    const char *self_id = ogs_sbi_self()->nf_instance ? ogs_sbi_self()->nf_instance->id : NULL;

    CHECK(self_id != NULL);
    request = build_request(amf_ue, &body);
    if (request) {
        CHECK(string_of(body, "amfId") && self_id && !strcmp(string_of(body, "amfId"), self_id));
        CHECK(string_of(body, "supi") && !strcmp(string_of(body, "supi"), "imsi-999700000000002"));
        CHECK(ncgi_is(cJSON_GetObjectItemCaseSensitive(body, "ncgi"), "999", "70", "000002001"));
        /* "ecgi" and "ncgi" shall not be present at the same time */
        CHECK(cJSON_GetObjectItemCaseSensitive(body, "ecgi") == NULL);
        ogs_sbi_request_free(request);
    }
    cJSON_Delete(body);
}

/*
 * TS 23.501 V19.9.0 clause 5.35A.6: “When the AMF provides user location information to other NFs (e.g. LMF as specified in
 * clause 5.9 of TS 23.273 [87]) for a UE connected via MBSR, the AMF may also send the Additional ULI received via N2
 * messages.”
 *
 * TS 29.572 V19.7.0 clause 6.1.6.2.2: “Indicates that serving cell of the UE belongs to a MBSR”
 *
 * TS 29.572 V19.7.0 clause 6.1.6.2.2: “This IE may be present, if the mbsrInfo IE is present.”
 *
 * TS 29.572 V19.7.0 clause 6.1.6.2.61: “NR Cell Identity of the serving cell of the MBSR UE (i.e., IAB UE)”
 */
static void test_f50098c91d35_a_ue_served_by_an_mbsr_gets_the_mbsr_info_and_the_additional_uli(void)
{
    amf_gnb_t *gnb = add_gnb(0x302, 4203);
    amf_ue_t *amf_ue = add_ue(gnb, 1, "imsi-999700000000003", true);
    ogs_sbi_request_t *request;
    cJSON *body, *mbsr_info, *additional_ue_info;

    request = build_request(amf_ue, &body);
    if (request) {
        mbsr_info = cJSON_GetObjectItemCaseSensitive(body, "mbsrInfo");
        additional_ue_info = cJSON_GetObjectItemCaseSensitive(body, "additionalUeInfo");

        /* the serving cell of the UE is the cell of the MBSR */
        CHECK(mbsr_info != NULL);
        CHECK(ncgi_is(cJSON_GetObjectItemCaseSensitive(mbsr_info, "ncgi"), "999", "70", "000002001"));
        CHECK(cJSON_GetObjectItemCaseSensitive(mbsr_info, "ecgi") == NULL);

        /* the Additional ULI is the one of the IAB-UE: the cell of the NG-RAN node that serves the MBSR UE */
        CHECK(additional_ue_info != NULL);
        CHECK(ncgi_is(cJSON_GetObjectItemCaseSensitive(additional_ue_info, "ncgi"), "999", "70", "000000777"));

        /* the serving cell of the UE stays the one of the MBSR */
        CHECK(ncgi_is(cJSON_GetObjectItemCaseSensitive(body, "ncgi"), "999", "70", "000002001"));
        ogs_sbi_request_free(request);
    }
    cJSON_Delete(body);
}

/*
 * TS 29.572 V19.7.0 clause 6.1.6.2.61: “Tracking Area Identity reflecting the location of the MWAB that serves the UE.”
 *
 * TS 29.572 V19.7.0 clause 6.1.6.2.2: “It shall indicate the ULI of the MBSR UE (i.e., ULI of IAB UE)”
 */
static void test_f50098c91d35_the_tracking_area_of_the_additional_uli_is_not_sent_for_an_mbsr(void)
{
    amf_gnb_t *gnb = add_gnb(0x303, 4204);
    amf_ue_t *amf_ue = add_ue(gnb, 1, "imsi-999700000000004", true);
    ogs_sbi_request_t *request;
    cJSON *body, *additional_ue_info;

    request = build_request(amf_ue, &body);
    if (request) {
        additional_ue_info = cJSON_GetObjectItemCaseSensitive(body, "additionalUeInfo");
        CHECK(additional_ue_info != NULL);
        /* the "tai" is the one of the MWAB, the MBSR case has the NR Cell Identity only */
        CHECK(cJSON_GetObjectItemCaseSensitive(additional_ue_info, "tai") == NULL);
        ogs_sbi_request_free(request);
    }
    cJSON_Delete(body);
}

/*
 * TS 29.572 V19.7.0 clause 6.1.6.2.2: “This IE shall be present if at least one feature defined in clause 6.1.9 is
 * supported.”
 *
 * TS 29.572 V19.7.0 clause 6.1.9: “Support of Mobile Base Station Relay. This feature indicates the support of location
 * service capability for MBSR.”
 */
static void test_f50098c91d35_the_request_gives_the_mbsr_feature_of_the_api_as_supported(void)
{
    amf_gnb_t *gnb = add_gnb(0x304, 4205);
    amf_ue_t *amf_ue = add_ue(gnb, 1, "imsi-999700000000005", true);
    ogs_sbi_request_t *request;
    cJSON *body;
    unsigned long features;

    request = build_request(amf_ue, &body);
    if (request) {
        CHECK(string_of(body, "supportedFeatures") != NULL);
        features = strtoul(string_of(body, "supportedFeatures") ? string_of(body, "supportedFeatures") : "0", NULL, 16);
        /* the feature number 4 is the bit 4 of the number: 0x8 */
        CHECK(features & (1UL << (4 - 1)));
        ogs_sbi_request_free(request);
    }
    cJSON_Delete(body);
}

/*
 * TS 29.572 V19.7.0 clause 6.1.6.2.2: “This IE may be present, if the mbsrInfo IE is present.”
 *
 * TS 23.501 V19.9.0 clause 5.35A.6: “After the MBSR is authorized as defined in 5.35A.4, when a UE is served by a cell of this
 * MBSR, the IAB-donor-CU may provide 'Additional ULI' in addition to User Location Information, in N2 messages.”
 */
static void test_f50098c91d35_a_ue_that_is_not_served_by_an_mbsr_gets_no_mbsr_info(void)
{
    amf_gnb_t *gnb = add_gnb(0x305, 4206);
    amf_ue_t *amf_ue = add_ue(gnb, 1, "imsi-999700000000006", false);
    ogs_sbi_request_t *request;
    cJSON *body;

    request = build_request(amf_ue, &body);
    if (request) {
        CHECK(cJSON_GetObjectItemCaseSensitive(body, "mbsrInfo") == NULL);
        CHECK(cJSON_GetObjectItemCaseSensitive(body, "additionalUeInfo") == NULL);
        /* the serving cell is still given */
        CHECK(ncgi_is(cJSON_GetObjectItemCaseSensitive(body, "ncgi"), "999", "70", "000002001"));
        ogs_sbi_request_free(request);
    }
    cJSON_Delete(body);
}

/*
 * TS 23.501 V19.9.0 clause 5.35A.6: “When the AMF provides user location information to other NFs (e.g. LMF as specified in
 * clause 5.9 of TS 23.273 [87]) for a UE connected via MBSR, the AMF may also send the Additional ULI received via N2
 * messages.”
 */
static void test_f50098c91d35_the_additional_uli_is_sent_only_when_the_amf_is_configured_to_consider_it(void)
{
    amf_gnb_t *gnb = add_gnb(0x306, 4207);
    amf_ue_t *amf_ue = add_ue(gnb, 1, "imsi-999700000000007", true);
    ogs_sbi_request_t *request;
    cJSON *body;
    bool configured = amf_self()->mbsr.additional_uli;

    amf_self()->mbsr.additional_uli = false;
    request = build_request(amf_ue, &body);
    if (request) {
        CHECK(cJSON_GetObjectItemCaseSensitive(body, "mbsrInfo") == NULL);
        CHECK(cJSON_GetObjectItemCaseSensitive(body, "additionalUeInfo") == NULL);
        ogs_sbi_request_free(request);
    }
    cJSON_Delete(body);

    amf_self()->mbsr.additional_uli = true;
    request = build_request(amf_ue, &body);
    if (request) {
        CHECK(cJSON_GetObjectItemCaseSensitive(body, "mbsrInfo") != NULL);
        CHECK(cJSON_GetObjectItemCaseSensitive(body, "additionalUeInfo") != NULL);
        ogs_sbi_request_free(request);
    }
    cJSON_Delete(body);

    amf_self()->mbsr.additional_uli = configured;
}

int main(void)
{
    if (amf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the AMF context\n");
        return 2;
    }

    test_f50098c91d35_the_request_is_the_determine_location_custom_operation_of_nlmf_loc();
    test_f50098c91d35_the_request_names_the_amf_the_supi_and_the_serving_cell();
    test_f50098c91d35_a_ue_served_by_an_mbsr_gets_the_mbsr_info_and_the_additional_uli();
    test_f50098c91d35_the_tracking_area_of_the_additional_uli_is_not_sent_for_an_mbsr();
    test_f50098c91d35_the_request_gives_the_mbsr_feature_of_the_api_as_supported();
    test_f50098c91d35_a_ue_that_is_not_served_by_an_mbsr_gets_no_mbsr_info();
    test_f50098c91d35_the_additional_uli_is_sent_only_when_the_amf_is_configured_to_consider_it();

    amf_context_final();
    ogs_sbi_context_final();
    amf_metrics_final();
    ogs_app_terminate();

    printf("amf-mbsr-lmf: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
