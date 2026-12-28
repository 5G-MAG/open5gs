/*
 * Unit test of the PFCP association of an MB-SMF that is in an MB-SMF set: the SMF Set ID it is configured with, and what its
 * association messages carry of it.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test pfcp-smf-set`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-pfcp.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

/* The SMF Set ID IE: a spare octet, then the FQDN in the label encoding of RFC 1035 without the trailing zero byte (clause 8.2.131) */
static const uint8_t smf_set_id_ie[] = { 0x00, 0x09, 'm', 'b', 's', 'm', 'f', 's', 'e', 't', '1',
    0x07, 'e', 'x', 'a', 'm', 'p', 'l', 'e', 0x03, 'o', 'r', 'g' };

static const char *test_config =
    "logger:\n"
    "  level: error\n"
    "global:\n"
    "  max:\n"
    "    ue: 1024\n"
    "smf:\n"
    "  pfcp:\n"
    "    server:\n"
    "      - address: 127.0.0.4\n"
    "    client:\n"
    "      upf:\n"
    "        - address: 127.0.0.7\n"
    "    smf_set_id: mbsmfset1.example.org\n"
    "    alternative_smf:\n"
    "      - address: 127.0.0.5\n"
    "        preferred: true\n"
    "      - address: 127.0.0.6\n";

static int setup(void)
{
    char dir[] = "/tmp/pfcp-smf-set-test-XXXXXX";
    char path[96];
    FILE *fp;
    const char *argv[] = { "pfcp-smf-set", "-c", path, NULL };

    if (!mkdtemp(dir)) return OGS_ERROR;
    snprintf(path, sizeof(path), "%s/test.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return OGS_ERROR;
    fputs(test_config, fp);
    fclose(fp);

    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) return OGS_ERROR;
    unlink(path);
    rmdir(dir);

    if (ogs_app_parse_local_conf("smf") != OGS_OK) return OGS_ERROR;
    ogs_pfcp_context_init();
    if (ogs_pfcp_context_parse_config("smf", "upf") != OGS_OK) return OGS_ERROR;
    /* the address of the PFCP socket of the SMF, which its Node ID has (the SMF takes it when it opens the socket) */
    if (ogs_addaddrinfo(&ogs_pfcp_self()->pfcp_addr, AF_INET, "127.0.0.4", ogs_pfcp_self()->pfcp_port, 0) != OGS_OK)
        return OGS_ERROR;
    return OGS_OK;
}

/* The message the builder made, as the peer parses it. The builders return the body of the message: the header is added as the transaction does. */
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

static bool carries_the_set(const ogs_pfcp_tlv_smf_set_id_t *ie)
{
    return ie->presence && ie->len == sizeof(smf_set_id_ie) && ie->data &&
        memcmp(ie->data, smf_set_id_ie, sizeof(smf_set_id_ie)) == 0;
}

static bool says_mpas(const ogs_pfcp_tlv_cp_function_features_t *ie)
{
    ogs_pfcp_cp_function_features_t features;

    memset(&features, 0, sizeof(features));
    if (!ie->presence) return false;
    features.octet5 = ie->u8;
    return features.mpas;
}

/*
 * The requirements of the SMF set apply to the MB-SMFs of an MB-SMF set: the MB-SMF gives the SMF Set ID, an FQDN
 * representing the set, and the MPAS feature in its PFCP Association Setup Request. The configuration of the SMF has the SMF
 * Set ID (pfcp.smf_set_id).
 *
 * TS 29.244 V19.6.0 clause 5.22.1: “The requirements specified in this clause for the UPF, SMF and SMF set shall also apply to:” “MB-SMF and MB-UPF, for MB-SMFs deployed in an MB-SMF set; and”
 * TS 29.244 V19.6.0 clause 7.4.4.1.1: “This IE shall be present if the (MB-)SMF advertises the support of the MPAS feature in the CP Function Features IE (see clause 5.22.3). When present, this IE shall contain an FQDN representing the (MB-)SMF set to which the (MB-)SMF belongs.”
 */
static void test_f4e4819d6d48_an_mb_smf_in_a_set_gives_its_smf_set_id_and_the_mpas_feature(void)
{
    ogs_pfcp_message_t *request;

    CHECK(strcmp(ogs_pfcp_self()->smf_set_id, "mbsmfset1.example.org") == 0);
    CHECK(ogs_pfcp_self()->cp_function_features.mpas == 1);

    request = parsed(ogs_pfcp_cp_build_association_setup_request(OGS_PFCP_ASSOCIATION_SETUP_REQUEST_TYPE),
            OGS_PFCP_ASSOCIATION_SETUP_REQUEST_TYPE);
    CHECK(request != NULL);
    if (request) {
        CHECK(says_mpas(&request->pfcp_association_setup_request.cp_function_features));
        CHECK(carries_the_set(&request->pfcp_association_setup_request.smf_set_id));
        ogs_pfcp_message_free(request);
    }
}

/*
 * The combined SMF/MB-SMF has one PFCP association with the combined UPF/MB-UPF for its PDU sessions and its MBS sessions, and
 * gives its set in the PFCP Association Setup Response too, when the association is set up by the UPF.
 *
 * TS 29.244 V19.6.0 clause 5.22.1: “The requirements specified in this clause for the UPF, SMF and SMF set shall also apply to:” “combined SMF/MB-SMF, combined UPF/MB-UPF for combined SMF/MB-SMFs Set.”
 */
static void test_4363529bb324_a_combined_smf_mb_smf_in_a_set_gives_it_in_the_association_response_too(void)
{
    ogs_pfcp_message_t *response;

    response = parsed(ogs_pfcp_cp_build_association_setup_response(OGS_PFCP_ASSOCIATION_SETUP_RESPONSE_TYPE,
                OGS_PFCP_CAUSE_REQUEST_ACCEPTED), OGS_PFCP_ASSOCIATION_SETUP_RESPONSE_TYPE);
    CHECK(response != NULL);
    if (response) {
        CHECK(says_mpas(&response->pfcp_association_setup_response.cp_function_features));
        CHECK(carries_the_set(&response->pfcp_association_setup_response.smf_set_id));
        ogs_pfcp_message_free(response);
    }
}

/*
 * An (MB-)SMF that is in no set has no SMF Set ID to give, and does not say it supports MPAS.
 *
 * TS 29.244 V19.6.0 clause 5.22.3: “The SMF shall indicate that it supports the MPAS feature (Multiple PFCP Associations to the SMFs in an SMF set) in the CP Function Features IE (see clause 8.2.58); this indicates to the UPF that the PFCP sessions established with this PFCP association can be successively controlled by different SMFs of the same SMF set according to the procedure defined in this clause.”
 */
static void test_f4e4819d6d48_an_mb_smf_in_no_set_gives_no_smf_set_id_and_no_mpas(void)
{
    ogs_pfcp_message_t *request;
    char saved_set[sizeof(ogs_pfcp_self()->smf_set_id)];
    uint8_t saved_features = ogs_pfcp_self()->cp_function_features.octet5;

    memcpy(saved_set, ogs_pfcp_self()->smf_set_id, sizeof(saved_set));
    memset(ogs_pfcp_self()->smf_set_id, 0, sizeof(ogs_pfcp_self()->smf_set_id));
    ogs_pfcp_self()->cp_function_features.octet5 = 0;

    request = parsed(ogs_pfcp_cp_build_association_setup_request(OGS_PFCP_ASSOCIATION_SETUP_REQUEST_TYPE),
            OGS_PFCP_ASSOCIATION_SETUP_REQUEST_TYPE);
    CHECK(request != NULL);
    if (request) {
        CHECK(!says_mpas(&request->pfcp_association_setup_request.cp_function_features));
        CHECK(!request->pfcp_association_setup_request.smf_set_id.presence);
        ogs_pfcp_message_free(request);
    }

    memcpy(ogs_pfcp_self()->smf_set_id, saved_set, sizeof(saved_set));
    ogs_pfcp_self()->cp_function_features.octet5 = saved_features;
}

/*
 * The (MB-)SMF gives the alternative PFCP entities of its set in the association messages, one Alternative SMF IP Address IE for each, and the PPE
 * flag (bit 3 of the octet 5) of a preferred one (the configuration, pfcp.alternative_smf).
 *
 * TS 29.244 V19.6.0 clause 5.22.3: “The SMF may also provide a list of alternative IP addresses of PFCP entities pertaining to the same SMF in the Alternative SMF IP Address IE in the PFCP Association Setup Request message and in the subsequent PFCP Association Update Request messages.”
 */
static void test_f4e4819d6d48_the_alternative_pfcp_entities_are_given_in_the_association_request(void)
{
    ogs_pfcp_message_t *request;

    CHECK(ogs_pfcp_self()->num_of_alternative_smf == 2);

    request = parsed(ogs_pfcp_cp_build_association_setup_request(OGS_PFCP_ASSOCIATION_SETUP_REQUEST_TYPE),
            OGS_PFCP_ASSOCIATION_SETUP_REQUEST_TYPE);
    CHECK(request != NULL);
    if (request) {
        const ogs_pfcp_tlv_alternative_smf_ip_address_t *alt = request->pfcp_association_setup_request.alternative_smf_ip_address;
        const uint8_t first[] = { 0x06, 127, 0, 0, 5 };         /* PPE and V4 */
        const uint8_t second[] = { 0x02, 127, 0, 0, 6 };        /* V4 */

        CHECK(alt[0].presence && alt[0].len == sizeof(first) && memcmp(alt[0].data, first, sizeof(first)) == 0);
        CHECK(alt[1].presence && alt[1].len == sizeof(second) && memcmp(alt[1].data, second, sizeof(second)) == 0);
        CHECK(!alt[2].presence);
        ogs_pfcp_message_free(request);
    }
}

/*
 * The answer of the (MB-)SMF to the PFCP Association Setup Request of the UPF has the list too, and not only the first of it.
 *
 * TS 29.244 V19.6.0 clause 7.4.4.2: “Several IEs with the same IE type may be present to represent multiple alternative (MB-)SMF IP addresses.”
 */
static void test_the_alternative_pfcp_entities_are_given_in_the_association_response(void)
{
    ogs_pfcp_message_t *response;

    response = parsed(ogs_pfcp_cp_build_association_setup_response(OGS_PFCP_ASSOCIATION_SETUP_RESPONSE_TYPE,
                OGS_PFCP_CAUSE_REQUEST_ACCEPTED), OGS_PFCP_ASSOCIATION_SETUP_RESPONSE_TYPE);
    CHECK(response != NULL);
    if (response) {
        const ogs_pfcp_tlv_alternative_smf_ip_address_t *alt = response->pfcp_association_setup_response.alternative_smf_ip_address;
        const uint8_t first[] = { 0x06, 127, 0, 0, 5 };         /* PPE and V4 */
        const uint8_t second[] = { 0x02, 127, 0, 0, 6 };        /* V4 */

        CHECK(alt[0].presence && alt[0].len == sizeof(first) && memcmp(alt[0].data, first, sizeof(first)) == 0);
        CHECK(alt[1].presence && alt[1].len == sizeof(second) && memcmp(alt[1].data, second, sizeof(second)) == 0);
        CHECK(!alt[2].presence);
        ogs_pfcp_message_free(response);
    }
}

int main(void)
{
    if (setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the PFCP context\n");
        return 2;
    }

    test_f4e4819d6d48_an_mb_smf_in_a_set_gives_its_smf_set_id_and_the_mpas_feature();
    test_4363529bb324_a_combined_smf_mb_smf_in_a_set_gives_it_in_the_association_response_too();
    test_f4e4819d6d48_an_mb_smf_in_no_set_gives_no_smf_set_id_and_no_mpas();
    test_f4e4819d6d48_the_alternative_pfcp_entities_are_given_in_the_association_request();
    test_the_alternative_pfcp_entities_are_given_in_the_association_response();

    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
