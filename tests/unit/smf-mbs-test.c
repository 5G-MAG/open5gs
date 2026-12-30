/*
 * Unit tests of the MB-SMF (src/smf) that need neither a peer nor a running SMF: functions of the MBS
 * handling that take their input as arguments.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test smf-mbs`.
 */

#include <ctype.h>
#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-pfcp.h"
#include "ogs-gtp.h"
#include "ogs-sbi.h"
#include "context.h"
#include "n4mb-build.h"
#include "nudm-build.h"
#include "nudm-handler.h"
#include "nsmf-handler.h"
#include "sbi-path.h"
#include "mbs-join.h"
#include "mbs-aoi.h"
#include "metrics.h"
#include "smf-sm.h"
#include "sbi-path.h"
#include "pfcp-path.h"
#include "n4mb-handler.h"
#include "n4mb-handler.h"
#include "ngap-build.h"
#include "namf-build.h"
#include "namf-handler.h"
#include "nmbsmf-handler.h"
#include "mbs-update.h"
#include "mbs-subsc.h"
#include "mbs-n3mb.h"
#include "mbs-restore.h"
#include "mbs-retained.h"
#include "mbs-tmgi.h"
#include "mbs-charging.h"
#include "mbs-pcf.h"
#include "gsm-handler.h"
#include "gsm-build.h"
#include "mbs-nas.h"
#include "mbs-chf.h"
#include "asn_internal.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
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

/* TS 23.003 V18.8.0 clause 30.2: "MBS Service ID uniquely identifies an MBS service within a PLMN." */
static void test_pick_mbs_service_id(void)
{
    ogs_list_t list;
    ogs_tmgi_t a, b, other_plmn;
    ogs_plmn_id_t plmn, plmn2;
    char *id;

    ogs_list_init(&list);
    ogs_plmn_id_build(&plmn, 1, 1, 2);
    ogs_plmn_id_build(&plmn2, 1, 2, 2);

    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    memset(&other_plmn, 0, sizeof(other_plmn));

    /* an empty pool gives the starting value */
    id = smf_tmgi_pick_mbs_service_id(&list, &plmn, 0x00ABCD);
    CHECK_STR("00ABCD", id);
    ogs_free(id);

    /* a taken value is skipped, the next free one is used */
    a.mbs_service_id = (char *)"00ABCD";
    memcpy(&a.plmn_id, &plmn, sizeof(plmn));
    ogs_list_add(&list, &a);
    id = smf_tmgi_pick_mbs_service_id(&list, &plmn, 0x00ABCD);
    CHECK_STR("00ABCE", id);
    ogs_free(id);

    b.mbs_service_id = (char *)"00ABCE";
    memcpy(&b.plmn_id, &plmn, sizeof(plmn));
    ogs_list_add(&list, &b);
    id = smf_tmgi_pick_mbs_service_id(&list, &plmn, 0x00ABCD);
    CHECK_STR("00ABCF", id);
    ogs_free(id);

    /* the same identifier under another PLMN is a different TMGI */
    other_plmn.mbs_service_id = (char *)"00ABCF";
    memcpy(&other_plmn.plmn_id, &plmn2, sizeof(plmn2));
    ogs_list_add(&list, &other_plmn);
    id = smf_tmgi_pick_mbs_service_id(&list, &plmn, 0x00ABCD);
    CHECK_STR("00ABCF", id);
    ogs_free(id);

    /* a TMGI that has no identifier yet does not take one */
    {
        ogs_tmgi_t fresh;
        memset(&fresh, 0, sizeof(fresh));
        ogs_list_add(&list, &fresh);
        id = smf_tmgi_pick_mbs_service_id(&list, &plmn, 0x00ABCD);
        CHECK_STR("00ABCF", id);
        ogs_free(id);
        ogs_list_remove(&list, &fresh);
    }

    /* the values wrap at FFFFFF */
    ogs_list_remove(&list, &a);
    ogs_list_remove(&list, &b);
    ogs_list_remove(&list, &other_plmn);
    a.mbs_service_id = (char *)"FFFFFF";
    ogs_list_add(&list, &a);
    id = smf_tmgi_pick_mbs_service_id(&list, &plmn, 0xFFFFFF);
    CHECK_STR("000000", id);
    ogs_free(id);

    /* case of the stored digits does not matter */
    a.mbs_service_id = (char *)"00abcd";
    id = smf_tmgi_pick_mbs_service_id(&list, &plmn, 0x00ABCD);
    CHECK_STR("00ABCE", id);
    ogs_free(id);

    ogs_list_remove(&list, &a);
}


/* A configuration that gives the SMF context what the MBS functions read: two tracking areas of two
 * PLMNs (the first listed is 001/01), one slice, room for the MBS sessions of a PDU session that joins more than 32.
 * No socket is opened. */
static const char *test_config =
    "logger:\n"
    "  level: error\n"
    "global:\n"
    "  max:\n"
    "    ue: 1024\n"
    "    mbs:\n"
    "      mbs_sessions: 1024\n"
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
    "    - 8.8.8.8\n"
    "  mbsTmgiValidity: 600\n"
    "  mbsOutsideAreaGraceTimer: 60\n"
    "  mbsFsaIds:\n"
    "    - 00A001\n"
    "    - 00a002\n"
    "  info:\n"
    "    - s_nssai:\n"
    "        - sst: 1\n"
    "          sd: 1\n"
    "          dnn:\n"
    "            - internet\n"
    "      tai:\n"
    "        - plmn_id:\n"
    "            mcc: 001\n"
    "            mnc: 01\n"
    "          tac: 1\n"
    "        - plmn_id:\n"
    "            mcc: 002\n"
    "            mnc: 02\n"
    "          tac: 2\n";

static int smf_context_setup(void)
{
    char dir[] = "/tmp/smf-mbs-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "smf-mbs", "-c", path, NULL };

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
    ogs_gtp_context_init(ogs_app()->pool.nf * OGS_MAX_NUM_OF_GTPU_RESOURCE);
    ogs_pfcp_context_init();
    ogs_sbi_context_init(OpenAPI_nf_type_SMF);
    smf_context_init();
    if (ogs_gtp_context_parse_config("smf", "upf") != OGS_OK) return OGS_ERROR;
    if (ogs_pfcp_context_parse_config("smf", "upf") != OGS_OK) return OGS_ERROR;
    if (ogs_sbi_context_parse_config("smf", "nrf", "scp") != OGS_OK) return OGS_ERROR;
    if (smf_context_parse_config() != OGS_OK) return OGS_ERROR;

    /* the local PFCP address is learned when the socket is opened; here it is taken from the configuration */
    {
        ogs_socknode_t *node = ogs_list_first(&ogs_pfcp_self()->pfcp_list);
        if (!node) return OGS_ERROR;
        ogs_pfcp_self()->pfcp_addr = node->addr;
    }
    return OGS_OK;
}

/* TS 29.532 V18.6.0 table 6.1.6.2.2-1, tmgiNumber: "Maximum: 255." With the default configuration a request for the
 * most TMGIs the attribute carries must fit the pool. */
static void test_tmgi_pool_default_holds_a_maximal_request(void)
{
    CHECK(ogs_global_conf()->max.mbs.tmgis >= 255);
}

/* TS 23.003 V18.8.0 clause 30.2, item 3: "The MNC identifies the PLMN which the MB-SMF belongs to". */
static void test_tmgi_plmn(void)
{
    ogs_plmn_id_t plmn;
    ogs_tmgi_t *tmgi;
    char *expiration = smf_tmgi_gen_expiration_time(60);

    /* no serving PLMN: the first listed tracking area, not the last */
    CHECK(smf_tmgi_own_plmn(&plmn));
    CHECK(ogs_plmn_id_mcc(&plmn) == 1);
    CHECK(ogs_plmn_id_mnc(&plmn) == 1);

    tmgi = smf_tmgi_allocate(expiration);
    CHECK(tmgi != NULL);
    if (tmgi) {
        CHECK(ogs_plmn_id_mcc(&tmgi->plmn_id) == 1);
        CHECK(ogs_plmn_id_mnc(&tmgi->plmn_id) == 1);
        CHECK(tmgi->mbs_service_id && strlen(tmgi->mbs_service_id) == 6);
        smf_tmgi_deallocate(tmgi);
    }

    /* a serving PLMN of the configuration takes precedence */
    ogs_plmn_id_build(&ogs_local_conf()->serving_plmn_id[0], 310, 14, 3);
    ogs_local_conf()->num_of_serving_plmn_id = 1;
    CHECK(smf_tmgi_own_plmn(&plmn));
    CHECK(ogs_plmn_id_mcc(&plmn) == 310);
    CHECK(ogs_plmn_id_mnc(&plmn) == 14);
    CHECK(ogs_plmn_id_mnc_len(&plmn) == 3);
    ogs_local_conf()->num_of_serving_plmn_id = 0;

    /* no PLMN anywhere: no TMGI with an all-zero PLMN */
    {
        ogs_sbi_nf_instance_t *self_nf = ogs_sbi_self()->nf_instance;
        ogs_sbi_nf_info_t *nf_info, *next;
        ogs_list_t saved;
        int before = smf_tmgi_count();

        memcpy(&saved, &self_nf->nf_info_list, sizeof(saved));
        memset(&self_nf->nf_info_list, 0, sizeof(self_nf->nf_info_list));
        ogs_list_init(&self_nf->nf_info_list);
        CHECK(!smf_tmgi_own_plmn(&plmn));
        CHECK(smf_tmgi_allocate(expiration) == NULL);
        CHECK(smf_tmgi_count() == before);
        memcpy(&self_nf->nf_info_list, &saved, sizeof(saved));
        (void)nf_info; (void)next;
    }

    ogs_free(expiration);
}

/* An MBS session of the SMF context for the builders: a broadcast session with a freshly allocated TMGI,
 * bound to the PFCP peer of the configuration. */
static smf_mbs_sess_t *new_broadcast_session(void)
{
    char *expiration = smf_tmgi_gen_expiration_time(60);
    ogs_tmgi_t *tmgi = smf_tmgi_allocate(expiration);
    smf_mbs_sess_t *mbs_sess;

    ogs_free(expiration);
    if (!tmgi) return NULL;
    mbs_sess = smf_mbs_sess_create(tmgi, true, NULL, "BROADCAST", NULL, NULL, false, NULL);
    if (!mbs_sess) return NULL;
    ogs_list_init(&mbs_sess->mbs_qos_flow_list);
    ogs_list_init(&mbs_sess->mbs_fsa_id_list);
    {
        /* the peer's address is learned at association; here it is taken from the configuration */
        ogs_pfcp_node_t *node = NULL;
    }
    smf_mbs_sess_create_mbs_data_forwarding(mbs_sess);
    return mbs_sess;
}

/* Parses the N4mb Session Establishment Request built for mbs_sess. The parsed IEs point into the packet,
 * so both are kept until the next call. */
static ogs_pfcp_message_t *build_and_parse_establishment(smf_mbs_sess_t *mbs_sess)
{
    static ogs_pfcp_message_t *message;
    static ogs_pkbuf_t *pkbuf;

    if (message) { ogs_pfcp_message_free(message); message = NULL; }
    if (pkbuf) { ogs_pkbuf_free(pkbuf); pkbuf = NULL; }

    pkbuf = smf_n4mb_build_session_establishment_request(mbs_sess, (ogs_pfcp_xact_t *)&message);
    if (!pkbuf) return NULL;
    {
        /* the builder returns the body; the transaction layer adds the header, so it is added here */
        ogs_pfcp_header_t h;
        memset(&h, 0, sizeof(h));
        h.version = 1;
        h.seid_presence = 1;
        h.type = OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE;
        h.length = htobe16(pkbuf->len + OGS_PFCP_HEADER_LEN - 4);
        ogs_pkbuf_push(pkbuf, OGS_PFCP_HEADER_LEN);
        memcpy(pkbuf->data, &h, OGS_PFCP_HEADER_LEN);
    }
    message = ogs_pfcp_parse_msg(pkbuf);
    return message;
}

/* TS 23.003 V18.8.0 clause 12.7.1: "The NID shall consist of 11 hexadecimal digits"; TS 29.244 V18.10.0
 * clause 8.2.206: the NID field of the MBS Session Identifier. */
static void test_77677b1106fb_4e88de98cac7_nid(void)
{
    uint8_t octets[6];
    smf_mbs_sess_t *mbs_sess;
    ogs_pfcp_message_t *msg;
    ogs_tlv_octet_t *id;
    static const uint8_t expected[6] = { 0x01, 0x23, 0x45, 0x67, 0x89, 0xA0 };

    CHECK(smf_nid_is_valid("0123456789A"));
    CHECK(smf_nid_is_valid("abcdefABCDE"));
    CHECK(!smf_nid_is_valid(NULL));
    CHECK(!smf_nid_is_valid(""));
    CHECK(!smf_nid_is_valid("0123456789"));
    CHECK(!smf_nid_is_valid("0123456789AB"));
    CHECK(!smf_nid_is_valid("0123456789G"));

    CHECK(smf_n4mb_nid_to_octets("0123456789A", octets));
    CHECK(memcmp(octets, expected, 6) == 0);
    CHECK(smf_n4mb_nid_to_octets("fFfFfFfFfFf", octets));
    {
        static const uint8_t ff[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xF0 };
        CHECK(memcmp(octets, ff, 6) == 0);
    }
    CHECK(!smf_n4mb_nid_to_octets("xyz", octets));

    /* without a NID the identifier carries the TMGI only */
    mbs_sess = new_broadcast_session();
    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    msg = build_and_parse_establishment(mbs_sess);
    CHECK(msg != NULL);
    if (msg) {
        id = &msg->pfcp_session_establishment_request.mbs_session_n4mb_control_information.mbs_session_identifier;
        CHECK(id->presence);
        CHECK(id->len == 7);
        CHECK(((uint8_t *)id->data)[0] == 0x01);
    }

    /* with a NID: NIDI set (bit 3) and the six octets after the TMGI */
    mbs_sess->mbs_session_id.nid = ogs_strdup("0123456789A");
    msg = build_and_parse_establishment(mbs_sess);
    CHECK(msg != NULL);
    if (msg) {
        id = &msg->pfcp_session_establishment_request.mbs_session_n4mb_control_information.mbs_session_identifier;
        CHECK(id->presence);
        CHECK(id->len == 13);
        CHECK(((uint8_t *)id->data)[0] == 0x05);
        CHECK(memcmp((uint8_t *)id->data + 7, expected, 6) == 0);
    }

    /* a NID that is not 11 hexadecimal digits is not sent */
    ogs_free(mbs_sess->mbs_session_id.nid);
    mbs_sess->mbs_session_id.nid = ogs_strdup("12345");
    CHECK(build_and_parse_establishment(mbs_sess) == NULL);

    /* the Namf_MBSBroadcast ContextCreate request carries the same NID in mbsSessionId (TS 29.518 V18.14.0
     * table 6.5.6.2.2-1) */
    ogs_free(mbs_sess->mbs_session_id.nid);
    mbs_sess->mbs_session_id.nid = NULL;
    {
        ogs_sbi_request_t *request = smf_namf_build_mbs_broadcast_context_create_request(mbs_sess, NULL);
        CHECK(request != NULL);
        if (request) {
            CHECK(request->http.content && strstr(request->http.content, "\"nid\"") == NULL);
            ogs_sbi_request_free(request);
        }
        mbs_sess->mbs_session_id.nid = ogs_strdup("0123456789A");
        request = smf_namf_build_mbs_broadcast_context_create_request(mbs_sess, NULL);
        CHECK(request != NULL);
        if (request) {
            CHECK(request->http.content && strstr(request->http.content, "\"nid\":\"0123456789A\"") != NULL);
            ogs_sbi_request_free(request);
        }
    }

    smf_mbs_sess_release(mbs_sess);
}

/* TS 29.532 V18.6.0 cl. 5.3.2.2.1: DNN and S-NSSAI of the Create request; TS 29.518 V18.14.0 table 6.5.6.2.2-1
 * (snssai) and NOTE 2: the S-NSSAI received, else a pre-configured default. */
static void test_a1a2a6ce3af6_dnn_snssai(void)
{
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();
    ogs_pfcp_message_t *msg;
    ogs_sbi_request_t *request;
    OpenAPI_snssai_t *snssai;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    /* none given: neither IE in the N4mb request; the ContextCreate takes the configured slice (1, sd 000001) */
    msg = build_and_parse_establishment(mbs_sess);
    CHECK(msg != NULL);
    if (msg) {
        CHECK(!msg->pfcp_session_establishment_request.apn_dnn.presence);
        CHECK(!msg->pfcp_session_establishment_request.s_nssai.presence);
    }
    CHECK(smf_mbs_sess_build_snssai(mbs_sess) == NULL);
    request = smf_namf_build_mbs_broadcast_context_create_request(mbs_sess, NULL);
    CHECK(request != NULL);
    if (request) {
        CHECK(request->http.content && strstr(request->http.content, "\"snssai\":{\"sst\":1,\"sd\":\"000001\"}"));
        ogs_sbi_request_free(request);
    }

    /* given: both are sent to the MB-UPF and the S-NSSAI to the AMF, in place of the configured one */
    mbs_sess->dnn = ogs_strdup("mbs");
    mbs_sess->has_s_nssai = true;
    mbs_sess->s_nssai.sst = 3;
    mbs_sess->s_nssai.sd = ogs_s_nssai_sd_from_string("0000AB");
    msg = build_and_parse_establishment(mbs_sess);
    CHECK(msg != NULL);
    if (msg) {
        ogs_tlv_octet_t *dnn = &msg->pfcp_session_establishment_request.apn_dnn;
        ogs_tlv_octet_t *nssai = &msg->pfcp_session_establishment_request.s_nssai;
        CHECK(dnn->presence);
        CHECK(dnn->len == 4 && memcmp(dnn->data, "\x03mbs", 4) == 0);
        CHECK(nssai->presence);
        CHECK(nssai->len == 4 && ((uint8_t *)nssai->data)[0] == 3);
        /* TS 29.244 V18.10.0 clause 8.2.176, TS 23.003 clause 28.4.2: the SD most significant octet first */
        CHECK(nssai->len == 4 && memcmp(nssai->data, "\x03\x00\x00\xab", 4) == 0);
    }
    snssai = smf_mbs_sess_build_snssai(mbs_sess);
    CHECK(snssai != NULL);
    if (snssai) {
        CHECK(snssai->sst == 3);
        CHECK_STR("0000ab", snssai->sd);
        OpenAPI_snssai_free(snssai);
    }
    request = smf_namf_build_mbs_broadcast_context_create_request(mbs_sess, NULL);
    CHECK(request != NULL);
    if (request) {
        CHECK(request->http.content && strstr(request->http.content, "\"snssai\":{\"sst\":3,\"sd\":\"0000ab\"}"));
        ogs_sbi_request_free(request);
    }

    /* an S-NSSAI without SD */
    mbs_sess->s_nssai.sd = ogs_s_nssai_sd_from_string(NULL);
    snssai = smf_mbs_sess_build_snssai(mbs_sess);
    CHECK(snssai != NULL);
    if (snssai) {
        CHECK(snssai->sst == 3);
        CHECK(snssai->sd == NULL);
        OpenAPI_snssai_free(snssai);
    }

    smf_mbs_sess_release(mbs_sess);
}

/* TS 29.518 V18.14.0 table 6.5.6.2.2-1, NOTE 2: the pre-configured default S-NSSAI is the first slice of smf.info,
 * and there is none when the configuration lists no slice. */
static void test_default_s_nssai(void)
{
    ogs_sbi_nf_info_t *nf_info = NULL;
    const ogs_s_nssai_t *s_nssai = smf_mbs_default_s_nssai();
    int saved[8], n = 0;

    CHECK(s_nssai != NULL);
    if (s_nssai) {
        CHECK(s_nssai->sst == 1);
        CHECK(s_nssai->sd.v == 1);
    }

    ogs_list_for_each(&ogs_sbi_self()->nf_instance->nf_info_list, nf_info) {
        if (n < 8) saved[n++] = nf_info->smf.num_of_slice;
        nf_info->smf.num_of_slice = 0;
    }
    CHECK(smf_mbs_default_s_nssai() == NULL);
    n = 0;
    ogs_list_for_each(&ogs_sbi_self()->nf_instance->nf_info_list, nf_info) {
        if (n < 8) nf_info->smf.num_of_slice = saved[n++];
    }
    CHECK(smf_mbs_default_s_nssai() == s_nssai);
}

/* A TMGI refreshed while an MBS session uses it keeps its place in the index of sessions by TMGI: a second
 * session on the same TMGI is still found to collide with it, and releasing the session removes it from the
 * index. */
static void test_tmgi_index_after_refresh(void)
{
    char *expiration = smf_tmgi_gen_expiration_time(60);
    ogs_tmgi_t *tmgi = smf_tmgi_allocate(expiration);
    smf_mbs_sess_t *first, *second, *third;

    ogs_free(expiration);
    CHECK(tmgi != NULL);
    if (!tmgi) return;

    first = smf_mbs_sess_create(tmgi, false, NULL, "BROADCAST", NULL, NULL, false, NULL);
    CHECK(first != NULL);
    if (!first) return;

    /* the refresh of TMGI Allocate: the expiration time is replaced by a new string */
    ogs_free(tmgi->expiration_time);
    tmgi->expiration_time = ogs_strdup("2099-01-01T00:00:00Z");

    second = smf_mbs_sess_create(tmgi, false, NULL, "BROADCAST", NULL, NULL, false, NULL);
    CHECK(second == NULL);
    if (second)
        smf_mbs_sess_release(second);

    smf_mbs_sess_release(first);

    third = smf_mbs_sess_create(tmgi, false, NULL, "BROADCAST", NULL, NULL, false, NULL);
    CHECK(third != NULL);
    if (third)
        smf_mbs_sess_release(third);

    smf_tmgi_deallocate(tmgi);
}

/* The Release of a broadcast MBS session does not take back the TMGI that the MB-SMF allocated with the Create: it
 * stays allocated for the AF to use again, until the AF deallocates it.
 * TS 29.532 V19.3.0 clause 5.3.2.4.1: “On success, the MB-SMF shall release ingress resource for the MBS session and
 * return a "204 No Content" response.”
 * TS 23.247 V19.3.0 clause 7.3.2: "It is possible for AF to stop MBS Session but keep TMGI allocated."
 * A TMGI of a Create that failed before it was answered, and one taken over from another MB-SMF, still go with the
 * session. */
static void test_tmgi_kept_after_release(void)
{
    int count = smf_tmgi_count();
    char *expiration = smf_tmgi_gen_expiration_time(60);
    ogs_tmgi_t *tmgi = smf_tmgi_allocate(expiration);
    ogs_tmgi_t key;
    char service_id[8];
    smf_mbs_sess_t *sess, *again;

    ogs_free(expiration);
    CHECK(tmgi != NULL);
    if (!tmgi) return;

    memset(&key, 0, sizeof(key));
    snprintf(service_id, sizeof(service_id), "%s", tmgi->mbs_service_id);
    key.mbs_service_id = service_id;
    key.plmn_id = tmgi->plmn_id;

    /* the Create is answered: the session is released, the TMGI is not */
    sess = smf_mbs_sess_create(tmgi, true, NULL, "BROADCAST", NULL, NULL, false, NULL);
    CHECK(sess != NULL);
    if (!sess) { smf_tmgi_deallocate(tmgi); return; }
    sess->tmgi_alloc_req = true;
    smf_mbs_sess_keep_tmgi(sess);
    smf_mbs_sess_release(sess);
    CHECK(smf_tmgi_count() == count + 1);
    CHECK(smf_tmgi_find_by_tmgi(&key) == tmgi);

    /* the AF creates the session again under that TMGI, and releases it again */
    again = smf_mbs_sess_create(tmgi, false, NULL, "BROADCAST", NULL, NULL, false, NULL);
    CHECK(again != NULL);
    if (again)
        smf_mbs_sess_release(again);
    CHECK(smf_tmgi_count() == count + 1);
    CHECK(smf_tmgi_find_by_tmgi(&key) == tmgi);

    /* only the TMGI Deallocate of the AF takes it back */
    smf_tmgi_deallocate(tmgi);
    CHECK(smf_tmgi_count() == count);
    CHECK(smf_tmgi_find_by_tmgi(&key) == NULL);

    /* the Create fails before it is answered: the TMGI allocated for it is given up with the session */
    expiration = smf_tmgi_gen_expiration_time(60);
    tmgi = smf_tmgi_allocate(expiration);
    ogs_free(expiration);
    CHECK(tmgi != NULL);
    if (!tmgi) return;
    snprintf(service_id, sizeof(service_id), "%s", tmgi->mbs_service_id);
    key.plmn_id = tmgi->plmn_id;
    sess = smf_mbs_sess_create(tmgi, true, NULL, "BROADCAST", NULL, NULL, false, NULL);
    CHECK(sess != NULL);
    if (!sess) { smf_tmgi_deallocate(tmgi); return; }
    sess->tmgi_alloc_req = true;
    smf_mbs_sess_release(sess);
    CHECK(smf_tmgi_count() == count);
    CHECK(smf_tmgi_find_by_tmgi(&key) == NULL);

    /* a TMGI taken over from another MB-SMF was not allocated for a TMGI allocation request */
    expiration = smf_tmgi_gen_expiration_time(60);
    tmgi = smf_tmgi_allocate(expiration);
    ogs_free(expiration);
    CHECK(tmgi != NULL);
    if (!tmgi) return;
    snprintf(service_id, sizeof(service_id), "%s", tmgi->mbs_service_id);
    key.plmn_id = tmgi->plmn_id;
    sess = smf_mbs_sess_create(tmgi, true, NULL, "BROADCAST", NULL, NULL, true, NULL);
    CHECK(sess != NULL);
    if (!sess) { smf_tmgi_deallocate(tmgi); return; }
    smf_mbs_sess_keep_tmgi(sess);
    smf_mbs_sess_release(sess);
    CHECK(smf_tmgi_count() == count);
    CHECK(smf_tmgi_find_by_tmgi(&key) == NULL);
}

/* The expiration time of an allocated TMGI comes from smf.mbsTmgiValidity, 600 seconds in the test configuration.
 * TS 29.532 V19.3.0 clause 5.2.2.2.1: "On success, the MB-SMF shall return a 200 OK response with a content (TmgiAllocated data structure), which contains the allocated TMGI(s) and their expiration time, i.e. one expiration time for all TMGIs." */
static struct {
    ogs_sbi_stream_common_t common;
} tmgi_stream;
static ogs_sbi_server_t tmgi_server;
static ogs_sbi_server_actions_t tmgi_server_actions;
static int tmgi_answer_status;
static char tmgi_answer_body[1024];

static bool tmgi_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    tmgi_answer_status = response->status;
    ogs_cpystrn(tmgi_answer_body, response->http.content ? response->http.content : "", sizeof(tmgi_answer_body));
    ogs_sbi_response_free(response);
    return true;
}

static void test_tmgi_validity(void)
{
    static const char *invalid[] = { "0", "-600", "abc", "600s", "", "99999999999" };
    OpenAPI_tmgi_allocate_t allocate;
    ogs_sbi_message_t message;
    ogs_tmgi_t *tmgi;
    ogs_time_t now, expiry = 0, wanted;
    size_t i;

    CHECK(smf_mbs_tmgi_validity() == 600);

    memset(&tmgi_server_actions, 0, sizeof(tmgi_server_actions));
    tmgi_server_actions.send_response = tmgi_send_response;
    memset(&tmgi_server, 0, sizeof(tmgi_server));
    tmgi_server.actions = &tmgi_server_actions;
    memset(&tmgi_stream, 0, sizeof(tmgi_stream));
    tmgi_stream.common.server = &tmgi_server;
    tmgi_answer_status = 0;

    memset(&allocate, 0, sizeof(allocate));
    allocate.is_tmgi_number = true;
    allocate.tmgi_number = 1;
    memset(&message, 0, sizeof(message));
    message.TmgiAllocate = &allocate;

    now = ogs_time_now();
    CHECK(smf_nmbsmf_handle_tmgi_allocate((ogs_sbi_stream_t *)&tmgi_stream, &message));
    CHECK(tmgi_answer_status == OGS_SBI_HTTP_STATUS_OK);

    tmgi = ogs_list_last(&smf_self()->tmgi_list);
    CHECK(tmgi && tmgi->expiration_time && ogs_sbi_time_from_string(&expiry, tmgi->expiration_time));
    wanted = now + ogs_time_from_sec(600);
    CHECK(expiry > wanted - ogs_time_from_sec(2) && expiry < wanted + ogs_time_from_sec(2));
    if (tmgi)
        smf_tmgi_deallocate(tmgi);

    /* a value that is not a positive number of seconds is refused and the validity stays */
    for (i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++)
        CHECK(!smf_mbs_tmgi_validity_configure(invalid[i]));
    CHECK(!smf_mbs_tmgi_validity_configure(NULL));
    CHECK(smf_mbs_tmgi_validity() == 600);
}

static ogs_mbs_service_area_t *area_of_tacs(const char *tac1, const char *tac2)
{
    ogs_mbs_service_area_t *area = ogs_calloc(1, sizeof(*area));
    const char *tacs[2] = { tac1, tac2 };
    int i;

    area->tai_list = ogs_calloc(1, sizeof(*area->tai_list));
    for (i = 0; i < 2; i++) {
        ogs_tai_t *tai;
        if (!tacs[i]) continue;
        tai = ogs_calloc(1, sizeof(*tai));
        ogs_plmn_id_build(&tai->plmn_id, 1, 1, 2);
        tai->tac = ogs_strdup(tacs[i]);
        ogs_list_add(area->tai_list, tai);
    }
    return area;
}

static smf_mbs_sess_t *create_session(ogs_tmgi_t *tmgi, bool allocated, bool location_dependent,
        const char *tac1, const char *tac2, smf_mbs_sess_create_result_e *result)
{
    return smf_mbs_sess_create(tmgi, allocated, NULL, "BROADCAST",
            tac1 ? area_of_tacs(tac1, tac2) : NULL, NULL, location_dependent, result);
}

/* TS 29.532 V18.6.0 table 6.2.7.3-1: MBS_SESSION_ALREADY_CREATED ("For a location dependent MBS session, this
 * error shall be used if the MBS session associated to the indicated MBS session identifier and MBS service area
 * has already been created in the MB-SMF. For non location dependent MBS session, this error shall be used if
 * the MBS session indicated by the MBS session identifier has been created in the MB-SMF.") and
 * OVERLAPPING_MBS_SERVICE_AREA ("if the new MBS service area overlaps with the service area of any MBS session
 * with the same MBS session identifier."); a full MB-SMF is neither. */
static void test_create_outcomes(void)
{
    char *expiration = smf_tmgi_gen_expiration_time(60);
    ogs_tmgi_t *tmgi = smf_tmgi_allocate(expiration);
    smf_mbs_sess_create_result_e result;
    smf_mbs_sess_t *a, *b, *c, *many[2048];
    int before, tmgis_before, n, max;

    ogs_free(expiration);
    CHECK(tmgi != NULL);
    if (!tmgi) return;
    before = ogs_list_count(&smf_self()->smf_mbs_sess_list);
    tmgis_before = smf_tmgi_count() - 1;    /* the TMGI above is the first of the test */

    /* a second session of a location independent MBS session */
    a = create_session(tmgi, true, false, NULL, NULL, &result);
    CHECK(a != NULL && result == SMF_MBS_SESS_CREATE_OK);
    b = create_session(tmgi, false, false, NULL, NULL, &result);
    CHECK(b == NULL && result == SMF_MBS_SESS_CREATE_ALREADY_CREATED);
    /* the refused session is not left in the list of sessions */
    CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == before + 1);
    /* a location dependent part next to a location independent session */
    b = create_session(tmgi, false, true, "1", NULL, &result);
    CHECK(b == NULL && result == SMF_MBS_SESS_CREATE_ALREADY_CREATED);
    smf_mbs_sess_release(a);
    /* the TMGI allocated with the only session goes with it */
    CHECK(smf_tmgi_count() == tmgis_before);

    /* location dependent: the parts of one TMGI in different areas coexist, with their own Area Session ID */
    tmgi = smf_tmgi_allocate(smf_tmgi_gen_expiration_time(60));
    CHECK(tmgi != NULL);
    if (!tmgi) return;
    a = create_session(tmgi, true, true, "1", "2", &result);
    CHECK(a != NULL && result == SMF_MBS_SESS_CREATE_OK);
    b = create_session(tmgi, false, true, "3", NULL, &result);
    CHECK(b != NULL && result == SMF_MBS_SESS_CREATE_OK);
    if (a && b) {
        CHECK(a->location_dependent && b->location_dependent);
        CHECK(a->area_session_id == 1);
        CHECK(b->area_session_id == 2);
    }
    /* the same area again: already created; an area that shares a TAI: overlapping */
    c = create_session(tmgi, false, true, "3", NULL, &result);
    CHECK(c == NULL && result == SMF_MBS_SESS_CREATE_ALREADY_CREATED);
    c = create_session(tmgi, false, true, "2", "9", &result);
    CHECK(c == NULL && result == SMF_MBS_SESS_CREATE_OVERLAPPING_MBS_SERVICE_AREA);
    /* a release frees its Area Session ID for the next part */
    if (a) smf_mbs_sess_release(a);
    c = create_session(tmgi, false, true, "7", NULL, &result);
    CHECK(c != NULL && result == SMF_MBS_SESS_CREATE_OK);
    if (c) CHECK(c->area_session_id == 1);

    /* the TMGI allocated with the first part (released above) goes with the last part */
    CHECK(smf_tmgi_count() == tmgis_before + 1);
    if (b) smf_mbs_sess_release(b);
    CHECK(smf_tmgi_count() == tmgis_before + 1);
    if (c) smf_mbs_sess_release(c);
    CHECK(smf_tmgi_count() == tmgis_before);

    /* a full MB-SMF is not "already created" */
    tmgi = smf_tmgi_allocate(smf_tmgi_gen_expiration_time(60));
    CHECK(tmgi != NULL);
    if (!tmgi) return;
    max = (int)ogs_global_conf()->max.mbs.mbs_sessions;
    CHECK(max > 0 && max <= 2048);
    for (n = 0; n < max; n++) {
        char tac[16];
        snprintf(tac, sizeof(tac), "%d", 100 + n);
        many[n] = create_session(tmgi, n == 0, true, tac, NULL, &result);
        CHECK(many[n] != NULL);
    }
    {
        smf_mbs_sess_t *extra = create_session(tmgi, false, true, "999", NULL, &result);
        CHECK(extra == NULL && result == SMF_MBS_SESS_CREATE_POOL_FULL);
    }
    /* a TMGI allocated for the request that finds the pool full is not left allocated */
    {
        int count = smf_tmgi_count();
        ogs_tmgi_t *fresh = smf_tmgi_allocate(smf_tmgi_gen_expiration_time(60));
        smf_mbs_sess_t *extra;

        CHECK(fresh != NULL && smf_tmgi_count() == count + 1);
        extra = create_session(fresh, true, false, NULL, NULL, &result);
        CHECK(extra == NULL && result == SMF_MBS_SESS_CREATE_POOL_FULL);
        CHECK(smf_tmgi_count() == count);
    }
    for (n = 0; n < max; n++)
        if (many[n]) smf_mbs_sess_release(many[n]);
    CHECK(smf_tmgi_count() == tmgis_before);
    CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == before);
}

/* An SSM of the Create request, IPv4: the multicast destination and the source address */
static ogs_ssm_t *ssm_v4(const char *dest, const char *src)
{
    ogs_ssm_t *ssm = ogs_calloc(1, sizeof(*ssm));
    struct in_addr addr;

    inet_pton(AF_INET, dest, &addr);
    ssm->dest_ip_addr.ipv4 = 1;
    ssm->dest_ip_addr.len = OGS_IPV4_LEN;
    ssm->dest_ip_addr.addr = addr.s_addr;
    inet_pton(AF_INET, src, &addr);
    ssm->src_ip_addr.ipv4 = 1;
    ssm->src_ip_addr.len = OGS_IPV4_LEN;
    ssm->src_ip_addr.addr = addr.s_addr;
    return ssm;
}

static smf_mbs_sess_t *create_part_with_ssm(ogs_tmgi_t *tmgi, bool allocated, const char *service_type, ogs_ssm_t *ssm,
        const char *tac, smf_mbs_sess_create_result_e *result)
{
    return smf_mbs_sess_create(tmgi, allocated, ssm, service_type, tac ? area_of_tacs(tac, NULL) : NULL, NULL, true, result);
}

/* TS 29.532 V19.3.0 clause 5.3.2.2.1:
 * “For a location dependent MBS service, TMGI shall be used to identify the MBS Session within 5GS. Different MBS Service Areas shall use different SSM (source specific IP multicast) addresses if multicast transport is used over N6mb.”
 * The parts of one location dependent MBS session (one TMGI) in different service areas are refused when they carry the same SSM
 * (case 764c3bc3e7e2); another TMGI, a part without an SSM and a part whose area is already served are judged as before. */
static void test_ee006c1217ed_location_dependent_parts_use_different_ssm(void)
{
    ogs_tmgi_t *tmgi = smf_tmgi_allocate(smf_tmgi_gen_expiration_time(60));
    ogs_tmgi_t *other = smf_tmgi_allocate(smf_tmgi_gen_expiration_time(60));
    smf_mbs_sess_create_result_e result;
    smf_mbs_sess_t *a, *b, *c, *d, *e, *f;
    int before, tmgis_before;

    CHECK(tmgi != NULL && other != NULL);
    if (!tmgi || !other) return;
    before = ogs_list_count(&smf_self()->smf_mbs_sess_list);
    tmgis_before = smf_tmgi_count() - 2;

    /* broadcast, the SSM of N6mb apart from the TMGI that identifies the session */
    a = create_part_with_ssm(tmgi, true, "BROADCAST", ssm_v4("232.1.1.1", "10.0.0.1"), "1", &result);
    CHECK(a != NULL && result == SMF_MBS_SESS_CREATE_OK);
    b = create_part_with_ssm(tmgi, false, "BROADCAST", ssm_v4("232.1.1.2", "10.0.0.1"), "3", &result);
    CHECK(b != NULL && result == SMF_MBS_SESS_CREATE_OK);
    c = create_part_with_ssm(tmgi, false, "BROADCAST", ssm_v4("232.1.1.1", "10.0.0.1"), "5", &result);
    CHECK(c == NULL && result == SMF_MBS_SESS_CREATE_SSM_OF_OTHER_AREA);
    CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == before + 2);
    /* the destination or the source alone makes another SSM */
    c = create_part_with_ssm(tmgi, false, "BROADCAST", ssm_v4("232.1.1.1", "10.0.0.2"), "5", &result);
    CHECK(c != NULL && result == SMF_MBS_SESS_CREATE_OK);
    /* no SSM: unicast transport over N6mb, nothing to compare */
    d = create_part_with_ssm(tmgi, false, "BROADCAST", NULL, "7", &result);
    CHECK(d != NULL && result == SMF_MBS_SESS_CREATE_OK);
    e = create_part_with_ssm(tmgi, false, "BROADCAST", NULL, "9", &result);
    CHECK(e != NULL && result == SMF_MBS_SESS_CREATE_OK);
    /* the same area is already created, an overlapping one overlaps, whatever the SSM */
    f = create_part_with_ssm(tmgi, false, "BROADCAST", ssm_v4("232.1.1.1", "10.0.0.1"), "1", &result);
    CHECK(f == NULL && result == SMF_MBS_SESS_CREATE_ALREADY_CREATED);
    f = create_part_with_ssm(tmgi, false, "BROADCAST", ssm_v4("232.1.1.1", "10.0.0.1"), "3", &result);
    CHECK(f == NULL && result == SMF_MBS_SESS_CREATE_ALREADY_CREATED);
    /* another MBS session (another TMGI) is another service: the clause names the areas of one service */
    f = create_part_with_ssm(other, true, "BROADCAST", ssm_v4("232.1.1.1", "10.0.0.1"), "5", &result);
    CHECK(f != NULL && result == SMF_MBS_SESS_CREATE_OK);
    /* the SSM of a part that is released is free for another area of the service */
    smf_mbs_sess_release(a);
    a = create_part_with_ssm(tmgi, false, "BROADCAST", ssm_v4("232.1.1.1", "10.0.0.1"), "11", &result);
    CHECK(a != NULL && result == SMF_MBS_SESS_CREATE_OK);

    if (a) smf_mbs_sess_release(a);
    if (b) smf_mbs_sess_release(b);
    if (c) smf_mbs_sess_release(c);
    if (d) smf_mbs_sess_release(d);
    if (e) smf_mbs_sess_release(e);
    if (f) smf_mbs_sess_release(f);

    /* multicast: the SSM of the request is the MBS session ID, so a second area with it is another part of the same session */
    tmgi = smf_tmgi_allocate(smf_tmgi_gen_expiration_time(60));
    CHECK(tmgi != NULL);
    if (tmgi) {
        a = create_part_with_ssm(tmgi, true, "MULTICAST", ssm_v4("232.2.2.2", "10.0.0.1"), "1", &result);
        CHECK(a != NULL && result == SMF_MBS_SESS_CREATE_OK);
        b = create_part_with_ssm(tmgi, false, "MULTICAST", ssm_v4("232.2.2.2", "10.0.0.1"), "3", &result);
        CHECK(b == NULL && result == SMF_MBS_SESS_CREATE_SSM_OF_OTHER_AREA);
        b = create_part_with_ssm(tmgi, false, "MULTICAST", ssm_v4("232.2.2.3", "10.0.0.1"), "3", &result);
        CHECK(b != NULL && result == SMF_MBS_SESS_CREATE_OK);
        if (a) smf_mbs_sess_release(a);
        if (b) smf_mbs_sess_release(b);
    }
    CHECK(smf_tmgi_count() == tmgis_before);
    CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == before);
}

/* TS 29.532 V18.6.0 cl. 5.3.2.2.1: "If the MBS service area received in the request cannot be entirely covered by
 * the MB-SMF service area, the MB-SMF shall reduce the MBS service area to be within the MB-SMF service area and
 * continue the Create service operation using the reduced MBS service area." */
/* TS 29.518 V18.14.0 table 6.5.6.2.2-1 NOTE 1: "Either the mbsServiceAreaInfoList IE or the mbsServiceArea IE shall be
 * present." A broadcast session requested without an MBS service area takes the MB-SMF service area; an MB-SMF with none
 * configured has none to give. */
static void test_own_service_area(void)
{
    ogs_mbs_service_area_t *saved = smf_self()->mbs_service_area;
    ogs_mbs_service_area_t *coverage = area_of_tacs("1", "2");
    ogs_mbs_service_area_t *empty = ogs_calloc(1, sizeof(*empty));
    ogs_mbs_service_area_t *copy;
    ogs_tai_t *tai;
    int count = 0;

    CHECK(smf_mbs_service_area_is_empty(NULL));
    CHECK(smf_mbs_service_area_is_empty(empty));
    CHECK(!smf_mbs_service_area_is_empty(coverage));

    smf_self()->mbs_service_area = NULL;
    CHECK(smf_mbs_own_service_area() == NULL);

    smf_self()->mbs_service_area = coverage;
    copy = smf_mbs_own_service_area();
    CHECK(copy != NULL && copy != coverage && copy->tai_list != NULL);
    if (copy && copy->tai_list) {
        ogs_list_for_each(copy->tai_list, tai)
            count++;
        CHECK(count == 2);
    }
    ogs_mbs_service_area_free(copy);

    smf_self()->mbs_service_area = saved;
    ogs_mbs_service_area_free(coverage);
    ogs_mbs_service_area_free(empty);
}

static void test_reduced_area_is_used(void)
{
    ogs_mbs_service_area_t *saved = smf_self()->mbs_service_area;
    ogs_mbs_service_area_t *coverage = area_of_tacs("1", "2");
    ogs_tmgi_t *tmgi = smf_tmgi_allocate(smf_tmgi_gen_expiration_time(60));
    smf_mbs_sess_t *mbs_sess;
    ogs_sbi_request_t *request;
    ogs_tai_t *tai;
    int count = 0;

    CHECK(tmgi != NULL);
    if (!tmgi) return;
    smf_self()->mbs_service_area = coverage;

    /* requested 1 and 9, covered 1 and 2: the session runs with 1 */
    mbs_sess = create_session(tmgi, true, false, "1", "9", NULL);
    CHECK(mbs_sess != NULL);
    if (mbs_sess) {
        CHECK(mbs_sess->service_area_reduced);
        CHECK(mbs_sess->mbs_service_area && mbs_sess->mbs_service_area->tai_list);
        if (mbs_sess->mbs_service_area && mbs_sess->mbs_service_area->tai_list) {
            ogs_list_for_each(mbs_sess->mbs_service_area->tai_list, tai) {
                CHECK_STR("1", tai->tac);
                count++;
            }
            CHECK(count == 1);
        }
        /* and that is what the AMF is asked to serve */
        ogs_list_init(&mbs_sess->mbs_qos_flow_list);
        ogs_list_init(&mbs_sess->mbs_fsa_id_list);
        request = smf_namf_build_mbs_broadcast_context_create_request(mbs_sess, NULL);
        CHECK(request != NULL);
        if (request) {
            CHECK(request->http.content && strstr(request->http.content, "\"tac\":\"1\"") != NULL);
            CHECK(request->http.content && strstr(request->http.content, "\"tac\":\"9\"") == NULL);
            ogs_sbi_request_free(request);
        }
        smf_mbs_sess_release(mbs_sess);
    }

    /* an area that is covered is not reduced */
    tmgi = smf_tmgi_allocate(smf_tmgi_gen_expiration_time(60));
    CHECK(tmgi != NULL);
    if (tmgi) {
        mbs_sess = create_session(tmgi, true, false, "1", "2", NULL);
        CHECK(mbs_sess != NULL);
        if (mbs_sess) {
            CHECK(!mbs_sess->service_area_reduced);
            smf_mbs_sess_release(mbs_sess);
        }
    }

    smf_self()->mbs_service_area = saved;
    ogs_mbs_service_area_free(coverage);
}

static int count_area_tais(ogs_mbs_service_area_t *area)
{
    ogs_tai_t *tai;
    int count = 0;

    if (area && area->tai_list)
        ogs_list_for_each(area->tai_list, tai) count++;
    return count;
}

/* The same TAC in any spelling is the same TAC: the coverage of an MB-SMF is written in its configuration ("1"), a
 * consumer sends the SBI spelling ("000001"), and a TAC in letters is the same in either case. What is not a number
 * is compared as text. The reduced area keeps the spelling of the request. */
static void test_tac_spelling_is_not_significant(void)
{
    ogs_mbs_service_area_t *saved = smf_self()->mbs_service_area;
    ogs_mbs_service_area_t *coverage = area_of_tacs("1", "ff");
    ogs_mbs_service_area_t *requested, *reduced = NULL;

    smf_self()->mbs_service_area = coverage;

    /* requested 000001 and 0000FF, covered 1 and ff: nothing is reduced */
    requested = area_of_tacs("000001", "0000FF");
    CHECK(!smf_mbs_service_area_reduce(requested, &reduced));
    CHECK(reduced == NULL);
    ogs_mbs_service_area_free(requested);

    /* requested 000001 and 000063, covered 1 and ff: 000001 stays, in the spelling of the request */
    requested = area_of_tacs("000001", "000063");
    CHECK(smf_mbs_service_area_reduce(requested, &reduced));
    CHECK(count_area_tais(reduced) == 1);
    if (reduced && reduced->tai_list)
        CHECK_STR("000001", ((ogs_tai_t *)ogs_list_first(reduced->tai_list))->tac);
    ogs_mbs_service_area_free(reduced);
    reduced = NULL;
    ogs_mbs_service_area_free(requested);

    /* the NR NTN Intended Service Areas of the request are kept, in order, by the reduction (TS 29.571 V19.8.0 clause 5.9.4.4
     * NOTE 2: the MB-SMF transfers them transparently) */
    requested = area_of_tacs("000001", "000063");
    requested->intended_area_list = ogs_calloc(1, sizeof(*requested->intended_area_list));
    {
        const char *isa_text[] = {"AQID/v8=", "oA=="};
        int i;

        for (i = 0; i < 2; i++) {
            ogs_intended_service_area_t *isa = ogs_calloc(1, sizeof(*isa));

            isa->bytes = ogs_strdup(isa_text[i]);
            ogs_list_add(requested->intended_area_list, isa);
        }
    }
    CHECK(smf_mbs_service_area_reduce(requested, &reduced));
    CHECK(reduced && reduced->intended_area_list && ogs_list_count(reduced->intended_area_list) == 2);
    if (reduced && reduced->intended_area_list && ogs_list_count(reduced->intended_area_list) == 2) {
        ogs_intended_service_area_t *first = ogs_list_first(reduced->intended_area_list);
        ogs_intended_service_area_t *second = ogs_list_next(first);

        CHECK_STR("AQID/v8=", first->bytes);
        CHECK_STR("oA==", second->bytes);
        CHECK(first != ogs_list_first(requested->intended_area_list));
    }
    ogs_mbs_service_area_free(reduced);
    reduced = NULL;
    ogs_mbs_service_area_free(requested);

    /* a TAC that is not a number is compared as text */
    smf_self()->mbs_service_area = NULL;
    ogs_mbs_service_area_free(coverage);
    coverage = area_of_tacs("zz", NULL);
    smf_self()->mbs_service_area = coverage;
    requested = area_of_tacs("zz", NULL);
    CHECK(!smf_mbs_service_area_reduce(requested, &reduced));
    ogs_mbs_service_area_free(requested);
    requested = area_of_tacs("0", NULL);
    CHECK(smf_mbs_service_area_reduce(requested, &reduced));
    CHECK(count_area_tais(reduced) == 0);
    ogs_mbs_service_area_free(reduced);
    ogs_mbs_service_area_free(requested);

    smf_self()->mbs_service_area = saved;
    ogs_mbs_service_area_free(coverage);
}

/* TS 29.532 V18.6.0 cl. 5.3.2.2.1, step 2a: the response contains "list of MBS FSA IDs, if any, for a broadcast
 * MBS session" (six hexadecimal digits, TS 23.003 V18.8.0 cl. 30.4). */
/* TS 29.571 V18.12.0, type MbsSession, attribute nrRedCapUeInfo (NrRedCapUeInfo, O, 0..1): "Indicates whether the
 * broadcast MBS session is intended only for NR (e)RedCap UEs, only for UEs that are neither NR RedCap UEs nor NR
 * eRedCap UEs, or for any kind of UEs." The model carries it as a string and writes it back unchanged. */
static void test_97fd51f847b3_nr_red_cap_ue_info_model(void)
{
    cJSON *json = cJSON_Parse("{\"serviceType\":\"BROADCAST\",\"nrRedCapUeInfo\":\"NR_REDCAP_UE_ONLY\"}");
    OpenAPI_ext_mbs_session_t *session = OpenAPI_ext_mbs_session_parseFromJSON(json);
    cJSON *back = NULL, *member = NULL;

    cJSON_Delete(json);
    CHECK(session != NULL);
    CHECK(session && session->nr_red_cap_ue_info == OpenAPI_nr_red_cap_ue_info_NR_REDCAP_UE_ONLY);
    back = session ? OpenAPI_ext_mbs_session_convertToJSON(session) : NULL;
    member = back ? cJSON_GetObjectItemCaseSensitive(back, "nrRedCapUeInfo") : NULL;
    CHECK(member && cJSON_IsString(member) && strcmp(member->valuestring, "NR_REDCAP_UE_ONLY") == 0);
    if (back) cJSON_Delete(back);
    if (session) OpenAPI_ext_mbs_session_free(session);

    json = cJSON_Parse("{\"serviceType\":\"BROADCAST\"}");
    session = OpenAPI_ext_mbs_session_parseFromJSON(json);
    cJSON_Delete(json);
    CHECK(session && session->nr_red_cap_ue_info == OpenAPI_nr_red_cap_ue_info_NULL);
    back = session ? OpenAPI_ext_mbs_session_convertToJSON(session) : NULL;
    CHECK(back && cJSON_GetObjectItemCaseSensitive(back, "nrRedCapUeInfo") == NULL);
    if (back) cJSON_Delete(back);
    if (session) OpenAPI_ext_mbs_session_free(session);
}

/* The Supported UE Type List of the MBS Session Setup or Modification Request Transfer. TS 38.413 V18.8.0 clause
 * 9.3.5.3: "Supported UE Type List |  | 0..<maxnoofUETypes> |  | YES | ignore" with "Supported UE Type | M |  |
 * ENUMERATED (Non-(e)RedCap UE, (e)RedCap UE, ...)". TS 23.247 V18.8.0 clause 7.3.1: "the MB-SMF includes the "NR
 * RedCap UE Information" parameter in N2 SM information." */
static int supported_ue_types_of(smf_mbs_sess_t *mbs_sess, long *types, int max)
{
    ogs_pkbuf_t *pkbuf = ngap_build_mbs_session_setup_or_modification_request_transfer(mbs_sess);
    NGAP_MBSSessionSetupOrModRequestTransfer_t message;
    int i, count = -1;

    CHECK(pkbuf != NULL);
    if (!pkbuf)
        return -1;
    memset(&message, 0, sizeof(message));
    CHECK(ogs_asn_decode(&asn_DEF_NGAP_MBSSessionSetupOrModRequestTransfer, &message, sizeof(message), pkbuf) ==
            OGS_OK);
    for (i = 0; i < OGS_ASN_LIST_COUNT(message.protocolIEs); i++) {
        NGAP_MBSSessionSetupOrModRequestTransferIEs_t *ie = OGS_ASN_LIST_GET(message.protocolIEs, i);

        if (ie->id == NGAP_ProtocolIE_ID_id_SupportedUETypeList) {
            int n;

            CHECK(ie->criticality == NGAP_Criticality_ignore);
            count = ie->value.choice.SupportedUETypeList->list.count;
            for (n = 0; n < count && n < max; n++)
                types[n] = *ie->value.choice.SupportedUETypeList->list.array[n];
        }
    }
    ogs_asn_free(&asn_DEF_NGAP_MBSSessionSetupOrModRequestTransfer, &message);
    ogs_pkbuf_free(pkbuf);
    return count;
}

static void test_nr_red_cap_ue_info_n2(void)
{
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();
    long types[8];

    CHECK(smf_mbs_nr_red_cap_from_string(NULL) == SMF_MBS_NR_RED_CAP_NONE);
    CHECK(smf_mbs_nr_red_cap_from_string("NR_REDCAP_UE_ONLY") == SMF_MBS_NR_RED_CAP_UE_ONLY);
    CHECK(smf_mbs_nr_red_cap_from_string("BOTH_NR_REDCAP_UE_AND_NON_REDCAP_UE") == SMF_MBS_NR_RED_CAP_BOTH);
    CHECK(smf_mbs_nr_red_cap_from_string("NON_REDCAP_UE_ONLY") == SMF_MBS_NR_RED_CAP_NON_REDCAP_UE_ONLY);
    CHECK(smf_mbs_nr_red_cap_from_string("SOMETHING_ELSE") == SMF_MBS_NR_RED_CAP_NONE);
    if (!mbs_sess) {
        CHECK(0);
        return;
    }

    /* absent: the IE is left out */
    CHECK(supported_ue_types_of(mbs_sess, types, 8) == -1);

    mbs_sess->nr_red_cap_ue_info = SMF_MBS_NR_RED_CAP_UE_ONLY;
    CHECK(supported_ue_types_of(mbs_sess, types, 8) == 1 && types[0] == NGAP_SupportedUEType_redCap_eRedCap_UE);
    mbs_sess->nr_red_cap_ue_info = SMF_MBS_NR_RED_CAP_NON_REDCAP_UE_ONLY;
    CHECK(supported_ue_types_of(mbs_sess, types, 8) == 1 && types[0] == NGAP_SupportedUEType_non_RedCap_eRedCap_UE);
    mbs_sess->nr_red_cap_ue_info = SMF_MBS_NR_RED_CAP_BOTH;
    CHECK(supported_ue_types_of(mbs_sess, types, 8) == 2 && types[0] == NGAP_SupportedUEType_non_RedCap_eRedCap_UE &&
            types[1] == NGAP_SupportedUEType_redCap_eRedCap_UE);

    /* a multicast session carries no NR RedCap UE information */
    ogs_free(mbs_sess->service_type);
    mbs_sess->service_type = ogs_strdup("MULTICAST");
    CHECK(supported_ue_types_of(mbs_sess, types, 8) == -1);

    smf_mbs_sess_release(mbs_sess);
}

/* TS 29.518 V18.14.0 table 6.5.6.2.10-1, type ContextStatusNotificationResponse: "mbsSessionId | MbsSessionId | M |
 * 1", "areaSessionId | AreaSessionId | C | 0..1" and "n2MbsSmInfoList | array(N2MbsSmInfo) | O | 1..10"; and the
 * NgapIeType values "BC_TRA_REQ", "BC_TRA_RSP" and "BC_TRA_FAIL" (Broadcast Transport Request, Response and Failure
 * Transfer). */
static void test_context_status_notification_response_model(void)
{
    const char *text = "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"001\","
        "\"mnc\":\"01\"}}},\"areaSessionId\":3,\"n2MbsSmInfoList\":[{\"ngapIeType\":\"BC_TRA_RSP\","
        "\"ngapData\":{\"contentId\":\"n2msg1\"}}]}";
    cJSON *json = cJSON_Parse(text), *back;
    OpenAPI_context_status_notification_response_t *response =
        OpenAPI_context_status_notification_response_parseFromJSON(json);
    OpenAPI_n2_mbs_sm_info_t *info = NULL;

    cJSON_Delete(json);
    CHECK(response != NULL);
    if (!response)
        return;
    CHECK(response->mbs_session_id && response->mbs_session_id->tmgi);
    CHECK(response->is_area_session_id && response->area_session_id == 3);
    CHECK(response->n2_mbs_sm_info_list && response->n2_mbs_sm_info_list->count == 1);
    if (response->n2_mbs_sm_info_list && response->n2_mbs_sm_info_list->count == 1)
        info = response->n2_mbs_sm_info_list->first->data;
    CHECK(info && info->ngap_ie_type == OpenAPI_ngap_ie_type_BC_TRA_RSP);
    back = OpenAPI_context_status_notification_response_convertToJSON(response);
    CHECK(back && cJSON_GetObjectItemCaseSensitive(back, "mbsSessionId") &&
            cJSON_GetObjectItemCaseSensitive(back, "n2MbsSmInfoList"));
    if (back) cJSON_Delete(back);
    OpenAPI_context_status_notification_response_free(response);

    CHECK(OpenAPI_ngap_ie_type_FromString((char *)"BC_TRA_REQ") == OpenAPI_ngap_ie_type_BC_TRA_REQ);
    CHECK(OpenAPI_ngap_ie_type_FromString((char *)"BC_TRA_FAIL") == OpenAPI_ngap_ie_type_BC_TRA_FAIL);
    CHECK(strcmp(OpenAPI_ngap_ie_type_ToString(OpenAPI_ngap_ie_type_BC_TRA_RSP), "BC_TRA_RSP") == 0);

    /* the mandatory mbsSessionId */
    json = cJSON_Parse("{\"areaSessionId\":1}");
    CHECK(OpenAPI_context_status_notification_response_parseFromJSON(json) == NULL);
    cJSON_Delete(json);
}

static void test_cde3d39040c2_fsa_id_list(void)
{
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();
    smf_mbs_fsa_id_t *a, *b;
    OpenAPI_list_t *list;
    OpenAPI_lnode_t *node;
    int count = 0;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    CHECK(smf_mbs_sess_build_fsa_id_list(mbs_sess) == NULL);

    a = ogs_calloc(1, sizeof(*a));
    a->id = ogs_uint24_from_string_hexadecimal((char *)"00abcd");
    ogs_list_add(&mbs_sess->mbs_fsa_id_list, a);
    b = ogs_calloc(1, sizeof(*b));
    b->id = ogs_uint24_from_string_hexadecimal((char *)"7");
    ogs_list_add(&mbs_sess->mbs_fsa_id_list, b);

    list = smf_mbs_sess_build_fsa_id_list(mbs_sess);
    CHECK(list != NULL);
    if (list) {
        OpenAPI_list_for_each(list, node) {
            if (count == 0) CHECK_STR("00abcd", (char *)node->data);
            if (count == 1) CHECK_STR("000007", (char *)node->data);
            count++;
        }
        CHECK(count == 2);
        OpenAPI_list_for_each(list, node)
            ogs_free(node->data);
        OpenAPI_list_free(list);
    }

    smf_mbs_sess_release(mbs_sess);
}

/* TS 29.518 V18.14.0 cl. 5.6.2.2: the ContextCreate "may also include the maxResponseTime IE" and "the MB-SMF
 * instance ID and MB-SMF service instance ID". Both are those of the MB-SMF instance registered at the NRF. */
static void test_99fee8bbaf22_context_create_optional_ids(void)
{
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();
    ogs_sbi_nf_instance_t *self_nf = ogs_sbi_self()->nf_instance;
    ogs_sbi_nf_instance_t *mbs_nf;
    ogs_sbi_nf_service_t *service;
    ogs_sbi_request_t *request;
    char expected[200];

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    /* no MB-SMF instance registered, no time configured: neither identity is given */
    request = smf_namf_build_mbs_broadcast_context_create_request(mbs_sess, NULL);
    CHECK(request != NULL);
    if (request) {
        CHECK(request->http.content && strstr(request->http.content, "mbsmfId") == NULL);
        CHECK(request->http.content && strstr(request->http.content, "mbsmfServiceInstId") == NULL);
        CHECK(request->http.content && strstr(request->http.content, "maxResponseTime") == NULL);
        ogs_sbi_request_free(request);
    }

    /* the MB-SMF instance of the process: its own ID, and the ID of its Nmbsmf_MBSSession service, not the SMF's */
    smf_sbi_build_nf_instances();
    mbs_nf = smf_sbi_mbs_nf_instance();
    CHECK(mbs_nf != NULL);
    service = mbs_nf ? ogs_sbi_nf_service_find_by_name(mbs_nf, OpenAPI_service_name_nmbsmf_mbssession) : NULL;
    CHECK(service != NULL);
    smf_self()->has_mbs_max_response_time = true;
    smf_self()->mbs_max_response_time = 7;
    request = smf_namf_build_mbs_broadcast_context_create_request(mbs_sess, NULL);
    CHECK(request != NULL);
    if (request && mbs_nf && service) {
        snprintf(expected, sizeof(expected), "\"mbsmfId\":\"%s\"", mbs_nf->id);
        CHECK(request->http.content && strstr(request->http.content, expected) != NULL);
        snprintf(expected, sizeof(expected), "\"mbsmfId\":\"%s\"", self_nf->id);
        CHECK(request->http.content && strstr(request->http.content, expected) == NULL);
        snprintf(expected, sizeof(expected), "\"mbsmfServiceInstId\":\"%s\"", service->id);
        CHECK(request->http.content && strstr(request->http.content, expected) != NULL);
        CHECK(request->http.content && strstr(request->http.content, "\"maxResponseTime\":7") != NULL);
    }
    if (request)
        ogs_sbi_request_free(request);
    smf_self()->has_mbs_max_response_time = false;

    /* take the NF instances built here away again */
    if (mbs_nf) {
        ogs_sbi_nf_service_remove_all(mbs_nf);
        ogs_sbi_nf_instance_remove(mbs_nf);
    }
    ogs_sbi_nf_service_remove_all(self_nf);
    ogs_sbi_nf_instance_clear(self_nf);

    smf_mbs_sess_release(mbs_sess);
}

/*
 * TS 29.518 V19.8.0 clause 5.6.2.2: "The NF Service Consumer (e.g. MB-SMF) shall create a broadcast MBS session context by using the HTTP POST method as shown in Figure 5.6.2.2-1."
 * TS 29.518 V19.8.0 clause 5.6.2.2: "1. The NF Service Consumer shall send a POST request targeting the Broadcast MBS session contexts collection resource of the AMF. The content of the POST request shall contain the following information:"
 *
 * Acceptance criterion: the request of the MB-SMF that creates the context of a broadcast MBS session in the AMF is a POST of the
 * service namf-mbs-bc that targets the collection resource of the contexts (mbs-contexts, no context named), and its content is the
 * ContextCreateReqData with the MBS session ID of the session.
 * Case 08fd4dae9294.
 */
static void test_08fd4dae9294_the_broadcast_context_is_created_by_a_post_to_the_contexts_collection(void)
{
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();
    ogs_sbi_request_t *request;
    char expected[80];

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    request = smf_namf_build_mbs_broadcast_context_create_request(mbs_sess, NULL);
    CHECK(request != NULL);
    if (request) {
        CHECK_STR("POST", request->h.method);
        CHECK_STR("namf-mbs-bc", request->h.service.name);
        CHECK_STR("v1", request->h.api.version);
        CHECK_STR("mbs-contexts", request->h.resource.component[0]);
        CHECK(request->h.resource.component[1] == NULL);
        CHECK(request->http.content != NULL);
        CHECK(request->http.content && strstr(request->http.content, "\"mbsSessionId\"") != NULL);
        snprintf(expected, sizeof(expected), "\"mbsServiceId\":\"%s\"", mbs_sess->tmgi->mbs_service_id);
        CHECK(request->http.content && strstr(request->http.content, expected) != NULL);
        ogs_sbi_request_free(request);
    }

    smf_mbs_sess_release(mbs_sess);
}

/* TS 29.571 V19.8.0 table 5.9.4.3-1: “IP multicast address used as destination address in related IP packets for identifying the multicast service associated with the source.” */
static void test_ssm_addresses_are_ip_addresses(void)
{
    static const struct {
        const char *json;
        bool valid;
    } cases[] = {
        { "{\"sourceIpAddr\":{\"ipv4Addr\":\"10.0.0.1\"},\"destIpAddr\":{\"ipv4Addr\":\"232.1.1.1\"}}", true },
        { "{\"sourceIpAddr\":{\"ipv6Addr\":\"2001:db8::1\"},\"destIpAddr\":{\"ipv6Addr\":\"ff3e::1\"}}", true },
        { "{\"sourceIpAddr\":{\"ipv6Prefix\":\"2001:db8::/64\"},\"destIpAddr\":{\"ipv6Addr\":\"ff3e::1\"}}", false },
        { "{\"sourceIpAddr\":{\"ipv6Addr\":\"2001:db8::1\"},\"destIpAddr\":{\"ipv6Prefix\":\"ff3e::/96\"}}", false },
        { "{\"sourceIpAddr\":{\"ipv4Addr\":\"10.0.0\"},\"destIpAddr\":{\"ipv4Addr\":\"232.1.1.1\"}}", false },
        { "{\"sourceIpAddr\":{\"ipv6Addr\":\"2001:db8::1\"},\"destIpAddr\":{\"ipv6Addr\":\"ff3e::1::2\"}}", false },
    };
    size_t i;

    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        cJSON *json = cJSON_Parse(cases[i].json);
        OpenAPI_ssm_t *Ssm = OpenAPI_ssm_parseFromJSON(json);
        ogs_ssm_t ssm;

        cJSON_Delete(json);
        CHECK(Ssm != NULL);
        if (!Ssm)
            continue;
        memset(&ssm, 0xff, sizeof(ssm));
        CHECK(ogs_sbi_parse_ssm(&ssm, Ssm) == cases[i].valid);
        if (i == 0)
            CHECK(ssm.src_ip_addr.ipv4 && !ssm.src_ip_addr.ipv6 && ssm.src_ip_addr.len == OGS_IPV4_LEN &&
                    ssm.dest_ip_addr.ipv4 && !ssm.dest_ip_addr.ipv6 &&
                    ssm.dest_ip_addr.addr == htobe32(0xe8010101));
        OpenAPI_ssm_free(Ssm);
    }
}

/* An SSM that is not two IP addresses is refused before anything is allocated: 400 ERROR_INPUT_PARAMETERS
 * (TS 29.532 V19.3.0 table 6.2.7.3-1). */
static void test_create_with_an_ssm_prefix_is_refused(void)
{
    static const char *const body =
        "{\"mbsSession\":{\"mbsSessionId\":{\"ssm\":{\"sourceIpAddr\":{\"ipv6Prefix\":\"2001:db8::/64\"},"
        "\"destIpAddr\":{\"ipv6Addr\":\"ff3e::1\"}}},\"tmgiAllocReq\":true,\"serviceType\":\"MULTICAST\","
        "\"snssai\":{\"sst\":1}}}";
    cJSON *json = cJSON_Parse(body);
    OpenAPI_create_req_data_t *req = OpenAPI_create_req_data_parseFromJSON(json);
    ogs_sbi_message_t message;
    int sessions = ogs_list_count(&smf_self()->smf_mbs_sess_list);
    int tmgis = smf_tmgi_count();

    cJSON_Delete(json);
    CHECK(req != NULL);
    if (!req)
        return;
    memset(&tmgi_server_actions, 0, sizeof(tmgi_server_actions));
    tmgi_server_actions.send_response = tmgi_send_response;
    memset(&tmgi_server, 0, sizeof(tmgi_server));
    tmgi_server.actions = &tmgi_server_actions;
    memset(&tmgi_stream, 0, sizeof(tmgi_stream));
    tmgi_stream.common.server = &tmgi_server;
    tmgi_answer_status = 0;
    memset(&message, 0, sizeof(message));
    message.CreateReqData = req;

    smf_nmbsmf_handle_mbs_session_create((ogs_sbi_stream_t *)&tmgi_stream, &message);
    CHECK(tmgi_answer_status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(strstr(tmgi_answer_body, "ERROR_INPUT_PARAMETERS") != NULL);
    CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == sessions);
    CHECK(smf_tmgi_count() == tmgis);
    OpenAPI_create_req_data_free(req);
}

/* TS 29.571 V19.8.0 table 5.9.4.1-1: “At least one of the tmgi IE and ssm IE shall be present.” */

static void check_create_is_refused_as_erroneous(const char *body)
{
    cJSON *json = cJSON_Parse(body);
    OpenAPI_create_req_data_t *req = OpenAPI_create_req_data_parseFromJSON(json);
    ogs_sbi_message_t message;
    int sessions = ogs_list_count(&smf_self()->smf_mbs_sess_list);
    int tmgis = smf_tmgi_count();

    cJSON_Delete(json);
    CHECK(req != NULL);
    if (!req)
        return;
    memset(&tmgi_server_actions, 0, sizeof(tmgi_server_actions));
    tmgi_server_actions.send_response = tmgi_send_response;
    memset(&tmgi_server, 0, sizeof(tmgi_server));
    tmgi_server.actions = &tmgi_server_actions;
    memset(&tmgi_stream, 0, sizeof(tmgi_stream));
    tmgi_stream.common.server = &tmgi_server;
    tmgi_answer_status = 0;
    memset(&message, 0, sizeof(message));
    message.CreateReqData = req;

    smf_nmbsmf_handle_mbs_session_create((ogs_sbi_stream_t *)&tmgi_stream, &message);
    CHECK(tmgi_answer_status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(strstr(tmgi_answer_body, "ERROR_INPUT_PARAMETERS") != NULL);
    CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == sessions);
    CHECK(smf_tmgi_count() == tmgis);
    OpenAPI_create_req_data_free(req);
}

static void test_create_with_an_mbs_session_id_without_tmgi_nor_ssm_is_refused(void)
{
    check_create_is_refused_as_erroneous(
        "{\"mbsSession\":{\"mbsSessionId\":{\"nid\":\"00000000001\"},\"serviceType\":\"BROADCAST\","
        "\"snssai\":{\"sst\":1}}}");
    check_create_is_refused_as_erroneous(
        "{\"mbsSession\":{\"mbsSessionId\":{\"nid\":\"00000000001\"},\"tmgiAllocReq\":true,"
        "\"serviceType\":\"BROADCAST\",\"snssai\":{\"sst\":1}}}");
}

/*
 * Case 7ba40fb27217: the Create request of an MBS session has the mbsSessionId or the tmgiAllocReq, and both only when the mbsSessionId has
 * no TMGI; a request without either, with the tmgiAllocReq false alone, or with a TMGI and the request for another one is refused as an
 * erroneous request, and nothing is created.
 * TS 29.571 V19.8.0 clause 5.9.4.6: “NOTE 1: At least one of the mbsSessionId IE and tmgiAllocReq IE shall be present. Both may be present if the mbsSessionId IE does not contain a TMGI (i.e. if it only contains a SSM).”
 */
static void test_7ba40fb27217_note_1_one_of_the_session_id_and_the_tmgi_request_is_there_and_both_only_for_a_ssm(void)
{
    check_create_is_refused_as_erroneous("{\"mbsSession\":{\"serviceType\":\"BROADCAST\",\"snssai\":{\"sst\":1}}}");
    check_create_is_refused_as_erroneous(
        "{\"mbsSession\":{\"tmgiAllocReq\":false,\"serviceType\":\"BROADCAST\",\"snssai\":{\"sst\":1}}}");
    check_create_is_refused_as_erroneous(
        "{\"mbsSession\":{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"0000ff\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}},"
        "\"tmgiAllocReq\":true,\"serviceType\":\"BROADCAST\",\"snssai\":{\"sst\":1}}}");
}

/*
 * Case 9c52423ca8db: the MB-SMF holds the MBS sessions of 800 concurrently operating groups, each with a TMGI of its own, in the
 * configuration as it is shipped.
 * TS 22.261 V19.15.0 clause 6.13.2: “The 5G system shall be able to support broadcast/multicast of voice, data and video group communication, allowing at least 800 concurrently operating groups per geographic area.”
 */
static void test_9c52423ca8db_the_mb_smf_holds_800_groups(void)
{
    enum { GROUPS = 800 };
    smf_mbs_sess_t **sess = ogs_calloc(GROUPS, sizeof(*sess));
    smf_mbs_sess_create_result_e result;
    int i, refused = 0, before = ogs_list_count(&smf_self()->smf_mbs_sess_list);
    int tmgis_before = smf_tmgi_count();

    CHECK(ogs_global_conf()->max.mbs.mbs_sessions >= GROUPS);
    CHECK(ogs_global_conf()->max.mbs.tmgis >= GROUPS);
    for (i = 0; i < GROUPS; i++) {
        char *expiration = smf_tmgi_gen_expiration_time(60);
        ogs_tmgi_t *tmgi = smf_tmgi_allocate(expiration);

        ogs_free(expiration);
        if (!tmgi) {
            refused++;
            continue;
        }
        sess[i] = create_session(tmgi, true, false, NULL, NULL, &result);
        if (!sess[i])
            refused++;
    }
    CHECK(refused == 0);
    CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == before + GROUPS - refused);
    CHECK(smf_tmgi_count() == tmgis_before + GROUPS - refused);
    for (i = 0; i < GROUPS; i++)
        if (sess[i])
            smf_mbs_sess_release(sess[i]);
    CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == before);
    CHECK(smf_tmgi_count() == tmgis_before);
    ogs_free(sess);
}

/* TS 29.571 V18.12.0 DateTime (RFC 3339 date-time): the MBS start and termination times of a Create request */
static void test_date_time(void)
{
    CHECK(smf_is_date_time("2026-11-01T10:00:00Z"));
    CHECK(smf_is_date_time("2026-11-01T10:00:00.123456Z"));
    CHECK(smf_is_date_time("2026-11-01T10:00:00+01:00"));
    CHECK(!smf_is_date_time(NULL));
    CHECK(!smf_is_date_time(""));
    CHECK(!smf_is_date_time("tomorrow"));
    CHECK(!smf_is_date_time("2026-11-01"));
}

static OpenAPI_mbs_service_info_t *service_info_with_5qis(const int *five_qis, int n)
{
    OpenAPI_list_t *comps = OpenAPI_list_create();
    int i;

    for (i = 0; i < n; i++) {
        OpenAPI_mbs_qo_s_req_t *qos = ogs_calloc(1, sizeof(*qos));
        OpenAPI_mbs_media_comp_rm_t *comp = ogs_calloc(1, sizeof(*comp));
        qos->_5qi = five_qis[i];
        comp->mbs_qo_s_req = qos;
        OpenAPI_list_add(comps, OpenAPI_map_create(ogs_msprintf("%d", i + 1), comp));
    }
    return OpenAPI_mbs_service_info_create(comps, 0, NULL, NULL);
}

/* TS 29.532 V18.6.0 table 6.2.7.3-1: INVALID_MBS_SERVICE_INFO; TS 29.571 V18.12.0 5Qi: "within the range 0 to
 * 255"; TS 38.413 V18.8.0 maxnoofMBSQoSFlows: "Value is 64." */
static void test_service_info_validity(void)
{
    const char *detail = NULL;
    int ok[3] = { 9, 0, 255 };
    int bad_high[2] = { 9, 256 };
    int bad_low[1] = { -1 };
    int many[SMF_MBS_MAX_QOS_FLOWS + 1];
    OpenAPI_mbs_service_info_t *info;
    int i;

    CHECK(smf_nmbsmf_mbs_service_info_is_valid(NULL, &detail));

    info = service_info_with_5qis(ok, 3);
    CHECK(smf_nmbsmf_mbs_service_info_is_valid(info, &detail));
    info = service_info_with_5qis(bad_high, 2);
    CHECK(!smf_nmbsmf_mbs_service_info_is_valid(info, &detail));
    CHECK(detail && strstr(detail, "5qi") != NULL);
    info = service_info_with_5qis(bad_low, 1);
    CHECK(!smf_nmbsmf_mbs_service_info_is_valid(info, &detail));

    for (i = 0; i <= SMF_MBS_MAX_QOS_FLOWS; i++)
        many[i] = 9;
    info = service_info_with_5qis(many, SMF_MBS_MAX_QOS_FLOWS);
    CHECK(smf_nmbsmf_mbs_service_info_is_valid(info, &detail));
    info = service_info_with_5qis(many, SMF_MBS_MAX_QOS_FLOWS + 1);
    CHECK(!smf_nmbsmf_mbs_service_info_is_valid(info, &detail));
    CHECK(detail && strstr(detail, "flows") != NULL);
}

/* TS 29.214 V18.4.0 cl. 5.3.8, Flow-Description AVP: "The Source Port may be omitted to indicate that any source
 * port is allowed. Lists or ranges shall not be used.", "Only the Action "permit" shall be used.", "No "options"
 * shall be used.", "The invert modifier "!" for addresses shall not be used.", "The keyword "assigned" shall not
 * be used.", "the Flow description AVP shall be used to describe a single IP flow." */
static void test_flow_description_restrictions(void)
{
    static const char *const valid[] = {
        "permit out ip from any to any",
        "permit out 17 from 10.0.0.1 to 224.0.2.1 5004",
        "permit in 17 from 10.0.0.1/24 5000 to 224.0.2.1/32 5004",
        "permit out udp from 2001:db8::1 to ff3e::1 5004-5010",
        "permit out udp from any to any 5004,5006",
        "permit out ip from me to any",
        "permit  out  tcp  from any to any",
        "permit out tcp from any 80 to any",
    };
    static const struct { const char *desc; smf_nmbsmf_flow_desc_result_e result; const char *fault; } bad[] = {
        { "permit out udp from any 5000-5010 to any 5004", SMF_NMBSMF_FLOW_DESC_RESTRICTION, "source port" },
        { "permit out udp from any 5000,5002 to any 5004", SMF_NMBSMF_FLOW_DESC_RESTRICTION, "source port" },
        { "deny out udp from any to any", SMF_NMBSMF_FLOW_DESC_RESTRICTION, "permit" },
        { "permit out udp from any to any 5004 frag", SMF_NMBSMF_FLOW_DESC_RESTRICTION, "options" },
        { "permit out tcp from any to any established", SMF_NMBSMF_FLOW_DESC_RESTRICTION, "options" },
        { "permit out udp from !10.0.0.1 to any", SMF_NMBSMF_FLOW_DESC_RESTRICTION, "invert" },
        { "permit out udp from any to !224.0.2.1 5004", SMF_NMBSMF_FLOW_DESC_RESTRICTION, "invert" },
        { "permit out udp from ! 10.0.0.1 to any", SMF_NMBSMF_FLOW_DESC_RESTRICTION, "invert" },
        { "permit out udp from assigned to any", SMF_NMBSMF_FLOW_DESC_RESTRICTION, "assigned" },
        { "permit out udp from any to assigned 5004", SMF_NMBSMF_FLOW_DESC_RESTRICTION, "assigned" },
        { "permit out udp from any to any permit in udp from any to any", SMF_NMBSMF_FLOW_DESC_RESTRICTION, "single" },
        { "", SMF_NMBSMF_FLOW_DESC_MALFORMED, "empty" },
        { "allow out udp from any to any", SMF_NMBSMF_FLOW_DESC_MALFORMED, "action" },
        { "permit sideways udp from any to any", SMF_NMBSMF_FLOW_DESC_MALFORMED, "permit in|out" },
        { "permit out udp from any", SMF_NMBSMF_FLOW_DESC_MALFORMED, "to" },
    };
    OpenAPI_mbs_service_info_t *info;
    OpenAPI_mbs_media_comp_rm_t *comp;
    OpenAPI_map_t *pair;
    const char *detail = NULL;
    size_t i;

    for (i = 0; i < sizeof(valid) / sizeof(valid[0]); i++) {
        detail = NULL;
        CHECK(smf_nmbsmf_flow_description_check(valid[i], &detail) == SMF_NMBSMF_FLOW_DESC_OK);
    }
    for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        detail = NULL;
        CHECK(smf_nmbsmf_flow_description_check(bad[i].desc, &detail) == bad[i].result);
        CHECK(detail && strstr(detail, bad[i].fault) != NULL);
    }

    /* through the service information: the flow of media component 2 carries the fault */
    {
        int five_qis[2] = { 9, 9 };

        info = service_info_with_5qis(five_qis, 2);
        CHECK(smf_nmbsmf_mbs_flow_descriptions_check(NULL, &detail) == SMF_NMBSMF_FLOW_DESC_OK);
        CHECK(smf_nmbsmf_mbs_flow_descriptions_check(info, &detail) == SMF_NMBSMF_FLOW_DESC_OK);
        pair = (OpenAPI_map_t *)info->mbs_media_comps->first->next->data;
        comp = (OpenAPI_mbs_media_comp_rm_t *)pair->value;
        comp->mbs_flow_descs = OpenAPI_list_create();
        OpenAPI_list_add(comp->mbs_flow_descs, ogs_strdup("permit out udp from any to 224.0.2.1 5004"));
        CHECK(smf_nmbsmf_mbs_flow_descriptions_check(info, &detail) == SMF_NMBSMF_FLOW_DESC_OK);
        OpenAPI_list_add(comp->mbs_flow_descs, ogs_strdup("permit out udp from any to 224.0.2.1 5004 frag"));
        CHECK(smf_nmbsmf_mbs_flow_descriptions_check(info, &detail) == SMF_NMBSMF_FLOW_DESC_RESTRICTION);
        CHECK(detail && strstr(detail, "media component 2") != NULL);
    }
}

/* TS 29.244 V18.10.0 cl. 5.34.2.2: "for each MBS QoS flow: a Create PDR ... a Create QER ... (associated with the
 * PDR ...) ...; the IQFISN ... flag in the Create QER IE shall be set to "1" ... a Create FAR ... (associated with
 * the PDR ...)", and table 7.5.2.7-1: the Traffic Endpoint ID that the DL PDR and the endpoint share. */
static void test_3aa7b98e1c79_6628b9c675f6_per_flow_user_plane(void)
{
    char *expiration = smf_tmgi_gen_expiration_time(60);
    ogs_tmgi_t *tmgi = smf_tmgi_allocate(expiration);
    smf_mbs_sess_t *mbs_sess;
    ogs_pfcp_message_t *msg;
    ogs_pfcp_session_establishment_request_t *req;
    int i;

    ogs_free(expiration);
    CHECK(tmgi != NULL);
    if (!tmgi) return;
    mbs_sess = smf_mbs_sess_create(tmgi, true, NULL, "BROADCAST", NULL, NULL, false, NULL);
    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    ogs_list_init(&mbs_sess->mbs_qos_flow_list);
    ogs_list_init(&mbs_sess->mbs_fsa_id_list);
    for (i = 0; i < 3; i++) {
        smf_mbs_qos_flow_t *flow = ogs_calloc(1, sizeof(*flow));
        flow->qfi = i + 1;
        flow->five_qi = 9;
        ogs_list_add(&mbs_sess->mbs_qos_flow_list, flow);
    }
    {
        ogs_pfcp_node_t *node = NULL;
    }
    mbs_sess->ingress_tun_addr_req = true;
    CHECK(smf_mbs_sess_create_mbs_data_forwarding(mbs_sess));

    msg = build_and_parse_establishment(mbs_sess);
    CHECK(msg != NULL);
    if (msg) {
        req = &msg->pfcp_session_establishment_request;
        for (i = 0; i < 3; i++) {
            CHECK(req->create_pdr[i].presence);
            CHECK(req->create_far[i].presence);
            CHECK(req->create_qer[i].presence);
            /* the QER of flow i carries QFI i+1 and IQFISN */
            CHECK(req->create_qer[i].qos_flow_identifier.presence &&
                    req->create_qer[i].qos_flow_identifier.u8 == i + 1);
            CHECK(req->create_qer[i].qer_indications.presence &&
                    req->create_qer[i].qer_indications.len == 1 &&
                    (*(uint8_t *)req->create_qer[i].qer_indications.data & 0x01));
            /* the PDR refers to its own QER and FAR, to the endpoint */
            CHECK(req->create_pdr[i].qer_id[0].presence && req->create_qer[i].qer_id.presence &&
                    req->create_pdr[i].qer_id[0].u32 == req->create_qer[i].qer_id.u32);
            CHECK(req->create_pdr[i].far_id.presence && req->create_far[i].far_id.presence &&
                    req->create_pdr[i].far_id.u32 == req->create_far[i].far_id.u32);
            CHECK(req->create_pdr[i].pdi.traffic_endpoint_id.presence &&
                    *(uint8_t *)req->create_pdr[i].pdi.traffic_endpoint_id.data == 1);
        }
        CHECK(!req->create_pdr[3].presence && !req->create_far[3].presence && !req->create_qer[3].presence);
        CHECK(req->create_traffic_endpoint.presence);
        CHECK(req->create_traffic_endpoint.traffic_endpoint_id.presence &&
                *(uint8_t *)req->create_traffic_endpoint.traffic_endpoint_id.data == 1);
        CHECK(req->create_traffic_endpoint.local_ingress_tunnel.presence);
        /* distinct ids */
        CHECK(req->create_qer[0].qer_id.u32 != req->create_qer[1].qer_id.u32);
        CHECK(req->create_pdr[0].pdr_id.u16 != req->create_pdr[1].pdr_id.u16);
        /* TS 29.244 Create PDR: Precedence is mandatory, and the MB-UPF refuses a Create PDR without it */
        CHECK(req->create_pdr[0].precedence.presence && req->create_pdr[1].precedence.presence);
    }
    smf_mbs_sess_release(mbs_sess);

    /* more flows than a PFCP session has QERs: refused, nothing provisioned */
    tmgi = smf_tmgi_allocate(smf_tmgi_gen_expiration_time(60));
    CHECK(tmgi != NULL);
    if (!tmgi) return;
    mbs_sess = smf_mbs_sess_create(tmgi, true, NULL, "BROADCAST", NULL, NULL, false, NULL);
    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    ogs_list_init(&mbs_sess->mbs_qos_flow_list);
    ogs_list_init(&mbs_sess->mbs_fsa_id_list);
    for (i = 0; i < OGS_MAX_NUM_OF_QER + 1; i++) {
        smf_mbs_qos_flow_t *flow = ogs_calloc(1, sizeof(*flow));
        flow->qfi = i + 1;
        ogs_list_add(&mbs_sess->mbs_qos_flow_list, flow);
    }
    CHECK(!smf_mbs_sess_create_mbs_data_forwarding(mbs_sess));
    CHECK(ogs_list_empty(&mbs_sess->pfcp.pdr_list));
    smf_mbs_sess_release(mbs_sess);
}


static OpenAPI_patch_item_t *patch_item(OpenAPI_patch_operation_e op, const char *path, const char *from,
        const char *value_json)
{
    cJSON *value = value_json ? cJSON_Parse(value_json) : NULL;
    OpenAPI_any_type_t *any = value ? OpenAPI_any_type_create(value) : NULL;

    if (value) cJSON_Delete(value);
    return OpenAPI_patch_item_create(op, ogs_strdup(path), from ? ogs_strdup(from) : NULL, false, any);
}

static void free_patch_items(OpenAPI_list_t *items)
{
    OpenAPI_lnode_t *node;

    OpenAPI_list_for_each(items, node)
        OpenAPI_patch_item_free(node->data);
    OpenAPI_list_free(items);
}

/* Applies one operation to a copy of the document text; returns the error or NULL, and the result in *out
 * (allocated). */
static const char *patch_one(const char *doc_text, OpenAPI_patch_operation_e op, const char *path,
        const char *from, const char *value_json, char **out)
{
    cJSON *doc = cJSON_Parse(doc_text);
    OpenAPI_list_t *items = OpenAPI_list_create();
    const char *err;

    OpenAPI_list_add(items, patch_item(op, path, from, value_json));
    err = smf_json_patch_apply(doc, items);
    *out = cJSON_PrintUnformatted(doc);
    cJSON_Delete(doc);
    free_patch_items(items);
    return err;
}

/* RFC 6902: 4.1 add ("If the target location specifies an array index, a new value is inserted into the array at
 * the specified index", "The specified index MUST NOT be greater than the number of elements in the array", "-"
 * appends), 4.2 remove ("The target location MUST exist"), 4.3 replace ("The target location MUST exist"),
 * 4.4 move, 4.5 copy, 4.6 test; RFC 6901: "~1" is "/" and "~0" is "~", an index has no leading zeros. */
static void test_json_patch(void)
{
    const char *doc = "{\"a\":{\"b\":[1,2,3],\"c/d\":1,\"e~f\":2}}";
    char *out;

    CHECK(patch_one(doc, OpenAPI_patch_operation_add, "/a/x", NULL, "{\"k\":1}", &out) == NULL);
    CHECK_STR("{\"a\":{\"b\":[1,2,3],\"c/d\":1,\"e~f\":2,\"x\":{\"k\":1}}}", out); ogs_free(out);
    CHECK(patch_one(doc, OpenAPI_patch_operation_add, "/a/b/1", NULL, "9", &out) == NULL);
    CHECK_STR("{\"a\":{\"b\":[1,9,2,3],\"c/d\":1,\"e~f\":2}}", out); ogs_free(out);
    CHECK(patch_one(doc, OpenAPI_patch_operation_add, "/a/b/-", NULL, "4", &out) == NULL);
    CHECK_STR("{\"a\":{\"b\":[1,2,3,4],\"c/d\":1,\"e~f\":2}}", out); ogs_free(out);
    CHECK(patch_one(doc, OpenAPI_patch_operation_add, "/a/b/3", NULL, "4", &out) == NULL);   /* index == size */
    ogs_free(out);
    CHECK(patch_one(doc, OpenAPI_patch_operation_add, "/a/b/4", NULL, "4", &out) != NULL);   /* index > size */
    ogs_free(out);
    CHECK(patch_one(doc, OpenAPI_patch_operation_add, "/a/b/01", NULL, "4", &out) != NULL);  /* leading zero */
    ogs_free(out);
    CHECK(patch_one(doc, OpenAPI_patch_operation_add, "/z/y", NULL, "4", &out) != NULL);     /* no parent */
    ogs_free(out);
    CHECK(patch_one(doc, OpenAPI_patch_operation_add, "/a/b", NULL, "[]", &out) == NULL);    /* replaces a member */
    CHECK_STR("{\"a\":{\"b\":[],\"c/d\":1,\"e~f\":2}}", out); ogs_free(out);

    CHECK(patch_one(doc, OpenAPI_patch_operation_replace, "/a/b/1", NULL, "9", &out) == NULL);
    CHECK_STR("{\"a\":{\"b\":[1,9,3],\"c/d\":1,\"e~f\":2}}", out); ogs_free(out);
    CHECK(patch_one(doc, OpenAPI_patch_operation_replace, "/a/c~1d", NULL, "7", &out) == NULL);
    CHECK_STR("{\"a\":{\"b\":[1,2,3],\"c/d\":7,\"e~f\":2}}", out); ogs_free(out);
    CHECK(patch_one(doc, OpenAPI_patch_operation_replace, "/a/e~0f", NULL, "7", &out) == NULL);
    CHECK_STR("{\"a\":{\"b\":[1,2,3],\"c/d\":1,\"e~f\":7}}", out); ogs_free(out);
    CHECK(patch_one(doc, OpenAPI_patch_operation_replace, "/a/nothing", NULL, "7", &out) != NULL);
    ogs_free(out);
    CHECK(patch_one(doc, OpenAPI_patch_operation_replace, "/a/b/3", NULL, "7", &out) != NULL);
    ogs_free(out);

    CHECK(patch_one(doc, OpenAPI_patch_operation__remove, "/a/b/0", NULL, NULL, &out) == NULL);
    CHECK_STR("{\"a\":{\"b\":[2,3],\"c/d\":1,\"e~f\":2}}", out); ogs_free(out);
    CHECK(patch_one(doc, OpenAPI_patch_operation__remove, "/a/c~1d", NULL, NULL, &out) == NULL);
    ogs_free(out);
    CHECK(patch_one(doc, OpenAPI_patch_operation__remove, "/a/nothing", NULL, NULL, &out) != NULL);
    ogs_free(out);
    CHECK(patch_one(doc, OpenAPI_patch_operation__remove, "/a/b/3", NULL, NULL, &out) != NULL);
    ogs_free(out);

    CHECK(patch_one(doc, OpenAPI_patch_operation_move, "/a/m", "/a/b", NULL, &out) == NULL);
    CHECK_STR("{\"a\":{\"c/d\":1,\"e~f\":2,\"m\":[1,2,3]}}", out); ogs_free(out);
    CHECK(patch_one(doc, OpenAPI_patch_operation_move, "/a/b/0", "/a/b", NULL, &out) != NULL);  /* into itself */
    ogs_free(out);
    CHECK(patch_one(doc, OpenAPI_patch_operation_copy, "/a/m", "/a/b", NULL, &out) == NULL);
    CHECK_STR("{\"a\":{\"b\":[1,2,3],\"c/d\":1,\"e~f\":2,\"m\":[1,2,3]}}", out); ogs_free(out);
    CHECK(patch_one(doc, OpenAPI_patch_operation_copy, "/a/m", "/a/none", NULL, &out) != NULL);
    ogs_free(out);

    CHECK(patch_one(doc, OpenAPI_patch_operation_test, "/a/b/1", NULL, "2", &out) == NULL);
    ogs_free(out);
    CHECK(patch_one(doc, OpenAPI_patch_operation_test, "/a/b/1", NULL, "3", &out) != NULL);
    ogs_free(out);
    CHECK(patch_one(doc, OpenAPI_patch_operation_test, "/a/b", NULL, "[1,2,3]", &out) == NULL);
    ogs_free(out);

    /* an operation without its value, a path that is no pointer */
    CHECK(patch_one(doc, OpenAPI_patch_operation_add, "/a/q", NULL, NULL, &out) != NULL);
    ogs_free(out);
    CHECK(patch_one(doc, OpenAPI_patch_operation_add, "a/q", NULL, "1", &out) != NULL);
    ogs_free(out);
}

static const char *const area_1_text =
    "{\"taiList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"1\"}]}";
static const char *const serv_info_2_text =
    "{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9}},"
    "\"2\":{\"mbsMedCompNum\":2,\"mbsQoSReq\":{\"5qi\":5}}}}";

/* A session as the Create handler leaves it: flows from the service information, QFIs in order, user plane
 * rules, the documents as sent. */
static smf_mbs_sess_t *make_session(const char *serv_info, const char *area)
{
    ogs_tmgi_t *tmgi = smf_tmgi_allocate(smf_tmgi_gen_expiration_time(60));
    smf_mbs_sess_t *mbs_sess;
    OpenAPI_mbs_service_info_t *info = NULL;
    smf_mbs_qos_flow_t *flow;
    uint8_t qfi = 1;

    if (!tmgi) return NULL;
    mbs_sess = smf_mbs_sess_create(tmgi, true, NULL, "BROADCAST", NULL, NULL, false, NULL);
    if (!mbs_sess) return NULL;
    ogs_list_init(&mbs_sess->mbs_qos_flow_list);
    ogs_list_init(&mbs_sess->mbs_fsa_id_list);
    {
        ogs_pfcp_node_t *node = NULL;
    }
    if (serv_info) {
        cJSON *json = cJSON_Parse(serv_info);
        info = OpenAPI_mbs_service_info_parseFromJSON(json);
        cJSON_Delete(json);
    }
    smf_mbs_qos_flows_from_service_info(info, &mbs_sess->mbs_qos_flow_list);
    ogs_list_for_each(&mbs_sess->mbs_qos_flow_list, flow)
        flow->qfi = qfi++;
    mbs_sess->mbs_serv_info_json = smf_mbs_service_info_to_json(info);
    if (info) OpenAPI_mbs_service_info_free(info);
    if (area) {
        cJSON *json = cJSON_Parse(area);
        OpenAPI_mbs_service_area_t *api_area = OpenAPI_mbs_service_area_parseFromJSON(json);
        cJSON_Delete(json);
        smf_mbs_service_area_from_openapi(api_area, &mbs_sess->mbs_service_area);
        mbs_sess->mbs_service_area_json = smf_mbs_service_area_to_json(api_area);
        OpenAPI_mbs_service_area_free(api_area);
    }
    smf_mbs_sess_create_mbs_data_forwarding(mbs_sess);
    return mbs_sess;
}

static int count_flows(smf_mbs_sess_t *mbs_sess)
{
    return ogs_list_count(&mbs_sess->mbs_qos_flow_list);
}

static smf_mbs_qos_flow_t *flow_of(smf_mbs_sess_t *mbs_sess, const char *key)
{
    smf_mbs_qos_flow_t *flow;

    ogs_list_for_each(&mbs_sess->mbs_qos_flow_list, flow)
        if (flow->med_comp_num && strcmp(flow->med_comp_num, key) == 0)
            return flow;
    return NULL;
}

static smf_mbs_update_result_e update_with(smf_mbs_sess_t *mbs_sess, smf_mbs_update_t *update, const char **detail,
        OpenAPI_patch_operation_e op, const char *path, const char *value_json)
{
    OpenAPI_list_t *items = OpenAPI_list_create();
    smf_mbs_update_result_e result;

    OpenAPI_list_add(items, patch_item(op, path, NULL, value_json));
    result = smf_mbs_sess_update(mbs_sess, items, update, detail);
    free_patch_items(items);
    return result;
}

static int count_tais(smf_mbs_sess_t *mbs_sess)
{
    ogs_tai_t *tai;
    int n = 0;

    if (!mbs_sess->mbs_service_area || !mbs_sess->mbs_service_area->tai_list)
        return 0;
    ogs_list_for_each(mbs_sess->mbs_service_area->tai_list, tai)
        n++;
    return n;
}

/* Parses the N4mb Session Modification Request built for the change of the flows of mbs_sess. */
static ogs_pfcp_message_t *build_and_parse_modification_of(smf_mbs_sess_t *mbs_sess, const smf_n4mb_modification_t *mod)
{
    static ogs_pfcp_message_t *message;
    static ogs_pkbuf_t *pkbuf;
    ogs_pfcp_header_t h;

    if (message) { ogs_pfcp_message_free(message); message = NULL; }
    if (pkbuf) { ogs_pkbuf_free(pkbuf); pkbuf = NULL; }

    pkbuf = smf_n4mb_build_session_modification_request(mbs_sess, mod);
    if (!pkbuf) return NULL;
    memset(&h, 0, sizeof(h));
    h.version = 1;
    h.seid_presence = 1;
    h.type = OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE;
    h.length = htobe16(pkbuf->len + OGS_PFCP_HEADER_LEN - 4);
    ogs_pkbuf_push(pkbuf, OGS_PFCP_HEADER_LEN);
    memcpy(pkbuf->data, &h, OGS_PFCP_HEADER_LEN);
    message = ogs_pfcp_parse_msg(pkbuf);
    return message;
}

static ogs_pfcp_message_t *build_and_parse_modification(smf_mbs_sess_t *mbs_sess, const smf_mbs_flow_change_t *flows)
{
    smf_n4mb_modification_t mod;

    memset(&mod, 0, sizeof(mod));
    mod.flows = flows;
    return build_and_parse_modification_of(mbs_sess, &mod);
}

/* TS 29.532 V18.6.0 cl. 5.3.2.3.1: "The following parameters may be modified: ... MBS Service Area and/or; MBS
 * service information." and for a broadcast MBS session "list of MBS FSA IDs", and "the NF service consumer shall
 * include the corresponding "contactPcfInd" attribute within the set of requested modifications."; TS 23.247
 * V18.8.0 cl. 7.1.1.6 step 4: "This may lead to addition of new MBS QoS Flow(s), removal of existing MBS QoS
 * Flow(s) or update of existing MBS QoS Flow(s)." */
/* TS 29.571 MbsQoSReq: "reqMbsArp | Arp | O | 0..1". The MBS QoS Flow Level QoS Parameters of the N2 SM information
 * carry the ARP the AF requested for the flow, and priority 8 without pre-emption for a flow without one. TS 38.413
 * clause 9.3.1.19: Priority Level, Pre-emption Capability and Pre-emption Vulnerability are mandatory. */
/* The MBS QoS Flow Level QoS Parameters of the flow qfi in the N2 SM information of mbs_sess: the MBS Session Setup or
 * Modification Request Transfer of a broadcast session, or the MBS Distribution Setup Response Transfer of a multicast
 * one. NULL when the flow is not there; valid until the next call. */
static NGAP_QosFlowLevelQosParameters_t *qos_parameters_of_flow(smf_mbs_sess_t *mbs_sess, bool multicast, long qfi)
{
    static NGAP_MBSSessionSetupOrModRequestTransfer_t broadcast;
    static NGAP_MBS_DistributionSetupResponseTransfer_t distribution;
    NGAP_MBS_QoSFlowsToBeSetupList_t *list = NULL;
    ogs_pkbuf_t *pkbuf;
    int i, n;

    ogs_asn_free(&asn_DEF_NGAP_MBSSessionSetupOrModRequestTransfer, &broadcast);
    ogs_asn_free(&asn_DEF_NGAP_MBS_DistributionSetupResponseTransfer, &distribution);
    memset(&broadcast, 0, sizeof(broadcast));
    memset(&distribution, 0, sizeof(distribution));

    if (multicast) {
        pkbuf = ngap_build_distribution_setup_response_transfer(mbs_sess);
        if (!pkbuf)
            return NULL;
        CHECK(ogs_asn_decode(&asn_DEF_NGAP_MBS_DistributionSetupResponseTransfer, &distribution,
                    sizeof(distribution), pkbuf) == OGS_OK);
        list = distribution.mBS_QoSFlowsToBeSetupList;
    } else {
        pkbuf = ngap_build_mbs_session_setup_or_modification_request_transfer(mbs_sess);
        if (!pkbuf)
            return NULL;
        CHECK(ogs_asn_decode(&asn_DEF_NGAP_MBSSessionSetupOrModRequestTransfer, &broadcast, sizeof(broadcast), pkbuf) ==
                OGS_OK);
        for (i = 0; i < OGS_ASN_LIST_COUNT(broadcast.protocolIEs); i++) {
            NGAP_MBSSessionSetupOrModRequestTransferIEs_t *ie = OGS_ASN_LIST_GET(broadcast.protocolIEs, i);

            if (ie->id == NGAP_ProtocolIE_ID_id_MBS_QoSFlowsToBeSetupModList)
                list = ie->value.choice.MBS_QoSFlowsToBeSetupList;
        }
    }
    ogs_pkbuf_free(pkbuf);

    for (n = 0; list && n < list->list.count; n++)
        if (list->list.array[n]->mBSqosFlowIdentifier == qfi)
            return list->list.array[n]->mBSqosFlowLevelQosParameters;
    return NULL;
}

static int arp_of_flow(smf_mbs_sess_t *mbs_sess, bool multicast, long qfi, long *level, long *cap, long *vuln)
{
    NGAP_QosFlowLevelQosParameters_t *params = qos_parameters_of_flow(mbs_sess, multicast, qfi);

    if (!params)
        return 0;
    *level = params->allocationAndRetentionPriority->priorityLevelARP;
    *cap = params->allocationAndRetentionPriority->pre_emptionCapability;
    *vuln = params->allocationAndRetentionPriority->pre_emptionVulnerability;
    return 1;
}

static void test_requested_arp(void)
{
    static const char *const with_arp =
        "{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9,\"reqMbsArp\":"
        "{\"priorityLevel\":3,\"preemptCap\":\"MAY_PREEMPT\",\"preemptVuln\":\"PREEMPTABLE\"}}},"
        "\"2\":{\"mbsMedCompNum\":2,\"mbsQoSReq\":{\"5qi\":5}}}}";
    static const char *const bad_arp =
        "{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9,\"reqMbsArp\":"
        "{\"priorityLevel\":16,\"preemptCap\":\"MAY_PREEMPT\",\"preemptVuln\":\"PREEMPTABLE\"}}}}}";
    smf_mbs_sess_t *mbs_sess = make_session(with_arp, area_1_text);
    long level = 0, cap = -1, vuln = -1;
    const char *detail = NULL;
    cJSON *json;
    OpenAPI_mbs_service_info_t *info;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess)
        return;
    CHECK(arp_of_flow(mbs_sess, false, 1, &level, &cap, &vuln));
    CHECK(level == 3 && cap == NGAP_Pre_emptionCapability_may_trigger_pre_emption &&
            vuln == NGAP_Pre_emptionVulnerability_pre_emptable);
    CHECK(arp_of_flow(mbs_sess, false, 2, &level, &cap, &vuln));
    CHECK(level == 8 && cap == NGAP_Pre_emptionCapability_shall_not_trigger_pre_emption &&
            vuln == NGAP_Pre_emptionVulnerability_not_pre_emptable);
    /* the same in the MBS Distribution Setup Response Transfer of a multicast session */
    mbs_sess->ll_ssm.dest_ip_addr.ipv4 = 1;
    mbs_sess->ll_ssm.src_ip_addr.ipv4 = 1;
    CHECK(arp_of_flow(mbs_sess, true, 1, &level, &cap, &vuln));
    CHECK(level == 3 && cap == NGAP_Pre_emptionCapability_may_trigger_pre_emption &&
            vuln == NGAP_Pre_emptionVulnerability_pre_emptable);
    CHECK(arp_of_flow(mbs_sess, true, 2, &level, &cap, &vuln));
    CHECK(level == 8 && cap == NGAP_Pre_emptionCapability_shall_not_trigger_pre_emption &&
            vuln == NGAP_Pre_emptionVulnerability_not_pre_emptable);
    smf_mbs_sess_release(mbs_sess);

    /* a priority level outside 1 to 15 is not an ARP */
    json = cJSON_Parse(bad_arp);
    info = OpenAPI_mbs_service_info_parseFromJSON(json);
    cJSON_Delete(json);
    CHECK(info != NULL);
    CHECK(info && !smf_nmbsmf_mbs_service_info_is_valid(info, &detail));
    CHECK(detail && strstr(detail, "reqMbsArp") != NULL);
    if (info)
        OpenAPI_mbs_service_info_free(info);
}

/* Case 966d79a8a4ae: the reservation priority of a media component, else that of the MBS service information, gives the ARP of the MBS
 * QoS flow that the NG-RAN is given, from the table of smf.mbsSdfResPrio, when the mbsQoSReq has no reqMbsArp.
 * TS 29.571 V19.8.0 table 5.9.4.17-1: “NOTE 2: When present, the value of this attribute shall apply for the MBS service data flow(s) identified by this MBS Media Component. It shall take precedence over the value of the same attribute within the parent MbsServiceInfo data structure.”
 * The operator says which ARP a reservation priority gets; a priority with no entry, and no priority, keep the ARP that the flow had. */
static void test_966d79a8a4ae_the_reservation_priority_of_the_media_component_gives_the_arp(void)
{
    static const char *const service_info =
        "{\"mbsSdfResPrio\":\"PRIO_5\",\"mbsMediaComps\":{"
        "\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9}},"
        "\"2\":{\"mbsMedCompNum\":2,\"mbsQoSReq\":{\"5qi\":9,\"reqMbsArp\":"
        "{\"priorityLevel\":3,\"preemptCap\":\"NOT_PREEMPT\",\"preemptVuln\":\"NOT_PREEMPTABLE\"}}},"
        "\"3\":{\"mbsMedCompNum\":3,\"mbsSdfResPrio\":\"PRIO_7\",\"mbsQoSReq\":{\"5qi\":9}},"
        "\"4\":{\"mbsMedCompNum\":4,\"mbsSdfResPrio\":\"PRIO_9\",\"mbsQoSReq\":{\"5qi\":9}}}}";
    smf_mbs_sess_t *mbs_sess;
    long level = 0, cap = -1, vuln = -1;

    smf_mbs_sdf_res_prio_reset();

    /* no table: every flow without reqMbsArp has priority 8 and no pre-emption */
    mbs_sess = make_session(service_info, area_1_text);
    CHECK(mbs_sess != NULL);
    if (!mbs_sess)
        return;
    CHECK(arp_of_flow(mbs_sess, false, 1, &level, &cap, &vuln));
    CHECK(level == 8 && cap == NGAP_Pre_emptionCapability_shall_not_trigger_pre_emption &&
            vuln == NGAP_Pre_emptionVulnerability_not_pre_emptable);
    smf_mbs_sess_release(mbs_sess);

    /* what the table does not accept */
    CHECK(!smf_mbs_sdf_res_prio_configure(0, 4, "MAY_PREEMPT", "PREEMPTABLE"));
    CHECK(!smf_mbs_sdf_res_prio_configure(17, 4, "MAY_PREEMPT", "PREEMPTABLE"));
    CHECK(!smf_mbs_sdf_res_prio_configure(5, 0, "MAY_PREEMPT", "PREEMPTABLE"));
    CHECK(!smf_mbs_sdf_res_prio_configure(5, 16, "MAY_PREEMPT", "PREEMPTABLE"));
    CHECK(!smf_mbs_sdf_res_prio_configure(5, 4, "MAY", "PREEMPTABLE"));
    CHECK(!smf_mbs_sdf_res_prio_configure(5, 4, "MAY_PREEMPT", "VULNERABLE"));
    CHECK(!smf_mbs_sdf_res_prio_configure(5, 4, NULL, "PREEMPTABLE"));

    CHECK(smf_mbs_sdf_res_prio_configure(5, 4, "MAY_PREEMPT", "PREEMPTABLE"));
    CHECK(smf_mbs_sdf_res_prio_configure(7, 6, "NOT_PREEMPT", "NOT_PREEMPTABLE"));
    CHECK(!smf_mbs_sdf_res_prio_configure(5, 2, "NOT_PREEMPT", "NOT_PREEMPTABLE"));

    mbs_sess = make_session(service_info, area_1_text);
    CHECK(mbs_sess != NULL);
    if (!mbs_sess)
        return;
    /* the component without a priority takes that of the service information */
    CHECK(arp_of_flow(mbs_sess, false, 1, &level, &cap, &vuln));
    CHECK(level == 4 && cap == NGAP_Pre_emptionCapability_may_trigger_pre_emption &&
            vuln == NGAP_Pre_emptionVulnerability_pre_emptable);
    /* a reqMbsArp is first */
    CHECK(arp_of_flow(mbs_sess, false, 2, &level, &cap, &vuln));
    CHECK(level == 3 && cap == NGAP_Pre_emptionCapability_shall_not_trigger_pre_emption &&
            vuln == NGAP_Pre_emptionVulnerability_not_pre_emptable);
    /* the priority of the component takes precedence over that of the service information */
    CHECK(arp_of_flow(mbs_sess, false, 3, &level, &cap, &vuln));
    CHECK(level == 6 && cap == NGAP_Pre_emptionCapability_shall_not_trigger_pre_emption &&
            vuln == NGAP_Pre_emptionVulnerability_not_pre_emptable);
    /* and it does so when the table has no entry for it: the flow keeps its ARP, it does not get that of the service information */
    CHECK(arp_of_flow(mbs_sess, false, 4, &level, &cap, &vuln));
    CHECK(level == 8 && cap == NGAP_Pre_emptionCapability_shall_not_trigger_pre_emption &&
            vuln == NGAP_Pre_emptionVulnerability_not_pre_emptable);
    /* the same in the MBS Distribution Setup Response Transfer of a multicast session */
    mbs_sess->ll_ssm.dest_ip_addr.ipv4 = 1;
    mbs_sess->ll_ssm.src_ip_addr.ipv4 = 1;
    CHECK(arp_of_flow(mbs_sess, true, 3, &level, &cap, &vuln));
    CHECK(level == 6);
    smf_mbs_sess_release(mbs_sess);

    smf_mbs_sdf_res_prio_reset();
}

/* The GBR QoS Flow Information of a GBR flow: its Maximum and Guaranteed Flow Bit Rates (TS 38.413 clause 9.3.1.10)
 * are the maxBitRate and guarBitRate of the mbsQoSReq of the flow, in the downlink.
 * - TS 38.413 V19.4.0 clause 9.3.1.12: "This IE shall be present for GBR QoS flows and is ignored otherwise."
 */
static int gbr_of_flow(smf_mbs_sess_t *mbs_sess, bool multicast, long qfi, uint64_t *mfbr_dl, uint64_t *gfbr_dl,
        uint64_t *mfbr_ul, uint64_t *gfbr_ul)
{
    NGAP_QosFlowLevelQosParameters_t *params = qos_parameters_of_flow(mbs_sess, multicast, qfi);
    NGAP_GBR_QosInformation_t *gbr = params ? params->gBR_QosInformation : NULL;

    if (!gbr)
        return 0;
    asn_INTEGER2uint64(&gbr->maximumFlowBitRateDL, mfbr_dl);
    asn_INTEGER2uint64(&gbr->guaranteedFlowBitRateDL, gfbr_dl);
    asn_INTEGER2uint64(&gbr->maximumFlowBitRateUL, mfbr_ul);
    asn_INTEGER2uint64(&gbr->guaranteedFlowBitRateUL, gfbr_ul);
    return 1;
}

static bool service_info_is_valid(const char *text, const char **detail)
{
    cJSON *json = cJSON_Parse(text);
    OpenAPI_mbs_service_info_t *info = OpenAPI_mbs_service_info_parseFromJSON(json);
    bool valid;

    cJSON_Delete(json);
    CHECK(info != NULL);
    if (!info)
        return false;
    *detail = NULL;
    valid = smf_nmbsmf_mbs_service_info_is_valid(info, detail);
    OpenAPI_mbs_service_info_free(info);
    return valid;
}

/* The MB-SMF takes the QoS of an MBS media component from its mbsQoSReq; the other two ways to give it are refused
 * with INVALID_MBS_SERVICE_INFO, and so is a component with more than one of them.
 * - TS 29.571 V19.8.0 table 5.9.4.17-1: “Only one of these attributes may be present.”
 */
static void test_media_component_takes_its_qos_from_mbs_qos_req(void)
{
    static const char *const qos_req = "{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9}}}}";
    static const char *const no_qos = "{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1}}}";
    static const char *const qos_ref = "{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"qosRef\":\"tv\"}}}";
    static const char *const media_info =
        "{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsMediaInfo\":{\"mbsMedType\":\"VIDEO\"}}}}";
    static const char *const two_ways =
        "{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"qosRef\":\"tv\",\"mbsQoSReq\":{\"5qi\":9}}}}";
    static const char *const second_without =
        "{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9}},"
        "\"2\":{\"mbsMedCompNum\":2,\"qosRef\":\"tv\"}}}";
    const char *detail = NULL;

    CHECK(service_info_is_valid(qos_req, &detail));
    CHECK(service_info_is_valid(no_qos, &detail));
    CHECK(!service_info_is_valid(qos_ref, &detail) && detail && strstr(detail, "[qosRef]") != NULL);
    CHECK(!service_info_is_valid(media_info, &detail) && detail && strstr(detail, "[mbsMediaInfo]") != NULL);
    CHECK(!service_info_is_valid(second_without, &detail) && detail && strstr(detail, "[qosRef]") != NULL);
    CHECK(!service_info_is_valid(two_ways, &detail) && detail && strstr(detail, "more than one") != NULL);
}

static void test_requested_flow_bit_rates(void)
{
    static const char *const gbr_and_non_gbr =
        "{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":4,"
        "\"guarBitRate\":\"2 Mbps\",\"maxBitRate\":\"4.5 Mbps\"}},"
        "\"2\":{\"mbsMedCompNum\":2,\"mbsQoSReq\":{\"5qi\":9,\"maxBitRate\":\"1 Mbps\"}}}}";
    smf_mbs_sess_t *mbs_sess = make_session(gbr_and_non_gbr, area_1_text);
    smf_mbs_update_t update;
    const char *detail = NULL;
    uint64_t mfbr = 0, gfbr = 0, mfbr_ul = 1, gfbr_ul = 1;
    int multicast;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess)
        return;
    mbs_sess->ll_ssm.dest_ip_addr.ipv4 = 1;
    mbs_sess->ll_ssm.src_ip_addr.ipv4 = 1;
    for (multicast = 0; multicast <= 1; multicast++) {
        CHECK(gbr_of_flow(mbs_sess, multicast, 1, &mfbr, &gfbr, &mfbr_ul, &gfbr_ul));
        CHECK(mfbr == 4500000 && gfbr == 2000000 && mfbr_ul == 0 && gfbr_ul == 0);
        /* a non-GBR flow has no GBR QoS Flow Information, whatever its mbsQoSReq says */
        CHECK(qos_parameters_of_flow(mbs_sess, multicast, 2) != NULL);
        CHECK(!gbr_of_flow(mbs_sess, multicast, 2, &mfbr, &gfbr, &mfbr_ul, &gfbr_ul));
    }

    /* another maxBitRate of the GBR flow is a change of its QoS: other N2 information */
    CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_replace,
            "/mbsServInfo/mbsMediaComps/1/mbsQoSReq/maxBitRate", "\"8 Mbps\"") == SMF_MBS_UPDATE_OK);
    CHECK(update.flow_change.qos_changed && update.n2_info_changed);
    CHECK(gbr_of_flow(mbs_sess, false, 1, &mfbr, &gfbr, &mfbr_ul, &gfbr_ul));
    CHECK(mfbr == 8000000 && gfbr == 2000000);
    smf_mbs_sess_release(mbs_sess);

    /* a GBR 5QI without its flow bit rates cannot give the GBR QoS Flow Information */
    CHECK(!service_info_is_valid("{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":82,"
                "\"maxBitRate\":\"4 Mbps\"}}}}", &detail));
    CHECK(detail && strstr(detail, "guarBitRate") != NULL);
    /* TS 29.571 clause 5.5.2, BitRate: two of its examples are 0.125 Gbps and 125000 Kbps */
    CHECK(service_info_is_valid("{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":1,"
                "\"guarBitRate\":\"0.125 Gbps\",\"maxBitRate\":\"125000 Kbps\"}}}}", &detail));
    CHECK(!service_info_is_valid("{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":1,"
                "\"guarBitRate\":\"2 mbps\",\"maxBitRate\":\"4 Mbps\"}}}}", &detail));
    CHECK(detail && strstr(detail, "BitRate") != NULL);
    CHECK(!service_info_is_valid("{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9,"
                "\"maxBitRate\":\"4Mbps\"}}}}", &detail));
    CHECK(!service_info_is_valid("{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9,"
                "\"maxBitRate\":\".5 Mbps\"}}}}", &detail));
}

/* The Maximum and Guaranteed Bitrate in the downlink of the Create QER of the flow qfi in the N4mb Session
 * Establishment Request of mbs_sess; 0 for one that is not there. */
static int create_qer_bit_rates(smf_mbs_sess_t *mbs_sess, uint8_t qfi, uint64_t *mbr, uint64_t *gbr)
{
    ogs_pfcp_message_t *msg = build_and_parse_establishment(mbs_sess);
    ogs_pfcp_session_establishment_request_t *req;
    ogs_pfcp_bitrate_t rate;
    int i;

    if (!msg)
        return 0;
    req = &msg->pfcp_session_establishment_request;
    for (i = 0; i < OGS_MAX_NUM_OF_QER && req->create_qer[i].presence; i++) {
        if (req->create_qer[i].qos_flow_identifier.u8 != qfi)
            continue;
        *mbr = *gbr = 0;
        if (req->create_qer[i].maximum_bitrate.presence) {
            ogs_pfcp_parse_bitrate(&rate, &req->create_qer[i].maximum_bitrate);
            *mbr = rate.downlink;
        }
        if (req->create_qer[i].guaranteed_bitrate.presence) {
            ogs_pfcp_parse_bitrate(&rate, &req->create_qer[i].guaranteed_bitrate);
            *gbr = rate.downlink;
        }
        return 1;
    }
    return 0;
}

/* The Maximum Bitrate in the downlink of the Update QER of the QER qer_id in the N4mb Session Modification Request of
 * the flow change; 0 for none. */
static int update_qer_mbr(smf_mbs_sess_t *mbs_sess, const smf_mbs_flow_change_t *change, uint32_t qer_id,
        uint64_t *mbr)
{
    ogs_pfcp_message_t *msg = build_and_parse_modification(mbs_sess, change);
    ogs_pfcp_session_modification_request_t *req;
    ogs_pfcp_bitrate_t rate;
    int i;

    if (!msg)
        return 0;
    req = &msg->pfcp_session_modification_request;
    for (i = 0; i < OGS_MAX_NUM_OF_QER && req->update_qer[i].presence; i++) {
        if (req->update_qer[i].qer_id.u32 != qer_id || !req->update_qer[i].maximum_bitrate.presence)
            continue;
        ogs_pfcp_parse_bitrate(&rate, &req->update_qer[i].maximum_bitrate);
        *mbr = rate.downlink;
        return 1;
    }
    return 0;
}

/* The MB-UPF enforces the MFBR of a GBR flow and the MBS Session-AMBR on the only non-GBR flow.
 * - TS 23.247 V19.3.0 clause 6.6: "Session-AMBR if provided is enforced at MB-UPF but not communicated to NG-RAN."
 */
static void test_enforced_bit_rates(void)
{
    static const char *const gbr_and_non_gbr =
        "{\"mbsSessionAmbr\":\"1 Mbps\",\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":4,"
        "\"guarBitRate\":\"2 Mbps\",\"maxBitRate\":\"4.5 Mbps\"}},"
        "\"2\":{\"mbsMedCompNum\":2,\"mbsQoSReq\":{\"5qi\":9}}}}";
    static const char *const two_non_gbr =
        "{\"mbsSessionAmbr\":\"1 Mbps\",\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9}},"
        "\"2\":{\"mbsMedCompNum\":2,\"mbsQoSReq\":{\"5qi\":8}}}}";
    smf_mbs_sess_t *mbs_sess = make_session(gbr_and_non_gbr, area_1_text);
    smf_mbs_update_t update;
    const char *detail = NULL;
    uint64_t mbr = 0, gbr = 0;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess)
        return;
    CHECK(create_qer_bit_rates(mbs_sess, 1, &mbr, &gbr));
    CHECK(mbr == 4500000 && gbr == 2000000);
    CHECK(create_qer_bit_rates(mbs_sess, 2, &mbr, &gbr));
    CHECK(mbr == 1000000 && gbr == 0);
    /* the Session-AMBR is not in the N2 information of the non-GBR flow */
    CHECK(qos_parameters_of_flow(mbs_sess, false, 2) && !qos_parameters_of_flow(mbs_sess, false, 2)->gBR_QosInformation);

    /* another maxBitRate: an Update QER of the GBR flow */
    CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_replace,
            "/mbsServInfo/mbsMediaComps/1/mbsQoSReq/maxBitRate", "\"8 Mbps\"") == SMF_MBS_UPDATE_OK);
    CHECK(update.flow_change.num_updated == 1 && update.flow_change.updated[0] == flow_of(mbs_sess, "1")->pdr);
    CHECK(update_qer_mbr(mbs_sess, &update.flow_change, flow_of(mbs_sess, "1")->pdr->qer->id, &mbr));
    CHECK(mbr == 8000000);
    /* without QER Indications, which N4mb has not in the Update QER (TS 29.244 table 7.5.4.5-1) */
    {
        ogs_pfcp_message_t *msg = build_and_parse_modification(mbs_sess, &update.flow_change);

        CHECK(msg && msg->pfcp_session_modification_request.update_qer[0].presence &&
                !msg->pfcp_session_modification_request.update_qer[0].qer_indications.presence);
    }

    /* another Session-AMBR: an Update QER of the non-GBR flow, nothing for NG-RAN */
    CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_replace,
            "/mbsServInfo/mbsSessionAmbr", "\"3 Mbps\"") == SMF_MBS_UPDATE_OK);
    CHECK(update.flow_change.num_updated == 1 && update.flow_change.updated[0] == flow_of(mbs_sess, "2")->pdr);
    CHECK(!update.flow_change.qos_changed && !update.n2_info_changed);
    CHECK(update_qer_mbr(mbs_sess, &update.flow_change, flow_of(mbs_sess, "2")->pdr->qer->id, &mbr));
    CHECK(mbr == 3000000);

    /* the same again: nothing to update */
    CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_replace,
            "/mbsServInfo/mbsSessionAmbr", "\"3000 Kbps\"") == SMF_MBS_UPDATE_OK);
    CHECK(update.flow_change.num_updated == 0);
    smf_mbs_sess_release(mbs_sess);

    /* Case e2f40498578b: two non-GBR flows share one QER, the Session-AMBR is its Maximum Bitrate and the QERs of the flows
     * have none.
     * TS 29.244 V19.6.0 table 7.5.2.5-1: “the Session-AMBR, for a QER that is referenced by all the PDRs of the non-GBR QoS flows of a PDU session” */
    mbs_sess = make_session(two_non_gbr, area_1_text);
    CHECK(mbs_sess != NULL);
    if (!mbs_sess)
        return;
    CHECK(create_qer_bit_rates(mbs_sess, 1, &mbr, &gbr) && mbr == 0);
    CHECK(create_qer_bit_rates(mbs_sess, 2, &mbr, &gbr) && mbr == 0);
    CHECK(mbs_sess->shared_qer != NULL);
    if (mbs_sess->shared_qer) {
        uint32_t shared = mbs_sess->shared_qer->id;

        /* the QER has no QFI: it is the one Create QER that has none */
        CHECK(mbs_sess->shared_qer->qfi == 0 && create_qer_bit_rates(mbs_sess, 0, &mbr, &gbr) && mbr == 1000000);
        CHECK(flow_of(mbs_sess, "1")->pdr->qer_more[0] == mbs_sess->shared_qer &&
                flow_of(mbs_sess, "2")->pdr->qer_more[0] == mbs_sess->shared_qer);

        /* another Session-AMBR: an Update QER of the shared QER and nothing else */
        CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_replace,
                "/mbsServInfo/mbsSessionAmbr", "\"3 Mbps\"") == SMF_MBS_UPDATE_OK);
        CHECK(update.flow_change.shared_qer_updated && update.flow_change.num_updated == 0 &&
                update.flow_change.num_requalified == 0 && !update.n2_info_changed);
        CHECK(update_qer_mbr(mbs_sess, &update.flow_change, shared, &mbr) && mbr == 3000000);

        /* no Session-AMBR: the QER goes, and the two PDRs name the QER of their flow only */
        CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation__remove,
                "/mbsServInfo/mbsSessionAmbr", NULL) == SMF_MBS_UPDATE_OK);
        CHECK(update.flow_change.shared_qer_removed_id == shared && update.flow_change.num_requalified == 2);
        CHECK(mbs_sess->shared_qer == NULL && flow_of(mbs_sess, "1")->pdr->qer_more[0] == NULL &&
                flow_of(mbs_sess, "2")->pdr->qer_more[0] == NULL);
    }
    smf_mbs_sess_release(mbs_sess);

    CHECK(!service_info_is_valid("{\"mbsSessionAmbr\":\"1Mbps\",\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,"
                "\"mbsQoSReq\":{\"5qi\":9}}}}", &detail));
    CHECK(detail && strstr(detail, "mbsSessionAmbr") != NULL);
}

static void test_1f974b9d142b_c9f111c36592_7c5120777959_967fda57a084_update(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(serv_info_2_text, area_1_text);
    smf_mbs_update_t update;
    const char *detail = NULL;
    smf_mbs_qos_flow_t *flow;
    int pdrs, qfi2;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(count_flows(mbs_sess) == 2);
    CHECK(flow_of(mbs_sess, "1") && flow_of(mbs_sess, "1")->qfi == 1 && flow_of(mbs_sess, "1")->pdr);
    CHECK(flow_of(mbs_sess, "2") && flow_of(mbs_sess, "2")->qfi == 2 && flow_of(mbs_sess, "2")->five_qi == 5);

    /* the service area grows by one TAI: the area changes, the flows do not */
    CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_add, "/mbsServiceArea/taiList/-",
            "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"2\"}") == SMF_MBS_UPDATE_OK);
    CHECK(update.area_in_request && update.area_changed && !update.area_reduced);
    CHECK(!update.flow_change.num_added && !update.flow_change.num_removed && !update.n2_info_changed);
    CHECK(count_tais(mbs_sess) == 2);

    /* the same request again leaves an area that is the same */
    CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_replace, "/mbsServiceArea/taiList/1/tac",
            "\"2\"") == SMF_MBS_UPDATE_OK);
    CHECK(update.area_in_request && !update.area_changed);

    /* the 5QI of a flow changes: same flow, same rules, other N2 information */
    CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_replace,
            "/mbsServInfo/mbsMediaComps/2/mbsQoSReq/5qi", "7") == SMF_MBS_UPDATE_OK);
    CHECK(update.service_info_changed && update.flow_change.qos_changed && update.n2_info_changed);
    CHECK(!update.flow_change.num_added && !update.flow_change.num_removed);
    CHECK(flow_of(mbs_sess, "2") && flow_of(mbs_sess, "2")->five_qi == 7 && flow_of(mbs_sess, "2")->qfi == 2);

    /* a media component comes: the lowest free QFI, a PDR, a FAR and a QER */
    pdrs = ogs_list_count(&mbs_sess->pfcp.pdr_list);
    CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_add, "/mbsServInfo/mbsMediaComps/3",
            "{\"mbsMedCompNum\":3,\"mbsQoSReq\":{\"5qi\":9}}") == SMF_MBS_UPDATE_OK);
    CHECK(update.flow_change.num_added == 1 && update.flow_change.num_removed == 0 && update.n2_info_changed);
    CHECK(flow_of(mbs_sess, "3") && flow_of(mbs_sess, "3")->qfi == 3);
    CHECK(ogs_list_count(&mbs_sess->pfcp.pdr_list) == pdrs + 1);
    /* the MB-UPF is told with a Create PDR, FAR and QER of the new flow, as at the establishment */
    {
        ogs_pfcp_message_t *msg = build_and_parse_modification(mbs_sess, &update.flow_change);
        ogs_pfcp_session_modification_request_t *req;

        CHECK(msg != NULL);
        if (msg) {
            req = &msg->pfcp_session_modification_request;
            CHECK(req->create_pdr[0].presence && !req->create_pdr[1].presence);
            CHECK(req->create_far[0].presence && !req->create_far[1].presence);
            CHECK(req->create_qer[0].presence && !req->create_qer[1].presence);
            CHECK(!req->remove_pdr[0].presence && !req->remove_far[0].presence && !req->remove_qer[0].presence);
            CHECK(req->create_qer[0].qos_flow_identifier.presence && req->create_qer[0].qos_flow_identifier.u8 == 3);
            CHECK(req->create_qer[0].qer_indications.presence && req->create_qer[0].qer_indications.len == 1 &&
                    (*(uint8_t *)req->create_qer[0].qer_indications.data & 0x01));
            CHECK(req->create_pdr[0].pdr_id.presence && req->create_pdr[0].pdr_id.u16 == update.flow_change.added[0]->id);
            CHECK(req->create_pdr[0].precedence.presence);
            CHECK(req->create_pdr[0].far_id.presence && req->create_pdr[0].far_id.u32 == req->create_far[0].far_id.u32);
            CHECK(req->create_pdr[0].qer_id[0].presence && req->create_pdr[0].qer_id[0].u32 == req->create_qer[0].qer_id.u32);
            CHECK(req->create_far[0].apply_action.presence);
        }
    }
    if (update.flow_change.num_added == 1) {
        ogs_pfcp_pdr_t *pdr = update.flow_change.added[0];
        CHECK(pdr == flow_of(mbs_sess, "3")->pdr && pdr->far && pdr->qer && pdr->qer->qfi == 3);
        CHECK(pdr->precedence > flow_of(mbs_sess, "1")->pdr->precedence);
    }

    /* a media component goes: its rules go with it, the others keep theirs and their QFI */
    qfi2 = flow_of(mbs_sess, "2")->qfi;
    {
        uint16_t pdr_id = flow_of(mbs_sess, "1")->pdr->id;
        uint32_t qer_id = flow_of(mbs_sess, "1")->pdr->qer->id;
        uint32_t far_id = flow_of(mbs_sess, "1")->pdr->far->id;

        CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation__remove,
                "/mbsServInfo/mbsMediaComps/1", NULL) == SMF_MBS_UPDATE_OK);
        CHECK(update.flow_change.num_removed == 1 && update.flow_change.num_added == 0);
        CHECK(update.flow_change.removed[0].pdr_id == pdr_id && update.flow_change.removed[0].qer_id == qer_id &&
                update.flow_change.removed[0].far_id == far_id);
        /* and a Remove PDR, FAR and QER of the flow that went, nothing created */
        {
            ogs_pfcp_message_t *msg = build_and_parse_modification(mbs_sess, &update.flow_change);

            CHECK(msg != NULL);
            if (msg) {
                ogs_pfcp_session_modification_request_t *req = &msg->pfcp_session_modification_request;

                CHECK(req->remove_pdr[0].presence && req->remove_pdr[0].pdr_id.u16 == pdr_id && !req->remove_pdr[1].presence);
                CHECK(req->remove_far[0].presence && req->remove_far[0].far_id.u32 == far_id && !req->remove_far[1].presence);
                CHECK(req->remove_qer[0].presence && req->remove_qer[0].qer_id.u32 == qer_id && !req->remove_qer[1].presence);
                CHECK(!req->create_pdr[0].presence && !req->create_far[0].presence && !req->create_qer[0].presence);
            }
        }
    }
    CHECK(count_flows(mbs_sess) == 2);
    CHECK(flow_of(mbs_sess, "1") == NULL && flow_of(mbs_sess, "2")->qfi == qfi2 && flow_of(mbs_sess, "3")->qfi == 3);
    CHECK(ogs_list_count(&mbs_sess->pfcp.pdr_list) == pdrs);
    /* a media component takes the QFI that is free again */
    CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_add, "/mbsServInfo/mbsMediaComps/4",
            "{\"mbsMedCompNum\":4,\"mbsQoSReq\":{\"5qi\":9}}") == SMF_MBS_UPDATE_OK);
    CHECK(flow_of(mbs_sess, "4") && flow_of(mbs_sess, "4")->qfi == 1);
    /* every PDR has its own FAR and QER, none is shared */
    ogs_list_for_each(&mbs_sess->mbs_qos_flow_list, flow) {
        CHECK(flow->pdr && flow->pdr->far && flow->pdr->qer && flow->pdr->qer->qfi == flow->qfi);
    }

    /* an update that does not fit leaves everything as it was: five flows are more than the QERs of a session */
    {
        int before = count_flows(mbs_sess);
        int rules = ogs_list_count(&mbs_sess->pfcp.qer_list);
        char *info_before = ogs_strdup(mbs_sess->mbs_serv_info_json);

        CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_add, "/mbsServInfo/mbsMediaComps/5",
                "{\"mbsMedCompNum\":5,\"mbsQoSReq\":{\"5qi\":9}}") == SMF_MBS_UPDATE_OK);
        CHECK(count_flows(mbs_sess) == before + 1);
        CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_add, "/mbsServInfo/mbsMediaComps/6",
                "{\"mbsMedCompNum\":6,\"mbsQoSReq\":{\"5qi\":9}}") == SMF_MBS_UPDATE_INSUFFICIENT_RESOURCES);
        CHECK(count_flows(mbs_sess) == before + 1);
        CHECK(ogs_list_count(&mbs_sess->pfcp.qer_list) == rules + 1);
        CHECK(mbs_sess->mbs_serv_info_json && strstr(mbs_sess->mbs_serv_info_json, "\"6\"") == NULL);
        ogs_free(info_before);
    }

    /* what cannot be applied or is erroneous changes nothing */
    {
        int flows = count_flows(mbs_sess), tais = count_tais(mbs_sess);

        CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_replace,
                "/mbsServInfo/mbsMediaComps/99/mbsQoSReq/5qi", "7") == SMF_MBS_UPDATE_PATCH_FAILED);
        CHECK(detail != NULL);
        CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_replace,
                "/mbsServInfo/mbsMediaComps/2/mbsQoSReq/5qi", "300") == SMF_MBS_UPDATE_INVALID_MBS_SERVICE_INFO);
        CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_add,
                "/mbsServInfo/mbsMediaComps/2/mbsFlowDescs",
                "[\"permit out udp from any 1-9 to any 5004\"]") ==
                SMF_MBS_UPDATE_FILTER_RESTRICTIONS_NOT_RESPECTED);
        CHECK(detail && strstr(detail, "source port") != NULL);
        CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_add,
                "/mbsServInfo/mbsMediaComps/2/mbsFlowDescs",
                "[\"permit out udp from any to any 5004 frag\"]") ==
                SMF_MBS_UPDATE_FILTER_RESTRICTIONS_NOT_RESPECTED);
        CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_add,
                "/mbsServInfo/mbsMediaComps/2/mbsFlowDescs", "[\"nonsense\"]") ==
                SMF_MBS_UPDATE_INVALID_MBS_SERVICE_INFO);
        CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_replace, "/mbsServiceArea",
                "{\"taiList\":[{\"tac\":\"1\"}]}") == SMF_MBS_UPDATE_ERROR_INPUT_PARAMETERS);
        CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_add, "/mbsFsaIdList",
                "[\"xyz\"]") == SMF_MBS_UPDATE_ERROR_INPUT_PARAMETERS);
        /* TS 38.413 V18.8.0 clause 9.3.5.3: "maxnoofMBSFSAs ... Value is 64": 65 entries are refused, 64 are not */
        {
            char list[65 * 10 + 4];
            int k, pos = 0;

            list[pos++] = '[';
            for (k = 0; k < 65; k++)
                pos += snprintf(list + pos, sizeof(list) - pos, "%s\"%06x\"", k ? "," : "", k + 1);
            list[pos++] = ']';
            list[pos] = 0;
            CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_add, "/mbsFsaIdList", list) ==
                    SMF_MBS_UPDATE_ERROR_INPUT_PARAMETERS);
            CHECK(detail && strstr(detail, "64") != NULL);
            pos = (int)(strrchr(list, ',') - list);
            list[pos] = ']';
            list[pos + 1] = 0;
            CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_add, "/mbsFsaIdList", list) ==
                    SMF_MBS_UPDATE_OK);
            CHECK(ogs_list_count(&mbs_sess->mbs_fsa_id_list) == 64);
            CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation__remove, "/mbsFsaIdList", NULL) ==
                    SMF_MBS_UPDATE_OK);
        }
        CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_add, "/contactPcfInd",
                "\"yes\"") == SMF_MBS_UPDATE_ERROR_INPUT_PARAMETERS);
        CHECK(count_flows(mbs_sess) == flows && count_tais(mbs_sess) == tais);
        CHECK(flow_of(mbs_sess, "2")->five_qi == 7);
        CHECK(ogs_list_empty(&mbs_sess->mbs_fsa_id_list) && !mbs_sess->has_contact_pcf_ind);
    }

    /* a valid flow description is accepted */
    CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_add,
            "/mbsServInfo/mbsMediaComps/2/mbsFlowDescs", "[\"permit out udp from any to 224.0.2.1 5004\"]") ==
            SMF_MBS_UPDATE_OK);

    /* the FSA IDs and contactPcfInd */
    CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_add, "/mbsFsaIdList",
            "[\"00abcd\",\"000007\"]") == SMF_MBS_UPDATE_OK);
    CHECK(update.fsa_changed && update.n2_info_changed && ogs_list_count(&mbs_sess->mbs_fsa_id_list) == 2);
    CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_replace, "/mbsFsaIdList",
            "[\"00ABCD\",\"000007\"]") == SMF_MBS_UPDATE_OK);
    CHECK(!update.fsa_changed);
    CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_add, "/mbsFsaIdList/-",
            "\"000008\"") == SMF_MBS_UPDATE_OK);
    CHECK(update.fsa_changed && ogs_list_count(&mbs_sess->mbs_fsa_id_list) == 3);
    CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation__remove, "/mbsFsaIdList",
            NULL) == SMF_MBS_UPDATE_OK);
    CHECK(update.fsa_changed && ogs_list_empty(&mbs_sess->mbs_fsa_id_list));
    CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_add, "/contactPcfInd",
            "true") == SMF_MBS_UPDATE_OK);
    CHECK(update.contact_pcf_ind_changed && !update.n2_info_changed && mbs_sess->has_contact_pcf_ind &&
            mbs_sess->contact_pcf_ind);
    CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_replace, "/contactPcfInd",
            "true") == SMF_MBS_UPDATE_OK);
    CHECK(!update.contact_pcf_ind_changed);

    /* TS 29.532 V18.6.0 cl. 5.3.2.3.1: "NR RedCap UE information to indicate whether the broadcast MBS session is
     * intended only for NR (e)RedCap UEs, only for UEs that are neither NR RedCap UEs nor NR eRedCap UEs, or for any
     * kind of UEs." is a modification of a broadcast MBS session; the N2 information changes with it. */
    {
        long types[8];

        CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_add, "/nrRedCapUeInfo",
                "\"NR_REDCAP_UE_ONLY\"") == SMF_MBS_UPDATE_OK);
        CHECK(update.n2_info_changed && mbs_sess->nr_red_cap_ue_info == SMF_MBS_NR_RED_CAP_UE_ONLY);
        CHECK(supported_ue_types_of(mbs_sess, types, 8) == 1 && types[0] == NGAP_SupportedUEType_redCap_eRedCap_UE);
        CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_replace, "/nrRedCapUeInfo",
                "\"NR_REDCAP_UE_ONLY\"") == SMF_MBS_UPDATE_OK);
        CHECK(!update.n2_info_changed);
        CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_replace, "/nrRedCapUeInfo",
                "\"BOTH_NR_REDCAP_UE_AND_NON_REDCAP_UE\"") == SMF_MBS_UPDATE_OK);
        CHECK(update.n2_info_changed && supported_ue_types_of(mbs_sess, types, 8) == 2);
        CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_add, "/nrRedCapUeInfo", "7") ==
                SMF_MBS_UPDATE_ERROR_INPUT_PARAMETERS);
        CHECK(mbs_sess->nr_red_cap_ue_info == SMF_MBS_NR_RED_CAP_BOTH);
        CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation__remove, "/nrRedCapUeInfo",
                NULL) == SMF_MBS_UPDATE_OK);
        CHECK(update.n2_info_changed && mbs_sess->nr_red_cap_ue_info == SMF_MBS_NR_RED_CAP_NONE &&
                supported_ue_types_of(mbs_sess, types, 8) == -1);
    }

    smf_mbs_sess_release(mbs_sess);
}

/* TS 29.532 V18.6.0 cl. 5.3.2.3.1 step 2b: "If the MBS service area received in the request cannot be entirely
 * covered by the MB-SMF service area, the MB-SMF shall reduce the MBS service area to be within the MB-SMF service
 * area and continue the Update service operation using the reduced MBS service area." */
/* The Flow Description of SDF filter j of a Create PDR, or "" */
static const char *create_pdr_flow_description(ogs_pfcp_tlv_create_pdr_t *create_pdr, int j)
{
    static char text[256];
    ogs_pfcp_sdf_filter_t sdf;

    text[0] = '\0';
    if (!create_pdr->pdi.sdf_filter[j].presence)
        return text;
    memset(&sdf, 0, sizeof(sdf));
    if (ogs_pfcp_parse_sdf_filter(&sdf, (ogs_tlv_octet_t *)&create_pdr->pdi.sdf_filter[j]) > 0 && sdf.fd &&
            sdf.flow_description_len < sizeof(text)) {
        memcpy(text, sdf.flow_description, sdf.flow_description_len);
        text[sdf.flow_description_len] = '\0';
    }
    return text;
}

/* The Create PDR of the PDR pdr_id in the parsed request, or NULL */
static ogs_pfcp_tlv_create_pdr_t *create_pdr_of(ogs_pfcp_tlv_create_pdr_t *create_pdr, int max, uint16_t pdr_id)
{
    int i;

    for (i = 0; i < max && create_pdr[i].presence; i++)
        if (create_pdr[i].pdr_id.presence && create_pdr[i].pdr_id.u16 == pdr_id)
            return &create_pdr[i];
    return NULL;
}

/* TS 29.571 MbsMediaComp, mbsFlowDescs: "Contains the flow description for the MBS Downlink IP flow(s)." The PDR of
 * each MBS QoS flow carries them as SDF filters (TS 29.244 table 7.5.2.2-2), and a PDR without filters, which matches
 * every packet, is looked up after those with filters (TS 29.244 clause 5.2.1: "Only the highest precedence PDR
 * matching the packet shall be selected"). */
static void test_flow_sdf_filters(void)
{
    static const char *const serv_info =
        "{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9}},"
        "\"2\":{\"mbsMedCompNum\":2,\"mbsFlowDescs\":[\"permit out 17 from 10.0.0.1 to 232.1.1.1 5004\"],"
        "\"mbsQoSReq\":{\"5qi\":9}},"
        "\"3\":{\"mbsMedCompNum\":3,\"mbsFlowDescs\":[\"permit out 17 from 10.0.0.1 to 232.1.1.1 5006\","
        "\"permit out 17 from 10.0.0.1 to 232.1.1.1 5008\"],\"mbsQoSReq\":{\"5qi\":9}}}}";
    smf_mbs_sess_t *mbs_sess = make_session(serv_info, area_1_text);
    smf_mbs_update_t update;
    const char *detail = NULL;
    ogs_pfcp_message_t *msg;
    ogs_pfcp_tlv_create_pdr_t *pdr1, *pdr2, *pdr3;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(count_flows(mbs_sess) == 3);
    msg = build_and_parse_establishment(mbs_sess);
    CHECK(msg != NULL);
    if (msg) {
        ogs_pfcp_session_establishment_request_t *req = &msg->pfcp_session_establishment_request;

        pdr1 = create_pdr_of(req->create_pdr, OGS_ARRAY_SIZE(req->create_pdr), flow_of(mbs_sess, "1")->pdr->id);
        pdr2 = create_pdr_of(req->create_pdr, OGS_ARRAY_SIZE(req->create_pdr), flow_of(mbs_sess, "2")->pdr->id);
        pdr3 = create_pdr_of(req->create_pdr, OGS_ARRAY_SIZE(req->create_pdr), flow_of(mbs_sess, "3")->pdr->id);
        CHECK(pdr1 && pdr2 && pdr3);
        if (pdr1 && pdr2 && pdr3) {
            CHECK(!pdr1->pdi.sdf_filter[0].presence);
            CHECK(strcmp(create_pdr_flow_description(pdr2, 0), "permit out 17 from 10.0.0.1 to 232.1.1.1 5004") == 0);
            CHECK(!pdr2->pdi.sdf_filter[1].presence);
            CHECK(strcmp(create_pdr_flow_description(pdr3, 0), "permit out 17 from 10.0.0.1 to 232.1.1.1 5006") == 0);
            CHECK(strcmp(create_pdr_flow_description(pdr3, 1), "permit out 17 from 10.0.0.1 to 232.1.1.1 5008") == 0);
            CHECK(!pdr3->pdi.sdf_filter[2].presence);
            /* a lower value is a higher precedence */
            CHECK(pdr2->precedence.u32 < pdr1->precedence.u32 && pdr3->precedence.u32 < pdr1->precedence.u32);
            CHECK(pdr2->precedence.u32 != pdr3->precedence.u32);
        }
    }

    /* a media component with a flow description comes: its Create PDR carries it, before the PDR without filters */
    CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_add, "/mbsServInfo/mbsMediaComps/4",
            "{\"mbsMedCompNum\":4,\"mbsFlowDescs\":[\"permit out 17 from 10.0.0.1 to 232.1.1.1 5010\"],"
            "\"mbsQoSReq\":{\"5qi\":9}}") == SMF_MBS_UPDATE_OK);
    CHECK(update.flow_change.num_added == 1);
    if (update.flow_change.num_added == 1) {
        ogs_pfcp_tlv_create_pdr_t *pdr4;

        msg = build_and_parse_modification(mbs_sess, &update.flow_change);
        CHECK(msg != NULL);
        pdr4 = msg ? &msg->pfcp_session_modification_request.create_pdr[0] : NULL;
        CHECK(pdr4 && pdr4->presence);
        if (pdr4 && pdr4->presence)
            CHECK(strcmp(create_pdr_flow_description(pdr4, 0), "permit out 17 from 10.0.0.1 to 232.1.1.1 5010") == 0);
        CHECK(flow_of(mbs_sess, "4")->pdr->precedence < flow_of(mbs_sess, "1")->pdr->precedence);
        CHECK(flow_of(mbs_sess, "4")->pdr->precedence > flow_of(mbs_sess, "3")->pdr->precedence);
    }

    /* a flow that stays keeps the filters the MB-UPF has, and its PDR still points to them */
    CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_replace,
            "/mbsServInfo/mbsMediaComps/2/mbsQoSReq/5qi", "8") == SMF_MBS_UPDATE_OK);
    {
        smf_mbs_qos_flow_t *flow = flow_of(mbs_sess, "2");

        CHECK(flow && flow->num_of_flow_desc == 1 && flow->pdr->num_of_flow == 1 &&
                flow->pdr->flow[0].description == flow->flow_desc[0] &&
                strcmp(flow->flow_desc[0], "permit out 17 from 10.0.0.1 to 232.1.1.1 5004") == 0);
    }
    CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_replace,
            "/mbsServInfo/mbsMediaComps/2/mbsFlowDescs/0", "\"permit out 17 from 10.0.0.1 to 232.1.1.1 6000\"") ==
            SMF_MBS_UPDATE_OK);
    {
        smf_mbs_qos_flow_t *flow = flow_of(mbs_sess, "2");

        CHECK(flow && flow->num_of_flow_desc == 1 && flow->pdr->flow[0].description == flow->flow_desc[0] &&
                strcmp(flow->flow_desc[0], "permit out 17 from 10.0.0.1 to 232.1.1.1 5004") == 0);
    }

    smf_mbs_sess_release(mbs_sess);

    /* more flow descriptions in one media component than the SDF filters of one PDR */
    {
        char text[2048];
        size_t len;
        int i;
        cJSON *json;
        OpenAPI_mbs_service_info_t *info;

        len = (size_t)snprintf(text, sizeof(text), "{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsFlowDescs\":[");
        for (i = 0; i <= OGS_MAX_NUM_OF_FLOW_IN_PDR; i++)
            len += (size_t)snprintf(text + len, sizeof(text) - len, "%s\"permit out 17 from 10.0.0.1 to 232.1.1.1 %d\"",
                    i ? "," : "", 5000 + i);
        snprintf(text + len, sizeof(text) - len, "],\"mbsQoSReq\":{\"5qi\":9}}}}");
        json = cJSON_Parse(text);
        info = OpenAPI_mbs_service_info_parseFromJSON(json);
        cJSON_Delete(json);
        CHECK(info != NULL);
        if (info) {
            CHECK(smf_nmbsmf_mbs_flow_descriptions_check(info, &detail) == SMF_NMBSMF_FLOW_DESC_TOO_MANY);
            OpenAPI_mbs_service_info_free(info);
        }
    }
}

/*
 * Case bd2f9f35ad1f: the MB-SMF takes the bit rates of UHD streaming video (4K about 25 to 50 Mbit/s, 8K about 80 to 100 Mbit/s, and
 * more for the whole session), gives the GBR QoS Flow Information to the NG-RAN node and the Maximum Bitrate and Guaranteed Bitrate to the
 * MB-UPF in the QER, with no loss to a limit of the QoS validation or of the encoding.
 * TS 22.261 V19.15.0 clause 6.13.2: “The 5G system shall be able to support broadcast/multicast of UHD streaming video (e.g. 4K/8K UHD).”
 */
static void test_bd2f9f35ad1f_the_bit_rates_of_uhd_video_reach_the_ng_ran_and_the_mb_upf(void)
{
    static const char *const uhd =
        "{\"mbsSessionAmbr\":\"2 Gbps\",\"mbsMediaComps\":{"
        "\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":4,\"guarBitRate\":\"50 Mbps\",\"maxBitRate\":\"60 Mbps\"}},"
        "\"2\":{\"mbsMedCompNum\":2,\"mbsQoSReq\":{\"5qi\":4,\"guarBitRate\":\"100 Mbps\",\"maxBitRate\":\"120 Mbps\"}},"
        "\"3\":{\"mbsMedCompNum\":3,\"mbsQoSReq\":{\"5qi\":9,\"maxBitRate\":\"1.5 Gbps\"}}}}";
    smf_mbs_sess_t *mbs_sess = NULL;
    const char *detail = NULL;
    uint64_t mfbr = 0, gfbr = 0, mfbr_ul = 1, gfbr_ul = 1, mbr = 0, gbr = 0;
    int multicast;

    CHECK(service_info_is_valid(uhd, &detail));
    mbs_sess = make_session(uhd, area_1_text);
    CHECK(mbs_sess != NULL);
    if (!mbs_sess)
        return;
    mbs_sess->ll_ssm.dest_ip_addr.ipv4 = 1;
    mbs_sess->ll_ssm.src_ip_addr.ipv4 = 1;
    for (multicast = 0; multicast <= 1; multicast++) {
        /* the 4K flow and the 8K flow: the GBR QoS Flow Information of the N2 QoS profile has the rates as they are */
        CHECK(gbr_of_flow(mbs_sess, multicast, 1, &mfbr, &gfbr, &mfbr_ul, &gfbr_ul));
        CHECK(mfbr == 60000000 && gfbr == 50000000);
        CHECK(gbr_of_flow(mbs_sess, multicast, 2, &mfbr, &gfbr, &mfbr_ul, &gfbr_ul));
        CHECK(mfbr == 120000000 && gfbr == 100000000);
    }
    /* the Maximum Bitrate and the Guaranteed Bitrate of the QERs of the MB-UPF */
    CHECK(create_qer_bit_rates(mbs_sess, 1, &mbr, &gbr) && mbr == 60000000 && gbr == 50000000);
    CHECK(create_qer_bit_rates(mbs_sess, 2, &mbr, &gbr) && mbr == 120000000 && gbr == 100000000);
    /* the non-GBR flow has the Session-AMBR as its Maximum Bitrate */
    CHECK(create_qer_bit_rates(mbs_sess, 3, &mbr, &gbr) && mbr == 2000000000ULL && gbr == 0);
    smf_mbs_sess_release(mbs_sess);
}

static void test_update_reduced_area(void)
{
    ogs_mbs_service_area_t *saved = smf_self()->mbs_service_area;
    ogs_mbs_service_area_t *coverage = area_of_tacs("1", "2");
    smf_mbs_sess_t *mbs_sess;
    smf_mbs_update_t update;
    const char *detail = NULL;

    smf_self()->mbs_service_area = coverage;
    mbs_sess = make_session(NULL, area_1_text);
    CHECK(mbs_sess != NULL);
    if (mbs_sess) {
        /* 1 and 9 requested, 1 and 2 covered: the session runs with 1 and the response reports it */
        CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_replace, "/mbsServiceArea",
                "{\"taiList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"1\"},"
                "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"9\"}]}") == SMF_MBS_UPDATE_OK);
        CHECK(update.area_in_request && update.area_changed && update.area_reduced);
        CHECK(mbs_sess->service_area_reduced && count_tais(mbs_sess) == 1);
        CHECK(mbs_sess->mbs_service_area_json && strstr(mbs_sess->mbs_service_area_json, "\"9\"") != NULL);

        /* a request that does not touch the area does not report one, and keeps the reduced area */
        CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_add, "/contactPcfInd",
                "false") == SMF_MBS_UPDATE_OK);
        CHECK(!update.area_in_request && !update.area_reduced && !update.area_changed);
        CHECK(count_tais(mbs_sess) == 1);

        /* a covered area is not reduced */
        CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_replace, "/mbsServiceArea",
                "{\"taiList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"2\"}]}") == SMF_MBS_UPDATE_OK);
        CHECK(update.area_changed && !update.area_reduced && !mbs_sess->service_area_reduced);
        CHECK(count_tais(mbs_sess) == 1);

        /* no area any more */
        CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation__remove, "/mbsServiceArea",
                NULL) == SMF_MBS_UPDATE_OK);
        CHECK(update.area_changed && mbs_sess->mbs_service_area == NULL && mbs_sess->mbs_service_area_json == NULL);
        smf_mbs_sess_release(mbs_sess);
    }
    smf_self()->mbs_service_area = saved;
    ogs_mbs_service_area_free(coverage);
}

/* TS 23.247 V18.8.0 cl. 7.3.2 step 3: "MB-SMF sends Namf_MBSBroadcast_ContextRelease request (TMGI) to the AMF(s)
 * that has been involved in the MBS Session."; the notification URI of a ContextCreate ends with the id of the
 * AMF entry, so that a ContextStatusNotify tells which AMF sent it. */
static void test_amf_entries(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(NULL, area_1_text);
    smf_mbs_amf_t *amf1, *amf2;
    ogs_sbi_request_t *request;
    char expected[64];

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    amf1 = smf_mbs_sess_amf_add(mbs_sess);
    amf2 = smf_mbs_sess_amf_add(mbs_sess);

    request = smf_namf_build_mbs_broadcast_context_create_request(mbs_sess, amf2);
    CHECK(request != NULL);
    if (request) {
        snprintf(expected, sizeof(expected), "/mbs-context-status-notify/%u\"", amf2->id);
        CHECK(request->http.content && strstr(request->http.content, expected) != NULL);
        ogs_sbi_request_free(request);
    }

    /* the request that releases one AMF's context addresses that context */
    amf1->mbs_context_ref = ogs_strdup("11");
    amf2->mbs_context_ref = ogs_strdup("22");
    request = smf_namf_build_mbs_broadcast_context_delete_request(mbs_sess, amf2);
    CHECK(request != NULL);
    if (request) {
        CHECK(request->h.method && strcmp(request->h.method, OGS_SBI_HTTP_METHOD_DELETE) == 0);
        CHECK(request->h.resource.component[0] && strcmp(request->h.resource.component[0], "mbs-contexts") == 0);
        CHECK(request->h.resource.component[1] && strcmp(request->h.resource.component[1], "22") == 0);
        ogs_sbi_request_free(request);
    }

    smf_mbs_sess_release(mbs_sess);     /* the entries go with the session */
}

/* TS 23.527 V18.6.0 clause 8.4.1.1: "the MB-SMF stores in its multicast MBS session context the NF Instance ID of each AMF
 * involved in the establishment of shared delivery to enable subsequent signalling towards these AMFs." and clause 8.4.1.2:
 * "the MB-SMF stores, for each AMF involved in the establishment of shared delivery, the list of NG-RAN Node IDs having
 * shared delivery established through the AMF." TS 29.532 V19.3.0 clause 5.3.2.5.1: "If the Leave indication was received
 * in the request, the MB-SMF shall remove the information of the AMF from the context of the multicast MBS session." The
 * request is parsed from its JSON as the handler receives it. */
static OpenAPI_nmbsmf_context_update_req_data_t *context_update_request(
        const char *amf_instance_id, const char *ran_node_id_json, bool leave)
{
    char text[640];
    cJSON *json;
    OpenAPI_nmbsmf_context_update_req_data_t *request;

    snprintf(text, sizeof(text),
            "{\"nfcInstanceId\":\"%s\",\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000001\","
            "\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}%s%s%s}",
            amf_instance_id,
            ran_node_id_json ? ",\"ranNodeId\":" : "", ran_node_id_json ? ran_node_id_json : "",
            leave ? ",\"leaveInd\":true" : "");
    json = cJSON_Parse(text);
    request = json ? OpenAPI_nmbsmf_context_update_req_data_parseFromJSON(json) : NULL;
    if (json) cJSON_Delete(json);
    return request;
}

static void test_f41844233143_shared_delivery_of_a_multicast_session(void)
{
    static const char *const ran_1 =
        "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"gNbId\":{\"bitLength\":24,\"gNBValue\":\"000001\"}}";
    static const char *const ran_2 =
        "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"gNbId\":{\"bitLength\":24,\"gNBValue\":\"000002\"}}";
    static const char *const ran_3 =
        "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"gNbId\":{\"bitLength\":24,\"gNBValue\":\"000003\"}}";
    smf_mbs_sess_t *mbs_sess = make_session(NULL, area_1_text);
    OpenAPI_nmbsmf_context_update_req_data_t *request;
    smf_mbs_shared_node_t *node;
    char *text;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    ogs_free(mbs_sess->service_type);
    mbs_sess->service_type = ogs_strdup("MULTICAST");
    CHECK(ogs_list_empty(&mbs_sess->shared_node_list));

    /* NG-RAN 1 and 2 establish shared delivery through AMF 1, NG-RAN 3 through AMF 2 */
    request = context_update_request("amf-1", ran_1, false);
    CHECK(request != NULL);
    if (request) {
        CHECK(smf_nmbsmf_take_shared_delivery(mbs_sess, request) == SMF_MBS_SHARED_STORED);
        OpenAPI_nmbsmf_context_update_req_data_free(request);
    }
    request = context_update_request("amf-1", ran_2, false);
    if (request) {
        CHECK(smf_nmbsmf_take_shared_delivery(mbs_sess, request) == SMF_MBS_SHARED_STORED);
        OpenAPI_nmbsmf_context_update_req_data_free(request);
    }
    request = context_update_request("amf-2", ran_3, false);
    if (request) {
        CHECK(smf_nmbsmf_take_shared_delivery(mbs_sess, request) == SMF_MBS_SHARED_STORED);
        OpenAPI_nmbsmf_context_update_req_data_free(request);
    }
    CHECK(ogs_list_count(&mbs_sess->shared_node_list) == 3);

    /* the list of NG-RAN Node IDs of an AMF, and the instance of the AMF, are the ones the requests named */
    request = context_update_request("amf-1", ran_1, false);
    text = request ? smf_mbs_ran_id_text(request->ran_node_id) : NULL;
    node = text ? smf_mbs_sess_shared_node_find(mbs_sess, "amf-1", text) : NULL;
    CHECK(node != NULL && strcmp(node->amf_instance_id, "amf-1") == 0);
    /* a repeated request adds nothing */
    if (request) {
        CHECK(smf_nmbsmf_take_shared_delivery(mbs_sess, request) == SMF_MBS_SHARED_STORED);
        CHECK(ogs_list_count(&mbs_sess->shared_node_list) == 3);
        OpenAPI_nmbsmf_context_update_req_data_free(request);
    }
    if (text) ogs_free(text);

    /* a node that establishes through another AMF as well is in the list of that AMF too (each AMF has its list) */
    request = context_update_request("amf-2", ran_1, false);
    text = request ? smf_mbs_ran_id_text(request->ran_node_id) : NULL;
    if (request) {
        CHECK(smf_nmbsmf_take_shared_delivery(mbs_sess, request) == SMF_MBS_SHARED_STORED);
        OpenAPI_nmbsmf_context_update_req_data_free(request);
    }
    CHECK(text && smf_mbs_sess_shared_node_find(mbs_sess, "amf-1", text) != NULL);
    CHECK(text && smf_mbs_sess_shared_node_find(mbs_sess, "amf-2", text) != NULL);
    CHECK(ogs_list_count(&mbs_sess->shared_node_list) == 4);
    if (text) ogs_free(text);

    /* a request that names no NG-RAN node and carries no leave indication stores nothing */
    request = context_update_request("amf-1", NULL, false);
    if (request) {
        CHECK(smf_nmbsmf_take_shared_delivery(mbs_sess, request) == SMF_MBS_SHARED_UNCHANGED);
        CHECK(ogs_list_count(&mbs_sess->shared_node_list) == 4);
        OpenAPI_nmbsmf_context_update_req_data_free(request);
    }

    /* the leave indication of AMF 2 removes it and the nodes that are with it, and nothing else */
    request = context_update_request("amf-2", NULL, true);
    CHECK(request != NULL && request->is_leave_ind && request->leave_ind);
    if (request) {
        CHECK(smf_nmbsmf_take_shared_delivery(mbs_sess, request) == SMF_MBS_SHARED_LEFT);
        OpenAPI_nmbsmf_context_update_req_data_free(request);
    }
    CHECK(ogs_list_count(&mbs_sess->shared_node_list) == 2);
    ogs_list_for_each(&mbs_sess->shared_node_list, node)
        CHECK(strcmp(node->amf_instance_id, "amf-1") == 0);

    smf_mbs_sess_release(mbs_sess);
}

/* The answer of the MB-SMF to a ContextUpdate of the AMF "amf-1" for NG-RAN node 000001, of the MBS session of TMGI
 * C0DE01, with the Area Session ID \p area_session_id (none when negative) and the leave indication if \p leave */
static void context_update_for_area(int area_session_id, bool leave)
{
    char text[512], area[32] = "";
    cJSON *json;
    ogs_sbi_message_t message;

    if (area_session_id >= 0)
        snprintf(area, sizeof(area), ",\"areaSessionId\":%d", area_session_id);
    snprintf(text, sizeof(text),
            "{\"nfcInstanceId\":\"amf-1\",\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"C0DE01\","
            "\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}},\"ranNodeId\":{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},"
            "\"gNbId\":{\"bitLength\":24,\"gNBValue\":\"000001\"}}%s%s}", area, leave ? ",\"leaveInd\":true" : "");
    json = cJSON_Parse(text);
    memset(&message, 0, sizeof(message));
    message.NmbsmfContextUpdateReqData = json ? OpenAPI_nmbsmf_context_update_req_data_parseFromJSON(json) : NULL;
    if (json) cJSON_Delete(json);
    CHECK(message.NmbsmfContextUpdateReqData != NULL);

    memset(&tmgi_server_actions, 0, sizeof(tmgi_server_actions));
    tmgi_server_actions.send_response = tmgi_send_response;
    memset(&tmgi_server, 0, sizeof(tmgi_server));
    tmgi_server.actions = &tmgi_server_actions;
    memset(&tmgi_stream, 0, sizeof(tmgi_stream));
    tmgi_stream.common.server = &tmgi_server;
    tmgi_answer_status = 0;
    tmgi_answer_body[0] = 0;
    if (message.NmbsmfContextUpdateReqData) {
        smf_nmbsmf_handle_mbs_session_context_update((ogs_sbi_stream_t *)&tmgi_stream, &message);
        OpenAPI_nmbsmf_context_update_req_data_free(message.NmbsmfContextUpdateReqData);
    }
}

/* TS 29.532 V19.3.0 clause 5.3.2.5.1: "The ContextUpdate service operation shall be used to start or terminate MBS data
 * reception of a multicast MBS session, or for a location dependent multicast MBS session, for the part of an MBS session
 * within an MBS service area."; clause 6.2.6.2.5, areaSessionId: "This IE shall be present if this is a location dependent
 * multicast MBS session."; clause 6.2.3.2.4.2.2: "UNKNOWN_MBS_SERVICE_AREA, if the MBS Area Session ID in the request cannot
 * be found for a location dependent MBS session." Two parts of one location dependent multicast MBS session, with Area
 * Session IDs 1 and 2: the request for Area Session ID 2 is answered with the C-TEID of that part and its AMF is stored
 * there; Area Session ID 3 is answered 404 UNKNOWN_MBS_SERVICE_AREA, no Area Session ID 400 MANDATORY_IE_MISSING. */
static void test_context_update_takes_the_part_of_its_area_session_id(void)
{
    static ogs_tmgi_t tmgi;
    smf_mbs_sess_create_result_e result;
    smf_mbs_sess_t *part[2];
    cJSON *json = cJSON_Parse(serv_info_2_text);
    OpenAPI_mbs_service_info_t *info = OpenAPI_mbs_service_info_parseFromJSON(json);
    smf_mbs_qos_flow_t *flow;
    int i;

    cJSON_Delete(json);
    memset(&tmgi, 0, sizeof(tmgi));
    tmgi.mbs_service_id = (char *)"C0DE01";
    ogs_plmn_id_build(&tmgi.plmn_id, 1, 1, 2);
    part[0] = create_session(&tmgi, false, true, "1", NULL, &result);
    part[1] = create_session(&tmgi, false, true, "2", NULL, &result);
    CHECK(part[0] && part[1] && part[0]->area_session_id == 1 && part[1]->area_session_id == 2);
    if (!part[0] || !part[1]) {
        OpenAPI_mbs_service_info_free(info);
        return;
    }
    for (i = 0; i < 2; i++) {
        ogs_free(part[i]->service_type);
        part[i]->service_type = ogs_strdup("MULTICAST");
        smf_mbs_qos_flows_from_service_info(info, &part[i]->mbs_qos_flow_list);
        ogs_list_for_each(&part[i]->mbs_qos_flow_list, flow)
            flow->qfi = 1;
        part[i]->ll_ssm.src_ip_addr.ipv4 = 1;
        part[i]->ll_ssm.src_ip_addr.len = OGS_IPV4_LEN;
        part[i]->ll_ssm.src_ip_addr.addr = htobe32(0x0a000001);
        part[i]->ll_ssm.dest_ip_addr.ipv4 = 1;
        part[i]->ll_ssm.dest_ip_addr.len = OGS_IPV4_LEN;
        part[i]->ll_ssm.dest_ip_addr.addr = htobe32(0xe8000001 + i);
        part[i]->c_teid = i ? 0x9a3b0001 : 0x101;
    }
    OpenAPI_mbs_service_info_free(info);

    context_update_for_area(2, false);
    CHECK(tmgi_answer_status == OGS_SBI_HTTP_STATUS_OK);
    CHECK(strstr(tmgi_answer_body, "\"cTeid\":2587557889") != NULL);
    CHECK(ogs_list_count(&part[1]->shared_node_list) == 1 && ogs_list_empty(&part[0]->shared_node_list));

    context_update_for_area(3, false);
    CHECK(tmgi_answer_status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK(strstr(tmgi_answer_body, "UNKNOWN_MBS_SERVICE_AREA") != NULL);

    context_update_for_area(-1, false);
    CHECK(tmgi_answer_status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(strstr(tmgi_answer_body, "MANDATORY_IE_MISSING") != NULL);
    CHECK(ogs_list_count(&part[1]->shared_node_list) == 1 && ogs_list_empty(&part[0]->shared_node_list));

    /* TS 29.532 V19.3.0 clause 6.2.3.2.4.2.2: "UNKNOWN_MBS_SESSION, if the indicated MBS session is not found in the
     * MB-SMF." A part in release, or a part that is not multicast, is answered so and its AMF is not stored; the leave
     * of an AMF from a part in release is taken. */
    part[0]->release_triggered = true;
    context_update_for_area(1, false);
    CHECK(tmgi_answer_status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK(strstr(tmgi_answer_body, "UNKNOWN_MBS_SESSION") != NULL);
    CHECK(ogs_list_empty(&part[0]->shared_node_list));
    context_update_for_area(1, true);
    CHECK(tmgi_answer_status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    part[0]->release_triggered = false;
    ogs_free(part[0]->service_type);
    part[0]->service_type = ogs_strdup("BROADCAST");
    context_update_for_area(1, false);
    CHECK(tmgi_answer_status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK(strstr(tmgi_answer_body, "UNKNOWN_MBS_SESSION") != NULL);
    CHECK(ogs_list_empty(&part[0]->shared_node_list));

    smf_mbs_sess_release(part[0]);
    smf_mbs_sess_release(part[1]);
}

/* Cases a0bc91b02cfd (the join) and b72074599e8d (the handover); the shared delivery establishment is the same answer.
 * TS 23.247 V19.3.0 clause 7.2.4.2.1: "The MB-SMF provides MBS service area information (Area Session ID(s), MBS service
 * area(s)) associated with the same MBS session to NG-RAN in the shared delivery establishment response."; TS 23.247
 * V19.3.0 clause 7.2.4.2.3: "The MB-SMF provides MBS session area information (Area Session ID(s), MBS service area(s))
 * associated with the MBS session to the NG-RAN in the shared delivery establishment reply."; TS 23.247 V19.3.0 clause
 * 7.2.4.2.1: "MB-SMF may either provide only the service areas concerning the target RAN node or all service areas
 * associated with the MBS session." TS 38.413 V19.4.0 clause 9.3.5.8 gives the MBS Distribution Setup Response Transfer
 * the MBS Service Area. Two parts of one location dependent session, TAC 1 with Area Session ID 1 and TAC 2 with Area
 * Session ID 2: the transfer of either part gives both areas, each with its Area Session ID and its TAI. */
static void test_a0bc91b02cfd_the_distribution_setup_response_gives_the_areas_of_the_session(void)
{
    static ogs_tmgi_t tmgi;
    smf_mbs_sess_create_result_e result;
    smf_mbs_sess_t *part[2];
    cJSON *json = cJSON_Parse(serv_info_2_text);
    OpenAPI_mbs_service_info_t *info = OpenAPI_mbs_service_info_parseFromJSON(json);
    smf_mbs_qos_flow_t *flow;
    int i, n;

    cJSON_Delete(json);
    memset(&tmgi, 0, sizeof(tmgi));
    tmgi.mbs_service_id = (char *)"C0DE02";
    ogs_plmn_id_build(&tmgi.plmn_id, 1, 1, 2);
    part[0] = create_session(&tmgi, false, true, "1", NULL, &result);
    part[1] = create_session(&tmgi, false, true, "2", NULL, &result);
    CHECK(part[0] && part[1]);
    if (!part[0] || !part[1]) {
        OpenAPI_mbs_service_info_free(info);
        return;
    }
    for (i = 0; i < 2; i++) {
        smf_mbs_qos_flows_from_service_info(info, &part[i]->mbs_qos_flow_list);
        ogs_list_for_each(&part[i]->mbs_qos_flow_list, flow)
            flow->qfi = 1;
        part[i]->ll_ssm.src_ip_addr.ipv4 = 1;
        part[i]->ll_ssm.src_ip_addr.len = OGS_IPV4_LEN;
        part[i]->ll_ssm.src_ip_addr.addr = htobe32(0x0a000001);
        part[i]->ll_ssm.dest_ip_addr.ipv4 = 1;
        part[i]->ll_ssm.dest_ip_addr.len = OGS_IPV4_LEN;
        part[i]->ll_ssm.dest_ip_addr.addr = htobe32(0xe8000001 + i);
    }
    OpenAPI_mbs_service_info_free(info);

    for (n = 0; n < 2; n++) {
        NGAP_MBS_DistributionSetupResponseTransfer_t transfer;
        ogs_pkbuf_t *pkbuf = ngap_build_distribution_setup_response_transfer(part[n]);
        bool found[2] = { false, false };

        CHECK(pkbuf != NULL);
        if (!pkbuf)
            continue;
        memset(&transfer, 0, sizeof(transfer));
        CHECK(ogs_asn_decode(&asn_DEF_NGAP_MBS_DistributionSetupResponseTransfer, &transfer, sizeof(transfer), pkbuf) ==
                OGS_OK);
        CHECK(transfer.mBS_AreaSessionID && *transfer.mBS_AreaSessionID == part[n]->area_session_id);
        CHECK(transfer.mBS_ServiceArea && transfer.mBS_ServiceArea->present == NGAP_MBS_ServiceArea_PR_locationdependent);
        if (transfer.mBS_ServiceArea && transfer.mBS_ServiceArea->present == NGAP_MBS_ServiceArea_PR_locationdependent) {
            NGAP_MBS_ServiceAreaInformationList_t *list = transfer.mBS_ServiceArea->choice.locationdependent;

            CHECK(list->list.count == 2);
            for (i = 0; i < list->list.count; i++) {
                NGAP_MBS_ServiceAreaInformationItem_t *item = list->list.array[i];
                NGAP_MBS_ServiceAreaTAIList_t *tais = item->mBS_ServiceAreaInformation->mBS_ServiceAreaTAIList;
                ogs_5gs_tai_t tai;
                int k;

                CHECK(tais && tais->list.count == 1);
                if (!tais || tais->list.count != 1)
                    continue;
                ogs_ngap_ASN_to_5gs_tai(tais->list.array[0], &tai);
                for (k = 0; k < 2; k++)
                    if (item->mBS_AreaSessionID == part[k]->area_session_id && tai.tac.v == (uint32_t)(k + 1))
                        found[k] = true;
            }
        }
        CHECK(found[0] && found[1]);
        ogs_asn_free(&asn_DEF_NGAP_MBS_DistributionSetupResponseTransfer, &transfer);
        ogs_pkbuf_free(pkbuf);
    }

    smf_mbs_sess_release(part[0]);
    smf_mbs_sess_release(part[1]);
}

/* TS 29.532 V19.3.0 clause 6.2.6.2.6, cTeid (Uint32): "When present, it shall contain the Common TEID allocated by the
 * MB-UPF."; TS 29.571 V19.8.0 clause 5.2.2, Uint32: "Integer where the allowed values correspond to the value range of an
 * unsigned 32-bit integer". The largest C-TEID is written and read as it is. */
static void test_context_update_answer_keeps_a_c_teid_of_32_bits(void)
{
    OpenAPI_nmbsmf_context_update_rsp_data_t *answer, *read = NULL;
    cJSON *json;
    char *text = NULL;

    answer = OpenAPI_nmbsmf_context_update_rsp_data_create(NULL, true, 0xffffffffU, NULL);
    json = answer ? OpenAPI_nmbsmf_context_update_rsp_data_convertToJSON(answer) : NULL;
    if (json) {
        text = cJSON_PrintUnformatted(json);
        read = OpenAPI_nmbsmf_context_update_rsp_data_parseFromJSON(json);
        cJSON_Delete(json);
    }
    CHECK(text && strstr(text, "\"cTeid\":4294967295") != NULL);
    CHECK(read && read->is_c_teid && (uint32_t)read->c_teid == 0xffffffffU && read->c_teid > 0);
    if (text) cJSON_free(text);
    if (read) OpenAPI_nmbsmf_context_update_rsp_data_free(read);
    if (answer) OpenAPI_nmbsmf_context_update_rsp_data_free(answer);
}

static const char *const ran_a_text = "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"gNbId\":{\"bitLength\":24,\"gNBValue\":\"000001\"}}";
static const char *const ran_b_text = "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"gNbId\":{\"bitLength\":24,\"gNBValue\":\"000002\"}}";

/* TS 38.413 V19.4.0 clause 9.3.5.13: the Multicast Session Update Request Transfer holds the MBS Session ID and the MBS
 * Service Area, in the arm of a location dependent session with its Area Session ID (clause 9.3.1.208). Whether \p transfer
 * carries the TMGI and the TAIs of \p mbs_sess; the TMGI read goes to \p got. */
static bool update_transfer_has_area(ogs_pkbuf_t *transfer, smf_mbs_sess_t *mbs_sess, ogs_tmgi_t *got)
{
    NGAP_MulticastSessionUpdateRequestTransfer_t t;
    NGAP_MBS_SessionID_t *session_id = NULL;
    NGAP_MBS_ServiceArea_t *area = NULL;
    NGAP_MBS_ServiceAreaInformation_t *info = NULL;
    bool ok = false;
    int i;

    memset(&t, 0, sizeof(t));
    if (ogs_asn_decode(&asn_DEF_NGAP_MulticastSessionUpdateRequestTransfer, &t, sizeof(t), transfer) != OGS_OK)
        return false;
    for (i = 0; i < OGS_ASN_LIST_COUNT(t.protocolIEs); i++) {
        NGAP_MulticastSessionUpdateRequestTransferIEs_t *ie = OGS_ASN_LIST_GET(t.protocolIEs, i);

        if (ie->value.present == NGAP_MulticastSessionUpdateRequestTransferIEs__value_PR_MBS_SessionID)
            session_id = ie->value.choice.MBS_SessionID;
        else if (ie->value.present == NGAP_MulticastSessionUpdateRequestTransferIEs__value_PR_MBS_ServiceArea)
            area = ie->value.choice.MBS_ServiceArea;
    }
    if (area && mbs_sess->location_dependent && area->present == NGAP_MBS_ServiceArea_PR_locationdependent &&
            area->choice.locationdependent->list.count == 1 &&
            area->choice.locationdependent->list.array[0]->mBS_AreaSessionID == mbs_sess->area_session_id)
        info = area->choice.locationdependent->list.array[0]->mBS_ServiceAreaInformation;
    if (area && !mbs_sess->location_dependent && area->present == NGAP_MBS_ServiceArea_PR_locationindependent)
        info = area->choice.locationindependent;
    if (session_id && session_id->tMGI.size == 6 && info && info->mBS_ServiceAreaTAIList &&
            info->mBS_ServiceAreaTAIList->list.count == count_tais(mbs_sess)) {
        ogs_ngap_ASN_to_5gs_tmgi(&session_id->tMGI, got);
        ok = ogs_strcasecmp(got->mbs_service_id, mbs_sess->tmgi->mbs_service_id) == 0;
    }
    ogs_asn_free(&asn_DEF_NGAP_MulticastSessionUpdateRequestTransfer, &t);
    return ok;
}

/* TS 23.247 V19.3.0 clause 7.2.5.2 step 11: "The MB-SMF invokes Namf_MBSCommunication_N2MessageTransfer Request (TMGI, N2 SM
 * Information (Activation, TMGI)) to the AMF" and clause 7.2.5.3 step 5: "the MB-SMF sends Namf_MBSCommunication_N2MessageTransfer
 * Request (TMGI, N2 SM information (Deactivation, TMGI)) to the AMFs." TS 29.518 V19.8.0 table 6.6.6.2.2-1: mbsSessionId (M),
 * areaSessionId (O), n2MbsSmInfo (M); TS 38.413 V19.4.0 clauses 9.3.5.11 and 9.3.5.12: the transfers hold "MBS Session ID | M".
 * The request is read as the AMF reads it (ogs_sbi_parse_request(): the JSON part and the part n2MbsSmInfo refers to). */
static void check_n2_transfer_request(smf_mbs_sess_t *mbs_sess, OpenAPI_mbs_ngap_ie_type_e ie_type, bool has_area,
        int area, const char *amf_id, int num_of_ran, const char *first_gnb_value)
{
    smf_namf_n2_transfer_param_t param;
    ogs_sbi_request_t *request;
    ogs_sbi_message_t parsed;
    OpenAPI_mbs_n2_message_transfer_req_data_t *data;
    ogs_pkbuf_t *transfer;
    ogs_tmgi_t got;

    memset(&param, 0, sizeof(param));
    param.ngap_ie_type = ie_type;
    param.amf_instance_id = amf_id;
    param.area = ie_type == OpenAPI_mbs_ngap_ie_type_MBS_SES_UPD_REQ;
    request = smf_namf_mbs_comm_build_n2_message_transfer(mbs_sess, &param);
    CHECK(request != NULL);
    if (!request)
        return;

    /* the path the AMF's server receives it on (the client sets it when it sends) */
    request->h.uri = ogs_strdup("/namf-mbs-comm/v1/n2-messages/transfer");
    memset(&parsed, 0, sizeof(parsed));
    CHECK(ogs_sbi_parse_request(&parsed, request) == OGS_OK);
    CHECK(parsed.h.method && strcmp(parsed.h.method, OGS_SBI_HTTP_METHOD_POST) == 0);
    CHECK(parsed.h.service.name && strcmp(parsed.h.service.name, "namf-mbs-comm") == 0);
    CHECK(parsed.h.resource.component[0] && strcmp(parsed.h.resource.component[0], "n2-messages") == 0);
    CHECK(parsed.h.resource.component[1] && strcmp(parsed.h.resource.component[1], "transfer") == 0);
    data = parsed.MbsN2MessageTransferReqData;
    CHECK(data != NULL && data->mbs_session_id && data->mbs_session_id->tmgi && data->n2_mbs_sm_info);
    if (data && data->mbs_session_id && data->mbs_session_id->tmgi && data->n2_mbs_sm_info) {
        CHECK(strcasecmp(data->mbs_session_id->tmgi->mbs_service_id, mbs_sess->tmgi->mbs_service_id) == 0);
        CHECK(data->mbs_session_id->ssm == NULL);
        CHECK(data->is_area_session_id == has_area && (!has_area || data->area_session_id == area));
        /* TS 23.527 V18.6.0 clause 8.4.1.2: the list of the NG-RAN Node IDs of the AMF of the request, a notification URI,
         * and RAN-ID-LIST indicated in supportedFeatures */
        CHECK(data->ran_node_id_list != NULL && data->ran_node_id_list->count == num_of_ran);
        if (data->ran_node_id_list && data->ran_node_id_list->count == num_of_ran && num_of_ran > 0) {
            OpenAPI_global_ran_node_id_t *first = data->ran_node_id_list->first->data;

            CHECK(first && first->g_nb_id && first->g_nb_id->g_nb_value &&
                    strcmp(first->g_nb_id->g_nb_value, first_gnb_value) == 0);
        }
        CHECK(data->notify_uri != NULL && strstr(data->notify_uri, "/namf-mbs-comm/v1/mbs-comm-notify") != NULL);
        CHECK(data->supported_features != NULL && strcmp(data->supported_features, "1") == 0);
        CHECK(data->n2_mbs_sm_info->ngap_ie_type == ie_type);
        CHECK(data->n2_mbs_sm_info->ngap_data && data->n2_mbs_sm_info->ngap_data->content_id);
        transfer = data->n2_mbs_sm_info->ngap_data && data->n2_mbs_sm_info->ngap_data->content_id ?
            ogs_sbi_find_part_by_content_id(&parsed, data->n2_mbs_sm_info->ngap_data->content_id) : NULL;
        CHECK(transfer != NULL);
        if (transfer) {
            ogs_pkbuf_t *copy = ogs_pkbuf_alloc(NULL, transfer->len);
            bool same = false;

            memset(&got, 0, sizeof(got));
            ogs_pkbuf_put_data(copy, transfer->data, transfer->len);
            if (ie_type == OpenAPI_mbs_ngap_ie_type_MBS_SES_ACT_REQ) {
                NGAP_MulticastSessionActivationRequestTransfer_t t;

                memset(&t, 0, sizeof(t));
                if (ogs_asn_decode(&asn_DEF_NGAP_MulticastSessionActivationRequestTransfer, &t, sizeof(t), copy) == OGS_OK &&
                        t.mBS_SessionID && t.mBS_SessionID->tMGI.size == 6) {
                    ogs_ngap_ASN_to_5gs_tmgi(&t.mBS_SessionID->tMGI, &got);
                    same = ogs_strcasecmp(got.mbs_service_id, mbs_sess->tmgi->mbs_service_id) == 0;
                }
                ogs_asn_free(&asn_DEF_NGAP_MulticastSessionActivationRequestTransfer, &t);
            } else if (ie_type == OpenAPI_mbs_ngap_ie_type_MBS_SES_UPD_REQ) {
                same = update_transfer_has_area(copy, mbs_sess, &got);
            } else {
                NGAP_MulticastSessionDeactivationRequestTransfer_t t;

                memset(&t, 0, sizeof(t));
                if (ogs_asn_decode(&asn_DEF_NGAP_MulticastSessionDeactivationRequestTransfer, &t, sizeof(t), copy) == OGS_OK &&
                        t.mBS_SessionID && t.mBS_SessionID->tMGI.size == 6) {
                    ogs_ngap_ASN_to_5gs_tmgi(&t.mBS_SessionID->tMGI, &got);
                    same = ogs_strcasecmp(got.mbs_service_id, mbs_sess->tmgi->mbs_service_id) == 0;
                }
                ogs_asn_free(&asn_DEF_NGAP_MulticastSessionDeactivationRequestTransfer, &t);
            }
            CHECK(same);
            if (got.mbs_service_id)
                ogs_free(got.mbs_service_id);
        }
    }
    CHECK(parsed.num_of_part == 1);
    ogs_sbi_message_free(&parsed);
    ogs_sbi_request_free(request);
}

/* The N2MessageTransfer request of the MB-SMF names the optional features it supports, RAN-ID-LIST (check_n2_transfer_request()).
 * TS 29.518 V19.8.0 clause 6.6.8: "The NF Service Consumer shall indicate the optional features it supports for the Namf_MBSCommunication service, if any, by including the supportedFeatures attribute in content of the HTTP Request Message for following service operations:"
 * TS 29.518 V19.8.0 clause 6.6.8: "- N2MessageTransfer, as specified in clause 5.7.2.2." */
static void test_cb80855b9e2a_multicast_n2_message_transfer(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(NULL, area_1_text);
    smf_namf_n2_transfer_param_t param;
    const char *ids[4];
    smf_mbs_shared_node_t *node;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    ogs_free(mbs_sess->service_type);
    mbs_sess->service_type = ogs_strdup("MULTICAST");

    /* NG-RAN nodes 000001 and 000002 established shared delivery through AMF 1, 000003 through AMF 2 */
    smf_mbs_sess_shared_node_set(mbs_sess, "amf-1", ran_a_text);
    smf_mbs_sess_shared_node_set(mbs_sess, "amf-1", ran_b_text);
    smf_mbs_sess_shared_node_set(mbs_sess, "amf-2",
            "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"gNbId\":{\"bitLength\":24,\"gNBValue\":\"000003\"}}");
    check_n2_transfer_request(mbs_sess, OpenAPI_mbs_ngap_ie_type_MBS_SES_ACT_REQ, false, 0, "amf-1", 2, "000001");
    check_n2_transfer_request(mbs_sess, OpenAPI_mbs_ngap_ie_type_MBS_SES_DEACT_REQ, false, 0, "amf-2", 1, "000003");
    check_n2_transfer_request(mbs_sess, OpenAPI_mbs_ngap_ie_type_MBS_SES_UPD_REQ, false, 0, "amf-1", 2, "000001");
    /* a location dependent session names its area */
    mbs_sess->location_dependent = true;
    mbs_sess->area_session_id = 3;
    check_n2_transfer_request(mbs_sess, OpenAPI_mbs_ngap_ie_type_MBS_SES_ACT_REQ, true, 3, "amf-1", 2, "000001");
    check_n2_transfer_request(mbs_sess, OpenAPI_mbs_ngap_ie_type_MBS_SES_UPD_REQ, true, 3, "amf-1", 2, "000001");

    /* a type with no transfer: nothing is sent for it */
    memset(&param, 0, sizeof(param));
    param.ngap_ie_type = OpenAPI_mbs_ngap_ie_type_NULL;
    param.amf_instance_id = "amf-1";
    CHECK(smf_namf_mbs_comm_build_n2_message_transfer(mbs_sess, &param) == NULL);

    /* the AMFs of the shared delivery, each once, in the order stored */
    CHECK(smf_mbs_sess_shared_amf_instances(mbs_sess, ids, 4) == 2);
    CHECK(strcmp(ids[0], "amf-1") == 0 && strcmp(ids[1], "amf-2") == 0);
    smf_mbs_sess_shared_node_set(mbs_sess, "amf-1", "ran-c");
    smf_mbs_sess_shared_node_set(mbs_sess, "amf-3", "ran-a");
    CHECK(smf_mbs_sess_shared_amf_instances(mbs_sess, ids, 4) == 3);
    CHECK(strcmp(ids[0], "amf-1") == 0 && strcmp(ids[1], "amf-2") == 0 && strcmp(ids[2], "amf-3") == 0);
    /* more AMFs than room: all are counted, the first ones are given */
    CHECK(smf_mbs_sess_shared_amf_instances(mbs_sess, ids, 2) == 3 && strcmp(ids[1], "amf-2") == 0);
    node = ogs_list_first(&mbs_sess->shared_node_list);
    CHECK(node != NULL);

    smf_mbs_sess_release(mbs_sess);
}

/* TS 23.527 V18.6.0 clause 8.4.1.2: "To enable the MB-SMF to be notified about this failure and to remove the NG RAN node ID from
 * its MBS session context, the MB-SMF shall include a notification URI in every Namf_MBSCommunication_N2MessageTransfer Request
 * it sends". The notification is read as the MB-SMF receives it (ogs_sbi_parse_request() of a POST to its callback resource):
 * TS 29.518 V19.8.0 table 6.6.6.2.5-1, mbsSessionId, areaSessionId, failureList (RanFailure: ranId, ranFailureCause or
 * ranFailureIndication). */
static void test_mbs_comm_notification(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(NULL, area_1_text);
    ogs_sbi_request_t *request;
    ogs_sbi_message_t parsed;
    char *mcc, *mnc, text[1200];
    const char *ran_c =
        "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"gNbId\":{\"bitLength\":24,\"gNBValue\":\"000003\"}}";
    int removed;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    ogs_free(mbs_sess->service_type);
    mbs_sess->service_type = ogs_strdup("MULTICAST");
    smf_mbs_sess_shared_node_set(mbs_sess, "amf-1", ran_a_text);
    smf_mbs_sess_shared_node_set(mbs_sess, "amf-1", ran_b_text);
    smf_mbs_sess_shared_node_set(mbs_sess, "amf-2", ran_b_text);
    smf_mbs_sess_shared_node_set(mbs_sess, "amf-2", ran_c);

    mcc = ogs_plmn_id_mcc_string(&mbs_sess->tmgi->plmn_id);
    mnc = ogs_plmn_id_mnc_string(&mbs_sess->tmgi->plmn_id);
    snprintf(text, sizeof(text),
            "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"%s\",\"mnc\":\"%s\"}}},"
            "\"failureList\":[{\"ranId\":%s,\"ranFailureCause\":{\"group\":0,\"value\":3}}],"
            "\"notifyCorrelationId\":\"corr-1\"}", mbs_sess->tmgi->mbs_service_id, mcc, mnc, ran_b_text);
    ogs_free(mcc);
    ogs_free(mnc);

    request = ogs_sbi_request_new();
    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_POST);
    request->h.uri = ogs_strdup("/namf-mbs-comm/v1/mbs-comm-notify");
    request->http.content = ogs_strdup(text);
    request->http.content_length = strlen(text);
    ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
    memset(&parsed, 0, sizeof(parsed));
    CHECK(ogs_sbi_parse_request(&parsed, request) == OGS_OK);
    CHECK(parsed.MbsCommNotification != NULL);
    if (parsed.MbsCommNotification) {
        /* the node is out of the lists of both AMFs; the others stay */
        removed = smf_namf_take_mbs_comm_notification(parsed.MbsCommNotification);
        CHECK(removed == 2);
        CHECK(ogs_list_count(&mbs_sess->shared_node_list) == 2);
        CHECK(smf_mbs_sess_shared_node_find(mbs_sess, "amf-1", ran_a_text) != NULL);
        CHECK(smf_mbs_sess_shared_node_find(mbs_sess, "amf-2", ran_c) != NULL);
        /* a second notification of the same node finds nothing to remove */
        CHECK(smf_namf_take_mbs_comm_notification(parsed.MbsCommNotification) == 0);
        /* a session that no multicast session has: not found */
        ogs_free(parsed.MbsCommNotification->mbs_session_id->tmgi->mbs_service_id);
        parsed.MbsCommNotification->mbs_session_id->tmgi->mbs_service_id = ogs_strdup("ABCDEF");
        CHECK(smf_namf_take_mbs_comm_notification(parsed.MbsCommNotification) == -1);
        CHECK(ogs_list_count(&mbs_sess->shared_node_list) == 2);
    }
    ogs_sbi_message_free(&parsed);
    ogs_sbi_request_free(request);
    smf_mbs_sess_release(mbs_sess);
}

/* TS 29.518 V18.14.0 cl. 5.6.2.3: the ContextUpdate "shall send a POST request targeting the individual Broadcast
 * MBS session context resource", with "N2 MBS Session Management container", "updated MBS service area, for a
 * Local broadcast MBS session; updated list of Area Session ID and related MBS service area, for a Location
 * dependent broadcast MBS session" and "the n2MbsInfoChangeInd IE set to "true" or "false""; the resource is
 * mbs-contexts/{mbsContextRef}/update (table 6.5.3.2.4.1-1, POST). */

static void test_98d31e9d77ec_64d18c7eeda2_context_update_request(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(serv_info_2_text, area_1_text);
    smf_mbs_amf_t *amf;
    smf_namf_context_update_param_t param;
    ogs_sbi_request_t *request;
    cJSON *json;
    const char *content;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    amf = smf_mbs_sess_amf_add(mbs_sess);
    amf->mbs_context_ref = ogs_strdup("5");

    memset(&param, 0, sizeof(param));
    param.amf = amf;
    param.service_area = true;
    param.n2_info_changed = false;
    request = smf_namf_build_mbs_broadcast_context_update_request(mbs_sess, &param);
    CHECK(request != NULL);
    if (request) {
        CHECK(request->h.method && strcmp(request->h.method, OGS_SBI_HTTP_METHOD_POST) == 0);
        CHECK(request->h.service.name && strcmp(request->h.service.name, "namf-mbs-bc") == 0);
        CHECK(request->h.resource.component[0] && strcmp(request->h.resource.component[0], "mbs-contexts") == 0);
        CHECK(request->h.resource.component[1] && strcmp(request->h.resource.component[1], "5") == 0);
        CHECK(request->h.resource.component[2] && strcmp(request->h.resource.component[2], "update") == 0);
        content = request->http.content;
        CHECK(content != NULL);
        if (content) {
            /* the JSON part, then the N2 container as the part n2MbsSmInfo refers to */
            const char *brace = strchr(content, '{');
            const char *end = brace ? strstr(brace, "\r\n--") : NULL;
            char *text = (brace && end) ? ogs_strndup(brace, end - brace) : NULL;

            CHECK(text != NULL);
            json = text ? cJSON_Parse(text) : NULL;
            CHECK(json != NULL);
            if (json) {
                CHECK(cJSON_GetObjectItemCaseSensitive(json, "mbsServiceArea") != NULL);
                CHECK(cJSON_GetObjectItemCaseSensitive(json, "mbsServiceAreaInfoList") == NULL);
                CHECK(cJSON_GetObjectItemCaseSensitive(json, "n2MbsSmInfo") != NULL);
                CHECK(cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(json, "n2MbsInfoChangeInd")));
                CHECK(cJSON_GetObjectItemCaseSensitive(json, "notifyUri") == NULL);
                cJSON_Delete(json);
            }
            if (text) ogs_free(text);
            CHECK(strstr(content, "Content-Id: ngap-sm") != NULL || strstr(content, "Content-ID: ngap-sm") != NULL);
        }
        ogs_sbi_request_free(request);
    }

    /* the area is left out when it did not change, the change indication is true */
    param.service_area = false;
    param.n2_info_changed = true;
    request = smf_namf_build_mbs_broadcast_context_update_request(mbs_sess, &param);
    CHECK(request != NULL);
    if (request) {
        CHECK(request->http.content && strstr(request->http.content, "mbsServiceArea") == NULL);
        CHECK(request->http.content && strstr(request->http.content, "\"n2MbsInfoChangeInd\":true") != NULL);
        ogs_sbi_request_free(request);
    }

    /* a location dependent session sends the list of Area Session ID and area */
    mbs_sess->location_dependent = true;
    mbs_sess->area_session_id = 3;
    param.service_area = true;
    request = smf_namf_build_mbs_broadcast_context_update_request(mbs_sess, &param);
    CHECK(request != NULL);
    if (request) {
        CHECK(request->http.content && strstr(request->http.content, "\"mbsServiceAreaInfoList\"") != NULL);
        CHECK(request->http.content && strstr(request->http.content, "\"areaSessionId\":3") != NULL);
        ogs_sbi_request_free(request);
    }

    /* TS 29.518 V18.14.0 table 6.5.6.2.5-1, ranIdList: "This IE may be included when the MBS session update is to be
     * performed only in a list of specific NG-RAN(s) as specified in clause 8.3.2.3 of TS 23.527." */
    {
        const char *ran_ids[2] = { ran_a_text, ran_b_text };

        param.service_area = false;
        param.n2_info_changed = true;
        request = smf_namf_build_mbs_broadcast_context_update_request(mbs_sess, &param);
        CHECK(request && request->http.content && strstr(request->http.content, "ranIdList") == NULL);
        if (request) ogs_sbi_request_free(request);

        param.ran_ids = ran_ids;
        param.num_ran_ids = 2;
        request = smf_namf_build_mbs_broadcast_context_update_request(mbs_sess, &param);
        CHECK(request != NULL);
        if (request && request->http.content) {
            const char *list = strstr(request->http.content, "\"ranIdList\"");

            CHECK(list != NULL);
            CHECK(strstr(request->http.content, "\"gNbId\"") != NULL);
            /* both entries, in order */
            if (list) {
                const char *first = strstr(list, "gNbId");
                const char *second = first ? strstr(first + 5, "gNbId") : NULL;

                CHECK(first && second);
            }
        }
        if (request) ogs_sbi_request_free(request);
        param.ran_ids = NULL;
        param.num_ran_ids = 0;
    }

    /* TS 23.527 V18.6.0 clause 8.5 step 3: the container carries the N3mb path failure indication */
    param.n3mb_path_failure = true;
    request = smf_namf_build_mbs_broadcast_context_update_request(mbs_sess, &param);
    CHECK(request != NULL);
    if (request) ogs_sbi_request_free(request);
    param.n3mb_path_failure = false;

    /* TS 29.518 cl. 5.6.2.3 steps 2a and 2b: "200 OK" and "204 No Content" are both success */
    {
        ogs_sbi_message_t answer;

        memset(&answer, 0, sizeof(answer));
        answer.res_status = OGS_SBI_HTTP_STATUS_NO_CONTENT;
        CHECK(smf_namf_handle_mbs_broadcast_context_update_response(mbs_sess, amf, &answer));
        answer.res_status = OGS_SBI_HTTP_STATUS_OK;
        CHECK(smf_namf_handle_mbs_broadcast_context_update_response(mbs_sess, amf, &answer));
        answer.res_status = OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR;
        CHECK(!smf_namf_handle_mbs_broadcast_context_update_response(mbs_sess, amf, &answer));
        /* a failed update leaves the context in place */
        CHECK(smf_mbs_sess_amf_find(mbs_sess, amf->id) == amf && amf->mbs_context_ref != NULL);
    }

    smf_mbs_sess_release(mbs_sess);
}

/* TS 29.244 V18.10.0 cl. 8.2.209 Local Ingress Tunnel: with the CH bit set the UDP port and the address fields are
 * not present; the spare bits of octet 5 are "0": octet 5 of a CHOOSE for IPv4 is 0x05, for IPv6 0x06. */
static void test_local_ingress_tunnel_choose(void)
{
    ogs_pfcp_local_ingress_tunnel_t tunnel;
    int len = 0;

    memset(&tunnel, 0xff, sizeof(tunnel));
    CHECK(ogs_pfcp_proto_choice_to_local_ingress_tunnel(true, false, &tunnel, &len) == OGS_OK);
    CHECK(len == 1 && tunnel.flags == 0x05);

    memset(&tunnel, 0xff, sizeof(tunnel));
    CHECK(ogs_pfcp_proto_choice_to_local_ingress_tunnel(false, true, &tunnel, &len) == OGS_OK);
    CHECK(len == 1 && tunnel.flags == 0x06);
}

static smf_mbs_sess_t *session_with_ssm(const char *dest, const char *src)
{
    ogs_tmgi_t *tmgi = smf_tmgi_allocate(smf_tmgi_gen_expiration_time(60));
    ogs_ssm_t *ssm = ogs_calloc(1, sizeof(*ssm));
    smf_mbs_sess_t *mbs_sess;
    struct in_addr a4;
    struct in6_addr a6;

    if (!tmgi) return NULL;
    if (inet_pton(AF_INET, dest, &a4) == 1) {
        ssm->dest_ip_addr.ipv4 = 1;
        ssm->dest_ip_addr.len = OGS_IPV4_LEN;
        ssm->dest_ip_addr.addr = a4.s_addr;
    } else {
        inet_pton(AF_INET6, dest, &a6);
        ssm->dest_ip_addr.ipv6 = 1;
        ssm->dest_ip_addr.len = OGS_IPV6_LEN;
        memcpy(ssm->dest_ip_addr.addr6, &a6, OGS_IPV6_LEN);
    }
    if (inet_pton(AF_INET, src, &a4) == 1) {
        ssm->src_ip_addr.ipv4 = 1;
        ssm->src_ip_addr.len = OGS_IPV4_LEN;
        ssm->src_ip_addr.addr = a4.s_addr;
    } else {
        inet_pton(AF_INET6, src, &a6);
        ssm->src_ip_addr.ipv6 = 1;
        ssm->src_ip_addr.len = OGS_IPV6_LEN;
        memcpy(ssm->src_ip_addr.addr6, &a6, OGS_IPV6_LEN);
    }
    mbs_sess = smf_mbs_sess_create(tmgi, true, ssm, "BROADCAST", NULL, NULL, false, NULL);
    if (!mbs_sess) return NULL;
    ogs_list_init(&mbs_sess->mbs_qos_flow_list);
    ogs_list_init(&mbs_sess->mbs_fsa_id_list);
    {
        ogs_pfcp_node_t *node = NULL;
    }
    smf_mbs_sess_create_mbs_data_forwarding(mbs_sess);
    return mbs_sess;
}

/* TS 29.571 table 5.9.4.6-1: "Represents the DNN Write-Only: true", and so the S-NSSAI, the SSM and anyUeInd: the
 * MBS session of the Create response leaves them out. serviceType, Write-Only too, stays (the encoder needs it). */
static void test_representation_leaves_out_write_only_attributes(void)
{
    ogs_tmgi_t *tmgi = smf_tmgi_allocate(smf_tmgi_gen_expiration_time(60));
    ogs_ssm_t *ssm = ogs_calloc(1, sizeof(*ssm));
    smf_mbs_sess_t *mbs_sess;
    OpenAPI_ext_mbs_session_t *rep;
    cJSON *json, *id;

    CHECK(tmgi != NULL);
    if (!tmgi) return;
    ssm->dest_ip_addr.ipv4 = 1;
    ssm->dest_ip_addr.len = OGS_IPV4_LEN;
    ssm->dest_ip_addr.addr = htobe32(0xe8010101);
    ssm->src_ip_addr.ipv4 = 1;
    ssm->src_ip_addr.len = OGS_IPV4_LEN;
    ssm->src_ip_addr.addr = htobe32(0x0a000001);
    mbs_sess = smf_mbs_sess_create(tmgi, false, ssm, "MULTICAST", NULL, NULL, false, NULL);
    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    ogs_list_init(&mbs_sess->mbs_qos_flow_list);
    ogs_list_init(&mbs_sess->mbs_fsa_id_list);
    CHECK(mbs_sess->mbs_session_id.is_ssm);
    mbs_sess->dnn = ogs_strdup("mbs");
    mbs_sess->has_s_nssai = true;
    mbs_sess->s_nssai.sst = 1;
    mbs_sess->s_nssai.sd = ogs_s_nssai_sd_from_string("000001");
    mbs_sess->any_ue_ind = true;

    rep = smf_mbs_sess_build_representation(mbs_sess, NULL, NULL);
    CHECK(rep != NULL);
    json = rep ? OpenAPI_ext_mbs_session_convertToJSON(rep) : NULL;
    CHECK(json != NULL);
    if (json) {
        CHECK(!cJSON_GetObjectItemCaseSensitive(json, "dnn"));
        CHECK(!cJSON_GetObjectItemCaseSensitive(json, "snssai"));
        CHECK(!cJSON_GetObjectItemCaseSensitive(json, "ssm"));
        CHECK(!cJSON_GetObjectItemCaseSensitive(json, "anyUeInd"));
        CHECK(!cJSON_GetObjectItemCaseSensitive(json, "tmgiAllocReq"));
        CHECK(!cJSON_GetObjectItemCaseSensitive(json, "ingressTunAddrReq"));
        CHECK(!cJSON_GetObjectItemCaseSensitive(json, "mbsServiceArea"));
        CHECK(cJSON_GetObjectItemCaseSensitive(json, "serviceType"));
        CHECK(cJSON_GetObjectItemCaseSensitive(json, "tmgi"));
        /* the SSM that identifies the session is not the ssm attribute */
        id = cJSON_GetObjectItemCaseSensitive(json, "mbsSessionId");
        CHECK(id && cJSON_GetObjectItemCaseSensitive(id, "ssm"));
        cJSON_Delete(json);
    }
    if (rep)
        OpenAPI_ext_mbs_session_free(rep);
    smf_mbs_sess_release(mbs_sess);
}

/* TS 29.244 V18.10.0 figures 8.2.137-1 (IP Multicast Address) and 8.2.138-1 (Source IP Address): octet 5 holds the
 * flags (IP Multicast Address: V6 bit 1, V4 bit 2; Source IP Address: V6 bit 1, V4 bit 2, MPL bit 3), and the
 * address fields follow it with no gap; an IPv6 address is 16 octets starting at octet 6. */
static void test_5805ff611607_ip_multicast_addressing_info_layout(void)
{
    static const uint8_t v6_group[16] = { 0xff, 0x3e, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x12, 0x34 };
    static const uint8_t v6_source[16] = { 0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x01 };
    smf_mbs_sess_t *mbs_sess;
    ogs_pfcp_message_t *msg;
    ogs_tlv_octet_t *group, *source;

    /* IPv6 group, IPv6 source */
    mbs_sess = session_with_ssm("ff3e::1234", "2001:db8::1");
    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    msg = build_and_parse_establishment(mbs_sess);
    CHECK(msg != NULL);
    if (msg) {
        group = &msg->pfcp_session_establishment_request.create_pdr[0].pdi.ip_multicast_addressing_info[0].ip_multicast_address;
        source = &msg->pfcp_session_establishment_request.create_pdr[0].pdi.ip_multicast_addressing_info[0].source_ip_address[0];
        CHECK(group->presence && group->len == 17);
        CHECK(group->len == 17 && ((uint8_t *)group->data)[0] == 0x01 && memcmp((uint8_t *)group->data + 1, v6_group, 16) == 0);
        CHECK(source->presence && source->len == 17);
        CHECK(source->len == 17 && ((uint8_t *)source->data)[0] == 0x01 && memcmp((uint8_t *)source->data + 1, v6_source, 16) == 0);
    }
    smf_mbs_sess_release(mbs_sess);

    /* IPv4 group, IPv4 source */
    mbs_sess = session_with_ssm("232.1.2.3", "10.0.0.9");
    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    msg = build_and_parse_establishment(mbs_sess);
    CHECK(msg != NULL);
    if (msg) {
        static const uint8_t g4[4] = { 232, 1, 2, 3 }, s4[4] = { 10, 0, 0, 9 };

        group = &msg->pfcp_session_establishment_request.create_pdr[0].pdi.ip_multicast_addressing_info[0].ip_multicast_address;
        source = &msg->pfcp_session_establishment_request.create_pdr[0].pdi.ip_multicast_addressing_info[0].source_ip_address[0];
        CHECK(group->len == 5 && ((uint8_t *)group->data)[0] == 0x02 && memcmp((uint8_t *)group->data + 1, g4, 4) == 0);
        CHECK(source->len == 5 && ((uint8_t *)source->data)[0] == 0x02 && memcmp((uint8_t *)source->data + 1, s4, 4) == 0);
    }
    smf_mbs_sess_release(mbs_sess);

    /* the encoders on their own: a range, any, a prefix length, and flags that are not valid */
    {
        ogs_pfcp_ip_multicast_address_t a;
        ogs_pfcp_source_ip_address_t b;
        uint8_t buf[OGS_PFCP_IP_MULTICAST_ADDRESS_MAX_LEN];
        uint8_t sbuf[OGS_PFCP_SOURCE_IP_ADDRESS_MAX_LEN];

        memset(&a, 0, sizeof(a));
        a.a = 1;
        CHECK(ogs_pfcp_build_ip_multicast_address(buf, &a) == 1 && buf[0] == 0x08);

        memset(&a, 0, sizeof(a));
        a.v4 = 1;
        a.r = 1;
        a.s_ipv4_addr = htonl(0xe8010203);
        a.e_ipv4_addr = htonl(0xe80102ff);
        CHECK(ogs_pfcp_build_ip_multicast_address(buf, &a) == 9 && buf[0] == 0x06 && buf[4] == 0x03 && buf[8] == 0xff);

        memset(&a, 0, sizeof(a));
        a.v6 = 1;
        a.r = 1;
        memcpy(a.s_ipv6_addr, v6_group, 16);
        memcpy(a.e_ipv6_addr, v6_source, 16);
        CHECK(ogs_pfcp_build_ip_multicast_address(buf, &a) == 33 && buf[0] == 0x05 &&
                memcmp(buf + 1, v6_group, 16) == 0 && memcmp(buf + 17, v6_source, 16) == 0);

        memset(&a, 0, sizeof(a));
        CHECK(ogs_pfcp_build_ip_multicast_address(buf, &a) == -1);      /* no address kind */
        a.v4 = 1;
        a.v6 = 1;
        CHECK(ogs_pfcp_build_ip_multicast_address(buf, &a) == -1);      /* two */

        memset(&b, 0, sizeof(b));
        b.v4 = 1;
        b.v6 = 1;
        b.mpl = 1;
        b.ipv4_addr = htonl(0x0a000009);
        memcpy(b.ipv6_addr, v6_source, 16);
        b.mask_prefix_len = 64;
        CHECK(ogs_pfcp_build_source_ip_address(sbuf, &b) == 22 && sbuf[0] == 0x07 && sbuf[4] == 0x09 &&
                memcmp(sbuf + 5, v6_source, 16) == 0 && sbuf[21] == 64);
        memset(&b, 0, sizeof(b));
        CHECK(ogs_pfcp_build_source_ip_address(sbuf, &b) == -1);
    }
}

static void free_event_list(OpenAPI_list_t *list)
{
    OpenAPI_lnode_t *node;

    OpenAPI_list_for_each(list, node)
        OpenAPI_mbs_session_event_free(node->data);
    OpenAPI_list_free(list);
}

/* TS 29.532 V18.6.0 cl. 5.3.2.6.2 / 5.3.2.8.1 and TS 29.571 V18.12.0 5.9.4.7 to 5.9.4.10: a status subscription of
 * an MBS session, the events it can be about, and the StatusNotify that reports one. */
/* The MBS session that a UE names by its SSM in the Requested MBS container: the source and the destination
 * address both match. */
static void test_mbs_session_found_by_its_ssm(void)
{
    smf_mbs_sess_t *v4 = session_with_ssm("232.1.2.3", "10.0.0.9");
    smf_mbs_sess_t *v6 = session_with_ssm("ff3e::1234", "2001:db8::1");
    ogs_ssm_t ssm;

    CHECK(v4 != NULL && v6 != NULL);
    if (!v4 || !v6) return;

    memset(&ssm, 0, sizeof(ssm));
    ssm = *v4->ssm;
    CHECK(smf_mbs_sess_find_by_ssm(&ssm) == v4);
    ssm = *v6->ssm;
    CHECK(smf_mbs_sess_find_by_ssm(&ssm) == v6);

    /* another source, another destination, and the source and the destination swapped */
    ssm = *v4->ssm;
    ssm.src_ip_addr.addr ^= htobe32(1);
    CHECK(smf_mbs_sess_find_by_ssm(&ssm) == NULL);
    ssm = *v6->ssm;
    ssm.dest_ip_addr.addr6[15] ^= 1;
    CHECK(smf_mbs_sess_find_by_ssm(&ssm) == NULL);
    ssm.src_ip_addr = v4->ssm->dest_ip_addr;
    ssm.dest_ip_addr = v4->ssm->src_ip_addr;
    CHECK(smf_mbs_sess_find_by_ssm(&ssm) == NULL);

    smf_mbs_sess_release(v4);
    smf_mbs_sess_release(v6);
}

/* TS 29.571 V19.8.0 table 5.9.4.7-1: “It shall be present for a location dependent MBS session, except for an MBS session subscription request that is sent within an MBS session creation request” */

static int subscribe_to(smf_mbs_sess_t *mbs_sess, bool with_area_session_id, uint16_t area_session_id)
{
    OpenAPI_list_t *events = OpenAPI_list_create();
    OpenAPI_mbs_session_id_t *id = OpenAPI_mbs_session_id_create(ogs_sbi_build_tmgi(mbs_sess->tmgi), NULL, NULL);
    OpenAPI_mbs_session_subscription_t *subscription;
    ogs_sbi_message_t message;
    ogs_sockaddr_t *addr = NULL;

    OpenAPI_list_add(events, OpenAPI_mbs_session_event_create(OpenAPI_mbs_session_event_type_MBS_REL_TMGI_EXPIRY));
    subscription = OpenAPI_mbs_session_subscription_create(false, id, with_area_session_id, area_session_id, events,
            ogs_strdup("http://127.0.91.50:9000/notify"), NULL, NULL, NULL, NULL);
    memset(&message, 0, sizeof(message));
    message.StatusSubscribeReqData = OpenAPI_status_subscribe_req_data_create(subscription);

    memset(&tmgi_server_actions, 0, sizeof(tmgi_server_actions));
    tmgi_server_actions.send_response = tmgi_send_response;
    memset(&tmgi_server, 0, sizeof(tmgi_server));
    tmgi_server.actions = &tmgi_server_actions;
    tmgi_server.scheme = OpenAPI_uri_scheme_http;
    ogs_assert(ogs_getaddrinfo(&addr, AF_UNSPEC, "127.0.0.4", 7777, 0) == OGS_OK);
    tmgi_server.node.addr = addr;
    memset(&tmgi_stream, 0, sizeof(tmgi_stream));
    tmgi_stream.common.server = &tmgi_server;
    tmgi_answer_status = 0;

    smf_nmbsmf_handle_status_subscribe((ogs_sbi_stream_t *)&tmgi_stream, &message);

    ogs_freeaddrinfo(addr);
    OpenAPI_status_subscribe_req_data_free(message.StatusSubscribeReqData);
    return tmgi_answer_status;
}

static void test_status_subscription_to_a_location_dependent_session_names_its_area(void)
{
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();
    int before = ogs_list_count(&smf_self()->smf_mbs_subsc_list);

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    mbs_sess->location_dependent = true;
    mbs_sess->area_session_id = 3;

    CHECK(subscribe_to(mbs_sess, false, 0) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(strstr(tmgi_answer_body, "MANDATORY_IE_MISSING") != NULL);
    CHECK(ogs_list_count(&smf_self()->smf_mbs_subsc_list) == before);

    CHECK(subscribe_to(mbs_sess, true, 3) == OGS_SBI_HTTP_STATUS_CREATED);
    CHECK(ogs_list_count(&smf_self()->smf_mbs_subsc_list) == before + 1);
}

static void test_6d3e886c0400_8ca2c08a8c1d_bd1319d5420b_d5b5ef68dbd4_f3761da97e03_status_subscription(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(NULL, area_1_text);
    smf_mbs_sess_t *other = make_session(NULL, area_1_text);
    smf_mbs_subsc_t *subsc, *dead, *gone;
    OpenAPI_list_t *list;
    bool unsupported;
    uint32_t events;
    ogs_sbi_request_t *request;
    cJSON *json = NULL;
    int before = ogs_list_count(&smf_self()->smf_mbs_subsc_list);

    CHECK(mbs_sess != NULL && other != NULL);
    if (!mbs_sess || !other) return;

    /* the events: the three of MbsSessionEventType; an entry without a type is not one of them */
    list = OpenAPI_list_create();
    OpenAPI_list_add(list, OpenAPI_mbs_session_event_create(OpenAPI_mbs_session_event_type_BROADCAST_DELIVERY_STATUS));
    events = smf_mbs_subsc_events_from_list(list, &unsupported);
    CHECK(events == SMF_MBS_EVENT(OpenAPI_mbs_session_event_type_BROADCAST_DELIVERY_STATUS) && !unsupported);
    OpenAPI_list_add(list, OpenAPI_mbs_session_event_create(OpenAPI_mbs_session_event_type_MBS_REL_TMGI_EXPIRY));
    events = smf_mbs_subsc_events_from_list(list, &unsupported);
    CHECK(events == (SMF_MBS_EVENT(OpenAPI_mbs_session_event_type_BROADCAST_DELIVERY_STATUS) |
                SMF_MBS_EVENT(OpenAPI_mbs_session_event_type_MBS_REL_TMGI_EXPIRY)) && !unsupported);
    {
        OpenAPI_list_t *no_type = OpenAPI_list_create();

        OpenAPI_list_add(no_type, OpenAPI_mbs_session_event_create(OpenAPI_mbs_session_event_type_NULL));
        CHECK(smf_mbs_subsc_events_from_list(no_type, &unsupported) == 0 && unsupported);
        free_event_list(no_type);
    }
    CHECK(smf_mbs_subsc_events_from_list(NULL, &unsupported) == 0);
    free_event_list(list);

    /* a subscription, found by its id, with its notification URI */
    subsc = smf_mbs_subsc_add(mbs_sess, SMF_MBS_EVENT(OpenAPI_mbs_session_event_type_BROADCAST_DELIVERY_STATUS),
            "http://127.0.91.50:9000/notify", "corr-1", NULL, NULL);
    CHECK(subsc != NULL);
    if (!subsc) return;
    CHECK(smf_mbs_subsc_find_by_id(subsc->id) == subsc && smf_mbs_subsc_find_by_id("nothing") == NULL);
    CHECK(subsc->client != NULL && subsc->notify_uri && strcmp(subsc->notify_uri, "http://127.0.91.50:9000/notify") == 0);
    CHECK(!smf_mbs_subsc_is_expired(subsc));
    CHECK(smf_mbs_subsc_add(mbs_sess, SMF_MBS_EVENT(1), "not a uri", NULL, NULL, NULL) == NULL);

    /* the expiry: past it the subscription is invalid */
    dead = smf_mbs_subsc_add(mbs_sess, SMF_MBS_EVENT(OpenAPI_mbs_session_event_type_BROADCAST_DELIVERY_STATUS),
            "http://127.0.91.50:9000/notify", NULL, "2020-01-01T00:00:00Z", NULL);
    CHECK(dead != NULL && smf_mbs_subsc_is_expired(dead));
    gone = smf_mbs_subsc_add(other, SMF_MBS_EVENT(OpenAPI_mbs_session_event_type_INGRESS_TUNNEL_ADD_CHANGE),
            "http://127.0.91.50:9000/other", NULL, "2099-01-01T00:00:00Z", NULL);
    CHECK(gone != NULL && !smf_mbs_subsc_is_expired(gone));

    /* the StatusNotify of a delivery status event: the report, the status, the correlation id */
    request = smf_mbs_subsc_build_status_notify(subsc, mbs_sess,
            OpenAPI_mbs_session_event_type_BROADCAST_DELIVERY_STATUS, OpenAPI_broadcast_delivery_status_STARTED);
    CHECK(request != NULL);
    if (request) {
        CHECK(request->h.method && strcmp(request->h.method, OGS_SBI_HTTP_METHOD_POST) == 0);
        CHECK(request->h.uri && strcmp(request->h.uri, "http://127.0.91.50:9000/notify") == 0);
        json = request->http.content ? cJSON_Parse(request->http.content) : NULL;
        CHECK(json != NULL);
        if (json) {
            cJSON *list_json = cJSON_GetObjectItemCaseSensitive(json, "eventList");
            cJSON *reports = list_json ? cJSON_GetObjectItemCaseSensitive(list_json, "eventReportList") : NULL;
            cJSON *report = reports ? cJSON_GetArrayItem(reports, 0) : NULL;

            CHECK(list_json && cJSON_GetObjectItemCaseSensitive(list_json, "notifyCorrelationId") &&
                    strcmp(cJSON_GetObjectItemCaseSensitive(list_json, "notifyCorrelationId")->valuestring, "corr-1") == 0);
            CHECK(report && cJSON_GetArraySize(reports) == 1);
            if (report) {
                cJSON *type = cJSON_GetObjectItemCaseSensitive(report, "eventType");
                cJSON *status = cJSON_GetObjectItemCaseSensitive(report, "broadcastDelStatus");

                CHECK(type && strcmp(type->valuestring, "BROADCAST_DELIVERY_STATUS") == 0);
                CHECK(status && strcmp(status->valuestring, "STARTED") == 0);
                CHECK(cJSON_GetObjectItemCaseSensitive(report, "timeStamp") != NULL);
                CHECK(cJSON_GetObjectItemCaseSensitive(report, "ingressTunAddrInfo") == NULL);
            }
            cJSON_Delete(json);
        }
        ogs_sbi_request_free(request);
    }

    /* an event that was not subscribed, an expired subscription: no request */
    CHECK(smf_mbs_subsc_build_status_notify(subsc, mbs_sess,
            OpenAPI_mbs_session_event_type_INGRESS_TUNNEL_ADD_CHANGE, OpenAPI_broadcast_delivery_status_NULL) == NULL);
    CHECK(smf_mbs_subsc_build_status_notify(dead, mbs_sess,
            OpenAPI_mbs_session_event_type_BROADCAST_DELIVERY_STATUS, OpenAPI_broadcast_delivery_status_STARTED) == NULL);

    /* the ingress tunnel event carries the address; with no address there is nothing to report */
    CHECK(smf_mbs_subsc_build_status_notify(gone, other,
            OpenAPI_mbs_session_event_type_INGRESS_TUNNEL_ADD_CHANGE, OpenAPI_broadcast_delivery_status_NULL) == NULL);
    ogs_addaddrinfo(&other->ingress_tun_addr, AF_INET, "127.0.91.7", 50000, 0);
    request = smf_mbs_subsc_build_status_notify(gone, other,
            OpenAPI_mbs_session_event_type_INGRESS_TUNNEL_ADD_CHANGE, OpenAPI_broadcast_delivery_status_NULL);
    CHECK(request != NULL);
    if (request) {
        CHECK(request->http.content && strstr(request->http.content, "\"INGRESS_TUNNEL_ADD_CHANGE\"") != NULL);
        CHECK(request->http.content && strstr(request->http.content, "\"ipv4Addr\":\"127.0.91.7\"") != NULL);
        CHECK(request->http.content && strstr(request->http.content, "\"portNumber\":50000") != NULL);
        CHECK(request->http.content && strstr(request->http.content, "broadcastDelStatus") == NULL);
        ogs_sbi_request_free(request);
    }

    /* the answer that describes a subscription: the session, the events, the expiry; the write-only attributes are not
     * in it, mbsSessionSubscUri only when asked for */
    {
        OpenAPI_mbs_session_subscription_t *answer = smf_mbs_subsc_build(gone, other, "http://x/subscriptions/9");
        cJSON *j = answer ? OpenAPI_mbs_session_subscription_convertToJSON(answer) : NULL;

        CHECK(answer != NULL && j != NULL);
        if (j) {
            CHECK(cJSON_GetObjectItemCaseSensitive(j, "mbsSessionId") != NULL);
            CHECK(cJSON_GetObjectItemCaseSensitive(j, "eventList") != NULL);
            CHECK(cJSON_GetObjectItemCaseSensitive(j, "expiryTime") != NULL);
            CHECK(cJSON_GetObjectItemCaseSensitive(j, "notifyUri") == NULL);
            CHECK(cJSON_GetObjectItemCaseSensitive(j, "mbsSessionSubscUri") != NULL);
            cJSON_Delete(j);
        }
        if (answer) OpenAPI_mbs_session_subscription_free(answer);
    }

    /* the subscriptions of a session end with it, the others stay */
    char *released_id = ogs_strdup(subsc->id);
    CHECK(released_id != NULL);
    smf_mbs_sess_release(mbs_sess);
    CHECK(smf_mbs_subsc_find_by_id(released_id) == NULL);   /* subsc is freed: only its id is used */
    ogs_free(released_id);
    CHECK(ogs_list_count(&smf_self()->smf_mbs_subsc_list) == before + 1);
    smf_mbs_sess_release(other);
    CHECK(ogs_list_count(&smf_self()->smf_mbs_subsc_list) == before);
}

/*
 * Case e298181fc24a: the StatusNotify that the MB-SMF sends to the subscriber of an MBS session carries the 3gpp-Sbi-Callback header,
 * with the name of the notify operation as the type of the callback (Annex B of TS 29.500 has no value for the Nmbsmf services), and
 * no other callback header. The subscriber's own request (a subscription) is not a callback.
 * TS 29.500 V19.7.1 clause 5.2.3.2.1: “This header should also be included in the HTTP POST message of any event notification request for direct communications.”
 * TS 29.500 V19.7.1 clause 5.2.3.2.3: “The value for the notification type is a string used identifying a particular type of callback (e.g. a notification, typically the name of the notify service operation).”
 */
static void test_e298181fc24a_the_status_notify_is_marked_as_a_callback(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(NULL, area_1_text);
    smf_mbs_subsc_t *subsc;
    ogs_sbi_request_t *request;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    subsc = smf_mbs_subsc_add(mbs_sess, SMF_MBS_EVENT(OpenAPI_mbs_session_event_type_BROADCAST_DELIVERY_STATUS),
            "http://127.0.91.50:9000/notify", "corr-1", NULL, NULL);
    CHECK(subsc != NULL);
    if (subsc) {
        request = smf_mbs_subsc_build_status_notify(subsc, mbs_sess,
                OpenAPI_mbs_session_event_type_BROADCAST_DELIVERY_STATUS, OpenAPI_broadcast_delivery_status_STARTED);
        CHECK(request != NULL);
        if (request) {
            CHECK_STR("Nmbsmf_MBSSession_StatusNotify", ogs_sbi_header_get(request->http.headers, "3gpp-Sbi-Callback"));
            CHECK(ogs_sbi_header_get(request->http.headers, "3gpp-Sbi-Target-Nf-Id") == NULL);
            ogs_sbi_request_free(request);
        }
    }
    smf_mbs_sess_release(mbs_sess);
}

/* The container of an NG-RAN: MBS Session Setup or Modification Response Transfer with a shared unicast tunnel
 * (TS 38.413 V18.8.0 clause 9.3.5.5, "MBS Session TNL Information NG-RAN | O"), or without; and the Failure
 * Transfer (clause 9.3.5.6, "Cause | M"). */
static ogs_pkbuf_t *encode_response_transfer(bool with_tunnel, const char *addr, uint32_t teid)
{
    NGAP_MBSSessionSetupOrModResponseTransfer_t transfer;
    ogs_pkbuf_t *pkbuf;

    memset(&transfer, 0, sizeof(transfer));
    if (with_tunnel) {
        NGAP_MBS_SessionTNLInfoNGRAN_t *tnl = CALLOC(1, sizeof(*tnl));
        NGAP_UPTransportLayerInformation_t *up = CALLOC(1, sizeof(*up));
        NGAP_GTPTunnel_t *gtp = CALLOC(1, sizeof(*gtp));
        ogs_ip_t ip;
        struct in_addr a4;

        memset(&ip, 0, sizeof(ip));
        inet_pton(AF_INET, addr, &a4);
        ip.ipv4 = 1;
        ip.addr = a4.s_addr;
        ip.len = OGS_IPV4_LEN;
        ogs_asn_ip_to_BIT_STRING(&ip, &gtp->transportLayerAddress);
        ogs_asn_uint32_to_OCTET_STRING(teid, &gtp->gTP_TEID);
        up->present = NGAP_UPTransportLayerInformation_PR_gTPTunnel;
        up->choice.gTPTunnel = gtp;
        tnl->present = NGAP_MBS_SessionTNLInfoNGRAN_PR_locationindependent;
        tnl->choice.locationindependent = up;
        transfer.mBS_SessionTNLInfoNGRAN = tnl;
    }
    /* the encoder frees what it encoded */
    pkbuf = ogs_asn_encode(&asn_DEF_NGAP_MBSSessionSetupOrModResponseTransfer, &transfer);
    return pkbuf;
}

static ogs_pkbuf_t *encode_failure_transfer(long radio_network_cause)
{
    NGAP_MBSSessionSetupOrModFailureTransfer_t transfer;
    ogs_pkbuf_t *pkbuf;

    memset(&transfer, 0, sizeof(transfer));
    transfer.cause = CALLOC(1, sizeof(*transfer.cause));
    transfer.cause->present = NGAP_Cause_PR_radioNetwork;
    transfer.cause->choice.radioNetwork = radio_network_cause;
    pkbuf = ogs_asn_encode(&asn_DEF_NGAP_MBSSessionSetupOrModFailureTransfer, &transfer);
    return pkbuf;
}

static OpenAPI_n2_mbs_sm_info_t *n2_info(OpenAPI_ngap_ie_type_e type, const char *content_id, const char *ran_text)
{
    cJSON *json = ran_text ? cJSON_Parse(ran_text) : NULL;
    OpenAPI_global_ran_node_id_t *ran = json ? OpenAPI_global_ran_node_id_parseFromJSON(json) : NULL;

    if (json) cJSON_Delete(json);
    return OpenAPI_n2_mbs_sm_info_create(type,
            content_id ? OpenAPI_ref_to_binary_data_create(ogs_strdup((char *)content_id)) : NULL, ran);
}

/* TS 29.518 V18.14.0 cl. 5.6.2.2 and table 6.5.6.2.3-1; TS 23.247 V18.8.0 cl. 7.3.1 step 7: "The MB-SMF stores the
 * AMF(s) which responds success in the MBS Session Context as the downstream nodes." and, for unicast N3mb transport,
 * the DL tunnel with its NG-RAN ID; cl. 7.3.5: the session has started once every AMF completed the operation. */
static void test_amf_answer(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(NULL, area_1_text);
    smf_mbs_amf_t *amf1, *amf2;
    ogs_sbi_message_t answer;
    OpenAPI_list_t *list;
    OpenAPI_lnode_t *node;
    smf_mbs_dl_tunnel_t *tunnel;
    ogs_pkbuf_t *rsp_a, *rsp_none, *fail;
    int changes;
    char *ran_a;
    OpenAPI_global_ran_node_id_t *ran;
    smf_mbs_tunnel_changes_t ch;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    amf1 = smf_mbs_sess_amf_add(mbs_sess);
    amf2 = smf_mbs_sess_amf_add(mbs_sess);
    amf1->mbs_context_ref = ogs_strdup("1");
    amf2->mbs_context_ref = ogs_strdup("2");

    /* completion: the session has started when every AMF with a context completed the start */
    memset(&answer, 0, sizeof(answer));
    CHECK(smf_mbs_sess_take_amf_answer(mbs_sess, amf1, OpenAPI_operation_status_MBS_SESSION_START_INCOMPLETE, NULL,
            &answer, NULL) == 0);
    CHECK(!amf1->start_complete && !mbs_sess->started);
    smf_mbs_sess_take_amf_answer(mbs_sess, amf1, OpenAPI_operation_status_MBS_SESSION_START_COMPLETE, NULL, &answer, NULL);
    CHECK(amf1->start_complete && !amf2->start_complete && !mbs_sess->started);
    smf_mbs_sess_take_amf_answer(mbs_sess, NULL, OpenAPI_operation_status_MBS_SESSION_START_COMPLETE, NULL, &answer, NULL);
    CHECK(!mbs_sess->started);      /* a notification of an unknown AMF completes nothing */
    smf_mbs_sess_take_amf_answer(mbs_sess, amf2, OpenAPI_operation_status_MBS_SESSION_START_COMPLETE, NULL, &answer, NULL);
    CHECK(amf2->start_complete && mbs_sess->started);

    /* an NG-RAN's unicast tunnel, from the container of its response */
    rsp_a = encode_response_transfer(true, "10.20.30.40", 0xabcd0001);
    rsp_none = encode_response_transfer(false, NULL, 0);
    fail = encode_failure_transfer(NGAP_CauseRadioNetwork_unspecified);
    CHECK(rsp_a && rsp_none && fail);
    if (!rsp_a || !rsp_none || !fail) return;
    {
        bool has_tunnel = false;
        ogs_ip_t addr;
        uint32_t teid = 0;
        int group = 0;
        long value = 0;

        CHECK(smf_mbs_n3mb_parse_response_transfer(rsp_a, false, 0, &has_tunnel, &addr, &teid) && has_tunnel &&
                addr.ipv4 && teid == 0xabcd0001);
        CHECK(smf_mbs_n3mb_parse_response_transfer(rsp_none, false, 0, &has_tunnel, &addr, &teid) && !has_tunnel);
        CHECK(smf_mbs_n3mb_parse_failure_transfer(fail, &group, &value) && group == NGAP_Cause_PR_radioNetwork &&
                value == NGAP_CauseRadioNetwork_unspecified);
    }

    memset(&answer, 0, sizeof(answer));
    answer.part[0].pkbuf = rsp_a;
    answer.part[0].content_id = (char *)"n2-a";
    answer.part[1].pkbuf = rsp_none;
    answer.part[1].content_id = (char *)"n2-none";
    answer.part[2].pkbuf = fail;
    answer.part[2].content_id = (char *)"n2-fail";
    answer.num_of_part = 3;

    ran = OpenAPI_global_ran_node_id_parseFromJSON(cJSON_Parse(ran_a_text));
    ran_a = smf_mbs_ran_id_text(ran);
    OpenAPI_global_ran_node_id_free(ran);

    list = OpenAPI_list_create();
    OpenAPI_list_add(list, n2_info(OpenAPI_ngap_ie_type_MBS_SES_RSP, "n2-a", ran_a_text));
    changes = smf_mbs_sess_take_amf_answer(mbs_sess, amf1, OpenAPI_operation_status_NULL, list, &answer, &ch);
    CHECK(changes == 1);
    tunnel = smf_mbs_sess_dl_tunnel_find(mbs_sess, ran_a);
    CHECK(tunnel != NULL && tunnel->teid == 0xabcd0001 && tunnel->addr.ipv4 && tunnel->unicast_params_id == 1);
    /* the MB-UPF is to be given it, under the tunnel's ID */
    CHECK(ch.count == 1 && ch.change[0].has_add && !ch.change[0].has_remove && ch.change[0].add_id == 1 &&
            ch.change[0].add_teid == 0xabcd0001 && ch.change[0].add_addr.ipv4);
    /* the same tunnel again is no change; a container without a tunnel changes nothing */
    changes = smf_mbs_sess_take_amf_answer(mbs_sess, amf1, OpenAPI_operation_status_NULL, list, &answer, &ch);
    CHECK(changes == 0 && ch.count == 0 && ogs_list_count(&mbs_sess->dl_tunnel_list) == 1);
    OpenAPI_list_for_each(list, node)
        OpenAPI_n2_mbs_sm_info_free(node->data);
    OpenAPI_list_free(list);
    list = OpenAPI_list_create();
    OpenAPI_list_add(list, n2_info(OpenAPI_ngap_ie_type_MBS_SES_RSP, "n2-none", ran_a_text));
    changes = smf_mbs_sess_take_amf_answer(mbs_sess, amf1, OpenAPI_operation_status_NULL, list, &answer, NULL);
    CHECK(changes == 0 && ogs_list_count(&mbs_sess->dl_tunnel_list) == 1);
    /* a container that is not in the message is left alone */
    OpenAPI_list_for_each(list, node)
        OpenAPI_n2_mbs_sm_info_free(node->data);
    OpenAPI_list_free(list);
    list = OpenAPI_list_create();
    OpenAPI_list_add(list, n2_info(OpenAPI_ngap_ie_type_MBS_SES_RSP, "n2-missing", ran_a_text));
    changes = smf_mbs_sess_take_amf_answer(mbs_sess, amf1, OpenAPI_operation_status_NULL, list, &answer, NULL);
    CHECK(changes == 0 && ogs_list_count(&mbs_sess->dl_tunnel_list) == 1);
    OpenAPI_list_for_each(list, node)
        OpenAPI_n2_mbs_sm_info_free(node->data);
    OpenAPI_list_free(list);

    /* a failure of the NG-RAN takes its tunnel away; its release too */
    list = OpenAPI_list_create();
    OpenAPI_list_add(list, n2_info(OpenAPI_ngap_ie_type_MBS_SES_FAIL, "n2-fail", ran_a_text));
    changes = smf_mbs_sess_take_amf_answer(mbs_sess, amf1, OpenAPI_operation_status_NULL, list, &answer, &ch);
    CHECK(changes == 1 && ogs_list_empty(&mbs_sess->dl_tunnel_list));
    CHECK(ch.count == 1 && !ch.change[0].has_add && ch.change[0].has_remove && ch.change[0].remove_id == 1);
    OpenAPI_list_for_each(list, node)
        OpenAPI_n2_mbs_sm_info_free(node->data);
    OpenAPI_list_free(list);
    list = OpenAPI_list_create();
    OpenAPI_list_add(list, n2_info(OpenAPI_ngap_ie_type_MBS_SES_RSP, "n2-a", ran_a_text));
    smf_mbs_sess_take_amf_answer(mbs_sess, amf1, OpenAPI_operation_status_NULL, list, &answer, &ch);
    CHECK(ogs_list_count(&mbs_sess->dl_tunnel_list) == 1 && ch.count == 1 && ch.change[0].add_id == 2);
    {
        /* the node gives another tunnel: a new ID, the old one removed with it */
        ogs_pkbuf_t *other = encode_response_transfer(true, "10.20.30.41", 0x11110002);
        ogs_sbi_message_t answer2;

        memset(&answer2, 0, sizeof(answer2));
        answer2.part[0].pkbuf = other;
        answer2.part[0].content_id = (char *)"n2-a";
        answer2.num_of_part = 1;
        changes = smf_mbs_sess_take_amf_answer(mbs_sess, amf1, OpenAPI_operation_status_NULL, list, &answer2, &ch);
        CHECK(changes == 1 && ch.count == 1 && ch.change[0].has_add && ch.change[0].add_id == 3 &&
                ch.change[0].add_teid == 0x11110002 && ch.change[0].has_remove && ch.change[0].remove_id == 2);
        CHECK(ogs_list_count(&mbs_sess->dl_tunnel_list) == 1);
        ogs_pkbuf_free(other);
    }
    OpenAPI_list_for_each(list, node)
        OpenAPI_n2_mbs_sm_info_free(node->data);
    OpenAPI_list_free(list);
    list = OpenAPI_list_create();
    OpenAPI_list_add(list, n2_info(OpenAPI_ngap_ie_type_MBS_SES_REL_RSP, NULL, ran_a_text));
    changes = smf_mbs_sess_take_amf_answer(mbs_sess, amf1, OpenAPI_operation_status_NULL, list, &answer, NULL);
    CHECK(changes == 1 && ogs_list_empty(&mbs_sess->dl_tunnel_list));
    OpenAPI_list_for_each(list, node)
        OpenAPI_n2_mbs_sm_info_free(node->data);
    OpenAPI_list_free(list);

    ogs_free(ran_a);
    ogs_pkbuf_free(rsp_a);
    ogs_pkbuf_free(rsp_none);
    ogs_pkbuf_free(fail);
    smf_mbs_sess_release(mbs_sess);
}

/* TS 23.247 V19.3.0 clause 7.3.3: "For the NG-RAN node to be added, the MB-SMF only establishes the shared tunnel towards
 * the DL GTP tunnel endpoint if the shared tunnel has not yet been established (as determined based on the stored DL GTP
 * Tunnel endpoint(s) for the MBS session)." and "If the related DL GTP tunnel is not in use by other NG-RAN nodes, the N3mb
 * unicast transport tunnel shall be removed." */
static void test_ca1bc2205360_shared_ngu_tunnel_of_a_broadcast_session(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(NULL, area_1_text);
    smf_mbs_amf_t *amf1;
    ogs_sbi_message_t answer;
    OpenAPI_list_t *list;
    OpenAPI_lnode_t *node;
    smf_mbs_dl_tunnel_t *ta, *tb;
    ogs_pkbuf_t *rsp_x, *rsp_y;
    smf_mbs_tunnel_changes_t ch;
    OpenAPI_global_ran_node_id_t *ran_a, *ran_b;
    OpenAPI_ngran_failure_event_t event;
    smf_mbs_ngran_restore_t restore;
    cJSON *json;
    char *text_a, *text_b;
    uint16_t id_x;
    int changes;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    amf1 = smf_mbs_sess_amf_add(mbs_sess);
    amf1->mbs_context_ref = ogs_strdup("1");

    json = cJSON_Parse(ran_a_text);
    ran_a = OpenAPI_global_ran_node_id_parseFromJSON(json);
    cJSON_Delete(json);
    text_a = smf_mbs_ran_id_text(ran_a);
    json = cJSON_Parse(ran_b_text);
    ran_b = OpenAPI_global_ran_node_id_parseFromJSON(json);
    cJSON_Delete(json);
    text_b = smf_mbs_ran_id_text(ran_b);

    rsp_x = encode_response_transfer(true, "10.20.30.40", 0xabcd0001);
    rsp_y = encode_response_transfer(true, "10.20.30.41", 0x11110002);
    CHECK(rsp_x && rsp_y);
    if (!rsp_x || !rsp_y) return;
    memset(&answer, 0, sizeof(answer));
    answer.part[0].pkbuf = rsp_x;
    answer.part[0].content_id = (char *)"n2-x";
    answer.part[1].pkbuf = rsp_y;
    answer.part[1].content_id = (char *)"n2-y";
    answer.num_of_part = 2;

    /* the first node gives the tunnel X: the MB-UPF is given it */
    list = OpenAPI_list_create();
    OpenAPI_list_add(list, n2_info(OpenAPI_ngap_ie_type_MBS_SES_RSP, "n2-x", ran_a_text));
    changes = smf_mbs_sess_take_amf_answer(mbs_sess, amf1, OpenAPI_operation_status_NULL, list, &answer, &ch);
    CHECK(changes == 1 && ch.count == 1 && ch.change[0].has_add && !ch.change[0].has_remove);
    ta = smf_mbs_sess_dl_tunnel_find(mbs_sess, text_a);
    CHECK(ta != NULL);
    if (!ta) return;
    id_x = ta->unicast_params_id;
    CHECK(ch.change[0].add_id == id_x);
    OpenAPI_list_for_each(list, node)
        OpenAPI_n2_mbs_sm_info_free(node->data);
    OpenAPI_list_free(list);

    /* a second node gives the same tunnel (a shared NG-U termination): the MB-UPF has it, nothing is asked of it, and
     * the node holds it under the same ID */
    list = OpenAPI_list_create();
    OpenAPI_list_add(list, n2_info(OpenAPI_ngap_ie_type_MBS_SES_RSP, "n2-x", ran_b_text));
    changes = smf_mbs_sess_take_amf_answer(mbs_sess, amf1, OpenAPI_operation_status_NULL, list, &answer, &ch);
    CHECK(changes == 1 && ch.count == 0);
    tb = smf_mbs_sess_dl_tunnel_find(mbs_sess, text_b);
    CHECK(tb != NULL && ogs_list_count(&mbs_sess->dl_tunnel_list) == 2);
    if (!tb) return;
    CHECK(tb->unicast_params_id == id_x);
    OpenAPI_list_for_each(list, node)
        OpenAPI_n2_mbs_sm_info_free(node->data);
    OpenAPI_list_free(list);

    /* the first node releases the session: the tunnel is in use by the second node, it stays at the MB-UPF */
    list = OpenAPI_list_create();
    OpenAPI_list_add(list, n2_info(OpenAPI_ngap_ie_type_MBS_SES_REL_RSP, NULL, ran_a_text));
    changes = smf_mbs_sess_take_amf_answer(mbs_sess, amf1, OpenAPI_operation_status_NULL, list, &answer, &ch);
    CHECK(changes == 1 && ch.count == 0);
    CHECK(smf_mbs_sess_dl_tunnel_find(mbs_sess, text_a) == NULL && smf_mbs_sess_dl_tunnel_find(mbs_sess, text_b));
    OpenAPI_list_for_each(list, node)
        OpenAPI_n2_mbs_sm_info_free(node->data);
    OpenAPI_list_free(list);

    /* the first node is back with the tunnel X, then moves to the tunnel Y: X stays for the second node */
    list = OpenAPI_list_create();
    OpenAPI_list_add(list, n2_info(OpenAPI_ngap_ie_type_MBS_SES_RSP, "n2-x", ran_a_text));
    changes = smf_mbs_sess_take_amf_answer(mbs_sess, amf1, OpenAPI_operation_status_NULL, list, &answer, &ch);
    CHECK(changes == 1 && ch.count == 0);
    ta = smf_mbs_sess_dl_tunnel_find(mbs_sess, text_a);
    CHECK(ta != NULL && ta->unicast_params_id == id_x);
    OpenAPI_list_for_each(list, node)
        OpenAPI_n2_mbs_sm_info_free(node->data);
    OpenAPI_list_free(list);
    list = OpenAPI_list_create();
    OpenAPI_list_add(list, n2_info(OpenAPI_ngap_ie_type_MBS_SES_RSP, "n2-y", ran_a_text));
    changes = smf_mbs_sess_take_amf_answer(mbs_sess, amf1, OpenAPI_operation_status_NULL, list, &answer, &ch);
    CHECK(changes == 1 && ch.count == 1 && ch.change[0].has_add && ch.change[0].add_teid == 0x11110002 &&
            !ch.change[0].has_remove);
    ta = smf_mbs_sess_dl_tunnel_find(mbs_sess, text_a);
    CHECK(ta != NULL && ta->unicast_params_id != id_x);
    OpenAPI_list_for_each(list, node)
        OpenAPI_n2_mbs_sm_info_free(node->data);
    OpenAPI_list_free(list);

    /* the second node, the last one with X, releases the session: now the tunnel X goes */
    list = OpenAPI_list_create();
    OpenAPI_list_add(list, n2_info(OpenAPI_ngap_ie_type_MBS_SES_REL_RSP, NULL, ran_b_text));
    changes = smf_mbs_sess_take_amf_answer(mbs_sess, amf1, OpenAPI_operation_status_NULL, list, &answer, &ch);
    CHECK(changes == 1 && ch.count == 1 && !ch.change[0].has_add && ch.change[0].has_remove &&
            ch.change[0].remove_id == id_x);
    CHECK(ogs_list_count(&mbs_sess->dl_tunnel_list) == 1);
    OpenAPI_list_for_each(list, node)
        OpenAPI_n2_mbs_sm_info_free(node->data);
    OpenAPI_list_free(list);

    /* both nodes have the tunnel Y; a failure of one of them without restart (TS 23.527 clause 8.3.3) takes only the
     * node's tunnel, the MB-UPF is told when the last node that had it fails */
    list = OpenAPI_list_create();
    OpenAPI_list_add(list, n2_info(OpenAPI_ngap_ie_type_MBS_SES_RSP, "n2-y", ran_b_text));
    changes = smf_mbs_sess_take_amf_answer(mbs_sess, amf1, OpenAPI_operation_status_NULL, list, &answer, &ch);
    CHECK(changes == 1 && ch.count == 0 && ogs_list_count(&mbs_sess->dl_tunnel_list) == 2);
    OpenAPI_list_for_each(list, node)
        OpenAPI_n2_mbs_sm_info_free(node->data);
    OpenAPI_list_free(list);
    memset(&event, 0, sizeof(event));
    event.ngran_failure_indication = OpenAPI_ngran_failure_indication_NG_RAN_FAILURE_WITHOUT_RESTART;
    event.ngran_id = ran_a;
    memset(&ch, 0, sizeof(ch));
    CHECK(smf_mbs_sess_take_ngran_failure_event(mbs_sess, &event, &ch, &restore) == 1 && ch.count == 0);
    CHECK(smf_mbs_sess_dl_tunnel_find(mbs_sess, text_a) == NULL && smf_mbs_sess_dl_tunnel_find(mbs_sess, text_b));
    event.ngran_id = ran_b;
    memset(&ch, 0, sizeof(ch));
    CHECK(smf_mbs_sess_take_ngran_failure_event(mbs_sess, &event, &ch, &restore) == 1);
    CHECK(ch.count == 1 && ch.change[0].has_remove && !ch.change[0].has_add);
    CHECK(ogs_list_empty(&mbs_sess->dl_tunnel_list));

    OpenAPI_global_ran_node_id_free(ran_a);
    OpenAPI_global_ran_node_id_free(ran_b);
    ogs_free(text_a);
    ogs_free(text_b);
    ogs_pkbuf_free(rsp_x);
    ogs_pkbuf_free(rsp_y);
    smf_mbs_sess_release(mbs_sess);
}

/* TS 29.244 V18.10.0 table 7.5.4.3-1 (Update FAR: FAR ID "M", Apply Action "C ... present if it is changed", Add MBS
 * Unicast Parameters, Remove MBS Unicast Parameters), table 7.5.2.3-6 (Add MBS Unicast Parameters: Destination
 * Interface "M", MBS Unicast Parameters ID "M", Outer Header Creation "M ... It shall contain the F-TEID of the remote
 * GTP-U peer when adding a GTP-U/UDP/IP header.") and table 7.5.4.3-4 (Remove MBS Unicast Parameters: the ID). */
/* A Broadcast Transport Request Transfer (TS 38.413 V18.8.0 clause 9.3.5.15: "MBS Session ID | M |  | 9.3.1.206",
 * "MBS Session TNL Information NG-RAN | M |  | 9.3.2.17") for \p tmgi, offering a shared unicast tunnel. */
static ogs_pkbuf_t *encode_transport_request_transfer(ogs_tmgi_t *tmgi, const char *addr, uint32_t teid)
{
    NGAP_BroadcastTransportRequestTransfer_t transfer;
    NGAP_UPTransportLayerInformation_t *up = CALLOC(1, sizeof(*up));
    NGAP_GTPTunnel_t *gtp = CALLOC(1, sizeof(*gtp));
    ogs_ip_t ip;
    struct in_addr a4;

    memset(&transfer, 0, sizeof(transfer));
    transfer.mBS_SessionID = CALLOC(1, sizeof(*transfer.mBS_SessionID));
    transfer.mBS_SessionTNLInfoNGRAN = CALLOC(1, sizeof(*transfer.mBS_SessionTNLInfoNGRAN));
    ogs_ngap_5gs_tmgi_to_ASN(tmgi, &transfer.mBS_SessionID->tMGI);
    memset(&ip, 0, sizeof(ip));
    inet_pton(AF_INET, addr, &a4);
    ip.ipv4 = 1;
    ip.addr = a4.s_addr;
    ip.len = OGS_IPV4_LEN;
    ogs_asn_ip_to_BIT_STRING(&ip, &gtp->transportLayerAddress);
    ogs_asn_uint32_to_OCTET_STRING(teid, &gtp->gTP_TEID);
    up->present = NGAP_UPTransportLayerInformation_PR_gTPTunnel;
    up->choice.gTPTunnel = gtp;
    transfer.mBS_SessionTNLInfoNGRAN->present = NGAP_MBS_SessionTNLInfoNGRAN_PR_locationindependent;
    transfer.mBS_SessionTNLInfoNGRAN->choice.locationindependent = up;
    return ogs_asn_encode(&asn_DEF_NGAP_BroadcastTransportRequestTransfer, &transfer);
}

/* The answer's transfer: 1 when it is a Response Transfer for \p tmgi, 2 when it is a Failure Transfer for it, 0
 * else; *cause_group and *cause_value of a Failure Transfer. */
static int decode_transport_answer(smf_mbs_transport_answer_t *answer, ogs_tmgi_t *tmgi, int *cause_group,
        long *cause_value)
{
    int kind = 0;
    ogs_tmgi_t got;
    ogs_pkbuf_t *copy = ogs_pkbuf_alloc(NULL, answer->transfer->len);

    memset(&got, 0, sizeof(got));
    ogs_pkbuf_put_data(copy, answer->transfer->data, answer->transfer->len);
    if (!answer->failure) {
        NGAP_BroadcastTransportResponseTransfer_t rsp;

        memset(&rsp, 0, sizeof(rsp));
        if (ogs_asn_decode(&asn_DEF_NGAP_BroadcastTransportResponseTransfer, &rsp, sizeof(rsp), copy) == OGS_OK &&
                rsp.mBS_SessionID->tMGI.size == 6) {
            ogs_ngap_ASN_to_5gs_tmgi(&rsp.mBS_SessionID->tMGI, &got);
            kind = ogs_strcasecmp(got.mbs_service_id, tmgi->mbs_service_id) == 0 ? 1 : 0;
        }
        ogs_asn_free(&asn_DEF_NGAP_BroadcastTransportResponseTransfer, &rsp);
    } else {
        NGAP_BroadcastTransportFailureTransfer_t fail;

        memset(&fail, 0, sizeof(fail));
        if (ogs_asn_decode(&asn_DEF_NGAP_BroadcastTransportFailureTransfer, &fail, sizeof(fail), copy) == OGS_OK &&
                fail.mBS_SessionID->tMGI.size == 6) {
            ogs_ngap_ASN_to_5gs_tmgi(&fail.mBS_SessionID->tMGI, &got);
            *cause_group = fail.cause->present;
            *cause_value = fail.cause->present == NGAP_Cause_PR_radioNetwork ? fail.cause->choice.radioNetwork :
                fail.cause->present == NGAP_Cause_PR_protocol ? fail.cause->choice.protocol : -1;
            kind = ogs_strcasecmp(got.mbs_service_id, tmgi->mbs_service_id) == 0 ? 2 : 0;
        }
        ogs_asn_free(&asn_DEF_NGAP_BroadcastTransportFailureTransfer, &fail);
    }
    if (got.mbs_service_id)
        ogs_free(got.mbs_service_id);
    ogs_pkbuf_free(copy);
    return kind;
}

/* TS 29.518 V18.14.0 clause 5.6.2.5 step 2a: the MB-SMF "shall return a "200 OK" with the ContextStatusNotification
 * Response containing one or more N2 MBS Session Management containers encapsulating a Broadcast Session Transport
 * Response Transfer IE or a Broadcast Session Transport Failure Transfer IE."; TS 38.413 V18.8.0 clause 8.17.5.2: "the
 * MB-SMF shall use the included information as the downlink termination point for the shared NG-U transport." */
static void test_f5f0129401a1_d753311a0033_transport_requests(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(NULL, area_1_text);
    smf_mbs_amf_t *amf_of_answer = NULL;
    smf_mbs_transport_answer_t answers[SMF_MBS_MAX_TRANSPORT_ANSWERS];
    smf_mbs_tunnel_changes_t changes;
    ogs_sbi_message_t message;
    OpenAPI_list_t *list;
    ogs_pkbuf_t *good, *other, *garbage;
    ogs_tmgi_t foreign;
    int group = 0, n, i;
    long value = 0;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    amf_of_answer = smf_mbs_sess_amf_add(mbs_sess);
    memset(&foreign, 0, sizeof(foreign));
    foreign.mbs_service_id = ogs_strdup("FFFFFE");
    foreign.plmn_id = mbs_sess->tmgi->plmn_id;

    good = encode_transport_request_transfer(mbs_sess->tmgi, "10.20.30.41", 0xabcd0002);
    other = encode_transport_request_transfer(&foreign, "10.20.30.42", 0xabcd0003);
    garbage = ogs_pkbuf_alloc(NULL, 4);
    ogs_pkbuf_put_data(garbage, "\xff\xff\xff\xff", 4);
    CHECK(good && other && garbage);
    if (!good || !other || !garbage) return;

    memset(&message, 0, sizeof(message));
    message.part[0].pkbuf = good;
    message.part[0].content_id = (char *)"n2-good";
    message.part[1].pkbuf = other;
    message.part[1].content_id = (char *)"n2-other";
    message.part[2].pkbuf = garbage;
    message.part[2].content_id = (char *)"n2-garbage";
    message.num_of_part = 3;

    list = OpenAPI_list_create();
    OpenAPI_list_add(list, n2_info(OpenAPI_ngap_ie_type_BC_TRA_REQ, "n2-good", ran_a_text));
    OpenAPI_list_add(list, n2_info(OpenAPI_ngap_ie_type_BC_TRA_REQ, "n2-other", ran_a_text));
    OpenAPI_list_add(list, n2_info(OpenAPI_ngap_ie_type_BC_TRA_REQ, "n2-garbage", ran_a_text));
    OpenAPI_list_add(list, n2_info(OpenAPI_ngap_ie_type_BC_TRA_REQ, "n2-absent", ran_a_text));
    OpenAPI_list_add(list, n2_info(OpenAPI_ngap_ie_type_MBS_SES_RSP, "n2-good", ran_a_text)); /* not a request */

    memset(answers, 0, sizeof(answers));
    n = smf_mbs_sess_answer_transport_requests(mbs_sess, amf_of_answer, list, &message, &changes, answers,
            SMF_MBS_MAX_TRANSPORT_ANSWERS);

    /* one answer for each request container, none for the other container */
    CHECK(n == 4);
    if (n == 4) {
        CHECK(!answers[0].failure && decode_transport_answer(&answers[0], mbs_sess->tmgi, &group, &value) == 1);
        /* the tunnel the request offers is the DL tunnel of the NG-RAN, and is told to the MB-UPF */
        CHECK(changes.count == 1 && changes.change[0].has_add && changes.change[0].add_teid == 0xabcd0002);
        CHECK(changes.count == 1 && changes.change[0].add_addr.ipv4 &&
                changes.change[0].add_addr.addr == inet_addr("10.20.30.41"));
        CHECK(answers[1].failure && decode_transport_answer(&answers[1], mbs_sess->tmgi, &group, &value) == 2 &&
                group == NGAP_Cause_PR_radioNetwork && value == NGAP_CauseRadioNetwork_unknown_MBS_Session_ID);
        CHECK(answers[2].failure && decode_transport_answer(&answers[2], mbs_sess->tmgi, &group, &value) == 2 &&
                group == NGAP_Cause_PR_protocol && value == NGAP_CauseProtocol_transfer_syntax_error);
        CHECK(answers[3].failure && decode_transport_answer(&answers[3], mbs_sess->tmgi, &group, &value) == 2 &&
                group == NGAP_Cause_PR_protocol && value == NGAP_CauseProtocol_transfer_syntax_error);
    }
    CHECK(ogs_list_count(&mbs_sess->dl_tunnel_list) == 1);
    {
        /* the tunnel keeps the AMF that gave it: a later ContextUpdate for the NG-RAN goes there */
        smf_mbs_dl_tunnel_t *tunnel = ogs_list_first(&mbs_sess->dl_tunnel_list);

        CHECK(tunnel && amf_of_answer && tunnel->amf_id == amf_of_answer->id);
    }
    for (i = 0; i < n; i++)
        ogs_pkbuf_free(answers[i].transfer);

    /* the same request again changes nothing */
    memset(answers, 0, sizeof(answers));
    n = smf_mbs_sess_answer_transport_requests(mbs_sess, amf_of_answer, list, &message, &changes, answers,
            SMF_MBS_MAX_TRANSPORT_ANSWERS);
    CHECK(n == 4 && changes.count == 0);
    for (i = 0; i < n; i++)
        ogs_pkbuf_free(answers[i].transfer);

    /* more request containers than answers fit: refused, none is left without its answer, nothing is taken in */
    memset(answers, 0, sizeof(answers));
    n = smf_mbs_sess_answer_transport_requests(mbs_sess, amf_of_answer, list, &message, &changes, answers, 2);
    CHECK(n == -1 && changes.count == 0 && answers[0].transfer == NULL);

    /* no containers at all */
    CHECK(smf_mbs_sess_answer_transport_requests(mbs_sess, amf_of_answer, NULL, &message, &changes, answers, 8) == 0);

    {
        OpenAPI_lnode_t *node;

        OpenAPI_list_for_each(list, node)
            OpenAPI_n2_mbs_sm_info_free(node->data);
        OpenAPI_list_free(list);
    }
    ogs_free(foreign.mbs_service_id);
    ogs_pkbuf_free(good);
    ogs_pkbuf_free(other);
    ogs_pkbuf_free(garbage);
    smf_mbs_sess_release(mbs_sess);
}

#define NOTIFICATION_JSON \
    "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}}"

static char *gnb_text(int n)
{
    char text[160];

    snprintf(text, sizeof(text), "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"gNbId\":{\"bitLength\":24,"
            "\"gNBValue\":\"%06X\"}}", n);
    return ogs_strdup(text);
}

/* The answers to \p k Broadcast Session Transport Request Transfer containers of NG-RAN nodes 1..k (the odd ones name
 * another MBS Session ID, so are answered with a Failure Transfer), taken to the ContextStatusNotificationResponse and
 * read back from its wire form. \p no_ran_id leaves the ranId out of the first container; \p same_content_id makes
 * every container refer to the part of the first one. */
static void check_transport_answers_of(int k, bool no_ran_id, bool same_content_id)
{
    smf_mbs_sess_t *mbs_sess = make_session(NULL, area_1_text);
    smf_mbs_amf_t *amf_of_answer = NULL;
    smf_mbs_transport_answer_t answers[SMF_MBS_MAX_TRANSPORT_ANSWERS];
    smf_mbs_tunnel_changes_t changes;
    ogs_sbi_message_t message, parsed;
    OpenAPI_list_t *list;
    OpenAPI_lnode_t *node;
    OpenAPI_context_status_notification_t *notification = NULL;
    OpenAPI_n2_mbs_sm_info_t *request[16];
    ogs_sbi_response_t *response;
    ogs_tmgi_t foreign;
    char content_id[16][16];
    ogs_pkbuf_t *transfer[16];
    char *text;
    cJSON *json;
    int i, n, group = 0, good = 0;
    long value = 0;

    CHECK(k >= 1 && k <= 10);
    CHECK(OGS_SBI_MAX_NUM_OF_PART >= 1 + 10);
    CHECK(mbs_sess != NULL);
    if (!mbs_sess || OGS_SBI_MAX_NUM_OF_PART < 1 + 10) return;
    amf_of_answer = smf_mbs_sess_amf_add(mbs_sess);
    memset(&foreign, 0, sizeof(foreign));
    foreign.mbs_service_id = ogs_strdup("FFFFFE");
    foreign.plmn_id = mbs_sess->tmgi->plmn_id;

    memset(&message, 0, sizeof(message));
    list = OpenAPI_list_create();
    for (i = 0; i < k; i++) {
        char address[32];
        char *ran = gnb_text(same_content_id ? 1 : i + 1);

        snprintf(address, sizeof(address), "10.20.30.%d", 41 + i);
        snprintf(content_id[i], sizeof(content_id[i]), "n2-%d", same_content_id ? 0 : i);
        transfer[i] = encode_transport_request_transfer(
                ((same_content_id ? 0 : i) & 1) ? &foreign : mbs_sess->tmgi, address, 0xabcd0000 + i);
        CHECK(transfer[i] != NULL);
        if (!same_content_id || i == 0) {
            message.part[message.num_of_part].pkbuf = transfer[i];
            message.part[message.num_of_part].content_id = content_id[i];
            message.num_of_part++;
        }
        request[i] = n2_info(OpenAPI_ngap_ie_type_BC_TRA_REQ, content_id[i], (i == 0 && no_ran_id) ? NULL : ran);
        OpenAPI_list_add(list, request[i]);
        ogs_free(ran);
        if (!(i & 1) || same_content_id)
            good++;
    }

    memset(answers, 0, sizeof(answers));
    n = smf_mbs_sess_answer_transport_requests(mbs_sess, amf_of_answer, list, &message, &changes, answers,
            SMF_MBS_MAX_TRANSPORT_ANSWERS);
    /* one answer for each container, whatever their number up to the 10 of table 6.5.6.2.4-1 */
    CHECK(n == k);
    if (n < 0 || n > k)
        n = 0;
    for (i = 0; i < n; i++) {
        bool failure = same_content_id ? false : (i & 1);

        CHECK(answers[i].failure == failure);
        CHECK(decode_transport_answer(&answers[i], mbs_sess->tmgi, &group, &value) == (failure ? 2 : 1));
    }
    /* a tunnel for each NG-RAN node that gave a valid one (the containers of one NG-RAN node, one tunnel) */
    if (same_content_id) {
        CHECK(ogs_list_count(&mbs_sess->dl_tunnel_list) == (no_ran_id ? 2 : 1));
    } else {
        CHECK(changes.count == good);
        CHECK(ogs_list_count(&mbs_sess->dl_tunnel_list) == good);
    }

    /* the 200 OK, read back from its wire form: as many entries and parts, each entry naming its NG-RAN node and its
     * part, no Content-Id twice */
    text = ogs_malloc(sizeof(NOTIFICATION_JSON) + 16);
    snprintf(text, sizeof(NOTIFICATION_JSON) + 16, NOTIFICATION_JSON, mbs_sess->tmgi->mbs_service_id);
    json = cJSON_Parse(text);
    notification = json ? OpenAPI_context_status_notification_parseFromJSON(json) : NULL;
    CHECK(notification != NULL);
    if (json) cJSON_Delete(json);
    ogs_free(text);
    response = (notification && n > 0) ? smf_namf_build_transport_answers_response(notification, answers, n) : NULL;
    CHECK(response != NULL);
    if (response) {
        OpenAPI_list_t *entries;

        response->h.method = ogs_strdup("POST");
        response->h.uri = ogs_strdup("http://127.0.0.1:7777/namf-mbs-bc/v1/mbs-context-status-notify/1");
        memset(&parsed, 0, sizeof(parsed));
        CHECK(ogs_sbi_parse_response(&parsed, response) == OGS_OK);
        CHECK(response->status == 200);
        CHECK(parsed.ContextStatusNotificationResponse != NULL);
        entries = parsed.ContextStatusNotificationResponse ?
            parsed.ContextStatusNotificationResponse->n2_mbs_sm_info_list : NULL;
        CHECK(entries != NULL && entries->count == k);
        CHECK(parsed.num_of_part == k);
        i = 0;
        if (entries)
            OpenAPI_list_for_each(entries, node) {
                OpenAPI_n2_mbs_sm_info_t *info = node->data;
                bool failure = same_content_id ? false : (i & 1);
                smf_mbs_transport_answer_t from_wire;
                char want[32], *got, *expected;
                int j;

                if (i >= k)
                    break;
                snprintf(want, sizeof(want), "ngap-sm-%d", i);
                CHECK(info && info->ngap_data && info->ngap_data->content_id &&
                        strcmp(info->ngap_data->content_id, want) == 0);
                CHECK(info && info->ngap_ie_type ==
                        (failure ? OpenAPI_ngap_ie_type_BC_TRA_FAIL : OpenAPI_ngap_ie_type_BC_TRA_RSP));
                for (j = 0; j < i; j++)
                    CHECK(parsed.part[j].content_id && strcmp(parsed.part[j].content_id, want) != 0);
                if (i == 0 && no_ran_id) {
                    CHECK(info && info->ran_id == NULL);
                } else {
                    got = info ? smf_mbs_ran_id_text(info->ran_id) : NULL;
                    expected = smf_mbs_ran_id_text(request[i]->ran_id);
                    CHECK(info && info->ran_id != NULL && got && expected && strcmp(got, expected) == 0);
                    if (got) ogs_free(got);
                    if (expected) ogs_free(expected);
                }
                memset(&from_wire, 0, sizeof(from_wire));
                from_wire.failure = failure;
                from_wire.transfer = (info && info->ngap_data && info->ngap_data->content_id) ?
                    ogs_sbi_find_part_by_content_id(&parsed, info->ngap_data->content_id) : NULL;
                CHECK(from_wire.transfer != NULL);
                if (from_wire.transfer)
                    CHECK(decode_transport_answer(&from_wire, mbs_sess->tmgi, &group, &value) == (failure ? 2 : 1));
                i++;
            }
        ogs_sbi_message_free(&parsed);
        ogs_sbi_response_free(response);
    }

    for (i = 0; i < n; i++)
        ogs_pkbuf_free(answers[i].transfer);
    if (notification) OpenAPI_context_status_notification_free(notification);
    OpenAPI_list_for_each(list, node)
        OpenAPI_n2_mbs_sm_info_free(node->data);
    OpenAPI_list_free(list);
    for (i = 0; i < k; i++)
        ogs_pkbuf_free(transfer[i]);
    ogs_free(foreign.mbs_service_id);
    smf_mbs_sess_release(mbs_sess);
}

/* TS 29.518 V18.14.0 table 6.5.6.2.4-1: "n2MbsSmInfoList | array(N2MbsSmInfo) | O | 1..10", and clause 5.6.2.5 step
 * 2a: the MB-SMF "shall return a "200 OK" with the ContextStatusNotificationResponse containing one or more N2 MBS
 * Session Management containers encapsulating a Broadcast Session Transport Response Transfer IE or a Broadcast Session
 * Transport Failure Transfer IE." Each container is answered, up to 10; a longer list is refused, not truncated. */
static void test_transport_request_bound(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(NULL, area_1_text);
    smf_mbs_amf_t *amf_of_answer = NULL;
    smf_mbs_transport_answer_t answers[SMF_MBS_MAX_TRANSPORT_ANSWERS];
    smf_mbs_tunnel_changes_t changes;
    ogs_sbi_message_t message;
    OpenAPI_list_t *list;
    OpenAPI_lnode_t *node;
    ogs_pkbuf_t *good;
    int i, n;

    CHECK(SMF_MBS_MAX_TRANSPORT_ANSWERS == 10);

    /* 1, 8, 9, 10 containers: one answer each (the 9th and 10th were left without one) */
    check_transport_answers_of(1, false, false);
    check_transport_answers_of(8, false, false);
    check_transport_answers_of(9, false, false);
    check_transport_answers_of(10, false, false);
    /* a container without its ranId is answered, its entry in the response has none */
    check_transport_answers_of(10, true, false);
    /* containers that refer to one and the same part (Content-Id) are each answered, the answers have distinct ones */
    check_transport_answers_of(10, false, true);
    check_transport_answers_of(2, true, true);

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    amf_of_answer = smf_mbs_sess_amf_add(mbs_sess);
    good = encode_transport_request_transfer(mbs_sess->tmgi, "10.20.30.41", 0xabcd0002);
    CHECK(good != NULL);
    memset(&message, 0, sizeof(message));
    message.part[0].pkbuf = good;
    message.part[0].content_id = (char *)"n2-good";
    message.num_of_part = 1;

    /* 11 containers (and 10 requests among 11 entries): refused, nothing answered, no tunnel taken in */
    for (n = 0; n < 2; n++) {
        list = OpenAPI_list_create();
        for (i = 0; i < 11; i++)
            OpenAPI_list_add(list, n2_info((n == 1 && i == 10) ? OpenAPI_ngap_ie_type_MBS_SES_RSP :
                        OpenAPI_ngap_ie_type_BC_TRA_REQ, "n2-good", ran_a_text));
        memset(answers, 0, sizeof(answers));
        CHECK(smf_mbs_sess_answer_transport_requests(mbs_sess, amf_of_answer, list, &message, &changes, answers,
                    SMF_MBS_MAX_TRANSPORT_ANSWERS) == -1);
        CHECK(changes.count == 0 && answers[0].transfer == NULL);
        CHECK(ogs_list_count(&mbs_sess->dl_tunnel_list) == 0);
        OpenAPI_list_for_each(list, node)
            OpenAPI_n2_mbs_sm_info_free(node->data);
        OpenAPI_list_free(list);
    }

    /* 10 entries of which 5 are requests: 5 answers */
    list = OpenAPI_list_create();
    for (i = 0; i < 10; i++)
        OpenAPI_list_add(list, n2_info((i & 1) ? OpenAPI_ngap_ie_type_MBS_SES_RSP : OpenAPI_ngap_ie_type_BC_TRA_REQ,
                    "n2-good", ran_a_text));
    memset(answers, 0, sizeof(answers));
    n = smf_mbs_sess_answer_transport_requests(mbs_sess, amf_of_answer, list, &message, &changes, answers,
            SMF_MBS_MAX_TRANSPORT_ANSWERS);
    CHECK(n == 5);
    for (i = 0; i < n; i++)
        ogs_pkbuf_free(answers[i].transfer);
    OpenAPI_list_for_each(list, node)
        OpenAPI_n2_mbs_sm_info_free(node->data);
    OpenAPI_list_free(list);

    ogs_pkbuf_free(good);
    smf_mbs_sess_release(mbs_sess);
}


/* An MBS Session Release Response Transfer (TS 38.413 V18.8.0 clause 9.3.5.14: "MBS Session TNL Information NG-RAN | O")
 * naming a shared unicast tunnel, or none. */
static ogs_pkbuf_t *encode_release_response_transfer(bool with_tunnel, const char *addr, uint32_t teid)
{
    NGAP_MBSSessionReleaseResponseTransfer_t transfer;

    memset(&transfer, 0, sizeof(transfer));
    if (with_tunnel) {
        NGAP_MBS_SessionTNLInfoNGRAN_t *tnl = CALLOC(1, sizeof(*tnl));
        NGAP_UPTransportLayerInformation_t *up = CALLOC(1, sizeof(*up));
        NGAP_GTPTunnel_t *gtp = CALLOC(1, sizeof(*gtp));
        ogs_ip_t ip;
        struct in_addr a4;

        memset(&ip, 0, sizeof(ip));
        inet_pton(AF_INET, addr, &a4);
        ip.ipv4 = 1;
        ip.addr = a4.s_addr;
        ip.len = OGS_IPV4_LEN;
        ogs_asn_ip_to_BIT_STRING(&ip, &gtp->transportLayerAddress);
        ogs_asn_uint32_to_OCTET_STRING(teid, &gtp->gTP_TEID);
        up->present = NGAP_UPTransportLayerInformation_PR_gTPTunnel;
        up->choice.gTPTunnel = gtp;
        tnl->present = NGAP_MBS_SessionTNLInfoNGRAN_PR_locationindependent;
        tnl->choice.locationindependent = up;
        transfer.mBS_SessionTNLInfoNGRAN = tnl;
    }
    return ogs_asn_encode(&asn_DEF_NGAP_MBSSessionReleaseResponseTransfer, &transfer);
}


/* TS 29.518 V18.14.0 clause 6.5.6.4.2.2: "An MBS Session Release Response Transfer IE shall only be sent to the MB-SMF
 * during a Broadcast MBS Session Release Require procedure (see clause 7.3.6 of TS 23.247 [55]), when unicast transport
 * applies over N3mb, to transfer the DL F-TEID of the NG-RAN node in which the MBS session has been released and
 * towards which the delivery of MBS data shall be stopped."; TS 23.247 V18.8.0 clause 7.3.6 step 4: "The MB-SMF
 * performs N4mb Session Modification to let MB-UPF stop the broadcast data forwarding towards the indicated DL tunnel
 * and release the DL tunnel". */
static void test_release_response_transfer(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(NULL, area_1_text);
    smf_mbs_tunnel_changes_t changes;
    ogs_sbi_message_t message;
    ogs_pkbuf_t *a_transfer, *unknown, *garbage;
    OpenAPI_list_t *list;
    ogs_ip_t ip;
    struct in_addr a4;
    bool changed;
    int n;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    memset(&ip, 0, sizeof(ip));
    inet_pton(AF_INET, "10.20.30.40", &a4);
    ip.ipv4 = 1; ip.addr = a4.s_addr; ip.len = OGS_IPV4_LEN;

    a_transfer = encode_release_response_transfer(true, "10.20.30.40", 0xabcd0001);
    unknown = encode_release_response_transfer(true, "10.20.30.99", 0x00000009);
    garbage = ogs_pkbuf_alloc(NULL, 3);
    ogs_pkbuf_put_data(garbage, "\xff\xff\xff", 3);
    CHECK(a_transfer && unknown && garbage);
    if (!a_transfer || !unknown || !garbage) return;

    memset(&message, 0, sizeof(message));
    message.part[0].pkbuf = a_transfer;  message.part[0].content_id = (char *)"a";
    message.part[1].pkbuf = unknown;     message.part[1].content_id = (char *)"unknown";
    message.part[2].pkbuf = garbage;     message.part[2].content_id = (char *)"garbage";
    message.num_of_part = 3;

    /* the transfer names the tunnel held for the node: that one is stopped */
    smf_mbs_sess_dl_tunnel_set(mbs_sess, ran_a_text, &ip, 0xabcd0001, &changed);
    list = OpenAPI_list_create();
    OpenAPI_list_add(list, n2_info(OpenAPI_ngap_ie_type_MBS_SES_REL_RSP, "a", ran_a_text));
    n = smf_mbs_sess_take_amf_answer(mbs_sess, NULL, OpenAPI_operation_status_NULL, list, &message, &changes);
    CHECK(n == 1 && changes.count == 1 && changes.change[0].has_remove && ogs_list_empty(&mbs_sess->dl_tunnel_list));

    /* the transfer of node B names the tunnel of node A: both are stopped */
    smf_mbs_sess_dl_tunnel_set(mbs_sess, ran_a_text, &ip, 0xabcd0001, &changed);
    ip.addr = a4.s_addr;
    smf_mbs_sess_dl_tunnel_set(mbs_sess, ran_b_text, &ip, 0xabcd0002, &changed);
    CHECK(ogs_list_count(&mbs_sess->dl_tunnel_list) == 2);
    OpenAPI_list_free(list);
    list = OpenAPI_list_create();
    OpenAPI_list_add(list, n2_info(OpenAPI_ngap_ie_type_MBS_SES_REL_RSP, "a", ran_b_text));
    n = smf_mbs_sess_take_amf_answer(mbs_sess, NULL, OpenAPI_operation_status_NULL, list, &message, &changes);
    CHECK(n == 2 && changes.count == 2 && ogs_list_empty(&mbs_sess->dl_tunnel_list));

    /* a tunnel this MB-SMF does not hold: the one held for the node still goes */
    smf_mbs_sess_dl_tunnel_set(mbs_sess, ran_a_text, &ip, 0xabcd0001, &changed);
    OpenAPI_list_free(list);
    list = OpenAPI_list_create();
    OpenAPI_list_add(list, n2_info(OpenAPI_ngap_ie_type_MBS_SES_REL_RSP, "unknown", ran_a_text));
    n = smf_mbs_sess_take_amf_answer(mbs_sess, NULL, OpenAPI_operation_status_NULL, list, &message, &changes);
    CHECK(n == 1 && ogs_list_empty(&mbs_sess->dl_tunnel_list));

    /* an undecodable transfer, and no transfer at all: by the node, as before */
    smf_mbs_sess_dl_tunnel_set(mbs_sess, ran_a_text, &ip, 0xabcd0001, &changed);
    OpenAPI_list_free(list);
    list = OpenAPI_list_create();
    OpenAPI_list_add(list, n2_info(OpenAPI_ngap_ie_type_MBS_SES_REL_RSP, "garbage", ran_a_text));
    n = smf_mbs_sess_take_amf_answer(mbs_sess, NULL, OpenAPI_operation_status_NULL, list, &message, &changes);
    CHECK(n == 1 && ogs_list_empty(&mbs_sess->dl_tunnel_list));
    smf_mbs_sess_dl_tunnel_set(mbs_sess, ran_a_text, &ip, 0xabcd0001, &changed);
    OpenAPI_list_free(list);
    list = OpenAPI_list_create();
    OpenAPI_list_add(list, n2_info(OpenAPI_ngap_ie_type_MBS_SES_REL_RSP, NULL, ran_a_text));
    n = smf_mbs_sess_take_amf_answer(mbs_sess, NULL, OpenAPI_operation_status_NULL, list, &message, &changes);
    CHECK(n == 1 && ogs_list_empty(&mbs_sess->dl_tunnel_list));

    /* the decoder alone */
    {
        bool has_tunnel = false;
        uint32_t teid = 0;
        ogs_ip_t got;
        ogs_pkbuf_t *none = encode_release_response_transfer(false, NULL, 0);

        CHECK(smf_mbs_n3mb_parse_release_response_transfer(a_transfer, false, 0, &has_tunnel, &got, &teid) &&
                has_tunnel && teid == 0xabcd0001 && got.ipv4);
        has_tunnel = true;
        CHECK(none && smf_mbs_n3mb_parse_release_response_transfer(none, false, 0, &has_tunnel, &got, &teid) &&
                !has_tunnel);
        CHECK(!smf_mbs_n3mb_parse_release_response_transfer(garbage, false, 0, &has_tunnel, &got, &teid));
        if (none) ogs_pkbuf_free(none);
    }

    {
        OpenAPI_lnode_t *node;
        OpenAPI_list_for_each(list, node)
            OpenAPI_n2_mbs_sm_info_free(node->data);
        OpenAPI_list_free(list);
    }
    ogs_pkbuf_free(a_transfer);
    ogs_pkbuf_free(unknown);
    ogs_pkbuf_free(garbage);
    smf_mbs_sess_release(mbs_sess);
}

/* TS 29.244 V18.10.0 clause 5.34.2.2: the Apply Action is "DROP", "if only unicast transport is used over N3mb or N19mb
 * and N3mb/N19mb DL F-TEIDs are not known yet". */
static void test_8632d3b0fc34_drop_until_dl_tunnels(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(serv_info_2_text, area_1_text);
    smf_n4mb_modification_t mod;
    ogs_pfcp_message_t *msg;
    ogs_pfcp_far_t *far;
    int n = 0;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    /* the MB-UPF gave a low layer SSM: the FARs keep FSSM */
    mbs_sess->ll_ssm.dest_ip_addr.ipv4 = 1;
    CHECK(!smf_mbs_sess_drop_until_dl_tunnels(mbs_sess));
    ogs_list_for_each(&mbs_sess->pfcp.far_list, far)
        CHECK(far->apply_action == OGS_PFCP_APPLY_ACTION_FSSM);

    /* it gave none: every FAR drops, and the Update FARs say so without a tunnel */
    memset(&mbs_sess->ll_ssm, 0, sizeof(mbs_sess->ll_ssm));
    CHECK(smf_mbs_sess_drop_until_dl_tunnels(mbs_sess));
    ogs_list_for_each(&mbs_sess->pfcp.far_list, far)
        CHECK(far->apply_action == OGS_PFCP_APPLY_ACTION_DROP);
    CHECK(!smf_mbs_sess_drop_until_dl_tunnels(mbs_sess));

    memset(&mod, 0, sizeof(mod));
    mod.update_apply_action = true;
    msg = build_and_parse_modification_of(mbs_sess, &mod);
    CHECK(msg != NULL);
    if (msg) {
        ogs_pfcp_session_modification_request_t *req = &msg->pfcp_session_modification_request;

        for (n = 0; n < 2; n++) {
            CHECK(req->update_far[n].presence && req->update_far[n].apply_action.presence);
            CHECK(req->update_far[n].apply_action.u16 == OGS_PFCP_APPLY_ACTION_DROP);
            CHECK(!req->update_far[n].add_mbs_unicast_parameters[0].presence);
            CHECK(!req->update_far[n].remove_mbs_unicast_parameters[0].presence);
        }
        CHECK(!req->update_far[2].presence);
    }
}

/* TS 29.244 V19.6.0 clause 5.34.2.4: at the deactivation of a multicast MBS session requested by the AF the MB-SMF asks the
 * MB-UPF "to change the Apply Action IE from "FSSM and/or MBSU" to "DROP" or "BUFF" in the FAR of the PFCP session
 * corresponding to the MBS session, if the deactivation is requested by the AF;", and at the (re)activation "by setting the
 * Apply Action IE from "BUFF" (with or without NOCP") or "DROP" to "FSSM and/or MBSU" in the FAR of the PFCP session;" */
static void test_4fc67beaf008_5c79932cf5a6_56bb631d557b_e0c55ae6718d_13df8cc1b82d_c0567f25b731_54c8f40b3bea_7fa58eb3d015_deactivation_stops_forwarding(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(serv_info_2_text, area_1_text);
    smf_n4mb_modification_t mod;
    smf_mbs_tunnel_change_t change;
    ogs_pfcp_message_t *msg;
    ogs_pfcp_far_t *far;
    int n;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    ogs_free(mbs_sess->service_type);
    mbs_sess->service_type = ogs_strdup("MULTICAST");
    mbs_sess->activity_status = OpenAPI_mbs_session_activity_status_ACTIVE;
    CHECK(!smf_mbs_sess_forwarding_stopped(mbs_sess));

    /* inactive: every Update FAR drops; the FARs of the MB-SMF keep what they forward with */
    mbs_sess->activity_status = OpenAPI_mbs_session_activity_status_INACTIVE;
    CHECK(smf_mbs_sess_forwarding_stopped(mbs_sess));
    memset(&mod, 0, sizeof(mod));
    mod.update_apply_action = true;
    msg = build_and_parse_modification_of(mbs_sess, &mod);
    CHECK(msg != NULL);
    if (msg) {
        ogs_pfcp_session_modification_request_t *req = &msg->pfcp_session_modification_request;

        for (n = 0; n < 2; n++)
            CHECK(req->update_far[n].presence && req->update_far[n].apply_action.presence &&
                    req->update_far[n].apply_action.u16 == OGS_PFCP_APPLY_ACTION_DROP);
        CHECK(!req->update_far[2].presence);
    }
    ogs_list_for_each(&mbs_sess->pfcp.far_list, far)
        CHECK(far->apply_action == OGS_PFCP_APPLY_ACTION_FSSM);

    /* a DL tunnel given while inactive: the MB-UPF keeps it, and the FARs still drop */
    memset(&change, 0, sizeof(change));
    change.has_add = true;
    change.add_addr.ipv4 = 1;
    change.add_addr.len = OGS_IPV4_LEN;
    change.add_addr.addr = htonl(0x0a141e28);
    change.add_teid = 0x11;
    change.add_id = 1;
    mod.tunnel = &change;
    ogs_list_for_each(&mbs_sess->pfcp.far_list, far)
        far->apply_action |= OGS_PFCP_APPLY_ACTION_MBSU;
    msg = build_and_parse_modification_of(mbs_sess, &mod);
    CHECK(msg != NULL);
    if (msg) {
        ogs_pfcp_session_modification_request_t *req = &msg->pfcp_session_modification_request;

        for (n = 0; n < 2; n++)
            CHECK(req->update_far[n].apply_action.presence &&
                    req->update_far[n].apply_action.u16 == OGS_PFCP_APPLY_ACTION_DROP &&
                    req->update_far[n].add_mbs_unicast_parameters[0].presence);
    }

    /* active again: the FARs forward as before, by multicast and unicast transport */
    mbs_sess->activity_status = OpenAPI_mbs_session_activity_status_ACTIVE;
    mod.tunnel = NULL;
    msg = build_and_parse_modification_of(mbs_sess, &mod);
    CHECK(msg != NULL);
    if (msg) {
        ogs_pfcp_session_modification_request_t *req = &msg->pfcp_session_modification_request;

        for (n = 0; n < 2; n++)
            CHECK(req->update_far[n].apply_action.presence &&
                    req->update_far[n].apply_action.u16 == (OGS_PFCP_APPLY_ACTION_FSSM | OGS_PFCP_APPLY_ACTION_MBSU) &&
                    !req->update_far[n].add_mbs_unicast_parameters[0].presence);
    }

    /* the activity status is of multicast sessions only */
    ogs_free(mbs_sess->service_type);
    mbs_sess->service_type = ogs_strdup("BROADCAST");
    mbs_sess->activity_status = OpenAPI_mbs_session_activity_status_INACTIVE;
    CHECK(!smf_mbs_sess_forwarding_stopped(mbs_sess));

    smf_mbs_sess_release(mbs_sess);
}

static void test_f0afd6b1ecc8_1c9a3c08412c_4ac9dbca4e7d_58040ef1e93c_cbd578ed65d7_26e09d4650f8_b79804439d94_037a05d728a4_unicast_tunnel_modification(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(serv_info_2_text, area_1_text);
    smf_n4mb_modification_t mod;
    smf_mbs_tunnel_change_t change;
    ogs_pfcp_message_t *msg;
    ogs_pfcp_far_t *far;
    int n;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    memset(&mod, 0, sizeof(mod));
    memset(&change, 0, sizeof(change));
    change.has_add = true;
    change.add_addr.ipv4 = 1;
    change.add_addr.len = OGS_IPV4_LEN;
    change.add_addr.addr = htonl(0x0a141e28);       /* 10.20.30.40 */
    change.add_teid = 0xabcd0001;
    change.add_id = 0x0102;
    mod.tunnel = &change;
    mod.update_apply_action = true;
    ogs_list_for_each(&mbs_sess->pfcp.far_list, far)
        far->apply_action |= OGS_PFCP_APPLY_ACTION_MBSU;

    msg = build_and_parse_modification_of(mbs_sess, &mod);
    CHECK(msg != NULL);
    if (msg) {
        ogs_pfcp_session_modification_request_t *req = &msg->pfcp_session_modification_request;
        static const uint8_t expected_ohc[10] = { 0x01, 0x00, 0xab, 0xcd, 0x00, 0x01, 10, 20, 30, 40 };
        static const uint8_t expected_id[2] = { 0x01, 0x02 };

        /* one Update FAR for each of the two flows, none else */
        for (n = 0; n < 2; n++) {
            ogs_pfcp_tlv_update_far_t *u = &req->update_far[n];

            CHECK(u->presence && u->far_id.presence);
            CHECK(u->apply_action.presence && (u->apply_action.u16 & OGS_PFCP_APPLY_ACTION_MBSU) &&
                    (u->apply_action.u16 & OGS_PFCP_APPLY_ACTION_FSSM));
            CHECK(u->add_mbs_unicast_parameters[0].presence &&
                    u->add_mbs_unicast_parameters[0].destination_interface.presence &&
                    u->add_mbs_unicast_parameters[0].destination_interface.u8 == OGS_PFCP_INTERFACE_ACCESS);
            CHECK(u->add_mbs_unicast_parameters[0].mbs_unicast_parameters_id.presence &&
                    u->add_mbs_unicast_parameters[0].mbs_unicast_parameters_id.len == 2 &&
                    memcmp(u->add_mbs_unicast_parameters[0].mbs_unicast_parameters_id.data, expected_id, 2) == 0);
            CHECK(u->add_mbs_unicast_parameters[0].outer_header_creation.presence &&
                    u->add_mbs_unicast_parameters[0].outer_header_creation.len == 10 &&
                    memcmp(u->add_mbs_unicast_parameters[0].outer_header_creation.data, expected_ohc, 10) == 0);
            CHECK(!u->remove_mbs_unicast_parameters[0].presence);
        }
        CHECK(!req->update_far[2].presence);
        CHECK(req->update_far[0].far_id.u32 != req->update_far[1].far_id.u32);
        CHECK(!req->create_pdr[0].presence && !req->remove_pdr[0].presence);
    }

    /* removal of a tunnel (and the Apply Action not changed): the ID of the tunnel */
    memset(&change, 0, sizeof(change));
    change.has_remove = true;
    change.remove_id = 0x0304;
    mod.update_apply_action = false;
    msg = build_and_parse_modification_of(mbs_sess, &mod);
    CHECK(msg != NULL);
    if (msg) {
        ogs_pfcp_tlv_update_far_t *u = &msg->pfcp_session_modification_request.update_far[0];
        static const uint8_t expected_remove[2] = { 0x03, 0x04 };

        CHECK(u->presence && !u->apply_action.presence && !u->add_mbs_unicast_parameters[0].presence);
        CHECK(u->remove_mbs_unicast_parameters[0].presence &&
                u->remove_mbs_unicast_parameters[0].mbs_unicast_parameters_id.presence &&
                u->remove_mbs_unicast_parameters[0].mbs_unicast_parameters_id.len == 2 &&
                memcmp(u->remove_mbs_unicast_parameters[0].mbs_unicast_parameters_id.data, expected_remove, 2) == 0);
    }

    /* an IPv6 tunnel: GTP-U/UDP/IPv6, 22 octets */
    memset(&change, 0, sizeof(change));
    change.has_add = true;
    change.add_addr.ipv6 = 1;
    change.add_addr.len = OGS_IPV6_LEN;
    inet_pton(AF_INET6, "2001:db8::7", change.add_addr.addr6);
    change.add_teid = 7;
    change.add_id = 5;
    msg = build_and_parse_modification_of(mbs_sess, &mod);
    CHECK(msg != NULL);
    if (msg) {
        ogs_pfcp_tlv_update_far_t *u = &msg->pfcp_session_modification_request.update_far[0];
        const uint8_t *d = u->add_mbs_unicast_parameters[0].outer_header_creation.data;

        CHECK(u->add_mbs_unicast_parameters[0].outer_header_creation.len == 22 && d[0] == 0x02 && d[1] == 0 &&
                d[5] == 7 && d[6] == 0x20 && d[7] == 0x01 && d[21] == 0x07);
    }

    smf_mbs_sess_release(mbs_sess);
}

/* TS 24.008 V18.8.0 figure 10.5.154 (octets 3 to 8 of the TMGI, as TS 29.244 V18.10.0 cl. 8.2.206 requires):
 * octet 6 "MCC digit 2 | MCC digit 1", octet 7 "MNC digit 3 | MCC digit 3", octet 8 "MNC digit 2 | MNC digit 1"
 * (a two-digit MNC leaves digit 3 as F, as the identity form of the IE says: "If a network operator decides to use
 * only two digits in the MNC, bits 5 to 8 of octet 6b shall be coded as "1111"."). */
static void test_77677b1106fb_fcff5261b324_tmgi_octets(void)
{
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();
    ogs_pfcp_message_t *msg;
    ogs_tlv_octet_t *id;
    uint8_t *d;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    /* PLMN 001/01: MCC digits 0 0 1, MNC digits 0 1 and F */
    ogs_plmn_id_build(&mbs_sess->tmgi->plmn_id, 1, 1, 2);
    msg = build_and_parse_establishment(mbs_sess);
    CHECK(msg != NULL);
    if (msg) {
        id = &msg->pfcp_session_establishment_request.mbs_session_n4mb_control_information.mbs_session_identifier;
        d = id->data;
        CHECK(id->len == 7);
        CHECK(d[4] == 0x00 && d[5] == 0xF1 && d[6] == 0x10);
        /* the octets 3 to 5 of the figure are the MBS Service ID, most significant octet first, and then come the three octets of the PLMN */
        {
            unsigned int a = 0, b = 0, c = 0;

            CHECK(sscanf(mbs_sess->tmgi->mbs_service_id, "%2x%2x%2x", &a, &b, &c) == 3);
            CHECK(d[1] == a && d[2] == b && d[3] == c);
        }
    }

    /* PLMN 310/014: MCC digits 3 1 0, MNC digits 0 1 4 */
    ogs_plmn_id_build(&mbs_sess->tmgi->plmn_id, 310, 14, 3);
    msg = build_and_parse_establishment(mbs_sess);
    CHECK(msg != NULL);
    if (msg) {
        id = &msg->pfcp_session_establishment_request.mbs_session_n4mb_control_information.mbs_session_identifier;
        d = id->data;
        CHECK(d[4] == 0x13 && d[5] == 0x40 && d[6] == 0x10);
    }

    /* the PLMN is part of the key of the index of sessions: put it back before the release */
    ogs_plmn_id_build(&mbs_sess->tmgi->plmn_id, 1, 1, 2);
    smf_mbs_sess_release(mbs_sess);
}

/* The MBS Service ID is hexadecimal of either case (TS 29.571 Tmgi.mbsServiceId, pattern '^[A-Fa-f0-9]{6}$'): a TMGI
 * written in lower case is found, as a TMGI, as an MBS session and as a part of a location dependent session. */
static void test_find_by_tmgi_ignores_the_case_of_the_service_id(void)
{
    smf_mbs_sess_t *a;
    ogs_tmgi_t *tmgi = smf_tmgi_allocate(smf_tmgi_gen_expiration_time(60));
    ogs_tmgi_t lower;
    int i;

    CHECK(tmgi != NULL);
    if (!tmgi) return;
    a = create_session(tmgi, true, true, "1", NULL, NULL);
    CHECK(a != NULL);
    if (!a) return;

    lower = *tmgi;
    lower.mbs_service_id = ogs_strdup(tmgi->mbs_service_id);
    for (i = 0; lower.mbs_service_id[i]; i++)
        lower.mbs_service_id[i] = (char)tolower((unsigned char)lower.mbs_service_id[i]);

    CHECK(smf_tmgi_find_by_tmgi(&lower) == tmgi);
    CHECK(smf_mbs_sess_find_by_tmgi(&lower) == a);
    CHECK(smf_mbs_sess_find_by_tmgi_and_area(&lower, true, a->area_session_id) == a);
    ogs_free(lower.mbs_service_id);
}

/* TS 29.518 V18.14.0 table 6.5.6.2.4-1: areaSessionId names the part of a location dependent session; releasedInd
 * true: the context is released in the AMF. */
static void test_notification_routing(void)
{
    smf_mbs_sess_t *a, *b, *plain;
    ogs_tmgi_t *tmgi = smf_tmgi_allocate(smf_tmgi_gen_expiration_time(60));
    ogs_tmgi_t *tmgi2 = smf_tmgi_allocate(smf_tmgi_gen_expiration_time(60));

    CHECK(tmgi != NULL && tmgi2 != NULL);
    if (!tmgi || !tmgi2) return;

    a = create_session(tmgi, true, true, "1", NULL, NULL);
    b = create_session(tmgi, false, true, "2", NULL, NULL);
    plain = create_session(tmgi2, true, false, NULL, NULL, NULL);
    CHECK(a && b && plain);
    if (!a || !b || !plain) return;

    CHECK(smf_mbs_sess_find_by_tmgi_and_area(tmgi, true, a->area_session_id) == a);
    CHECK(smf_mbs_sess_find_by_tmgi_and_area(tmgi, true, b->area_session_id) == b);
    CHECK(smf_mbs_sess_find_by_tmgi_and_area(tmgi, true, 99) == NULL);
    CHECK(smf_mbs_sess_find_by_tmgi_and_area(tmgi, false, 0) != NULL);
    /* a session that is not location dependent is found by its TMGI */
    CHECK(smf_mbs_sess_find_by_tmgi_and_area(tmgi2, false, 0) == plain);
    CHECK(smf_mbs_sess_find_by_tmgi_and_area(tmgi2, true, 5) == plain);

    {
        smf_mbs_amf_t *amf1 = smf_mbs_sess_amf_add(a), *amf2 = smf_mbs_sess_amf_add(a);

        CHECK(amf1 && amf2 && amf1->id != amf2->id);
        amf1->mbs_context_ref = ogs_strdup("17");
        amf2->mbs_context_ref = ogs_strdup("18");
        CHECK(smf_mbs_sess_amf_find(a, amf1->id) == amf1 && smf_mbs_sess_amf_find(a, amf2->id) == amf2);
        CHECK(smf_mbs_sess_amf_find(a, amf2->id + 1) == NULL);
        /* the AMF that reported its context released goes, the other stays */
        smf_mbs_sess_context_released(a, amf1);
        CHECK(ogs_list_count(&a->amf_list) == 1 && smf_mbs_sess_amf_find(a, amf2->id) == amf2);
        smf_mbs_sess_context_released(a, NULL);   /* a notification from an unknown AMF */
        CHECK(ogs_list_count(&a->amf_list) == 1);
    }

    smf_mbs_sess_release(a);
    smf_mbs_sess_release(b);
    smf_mbs_sess_release(plain);
}

/* TS 38.413 V18.8.0 clause 9.3.5.3: "MBS NG-U Failure Indication | O |  | 9.3.2.18 |  | YES | reject", and clause
 * 9.3.2.18: location independent "MBS User Plane Failure Indication | M |  | ENUMERATED (NG-U path failure
 * detected, ...)"; location dependent, an item of "MBS Area Session ID" and that indication. */
static void test_ngu_failure_indication(void)
{
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();
    int pass;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    for (pass = 0; pass < 3; pass++) {
        ogs_pkbuf_t *pkbuf;
        NGAP_MBSSessionSetupOrModRequestTransfer_t message;
        int i, found = 0;

        if (pass == 2) {
            mbs_sess->location_dependent = true;
            mbs_sess->area_session_id = 7;
        }
        /* pass 0: no failure; pass 1: failure, location independent; pass 2: failure, location dependent */
        pkbuf = ngap_build_mbs_session_modification_request_transfer(mbs_sess, pass != 0);
        CHECK(pkbuf != NULL);
        if (!pkbuf) continue;
        memset(&message, 0, sizeof(message));
        CHECK(ogs_asn_decode(&asn_DEF_NGAP_MBSSessionSetupOrModRequestTransfer, &message, sizeof(message), pkbuf) ==
                OGS_OK);
        for (i = 0; i < OGS_ASN_LIST_COUNT(message.protocolIEs); i++) {
            NGAP_MBSSessionSetupOrModRequestTransferIEs_t *ie = OGS_ASN_LIST_GET(message.protocolIEs, i);
            NGAP_MBS_NGUFailureIndication_t *f;

            if (ie->id != NGAP_ProtocolIE_ID_id_MBS_NGUFailureIndication)
                continue;
            found++;
            CHECK(ie->criticality == NGAP_Criticality_reject);
            f = ie->value.choice.MBS_NGUFailureIndication;
            if (pass == 1) {
                CHECK(f->present == NGAP_MBS_NGUFailureIndication_PR_locationindependent);
                CHECK(f->choice.locationindependent == NGAP_MBS_UP_FailureIndication_ng_u_path_failure_detected);
            } else {
                CHECK(f->present == NGAP_MBS_NGUFailureIndication_PR_locationdependent);
                CHECK(f->choice.locationdependent && f->choice.locationdependent->list.count == 1);
                if (f->choice.locationdependent && f->choice.locationdependent->list.count == 1) {
                    CHECK(f->choice.locationdependent->list.array[0]->mBS_AreaSessionID == 7);
                    CHECK(f->choice.locationdependent->list.array[0]->mBS_UP_FailureIndication ==
                            NGAP_MBS_UP_FailureIndication_ng_u_path_failure_detected);
                }
            }
        }
        CHECK(found == (pass != 0 ? 1 : 0));
        ogs_asn_free(&asn_DEF_NGAP_MBSSessionSetupOrModRequestTransfer, &message);
        ogs_pkbuf_free(pkbuf);
    }

    smf_mbs_sess_release(mbs_sess);
}

/* TS 23.527 V18.6.0 clause 8.3.2.3 steps 5 and 6 (NG-RAN restart or new NG-RAN) and clause 8.3.3 step 5 (NG-RAN failure
 * without restart); TS 29.518 V18.14.0 table 6.5.6.2.9-1, NgranFailureEvent. */
static void test_64d18c7eeda2_ngran_failure_events(void)
{
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();
    smf_mbs_dl_tunnel_t *a, *b;
    smf_mbs_tunnel_changes_t changes;
    smf_mbs_ngran_restore_t restore;
    OpenAPI_ngran_failure_event_t event;
    ogs_ip_t addr;
    bool changed;
    char *text_a, *text_b;
    OpenAPI_global_ran_node_id_t *ran_a, *ran_b;
    cJSON *json;
    uint16_t id_a, id_b;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    json = cJSON_Parse(ran_a_text);
    ran_a = OpenAPI_global_ran_node_id_parseFromJSON(json);
    cJSON_Delete(json);
    json = cJSON_Parse(ran_b_text);
    ran_b = OpenAPI_global_ran_node_id_parseFromJSON(json);
    cJSON_Delete(json);
    CHECK(ran_a && ran_b);
    if (!ran_a || !ran_b) return;
    text_a = smf_mbs_ran_id_text(ran_a);
    text_b = smf_mbs_ran_id_text(ran_b);

    memset(&addr, 0, sizeof(addr));
    addr.ipv4 = 1;
    addr.len = OGS_IPV4_LEN;
    addr.addr = htonl(0x0a141e28);
    a = smf_mbs_sess_dl_tunnel_set(mbs_sess, text_a, &addr, 0x11, &changed);
    addr.addr = htonl(0x0a141e29);
    b = smf_mbs_sess_dl_tunnel_set(mbs_sess, text_b, &addr, 0x22, &changed);
    CHECK(a && b);
    id_a = a->unicast_params_id;
    id_b = b->unicast_params_id;
    CHECK(id_a != 0 && id_b != 0 && id_a != id_b);

    memset(&event, 0, sizeof(event));

    /* a restart or start: the DL tunnel goes (the MB-UPF is told), and the NG-RAN gets the session again */
    event.ngran_id = ran_a;
    event.ngran_failure_indication = OpenAPI_ngran_failure_indication_NG_RAN_RESTART_OR_START;
    memset(&changes, 0, sizeof(changes));
    CHECK(smf_mbs_sess_take_ngran_failure_event(mbs_sess, &event, &changes, &restore) == 1);
    CHECK(restore.restore && restore.ran_id && strcmp(restore.ran_id, text_a) == 0);
    CHECK(changes.count == 1 && changes.change[0].has_remove && !changes.change[0].has_add &&
            changes.change[0].remove_id == id_a);
    CHECK(smf_mbs_sess_dl_tunnel_find(mbs_sess, text_a) == NULL && smf_mbs_sess_dl_tunnel_find(mbs_sess, text_b));
    if (restore.ran_id) ogs_free(restore.ran_id);

    /* the same again: no tunnel left, the restoration still goes (multicast transport has none) */
    memset(&changes, 0, sizeof(changes));
    CHECK(smf_mbs_sess_take_ngran_failure_event(mbs_sess, &event, &changes, &restore) == 0);
    CHECK(restore.restore && changes.count == 0);
    if (restore.ran_id) ogs_free(restore.ran_id);

    /* a failure without restart: the DL tunnel goes, nothing is restored */
    event.ngran_id = ran_b;
    event.ngran_failure_indication = OpenAPI_ngran_failure_indication_NG_RAN_FAILURE_WITHOUT_RESTART;
    memset(&changes, 0, sizeof(changes));
    CHECK(smf_mbs_sess_take_ngran_failure_event(mbs_sess, &event, &changes, &restore) == 1);
    CHECK(!restore.restore && restore.ran_id == NULL);
    CHECK(changes.count == 1 && changes.change[0].remove_id == id_b);
    CHECK(smf_mbs_sess_dl_tunnel_find(mbs_sess, text_b) == NULL);

    /* an NG-RAN that is not reachable: nothing */
    smf_mbs_sess_dl_tunnel_set(mbs_sess, text_b, &addr, 0x22, &changed);
    event.ngran_failure_indication = OpenAPI_ngran_failure_indication_NG_RAN_NOT_REACHABLE;
    memset(&changes, 0, sizeof(changes));
    CHECK(smf_mbs_sess_take_ngran_failure_event(mbs_sess, &event, &changes, &restore) == 0);
    CHECK(!restore.restore && !restore.restore_later && changes.count == 0 &&
            smf_mbs_sess_dl_tunnel_find(mbs_sess, text_b));

    /* the release required by the NG-RAN: restored later, the tunnel stays (the release answer takes it away) */
    event.ngran_failure_indication = OpenAPI_ngran_failure_indication_NG_RAN_REQUIRED_RELEASE;
    CHECK(smf_mbs_sess_take_ngran_failure_event(mbs_sess, &event, &changes, &restore) == 0);
    CHECK(!restore.restore && restore.restore_later && restore.ran_id && strcmp(restore.ran_id, text_b) == 0 &&
            changes.count == 0 && smf_mbs_sess_dl_tunnel_find(mbs_sess, text_b));
    {
        smf_mbs_amf_t *amf = smf_mbs_sess_amf_add(mbs_sess);
        smf_mbs_ngran_restoration_t *pending;

        amf->mbs_context_ref = ogs_strdup("4");

        /* no smf.ngranRestoreDelay: no restoration is scheduled */
        smf_self()->has_mbs_ngran_restore_delay = false;
        CHECK(smf_mbs_sess_schedule_ngran_restoration(mbs_sess, amf, restore.ran_id) == 0);
        CHECK(smf_mbs_ngran_restorations_pending() == 0);

        /* with it: scheduled once; the same one again is not scheduled twice, another NG-RAN is */
        smf_self()->has_mbs_ngran_restore_delay = true;
        smf_self()->mbs_ngran_restore_delay = 3600;
        CHECK(smf_mbs_sess_schedule_ngran_restoration(mbs_sess, amf, restore.ran_id) == 1);
        CHECK(smf_mbs_ngran_restorations_pending() == 1);
        CHECK(smf_mbs_sess_schedule_ngran_restoration(mbs_sess, amf, restore.ran_id) == 0);
        CHECK(smf_mbs_sess_schedule_ngran_restoration(mbs_sess, amf, text_a) == 1);
        CHECK(smf_mbs_ngran_restorations_pending() == 2);

        /* the time elapsed after the session was released: nothing is sent, the entry goes */
        pending = smf_mbs_ngran_restoration_first();
        CHECK(pending && pending->mbs_sess_id == mbs_sess->id && pending->amf_id == amf->id);
        if (pending) {
            smf_mbs_sess_t *other = new_broadcast_session();
            smf_mbs_amf_t *other_amf = other ? smf_mbs_sess_amf_add(other) : NULL;

            /* the AMF of the entry is gone from the session */
            smf_mbs_sess_amf_remove(mbs_sess, amf);
            smf_mbs_ngran_restoration_expired(pending);
            CHECK(smf_mbs_ngran_restorations_pending() == 1);
            (void)other_amf;
            if (other)
                smf_mbs_sess_release(other);
        }
        smf_mbs_ngran_restoration_remove_all();
        CHECK(smf_mbs_ngran_restorations_pending() == 0);
        smf_self()->has_mbs_ngran_restore_delay = false;
    }
    if (restore.ran_id) ogs_free(restore.ran_id);

    /* an event without the NG-RAN ID (mandatory in the table) is ignored */
    event.ngran_id = NULL;
    event.ngran_failure_indication = OpenAPI_ngran_failure_indication_NG_RAN_RESTART_OR_START;
    CHECK(smf_mbs_sess_take_ngran_failure_event(mbs_sess, &event, &changes, &restore) == 0);
    CHECK(!restore.restore && changes.count == 0);

    /* the builder reads the parameters and keeps nothing of them (ogs_sbi_xact_add() calls it before it returns, and
     * keeps no pointer): the same parameters, and the NG-RAN ID text on the stack, serve a second request */
    {
        smf_namf_context_update_param_t param;
        const char *ids[1];
        smf_mbs_amf_t *amf = smf_mbs_sess_amf_add(mbs_sess);
        ogs_sbi_request_t *request;
        int pass;

        amf->mbs_context_ref = ogs_strdup("9");
        ids[0] = text_a;
        memset(&param, 0, sizeof(param));
        param.amf = amf;
        param.no_n2_info_change_ind = true;
        param.ran_ids = ids;
        param.num_ran_ids = 1;
        for (pass = 0; pass < 2; pass++) {
            request = smf_namf_build_mbs_broadcast_context_update_request(mbs_sess, &param);
            CHECK(request && request->http.content && strstr(request->http.content, "\"ranIdList\"") &&
                    strstr(request->http.content, "n2MbsInfoChangeInd") == NULL);
            if (request) ogs_sbi_request_free(request);
        }
        CHECK(param.ran_ids == ids && ids[0] == text_a);
    }

    ogs_free(text_a);
    ogs_free(text_b);
    OpenAPI_global_ran_node_id_free(ran_a);
    OpenAPI_global_ran_node_id_free(ran_b);
    smf_mbs_sess_release(mbs_sess);
}

/* TS 29.518 V18.14.0 table 6.5.6.2.8-1, amfId: "This IE shall be present to contain the NF Instance ID of the AMF sending
 * the Context Status Notify Request message if the operation event type indicates an AMF change event."; TS 23.527
 * V18.6.0 cl. 8.3.2.4 step 5: "The MB-SMF acknowledges the notification and will send subsequent signalling message
 * for this Broadcast MBS Session via the AMF2." */
static void test_amf_change_event(void)
{
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();
    smf_mbs_amf_t *amf;
    OpenAPI_operation_event_t *event;
    cJSON *json;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    amf = smf_mbs_sess_amf_add(mbs_sess);
    CHECK(amf != NULL);
    if (!amf) { smf_mbs_sess_release(mbs_sess); return; }
    amf->mbs_context_ref = ogs_strdup("ctx-1");
    amf->nf_instance_id = ogs_strdup("11111111-1111-1111-1111-111111111111");

    json = cJSON_Parse("{\"opEventType\":\"AMF_CHANGE\",\"amfId\":\"22222222-2222-2222-2222-222222222222\"}");
    event = OpenAPI_operation_event_parseFromJSON(json);
    cJSON_Delete(json);
    CHECK(event && event->op_event_type == OpenAPI_op_event_type_AMF_CHANGE);
    if (event) {
        /* the entry is bound to the AMF that took over; the context reference stays */
        CHECK(smf_mbs_sess_take_amf_change_event(amf, event));
        CHECK_STR("22222222-2222-2222-2222-222222222222", amf->nf_instance_id);
        CHECK_STR("ctx-1", amf->mbs_context_ref);

        /* an entry that was not bound to an instance is bound */
        ogs_free(amf->nf_instance_id);
        amf->nf_instance_id = NULL;
        CHECK(smf_mbs_sess_take_amf_change_event(amf, event));
        CHECK_STR("22222222-2222-2222-2222-222222222222", amf->nf_instance_id);

        /* from an AMF that no entry is known for */
        CHECK(!smf_mbs_sess_take_amf_change_event(NULL, event));

        /* without the amfId, or with an empty one, the entry is left as it is */
        ogs_free(event->amf_id);
        event->amf_id = NULL;
        CHECK(!smf_mbs_sess_take_amf_change_event(amf, event));
        CHECK_STR("22222222-2222-2222-2222-222222222222", amf->nf_instance_id);
        event->amf_id = ogs_strdup("");
        CHECK(!smf_mbs_sess_take_amf_change_event(amf, event));
        CHECK_STR("22222222-2222-2222-2222-222222222222", amf->nf_instance_id);
        OpenAPI_operation_event_free(event);
    }

    smf_mbs_sess_release(mbs_sess);
}

/* TS 23.527 V18.6.0 clause 8.5, N3mb path failure: the PFCP Node Report Request of the MB-UPF with a User Plane
 * Path Failure Report (TS 29.244 V18.10.0 clauses 7.4.5.1.2 and 8.2.70) and the PFCP Node Report Response. */
static void test_node_report(void)
{
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();
    smf_mbs_dl_tunnel_t *a, *b;
    ogs_ip_t peer, addr;
    bool changed;
    /* flags: V4 (bit 2); address 10.20.30.40 */
    static const uint8_t v4[] = { 0x02, 10, 20, 30, 40 };
    /* flags: V6 (bit 1) */
    static const uint8_t v6[] = { 0x01, 0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 };
    static const uint8_t none[] = { 0x00 };
    static const uint8_t truncated[] = { 0x02, 10, 20 };
    ogs_pfcp_node_t node, node_unused;
    ogs_pfcp_node_report_request_t req;
    uint8_t type_upfr = 0x01, type_upfr_uprr = 0x03, type_clock = 0x04;
    uint16_t offending = 0;
    ogs_pkbuf_t *pkbuf;
    ogs_pfcp_message_t *msg;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    memset(&node_unused, 0, sizeof(node_unused));
    mbs_sess->pfcp_node = &node;

    CHECK(smf_mbs_decode_remote_gtp_u_peer(v4, sizeof(v4), &peer) && peer.ipv4 && !peer.ipv6 &&
            peer.addr == htonl(0x0a141e28));
    CHECK(smf_mbs_decode_remote_gtp_u_peer(v6, sizeof(v6), &peer) && !peer.ipv4 && peer.ipv6 &&
            peer.addr6[0] == 0x20 && peer.addr6[15] == 1);
    CHECK(!smf_mbs_decode_remote_gtp_u_peer(none, sizeof(none), &peer));
    CHECK(!smf_mbs_decode_remote_gtp_u_peer(truncated, sizeof(truncated), &peer));
    CHECK(!smf_mbs_decode_remote_gtp_u_peer(NULL, 0, &peer));

    CHECK(!smf_mbs_node_has_sessions(&node_unused) && smf_mbs_node_has_sessions(&node));
    /* the NG-RAN is found by the address of its DL tunnel */
    memset(&addr, 0, sizeof(addr));
    addr.ipv4 = 1;
    addr.len = OGS_IPV4_LEN;
    addr.addr = htonl(0x0a141e28);
    a = smf_mbs_sess_dl_tunnel_set(mbs_sess, "ran-a", &addr, 0x11, &changed);
    addr.addr = htonl(0x0a141e29);
    b = smf_mbs_sess_dl_tunnel_set(mbs_sess, "ran-b", &addr, 0x22, &changed);
    CHECK(a && b);
    smf_mbs_decode_remote_gtp_u_peer(v4, sizeof(v4), &peer);
    CHECK(smf_mbs_sess_dl_tunnel_find_by_peer(mbs_sess, &peer) == a);
    peer.addr = htonl(0x0a141e29);
    CHECK(smf_mbs_sess_dl_tunnel_find_by_peer(mbs_sess, &peer) == b);
    peer.addr = htonl(0x0a141e2a);
    CHECK(smf_mbs_sess_dl_tunnel_find_by_peer(mbs_sess, &peer) == NULL);
    smf_mbs_decode_remote_gtp_u_peer(v6, sizeof(v6), &peer);
    CHECK(smf_mbs_sess_dl_tunnel_find_by_peer(mbs_sess, &peer) == NULL);

    /* the handler: cause 1 for a report it can read, 66 and 69 with the offending IE for one it cannot */
    memset(&node, 0, sizeof(node));
    memset(&req, 0, sizeof(req));
    CHECK(smf_n4mb_handle_node_report_request(&node, &req, &offending) == OGS_PFCP_CAUSE_MANDATORY_IE_MISSING &&
            offending == OGS_PFCP_NODE_REPORT_TYPE_TYPE);
    req.node_report_type.presence = 1;
    req.node_report_type.data = &type_clock;
    req.node_report_type.len = 1;
    CHECK(smf_n4mb_handle_node_report_request(&node, &req, &offending) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED &&
            offending == 0);
    req.node_report_type.data = &type_upfr;
    CHECK(smf_n4mb_handle_node_report_request(&node, &req, &offending) == OGS_PFCP_CAUSE_MANDATORY_IE_MISSING &&
            offending == OGS_PFCP_USER_PLANE_PATH_FAILURE_REPORT_TYPE);
    req.user_plane_path_failure_report.presence = 1;
    CHECK(smf_n4mb_handle_node_report_request(&node, &req, &offending) == OGS_PFCP_CAUSE_MANDATORY_IE_MISSING &&
            offending == OGS_PFCP_REMOTE_GTP_U_PEER_TYPE);
    req.user_plane_path_failure_report.remote_gtp_u_peer.presence = 1;
    req.user_plane_path_failure_report.remote_gtp_u_peer.data = (void *)truncated;
    req.user_plane_path_failure_report.remote_gtp_u_peer.len = sizeof(truncated);
    CHECK(smf_n4mb_handle_node_report_request(&node, &req, &offending) == OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT &&
            offending == OGS_PFCP_REMOTE_GTP_U_PEER_TYPE);
    /* a peer none of the sessions of the node has a tunnel to: accepted, nothing sent */
    req.user_plane_path_failure_report.remote_gtp_u_peer.data = (void *)v6;
    req.user_plane_path_failure_report.remote_gtp_u_peer.len = sizeof(v6);
    req.node_report_type.data = &type_upfr_uprr;
    CHECK(smf_n4mb_handle_node_report_request(&node, &req, &offending) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);

    /* the response: Node ID, Cause and, with a rejection, the Offending IE */
    pkbuf = smf_n4mb_build_node_report_response(OGS_PFCP_CAUSE_MANDATORY_IE_MISSING, OGS_PFCP_NODE_REPORT_TYPE_TYPE);
    CHECK(pkbuf != NULL);
    if (pkbuf) {
        ogs_pfcp_header_t h;

        memset(&h, 0, sizeof(h));
        h.version = 1;
        h.type = OGS_PFCP_NODE_REPORT_RESPONSE_TYPE;
        h.length = htobe16(pkbuf->len + OGS_PFCP_HEADER_LEN - 4 - 8);
        ogs_pkbuf_push(pkbuf, OGS_PFCP_HEADER_LEN - 8);
        memcpy(pkbuf->data, &h, OGS_PFCP_HEADER_LEN - 8);
        msg = ogs_pfcp_parse_msg(pkbuf);
        CHECK(msg != NULL);
        if (msg) {
            CHECK(msg->pfcp_node_report_response.node_id.presence);
            CHECK(msg->pfcp_node_report_response.cause.presence &&
                    msg->pfcp_node_report_response.cause.u8 == OGS_PFCP_CAUSE_MANDATORY_IE_MISSING);
            CHECK(msg->pfcp_node_report_response.offending_ie.presence &&
                    msg->pfcp_node_report_response.offending_ie.u16 == OGS_PFCP_NODE_REPORT_TYPE_TYPE);
            ogs_pfcp_message_free(msg);
        }
        ogs_pkbuf_free(pkbuf);
    }

    mbs_sess->pfcp_node = NULL;
    smf_mbs_sess_release(mbs_sess);
}

/* TS 23.527 V18.6.0 clause 8.2.2, restoration after an MB-UPF restart: the establishment request carries the MBS
 * RESTI flag, not PLLSSM, the Multicast Transport Information (LL SSM and C-TEID of before), and for unicast the
 * ingress tunnel address without CHOOSE and the MBSU FAR with the DL tunnels. */
static ogs_sbi_request_t *build_context_request(void *context, void *data)
{
    ogs_sbi_message_t message;

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.h.service.name = (char *)OGS_SBI_SERVICE_NAME_NAMF_MBS_BC;
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_MBS_CONTEXTS;
    return ogs_sbi_build_request(&message);
}

/* The SBI transactions of an MBS session go with it: none is left pointing at the freed session. */
static void test_sbi_transactions_go_with_the_session(void)
{
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();
    ogs_sbi_xact_t *xact;
    ogs_pool_id_t xact_id;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    xact = ogs_sbi_xact_add(mbs_sess->id, &mbs_sess->sbi, OpenAPI_service_name_namf_mbs_bc, NULL,
            build_context_request, mbs_sess, NULL);
    CHECK(xact != NULL);
    if (!xact) return;
    xact_id = xact->id;
    CHECK(ogs_sbi_xact_find_by_id(xact_id) == xact);

    smf_mbs_sess_release(mbs_sess);
    CHECK(ogs_sbi_xact_find_by_id(xact_id) == NULL);
}

/* A Create whose N4mb Session Establishment Request gets no answer is answered with an error and its session is
 * released with its TMGI, as on a rejection; the establishment of a restoration is left to the restoration. */
static void test_establishment_without_answer(void)
{
    int sessions_before = ogs_list_count(&smf_self()->smf_mbs_sess_list);
    int tmgis_before = smf_tmgi_count();
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();
    ogs_pool_id_t id;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    id = mbs_sess->id;
    CHECK(smf_tmgi_count() == tmgis_before + 1);

    mbs_sess->restoring = true;
    CHECK(!smf_n4mb_handle_session_establishment_failure(mbs_sess, NULL));
    CHECK(smf_mbs_sess_find_by_id(id) == mbs_sess);
    mbs_sess->restoring = false;

    CHECK(smf_n4mb_handle_session_establishment_failure(mbs_sess, NULL));
    CHECK(smf_mbs_sess_find_by_id(id) == NULL);
    CHECK(smf_tmgi_count() == tmgis_before);
    CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == sessions_before);
}

static void test_0a0ada690b43_d871f37873ef_a2174bed8417_72bf4fc6ae6e_906914f55cfc_4d9957743738_restoration_request(void)
{
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();
    ogs_pfcp_message_t *msg;
    ogs_pfcp_far_t *far;
    ogs_pfcp_mbsn4mbreq_flags_t flags;
    ogs_pfcp_multicast_transport_information_t mti;
    smf_mbs_dl_tunnel_t *tunnel;
    ogs_ip_t addr;
    bool changed;
    int i;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    /* a session as the MB-UPF made it: LL SSM 232.1.2.3 from 10.0.0.1 and C-TEID 0x01020304 */
    mbs_sess->ll_ssm.dest_ip_addr.ipv4 = 1;
    mbs_sess->ll_ssm.dest_ip_addr.len = OGS_IPV4_LEN;
    mbs_sess->ll_ssm.dest_ip_addr.addr = htonl(0xe8010203);
    mbs_sess->ll_ssm.src_ip_addr.ipv4 = 1;
    mbs_sess->ll_ssm.src_ip_addr.len = OGS_IPV4_LEN;
    mbs_sess->ll_ssm.src_ip_addr.addr = htonl(0x0a000001);
    mbs_sess->c_teid = 0x01020304;

    /* not a restoration: PLLSSM, no RESTI, no Multicast Transport Information */
    msg = build_and_parse_establishment(mbs_sess);
    CHECK(msg != NULL);
    if (msg) {
        flags.value = ((uint8_t *)msg->pfcp_session_establishment_request.mbs_session_n4mb_control_information
                .mbsn4mbreq_flags.data)[0];
        CHECK(flags.provide_lower_layer_ssm && !flags.restoration_indication);
        CHECK(!msg->pfcp_session_establishment_request.mbs_session_n4mb_control_information
                .multicast_transport_information_for_n3mb_and_or_n19mb.presence);
    }

    mbs_sess->restoring = true;
    msg = build_and_parse_establishment(mbs_sess);
    CHECK(msg != NULL);
    if (msg) {
        ogs_tlv_octet_t *octet = &msg->pfcp_session_establishment_request.mbs_session_n4mb_control_information
                .multicast_transport_information_for_n3mb_and_or_n19mb;

        flags.value = ((uint8_t *)msg->pfcp_session_establishment_request.mbs_session_n4mb_control_information
                .mbsn4mbreq_flags.data)[0];
        CHECK(flags.restoration_indication && !flags.provide_lower_layer_ssm);
        CHECK(octet->presence);
        if (octet->presence) {
            ogs_pfcp_parse_multicast_transport_information(&mti, octet);
            CHECK(mti.ip_multicast_distribution_address.address_type == 0 &&
                    mti.ip_multicast_distribution_address.ipv4_addr == htonl(0xe8010203));
            CHECK(mti.ip_source_address.address_type == 0 && mti.ip_source_address.ipv4_addr == htonl(0x0a000001));
            CHECK(be32toh(mti.c_teid) == 0x01020304);
        }
        /* no DL tunnel: no Add MBS Unicast Parameters */
        CHECK(!msg->pfcp_session_establishment_request.create_far[0].add_mbs_unicast_parameters[0].presence);
    }

    /* unicast N3mb: the FARs have MBSU and the Create FAR gives the DL tunnels */
    memset(&addr, 0, sizeof(addr));
    addr.ipv4 = 1;
    addr.len = OGS_IPV4_LEN;
    addr.addr = htonl(0x0a141e28);
    tunnel = smf_mbs_sess_dl_tunnel_set(mbs_sess, "ran-a", &addr, 0xabcd0001, &changed);
    CHECK(tunnel != NULL);
    if (tunnel) tunnel->unicast_params_id = 5;
    ogs_list_for_each(&mbs_sess->pfcp.far_list, far)
        far->apply_action |= OGS_PFCP_APPLY_ACTION_MBSU;
    msg = build_and_parse_establishment(mbs_sess);
    CHECK(msg != NULL);
    if (msg) {
        ogs_pfcp_tlv_add_mbs_unicast_parameters_t *add =
                &msg->pfcp_session_establishment_request.create_far[0].add_mbs_unicast_parameters[0];

        CHECK(add->presence && add->mbs_unicast_parameters_id.presence &&
                ((uint8_t *)add->mbs_unicast_parameters_id.data)[0] == 0 &&
                ((uint8_t *)add->mbs_unicast_parameters_id.data)[1] == 5);
        CHECK(add->destination_interface.presence && add->outer_header_creation.presence &&
                add->outer_header_creation.len == 2 + 4 + OGS_IPV4_LEN);
        CHECK(!msg->pfcp_session_establishment_request.create_far[0].add_mbs_unicast_parameters[1].presence);
    }

    /* a second NG-RAN node that gave the same tunnel (a shared NG-U termination) holds it under the same ID: the Create
     * FAR gives it once; a node with another tunnel adds the second one */
    tunnel = smf_mbs_sess_dl_tunnel_set(mbs_sess, "ran-b", &addr, 0xabcd0001, &changed);
    CHECK(tunnel != NULL);
    if (tunnel) tunnel->unicast_params_id = 5;
    msg = build_and_parse_establishment(mbs_sess);
    CHECK(msg != NULL);
    if (msg)
        CHECK(msg->pfcp_session_establishment_request.create_far[0].add_mbs_unicast_parameters[0].presence &&
                !msg->pfcp_session_establishment_request.create_far[0].add_mbs_unicast_parameters[1].presence);
    addr.addr = htonl(0x0a141e29);
    tunnel = smf_mbs_sess_dl_tunnel_set(mbs_sess, "ran-c", &addr, 0xabcd0003, &changed);
    CHECK(tunnel != NULL);
    if (tunnel) tunnel->unicast_params_id = 6;
    msg = build_and_parse_establishment(mbs_sess);
    CHECK(msg != NULL);
    if (msg) {
        ogs_pfcp_tlv_add_mbs_unicast_parameters_t *add =
                msg->pfcp_session_establishment_request.create_far[0].add_mbs_unicast_parameters;

        CHECK(add[1].presence && ((uint8_t *)add[1].mbs_unicast_parameters_id.data)[1] == 6 && !add[2].presence);
    }

    /* not a restoration: no Add MBS Unicast Parameters in the Create FAR */
    mbs_sess->restoring = false;
    msg = build_and_parse_establishment(mbs_sess);
    CHECK(msg != NULL);
    if (msg)
        CHECK(!msg->pfcp_session_establishment_request.create_far[0].add_mbs_unicast_parameters[0].presence);

    /* the answer: accepted keeps the session; refused (cause 86 or any other) releases it */
    mbs_sess->restoring = true;
    CHECK(smf_mbs_sess_restoration_response(mbs_sess, OGS_PFCP_CAUSE_REQUEST_ACCEPTED) && !mbs_sess->restoring);
    i = ogs_list_count(&smf_self()->smf_mbs_sess_list);
    mbs_sess->restoring = true;
    CHECK(!smf_mbs_sess_restoration_response(mbs_sess, OGS_PFCP_CAUSE_RESTORATION_FAILURE_RESOURCE_NOT_AVAILABLE));
    CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == i - 1);
}

/* TS 23.527 V18.6.0 clause 8.2.2: while the restoration of the PFCP session is pending, the MB-UPF has no session to
 * modify: the N3mb DL tunnel changes wait (and the modification sender refuses, for it has no UP SEID). */
static void test_changes_during_restoration(void)
{
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();
    smf_mbs_tunnel_changes_t changes;
    smf_n4mb_modification_t mod;
    int i;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    memset(&changes, 0, sizeof(changes));
    changes.count = 1;
    changes.change[0].has_add = true;
    changes.change[0].add_teid = 0x77;
    changes.change[0].add_id = 3;

    mbs_sess->restoring = true;
    mbs_sess->upf_n4mb_seid = 0;
    CHECK(smf_mbs_sess_send_tunnel_changes(mbs_sess, &changes) == 0);
    CHECK(mbs_sess->deferred_tunnel_changes.count == 1 && mbs_sess->deferred_tunnel_changes.change[0].add_id == 3);
    changes.change[0].add_id = 4;
    CHECK(smf_mbs_sess_send_tunnel_changes(mbs_sess, &changes) == 0);
    CHECK(mbs_sess->deferred_tunnel_changes.count == 2 && mbs_sess->deferred_tunnel_changes.change[1].add_id == 4);

    /* the bound is the size of the list of a change set; what does not fit is reported as not sent */
    for (i = 0; i < SMF_MBS_MAX_TUNNEL_CHANGES; i++)
        smf_mbs_sess_send_tunnel_changes(mbs_sess, &changes);
    CHECK(mbs_sess->deferred_tunnel_changes.count == SMF_MBS_MAX_TUNNEL_CHANGES);
    CHECK(smf_mbs_sess_send_tunnel_changes(mbs_sess, &changes) == 1);

    /* a modification cannot be sent without the UP SEID */
    memset(&mod, 0, sizeof(mod));
    mod.tunnel = &changes.change[0];
    CHECK(smf_5gc_pfcp_n4mb_send_session_modification_request(mbs_sess, &mod) == OGS_ERROR);

    mbs_sess->restoring = false;
    smf_mbs_sess_release(mbs_sess);
}

/* TS 23.527 V18.6.0 clause 8.2.3, MB-UPF failure without restart: the alternative MB-UPF is asked for new addresses
 * (PLLSSM, a CHOOSE ingress tunnel, no RESTI, no Multicast Transport Information) and is given the DL tunnels. */
static void test_relocation(void)
{
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();
    ogs_pfcp_message_t *msg;
    ogs_pfcp_far_t *far;
    ogs_pfcp_mbsn4mbreq_flags_t flags;
    ogs_pfcp_node_t failed, other;
    smf_mbs_dl_tunnel_t *tunnel;
    ogs_ip_t addr;
    bool changed;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    /* a session with an ingress tunnel of the failed MB-UPF, an LL SSM and a DL tunnel */
    mbs_sess->ingress_tun_addr_req = true;
    ogs_addaddrinfo(&mbs_sess->ingress_tun_addr, AF_INET, "10.9.9.9", 4000, 0);
    mbs_sess->ll_ssm.dest_ip_addr.ipv4 = 1;
    mbs_sess->ll_ssm.dest_ip_addr.addr = htonl(0xe8010203);
    mbs_sess->c_teid = 0x01020304;
    memset(&addr, 0, sizeof(addr));
    addr.ipv4 = 1;
    addr.len = OGS_IPV4_LEN;
    addr.addr = htonl(0x0a141e28);
    tunnel = smf_mbs_sess_dl_tunnel_set(mbs_sess, "ran-a", &addr, 0xabcd0001, &changed);
    if (tunnel) tunnel->unicast_params_id = 5;
    ogs_list_for_each(&mbs_sess->pfcp.far_list, far)
        far->apply_action |= OGS_PFCP_APPLY_ACTION_MBSU;

    mbs_sess->relocating = true;
    msg = build_and_parse_establishment(mbs_sess);
    CHECK(msg != NULL);
    if (msg) {
        ogs_tlv_octet_t *lit = &msg->pfcp_session_establishment_request.create_traffic_endpoint.local_ingress_tunnel;

        flags.value = ((uint8_t *)msg->pfcp_session_establishment_request.mbs_session_n4mb_control_information
                .mbsn4mbreq_flags.data)[0];
        CHECK(flags.provide_lower_layer_ssm && !flags.restoration_indication);
        CHECK(!msg->pfcp_session_establishment_request.mbs_session_n4mb_control_information
                .multicast_transport_information_for_n3mb_and_or_n19mb.presence);
        /* CHOOSE (bit 3 of octet 5 of the Local Ingress Tunnel IE): no address is asked for */
        CHECK(lit->presence && lit->len >= 1 && (((uint8_t *)lit->data)[0] & 0x04));
        CHECK(msg->pfcp_session_establishment_request.create_far[0].add_mbs_unicast_parameters[0].presence);
    }

    /* the failed MB-UPF has no alternative: the session stays */
    memset(&failed, 0, sizeof(failed));
    memset(&other, 0, sizeof(other));
    mbs_sess->relocating = false;
    mbs_sess->pfcp_node = &failed;
    CHECK(smf_mbs_alternative_upf(&failed) == NULL);
    CHECK(smf_mbs_node_failed(&failed) == 0 && mbs_sess->pfcp_node == &failed && !mbs_sess->relocating);

    /* changes that come while the session is on its way to the alternative wait */
    mbs_sess->relocating = true;
    {
        smf_mbs_tunnel_changes_t changes;

        memset(&changes, 0, sizeof(changes));
        changes.count = 1;
        changes.change[0].has_add = true;
        CHECK(smf_mbs_sess_send_tunnel_changes(mbs_sess, &changes) == 0 &&
                mbs_sess->deferred_tunnel_changes.count == 1);
    }
    mbs_sess->relocating = false;
    mbs_sess->pfcp_node = NULL;
    smf_mbs_sess_release(mbs_sess);
}

/* TS 29.244 V18.10.0 clause 8.2.207: a Multicast Transport Information whose octets are malformed is refused */
static void test_multicast_transport_information_answer(void)
{
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();
    ogs_pfcp_multicast_transport_information_t mti;
    ogs_tlv_octet_t octet;
    uint8_t buf[64];
    static const uint8_t truncated[] = { 0x00, 0x01, 0x02, 0x03, 0x04, 0x04, 0xe8, 0x01 };

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    memset(&mti, 0, sizeof(mti));
    mti.c_teid = htobe32(0x0a0b0c0d);
    mti.ip_multicast_distribution_address.address_type = 0;
    mti.ip_multicast_distribution_address.address_length = OGS_IPV4_LEN;
    mti.ip_multicast_distribution_address.ipv4_addr = htonl(0xe8010203);
    mti.ip_source_address.address_type = 0;
    mti.ip_source_address.address_length = OGS_IPV4_LEN;
    mti.ip_source_address.ipv4_addr = htonl(0x0a000001);
    memset(&octet, 0, sizeof(octet));
    ogs_pfcp_build_multicast_transport_information(&octet, &mti, buf, sizeof(buf));
    CHECK(smf_n4mb_take_multicast_transport_information(mbs_sess, &octet));
    CHECK(mbs_sess->ll_ssm.dest_ip_addr.ipv4 && mbs_sess->ll_ssm.dest_ip_addr.addr == htonl(0xe8010203) &&
            mbs_sess->ll_ssm.src_ip_addr.addr == htonl(0x0a000001) && mbs_sess->c_teid == 0x0a0b0c0d);

    /* an address of another type (clause 8.2.207: "Other combinations of values are not valid"): refused */
    {
        static const uint8_t bad_type[] = { 0x00, 0x01, 0x02, 0x03, 0x04, 0x84, 0xe8, 0x01, 0x02, 0x03,
            0x04, 0x0a, 0x00, 0x00, 0x01 };

        memset(&octet, 0, sizeof(octet));
        octet.presence = 1;
        octet.data = (void *)bad_type;
        octet.len = sizeof(bad_type);
        CHECK(!smf_n4mb_take_multicast_transport_information(mbs_sess, &octet));
        CHECK(mbs_sess->c_teid == 0x0a0b0c0d);
    }

    /* a truncated IE: refused, and the session keeps what it had */
    memset(&octet, 0, sizeof(octet));
    octet.presence = 1;
    octet.data = (void *)truncated;
    octet.len = sizeof(truncated);
    CHECK(!smf_n4mb_take_multicast_transport_information(mbs_sess, &octet));
    CHECK(mbs_sess->c_teid == 0x0a0b0c0d && mbs_sess->ll_ssm.dest_ip_addr.addr == htonl(0xe8010203));

    smf_mbs_sess_release(mbs_sess);
}

static int path_failure_updates;
static char path_failure_rans[8][128];
static bool path_failure_flag[8];

static int count_context_update(smf_mbs_sess_t *mbs_sess, smf_namf_context_update_param_t *param)
{
    if (path_failure_updates < 8) {
        snprintf(path_failure_rans[path_failure_updates], sizeof(path_failure_rans[0]), "%s", param->ran_ids[0]);
        path_failure_flag[path_failure_updates] = param->n3mb_path_failure;
    }
    path_failure_updates++;
    return OGS_OK;
}

/* TS 29.244 V18.10.0 table 7.4.5.1.2-1: "More than one IE with this type may be included to represent multiple remote
 * GTP-U peers towards which a user plane path failure has been detected." The layout is the one the MB-UPF sends
 * (src/upf/path-management.c): the IEs in remote_gtp_u_peers[], each flags octet 0x02 (V4) and the address. */
static void test_node_report_several_peers(void)
{
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();
    smf_mbs_amf_t *amf;
    ogs_pfcp_node_t node;
    ogs_pfcp_node_report_request_t req;
    ogs_ip_t addr;
    bool changed;
    static const char *ran_names[3] = { "ran-1", "ran-2", "ran-3" };
    static uint8_t peers[4][1 + OGS_IPV4_LEN] = {
        { 0x02, 10, 20, 30, 41 }, { 0x02, 10, 20, 30, 99 }, { 0x02, 10, 20, 30, 43 }, { 0x02, 10, 20, 30, 42 } };
    uint8_t type_upfr = 0x01;
    uint16_t offending = 0;
    int i;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    memset(&node, 0, sizeof(node));
    mbs_sess->pfcp_node = &node;
    amf = smf_mbs_sess_amf_add(mbs_sess);
    amf->mbs_context_ref = ogs_strdup("2");
    memset(&addr, 0, sizeof(addr));
    addr.ipv4 = 1;
    addr.len = OGS_IPV4_LEN;
    for (i = 0; i < 3; i++) {
        smf_mbs_dl_tunnel_t *tunnel;

        addr.addr = htonl(0x0a141e29 + i);          /* 10.20.30.41, .42, .43 */
        tunnel = smf_mbs_sess_dl_tunnel_set(mbs_sess, ran_names[i], &addr, 0x100 + i, &changed);
        if (tunnel) tunnel->amf_id = amf->id;
    }

    memset(&req, 0, sizeof(req));
    req.node_report_type.presence = 1;
    req.node_report_type.data = &type_upfr;
    req.node_report_type.len = 1;
    req.user_plane_path_failure_report.presence = 1;
    /* .41, .99 (no tunnel), .43 */
    for (i = 0; i < 3; i++) {
        req.user_plane_path_failure_report.remote_gtp_u_peers[i].presence = 1;
        req.user_plane_path_failure_report.remote_gtp_u_peers[i].data = peers[i];
        req.user_plane_path_failure_report.remote_gtp_u_peers[i].len = sizeof(peers[i]);
    }

    smf_mbs_set_context_update_sender(count_context_update);
    path_failure_updates = 0;
    CHECK(smf_n4mb_handle_node_report_request(&node, &req, &offending) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    /* the peers with a tunnel, one ContextUpdate each, in the order of the report, with the failure indication */
    CHECK(path_failure_updates == 2);
    CHECK(strstr(path_failure_rans[0], "ran-1") && strstr(path_failure_rans[1], "ran-3"));
    CHECK(path_failure_flag[0] && path_failure_flag[1]);

    /* three peers that all have a tunnel */
    memcpy(peers[1], peers[3], sizeof(peers[1]));       /* .42 in the middle */
    path_failure_updates = 0;
    CHECK(smf_n4mb_handle_node_report_request(&node, &req, &offending) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    CHECK(path_failure_updates == 3);
    CHECK(strstr(path_failure_rans[0], "ran-1") && strstr(path_failure_rans[1], "ran-2") &&
            strstr(path_failure_rans[2], "ran-3"));

    /* one that cannot be read refuses the report and nothing is done */
    peers[1][0] = 0x00;
    path_failure_updates = 0;
    CHECK(smf_n4mb_handle_node_report_request(&node, &req, &offending) == OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT &&
            offending == OGS_PFCP_REMOTE_GTP_U_PEER_TYPE);
    CHECK(path_failure_updates == 0);

    smf_mbs_set_context_update_sender(NULL);
    mbs_sess->pfcp_node = NULL;
    smf_mbs_sess_release(mbs_sess);
}

static int context_creates;
static bool amf_registered;

static bool fake_amf_available(void)
{
    return amf_registered;
}

static int count_context_create(smf_mbs_sess_t *mbs_sess)
{
    context_creates++;
    return OGS_OK;
}

/* The first broadcast context of a session is asked for again when its Create gets no answer, as after the loss of an
 * AMF; before, the session stayed without a context. */
static void test_first_context_create_is_asked_again(void)
{
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();
    smf_mbs_amf_t *amf;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    smf_mbs_set_context_create_sender(count_context_create);
    smf_mbs_set_amf_available_check(fake_amf_available);
    amf_registered = true;
    context_creates = 0;

    CHECK(smf_mbs_create_first_context(mbs_sess) == OGS_OK);
    CHECK(context_creates == 1);
    CHECK(mbs_sess->broadcast_context_pending);

    /* the Create (its AMF entry, as the real sender adds it) gets no answer: it is asked again */
    amf = smf_mbs_sess_amf_add(mbs_sess);
    smf_mbs_namf_request_timed_out(mbs_sess, amf);
    CHECK(context_creates == 2);

    smf_mbs_set_context_create_sender(NULL);
    smf_mbs_set_amf_available_check(NULL);
    smf_mbs_sess_release(mbs_sess);
}

/* TS 23.527 V18.6.0 cl. 8.3.2.4: the AMF that holds the broadcast context failed; the MB-SMF "detects that the AMF1 has
 * failed ... via notifications from the NRF for the NF Status Change", and the context is created again in an AMF */
static void test_amf_context_lost(void)
{
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();
    smf_mbs_amf_t *amf, *other;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    smf_mbs_set_context_create_sender(count_context_create);
    smf_mbs_set_amf_available_check(fake_amf_available);
    amf_registered = true;

    /* a 404 from an AMF that is not known to be the one holding the context says nothing: the entry is kept */
    amf = smf_mbs_sess_amf_add(mbs_sess);
    amf->mbs_context_ref = ogs_strdup("7");
    context_creates = 0;
    CHECK(smf_mbs_amf_context_lost(mbs_sess, amf) == OGS_OK);
    CHECK(context_creates == 0);
    CHECK(ogs_list_count(&mbs_sess->amf_list) == 1);
    CHECK(!mbs_sess->broadcast_context_pending);

    /* a 404 from the AMF instance the context is bound to: the entry is dropped and the context created again */
    amf->nf_instance_id = ogs_strdup("instance-a");
    CHECK(smf_mbs_amf_context_lost(mbs_sess, amf) == OGS_OK);
    CHECK(context_creates == 1);
    CHECK(ogs_list_empty(&mbs_sess->amf_list));
    CHECK(mbs_sess->broadcast_context_pending);

    /* the instance leaves the NRF: only the contexts bound to it are dropped; a session that still has an entry waits
     * for no Create */
    mbs_sess->broadcast_context_pending = false;
    amf = smf_mbs_sess_amf_add(mbs_sess);
    amf->mbs_context_ref = ogs_strdup("8");
    amf->nf_instance_id = ogs_strdup("instance-a");
    other = smf_mbs_sess_amf_add(mbs_sess);
    other->mbs_context_ref = ogs_strdup("9");
    other->nf_instance_id = ogs_strdup("instance-b");
    context_creates = 0;
    CHECK(smf_mbs_amf_instance_lost("instance-a") == 1);
    CHECK(ogs_list_count(&mbs_sess->amf_list) == 1);
    CHECK(context_creates == 0);
    CHECK(smf_mbs_amf_instance_lost("instance-unknown") == 0);

    /* the last instance leaves and no other AMF is registered: nothing is sent, as a Create would only fail; the session
     * waits, and its Create is sent when an AMF registers */
    amf_registered = false;
    context_creates = 0;
    CHECK(smf_mbs_amf_instance_lost("instance-b") == 1);
    CHECK(context_creates == 0);
    CHECK(ogs_list_empty(&mbs_sess->amf_list) && mbs_sess->broadcast_context_pending);
    CHECK(smf_mbs_create_pending_contexts() >= 1);
    CHECK(context_creates == 1);

    /* a Create waiting for its answer is not repeated */
    amf = smf_mbs_sess_amf_add(mbs_sess);
    CHECK(smf_mbs_create_pending_contexts() == 0);
    CHECK(context_creates == 1);

    /* a Create that nothing answered: its entry is dropped, and a session that waits for its context asks again */
    smf_mbs_sess_amf_remove(mbs_sess, amf);     /* the entry of the Create above that waits for its answer */
    amf = smf_mbs_sess_amf_add(mbs_sess);
    mbs_sess->broadcast_context_pending = true;
    amf_registered = true;
    context_creates = 0;
    smf_mbs_namf_request_timed_out(mbs_sess, amf);
    CHECK(context_creates == 1);
    CHECK(ogs_list_count(&mbs_sess->amf_list) == 0);
    /* a timed out request about an existing context keeps its entry */
    amf = smf_mbs_sess_amf_add(mbs_sess);
    amf->mbs_context_ref = ogs_strdup("11");
    mbs_sess->broadcast_context_pending = false;
    context_creates = 0;
    smf_mbs_namf_request_timed_out(mbs_sess, amf);
    CHECK(context_creates == 0 && ogs_list_count(&mbs_sess->amf_list) == 1);
    smf_mbs_sess_amf_remove(mbs_sess, amf);

    /* another AMF is registered when the instance leaves: the Create goes to it at once */
    amf = smf_mbs_sess_amf_add(mbs_sess);
    amf->mbs_context_ref = ogs_strdup("10");
    amf->nf_instance_id = ogs_strdup("instance-c");
    mbs_sess->broadcast_context_pending = false;
    amf_registered = true;
    context_creates = 0;
    CHECK(smf_mbs_amf_instance_lost("instance-c") == 1);
    CHECK(context_creates == 1);

    /* with smf.mbsContextRetryDelay configured, a failed or timed out Create makes the session ask again after that time
     * and not at once */
    smf_self()->has_mbs_context_retry_delay = true;
    smf_self()->mbs_context_retry_delay = 1;
    mbs_sess->broadcast_context_pending = true;
    amf = smf_mbs_sess_amf_add(mbs_sess);       /* the entry of the Create that nothing answered */
    context_creates = 0;
    smf_mbs_namf_request_timed_out(mbs_sess, amf);
    CHECK(context_creates == 0);
    CHECK(smf_mbs_context_retry_scheduled());
    smf_mbs_context_retry_expired();            /* the time is over */
    CHECK(context_creates == 1);
    amf = ogs_list_first(&mbs_sess->amf_list);
    if (amf) {
        smf_mbs_sess_amf_remove(mbs_sess, amf); /* the Create of the retry is refused (500) */
        smf_mbs_context_create_failed(mbs_sess);
        CHECK(smf_mbs_context_retry_scheduled());
    }
    /* a session that does not wait for its context does not ask again */
    mbs_sess->broadcast_context_pending = false;
    smf_self()->has_mbs_context_retry_delay = false;

    smf_mbs_set_amf_available_check(NULL);
    smf_mbs_set_context_create_sender(NULL);
    smf_mbs_sess_release(mbs_sess);
}

/* The JSON part of a request built by the builder: the content up to the part that follows it (the caller frees it) */
static cJSON *request_json(const ogs_sbi_request_t *request)
{
    const char *brace = request->http.content ? strchr(request->http.content, '{') : NULL;
    const char *end = brace ? strstr(brace, "\r\n--") : NULL;
    char *text = (brace && end) ? ogs_strndup(brace, end - brace) : NULL;
    cJSON *json = text ? cJSON_Parse(text) : NULL;

    if (text) ogs_free(text);
    return json;
}

/* TS 29.518 V18.14.0 table 6.5.6.2.5-1, noNgapSignallingInd: "This IE may be present during the restoration procedure to
 * select an alternative AMF for a Broadcast MBS Session at AMF failure as specified in clause 8.3.2.4 of TS 23.527 [33]).
 * When present, this IE shall be set as following: true: the AMF may consider to not trigger a NGAP signaling message to
 * any NG-RAN." The request that hands the context to an alternative AMF carries it; no other ContextUpdate does. */
static void test_no_ngap_signalling_ind_in_request(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(serv_info_2_text, area_1_text);
    smf_mbs_amf_t *amf;
    smf_namf_context_update_param_t param;
    ogs_sbi_request_t *request;
    cJSON *json, *item;
    const char *ran_ids[1] = { ran_a_text };

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    amf = smf_mbs_sess_amf_add(mbs_sess);
    amf->mbs_context_ref = ogs_strdup("5");

    /* the hand over: the indication is true, with the service area and the container of the session */
    memset(&param, 0, sizeof(param));
    param.amf = amf;
    param.service_area = true;
    param.no_n2_info_change_ind = true;
    param.no_ngap_signalling = true;
    request = smf_namf_build_mbs_broadcast_context_update_request(mbs_sess, &param);
    CHECK(request != NULL);
    json = request ? request_json(request) : NULL;
    CHECK(json != NULL);
    if (json) {
        item = cJSON_GetObjectItemCaseSensitive(json, "noNgapSignallingInd");
        CHECK(cJSON_IsTrue(item));
        CHECK(cJSON_GetObjectItemCaseSensitive(json, "mbsServiceArea") != NULL);
        CHECK(cJSON_GetObjectItemCaseSensitive(json, "n2MbsSmInfo") != NULL);
        CHECK(cJSON_GetObjectItemCaseSensitive(json, "ranIdList") == NULL);
        CHECK(cJSON_GetObjectItemCaseSensitive(json, "n2MbsInfoChangeInd") == NULL);
        cJSON_Delete(json);
    }
    if (request) ogs_sbi_request_free(request);

    /* every other kind of update leaves the attribute out: the service area, the container that changed, the container
     * that did not, the NG-RAN list of a restoration, the N3mb path failure */
    memset(&param, 0, sizeof(param));
    param.amf = amf;
    {
        int kind;

        for (kind = 0; kind < 5; kind++) {
            memset(&param, 0, sizeof(param));
            param.amf = amf;
            switch (kind) {
            case 0: param.service_area = true; break;
            case 1: param.n2_info_changed = true; break;
            case 2: break;
            case 3: param.no_n2_info_change_ind = true; param.ran_ids = ran_ids; param.num_ran_ids = 1; break;
            case 4: param.no_n2_info_change_ind = true; param.n3mb_path_failure = true; break;
            }
            request = smf_namf_build_mbs_broadcast_context_update_request(mbs_sess, &param);
            CHECK(request != NULL);
            json = request ? request_json(request) : NULL;
            CHECK(json != NULL);
            if (json) {
                CHECK(cJSON_GetObjectItemCaseSensitive(json, "noNgapSignallingInd") == NULL);
                cJSON_Delete(json);
            }
            if (request) ogs_sbi_request_free(request);
        }
    }

    /* a location dependent session carries it with its list of Area Session ID and area */
    mbs_sess->location_dependent = true;
    mbs_sess->area_session_id = 3;
    memset(&param, 0, sizeof(param));
    param.amf = amf;
    param.service_area = true;
    param.no_ngap_signalling = true;
    request = smf_namf_build_mbs_broadcast_context_update_request(mbs_sess, &param);
    CHECK(request != NULL);
    json = request ? request_json(request) : NULL;
    CHECK(json != NULL);
    if (json) {
        CHECK(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(json, "noNgapSignallingInd")));
        CHECK(cJSON_GetObjectItemCaseSensitive(json, "mbsServiceAreaInfoList") != NULL);
        cJSON_Delete(json);
    }
    if (request) ogs_sbi_request_free(request);

    smf_mbs_sess_release(mbs_sess);
}

/* The AMF sets and the alternative AMFs of the test: each instance has a set, and is registered or not */
static struct {
    const char *id;
    uint8_t set_id;
    uint16_t region_id;
    bool registered;
} fake_amfs[] = {
    { "amf-1", 1, 2, true }, { "amf-2", 1, 2, true }, { "amf-3", 1, 2, true },
    { "amf-x", 9, 2, true }, { "amf-y", 1, 7, true },
};
#define NUM_FAKE_AMFS ((int)(sizeof(fake_amfs) / sizeof(fake_amfs[0])))

static bool fake_amf_set_of(const char *id, smf_mbs_amf_set_t *set)
{
    int i;

    memset(set, 0, sizeof(*set));
    for (i = 0; i < NUM_FAKE_AMFS; i++) {
        if (strcmp(fake_amfs[i].id, id) == 0) {
            set->known = true;
            set->set_id = fake_amfs[i].set_id;
            set->region_id = fake_amfs[i].region_id;
            return true;
        }
    }
    return false;
}

static const char *fake_alternative_amf(const smf_mbs_amf_set_t *set, const char *not_id)
{
    int i;

    for (i = 0; i < NUM_FAKE_AMFS; i++) {
        smf_mbs_amf_set_t other;

        if (!fake_amfs[i].registered || strcmp(fake_amfs[i].id, not_id) == 0)
            continue;
        if (fake_amf_set_of(fake_amfs[i].id, &other) && smf_mbs_amf_set_equal(set, &other))
            return fake_amfs[i].id;
    }
    return NULL;
}

static void fake_amf_registered(const char *id, bool registered)
{
    int i;

    for (i = 0; i < NUM_FAKE_AMFS; i++)
        if (strcmp(fake_amfs[i].id, id) == 0)
            fake_amfs[i].registered = registered;
}

/* what the ContextUpdate sender of the test saw */
static int takeover_updates;
static int takeover_updates_failing;        /* the sender refuses */
static smf_namf_context_update_param_t takeover_last;
static char takeover_last_instance[32];
static char takeover_last_ref[32];

static int record_takeover_update(smf_mbs_sess_t *mbs_sess, smf_namf_context_update_param_t *param)
{
    takeover_updates++;
    takeover_last = *param;
    takeover_last.ran_ids = NULL;       /* the caller's array does not outlive the call */
    snprintf(takeover_last_instance, sizeof(takeover_last_instance), "%s",
            param->amf->nf_instance_id ? param->amf->nf_instance_id : "");
    snprintf(takeover_last_ref, sizeof(takeover_last_ref), "%s",
            param->amf->mbs_context_ref ? param->amf->mbs_context_ref : "");
    return takeover_updates_failing ? OGS_ERROR : OGS_OK;
}

static smf_mbs_amf_t *bound_entry(smf_mbs_sess_t *mbs_sess, const char *ref, const char *instance)
{
    smf_mbs_amf_t *amf = smf_mbs_sess_amf_add(mbs_sess);

    amf->mbs_context_ref = ogs_strdup(ref);
    amf->nf_instance_id = ogs_strdup(instance);
    smf_mbs_amf_note_set(amf);
    return amf;
}

/* TS 29.518 V18.14.0 cl. 5.6.2.3: "During a restoration procedure upon an AMF failure without restart, for an AMF
 * deployed in an AMF set, the MB-SMF may set the noNgapSignallingInd IE to "true" when the MB-SMF detects the original
 * AMF has failed and then selects an alternative AMF to take over the MBS session but without a need to trigger any NGAP
 * signalling towards NG-RANs, as specified in clause 8.3.2.4 of TS 23.527 [33]." TS 23.527 V18.6.0 cl. 8.3.2.4 step 7:
 * "The MB-SMF selects an alternative AMF pertaining to the same AMF set using the Binding Indication provided by the
 * old AMF or using the NF profile of the old AMF." Step 8: "The MB-SMF sends a Namf_MBSBroadcast_ContextUpdate Request
 * including a MBS Session ID, the corresponding MBS Service Area, a MBS Session Setup or Modification Request Transfer,
 * and sets the "noNgapSignallingInd" to "true"". */
static void test_88cc8b830cfd_amf_takeover(void)
{
    smf_mbs_sess_t *mbs_sess = new_broadcast_session(), *other_sess = new_broadcast_session();
    smf_mbs_amf_t *amf, *amf2;
    ogs_sbi_request_t *request;
    cJSON *json;
    ogs_sbi_message_t answer;

    CHECK(mbs_sess != NULL && other_sess != NULL);
    if (!mbs_sess || !other_sess) return;

    smf_mbs_set_context_create_sender(count_context_create);
    smf_mbs_set_amf_available_check(fake_amf_available);
    smf_mbs_set_context_update_sender(record_takeover_update);
    smf_mbs_set_amf_set_lookup(fake_amf_set_of, fake_alternative_amf);
    amf_registered = true;
    memset(&answer, 0, sizeof(answer));

    /* the AMF set is read when the entry is bound; an entry that is not bound, or bound to an instance nothing is
     * known of, has none */
    amf = smf_mbs_sess_amf_add(mbs_sess);
    smf_mbs_amf_note_set(amf);
    CHECK(!amf->amf_set.known);
    amf->nf_instance_id = ogs_strdup("amf-unknown");
    smf_mbs_amf_note_set(amf);
    CHECK(!amf->amf_set.known);
    ogs_free(amf->nf_instance_id);
    amf->nf_instance_id = ogs_strdup("amf-1");
    smf_mbs_amf_note_set(amf);
    CHECK(amf->amf_set.known && amf->amf_set.set_id == 1 && amf->amf_set.region_id == 2);
    smf_mbs_sess_amf_remove(mbs_sess, amf);

    /* the AMF fails, an alternative AMF of its set is registered: the context goes to it with a ContextUpdate that has
     * noNgapSignallingInd true, the service area and no ranIdList; no Create is sent */
    amf = bound_entry(mbs_sess, "7", "amf-1");
    takeover_updates = 0;
    context_creates = 0;
    CHECK(smf_mbs_amf_instance_lost("amf-1") == 1);
    CHECK(takeover_updates == 1);
    CHECK(context_creates == 0);
    CHECK(takeover_last.no_ngap_signalling);
    CHECK(takeover_last.service_area);
    CHECK(takeover_last.num_ran_ids == 0);
    CHECK(takeover_last.amf == amf);
    CHECK_STR("amf-2", takeover_last_instance);
    CHECK_STR("7", takeover_last_ref);
    CHECK(ogs_list_count(&mbs_sess->amf_list) == 1 && ogs_list_first(&mbs_sess->amf_list) == amf);
    CHECK_STR("amf-2", amf->nf_instance_id);
    CHECK(amf->takeover);
    CHECK(!mbs_sess->broadcast_context_pending);
    /* the request built from what was handed to the sender carries the indication */
    request = smf_namf_build_mbs_broadcast_context_update_request(mbs_sess, &takeover_last);
    CHECK(request != NULL);
    json = request ? request_json(request) : NULL;
    CHECK(json && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(json, "noNgapSignallingInd")));
    if (json) cJSON_Delete(json);
    if (request) {
        CHECK(request->h.resource.component[1] && strcmp(request->h.resource.component[1], "7") == 0);
        ogs_sbi_request_free(request);
    }

    /* the AMF answers 204: the hand over is over, the entry stays */
    smf_mbs_amf_takeover_answered(mbs_sess, amf, true);
    CHECK(!amf->takeover);
    CHECK(ogs_list_count(&mbs_sess->amf_list) == 1 && context_creates == 0);
    /* an answer of another request of the entry does not touch it */
    smf_mbs_amf_takeover_answered(mbs_sess, amf, false);
    CHECK(ogs_list_count(&mbs_sess->amf_list) == 1 && context_creates == 0);

    /* that AMF fails too: the set is the same, a third AMF of it takes the context */
    fake_amf_registered("amf-1", false);
    takeover_updates = 0;
    CHECK(smf_mbs_amf_instance_lost("amf-2") == 1);
    CHECK(takeover_updates == 1 && takeover_last.no_ngap_signalling);
    CHECK_STR("amf-3", amf->nf_instance_id);
    CHECK(amf->takeover && context_creates == 0);

    /* the alternative AMF refuses (or the answer is not 200 or 204): the entry is dropped and the context created
     * again in an AMF */
    smf_mbs_amf_takeover_answered(mbs_sess, amf, false);
    CHECK(ogs_list_empty(&mbs_sess->amf_list));
    CHECK(mbs_sess->broadcast_context_pending);
    CHECK(context_creates == 1);
    mbs_sess->broadcast_context_pending = false;

    /* the alternative AMF does not know the context (404): the same */
    amf = bound_entry(mbs_sess, "8", "amf-2");
    takeover_updates = 0;
    context_creates = 0;
    fake_amf_registered("amf-1", true);
    CHECK(smf_mbs_amf_instance_lost("amf-2") == 1);
    CHECK(takeover_updates == 1 && amf->takeover);
    CHECK(smf_mbs_amf_context_lost(mbs_sess, amf) == OGS_OK);
    CHECK(ogs_list_empty(&mbs_sess->amf_list) && context_creates == 1);
    mbs_sess->broadcast_context_pending = false;

    /* nothing answers the hand over: the same */
    amf = bound_entry(mbs_sess, "9", "amf-1");
    takeover_updates = 0;
    context_creates = 0;
    CHECK(smf_mbs_amf_instance_lost("amf-1") == 1);
    CHECK(takeover_updates == 1 && amf->takeover);
    smf_mbs_namf_request_timed_out(mbs_sess, amf);
    CHECK(ogs_list_empty(&mbs_sess->amf_list) && context_creates == 1);
    mbs_sess->broadcast_context_pending = false;

    /* the request cannot be sent: the entry is dropped, the context created again, no hand over waits */
    amf = bound_entry(mbs_sess, "10", "amf-1");
    takeover_updates = 0;
    takeover_updates_failing = 1;
    context_creates = 0;
    CHECK(smf_mbs_amf_instance_lost("amf-1") == 1);
    CHECK(takeover_updates == 1);
    CHECK(ogs_list_empty(&mbs_sess->amf_list));
    CHECK(mbs_sess->broadcast_context_pending && context_creates == 1);
    takeover_updates_failing = 0;
    mbs_sess->broadcast_context_pending = false;

    /* no other AMF of the set is registered: no Update, the Create of before */
    fake_amf_registered("amf-2", false);
    fake_amf_registered("amf-3", false);
    amf = bound_entry(mbs_sess, "11", "amf-1");
    takeover_updates = 0;
    context_creates = 0;
    CHECK(smf_mbs_amf_instance_lost("amf-1") == 1);
    CHECK(takeover_updates == 0);
    CHECK(ogs_list_empty(&mbs_sess->amf_list) && mbs_sess->broadcast_context_pending && context_creates == 1);
    mbs_sess->broadcast_context_pending = false;

    /* an AMF of another set or of another region is registered, none of the same set: the same */
    fake_amf_registered("amf-2", false);
    amf = bound_entry(mbs_sess, "12", "amf-1");
    takeover_updates = 0;
    context_creates = 0;
    CHECK(smf_mbs_amf_instance_lost("amf-1") == 1);
    CHECK(takeover_updates == 0 && context_creates == 1);
    mbs_sess->broadcast_context_pending = false;
    fake_amf_registered("amf-2", true);
    fake_amf_registered("amf-3", true);

    /* an entry whose AMF set is not known is created again, as before */
    amf = smf_mbs_sess_amf_add(mbs_sess);
    amf->mbs_context_ref = ogs_strdup("13");
    amf->nf_instance_id = ogs_strdup("amf-1");
    takeover_updates = 0;
    context_creates = 0;
    CHECK(!amf->amf_set.known);
    CHECK(smf_mbs_amf_instance_lost("amf-1") == 1);
    CHECK(takeover_updates == 0 && context_creates == 1);
    CHECK(ogs_list_empty(&mbs_sess->amf_list));
    mbs_sess->broadcast_context_pending = false;

    /* an entry without a context (its Create is not answered) has nothing to hand over */
    amf = smf_mbs_sess_amf_add(mbs_sess);
    amf->nf_instance_id = ogs_strdup("amf-1");
    smf_mbs_amf_note_set(amf);
    takeover_updates = 0;
    context_creates = 0;
    CHECK(smf_mbs_amf_instance_lost("amf-1") == 1);
    CHECK(takeover_updates == 0 && ogs_list_empty(&mbs_sess->amf_list));
    mbs_sess->broadcast_context_pending = false;
    context_creates = 0;

    /* only the entries bound to the failed instance are handed over, in every session; an entry of another AMF stays as
     * it is */
    amf = bound_entry(mbs_sess, "14", "amf-1");
    amf2 = bound_entry(mbs_sess, "15", "amf-x");
    bound_entry(other_sess, "16", "amf-1");
    bound_entry(other_sess, "17", "amf-3");
    takeover_updates = 0;
    CHECK(smf_mbs_amf_instance_lost("amf-1") == 2);
    CHECK(takeover_updates == 2 && context_creates == 0);
    CHECK(amf->takeover && !amf2->takeover);
    CHECK_STR("amf-x", amf2->nf_instance_id);
    CHECK(ogs_list_count(&mbs_sess->amf_list) == 2 && ogs_list_count(&other_sess->amf_list) == 2);
    CHECK(smf_mbs_amf_instance_lost("amf-unknown") == 0);

    /* alternative A binds the entry to the AMF that reports having taken the context: the set is kept */
    {
        OpenAPI_operation_event_t *event;
        cJSON *ev = cJSON_Parse("{\"opEventType\":\"AMF_CHANGE\",\"amfId\":\"amf-3\"}");

        event = OpenAPI_operation_event_parseFromJSON(ev);
        cJSON_Delete(ev);
        CHECK(event != NULL);
        if (event) {
            CHECK(smf_mbs_sess_take_amf_change_event(amf2, event));
            CHECK_STR("amf-3", amf2->nf_instance_id);
            CHECK(amf2->amf_set.known && amf2->amf_set.set_id == 9);
            /* an entry that had no set takes the one of the AMF that took over */
            memset(&amf2->amf_set, 0, sizeof(amf2->amf_set));
            CHECK(smf_mbs_sess_take_amf_change_event(amf2, event));
            CHECK(amf2->amf_set.known && amf2->amf_set.set_id == 1 && amf2->amf_set.region_id == 2);
            OpenAPI_operation_event_free(event);
        }
    }

    smf_mbs_set_amf_set_lookup(NULL, NULL);
    smf_mbs_set_context_update_sender(NULL);
    smf_mbs_set_amf_available_check(NULL);
    smf_mbs_set_context_create_sender(NULL);
    smf_mbs_sess_release(mbs_sess);
    smf_mbs_sess_release(other_sess);
}

/* The AMF set and the alternative AMF from the NF instances of the NRF (the lookups of the real MB-SMF): the amfSetId and
 * amfRegionId of the amfInfo of the NF profile; "another AMF of the same AMF set" is a registered AMF instance with the
 * same two values (and the same PLMN when the profiles give one). */
static ogs_sbi_nf_instance_t *add_amf_instance(const char *id, uint16_t set_id, uint16_t region_id, const char *mnc,
        OpenAPI_nf_status_e status)
{
    ogs_sbi_nf_instance_t *nf_instance = ogs_sbi_nf_instance_add();
    ogs_sbi_nf_info_t *nf_info;

    ogs_sbi_nf_instance_set_id(nf_instance, (char *)id);
    ogs_sbi_nf_instance_set_type(nf_instance, OpenAPI_nf_type_AMF);
    nf_instance->nf_status = status;
    nf_info = ogs_sbi_nf_info_add(&nf_instance->nf_info_list, OpenAPI_nf_type_AMF);
    nf_info->amf.amf_set_id = set_id;
    nf_info->amf.amf_region_id = region_id;
    if (mnc) {
        nf_info->amf.num_of_guami = 1;
        ogs_plmn_id_build(&nf_info->amf.guami[0].plmn_id, 1, (uint16_t)atoi(mnc), 2);
    }
    return nf_instance;
}

static void test_amf_alternative_from_nrf(void)
{
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();
    smf_mbs_amf_t *amf;
    ogs_sbi_nf_instance_t *a, *b, *c, *d, *e, *f;
    int before;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    smf_mbs_set_context_create_sender(count_context_create);
    smf_mbs_set_amf_available_check(fake_amf_available);
    smf_mbs_set_context_update_sender(record_takeover_update);
    amf_registered = true;

    a = add_amf_instance("nrf-amf-a", 4, 3, "01", OpenAPI_nf_status_REGISTERED);
    b = add_amf_instance("nrf-amf-b", 4, 3, "01", OpenAPI_nf_status_SUSPENDED);        /* not registered */
    c = add_amf_instance("nrf-amf-c", 5, 3, "01", OpenAPI_nf_status_REGISTERED);        /* another set */
    d = add_amf_instance("nrf-amf-d", 4, 8, "01", OpenAPI_nf_status_REGISTERED);        /* another region */
    e = add_amf_instance("nrf-amf-e", 4, 3, "02", OpenAPI_nf_status_REGISTERED);        /* another PLMN */

    /* the set is read from the profile when the entry is bound */
    amf = bound_entry(mbs_sess, "21", "nrf-amf-a");
    CHECK(amf->amf_set.known && amf->amf_set.set_id == 4 && amf->amf_set.region_id == 3 && amf->amf_set.has_plmn);
    /* the failure removes the profile, as the NRF notification does; the set is already read */
    ogs_sbi_nf_instance_remove(a);
    takeover_updates = 0;
    context_creates = 0;
    /* no registered AMF of the same set, region and PLMN: the Create */
    CHECK(smf_mbs_amf_instance_lost("nrf-amf-a") == 1);
    CHECK(takeover_updates == 0 && context_creates == 1 && ogs_list_empty(&mbs_sess->amf_list));
    mbs_sess->broadcast_context_pending = false;

    /* one is registered: the hand over goes to it */
    f = add_amf_instance("nrf-amf-f", 4, 3, "01", OpenAPI_nf_status_REGISTERED);
    a = add_amf_instance("nrf-amf-a", 4, 3, "01", OpenAPI_nf_status_REGISTERED);
    amf = bound_entry(mbs_sess, "22", "nrf-amf-a");
    before = takeover_updates;
    context_creates = 0;
    CHECK(smf_mbs_amf_instance_lost("nrf-amf-a") == 1);
    CHECK(takeover_updates == before + 1 && takeover_last.no_ngap_signalling && context_creates == 0);
    CHECK_STR("nrf-amf-f", amf->nf_instance_id);

    smf_mbs_set_context_update_sender(NULL);
    smf_mbs_set_amf_available_check(NULL);
    smf_mbs_set_context_create_sender(NULL);
    smf_mbs_sess_release(mbs_sess);
    ogs_sbi_nf_instance_remove(a);
    ogs_sbi_nf_instance_remove(b);
    ogs_sbi_nf_instance_remove(c);
    ogs_sbi_nf_instance_remove(d);
    ogs_sbi_nf_instance_remove(e);
    ogs_sbi_nf_instance_remove(f);
}

/* The AMF Set ID is 10 bits (an AMF set of 257 is not the set of 1): the alternative AMF of the set is one of the same set.
 *
 * TS 29.571 V19.8.0 clause 5.3.2: “String representing the AMF Set ID (10 bits) as specified in clause 2.10.1 of TS 23.003 [7].”
 */
static void test_amf_set_id_has_ten_bits(void)
{
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();
    smf_mbs_amf_t *amf;
    ogs_sbi_nf_instance_t *owner, *same_low_bits, *same_set;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    smf_mbs_set_context_create_sender(count_context_create);
    smf_mbs_set_amf_available_check(fake_amf_available);
    smf_mbs_set_context_update_sender(record_takeover_update);
    amf_registered = true;

    owner = add_amf_instance("set-amf-owner", 257, 3, "01", OpenAPI_nf_status_REGISTERED);
    same_low_bits = add_amf_instance("set-amf-one", 1, 3, "01", OpenAPI_nf_status_REGISTERED);
    amf = bound_entry(mbs_sess, "41", "set-amf-owner");
    CHECK(amf->amf_set.known && amf->amf_set.set_id == 257 && amf->amf_set.region_id == 3);

    /* the AMF of set 1 is not of the set of the failed AMF (257): the context is created again */
    ogs_sbi_nf_instance_remove(owner);
    takeover_updates = 0;
    context_creates = 0;
    CHECK(smf_mbs_amf_instance_lost("set-amf-owner") == 1);
    CHECK(takeover_updates == 0 && context_creates == 1);
    mbs_sess->broadcast_context_pending = false;

    /* an AMF of set 257 is */
    owner = add_amf_instance("set-amf-owner", 257, 3, "01", OpenAPI_nf_status_REGISTERED);
    same_set = add_amf_instance("set-amf-257", 257, 3, "01", OpenAPI_nf_status_REGISTERED);
    amf = bound_entry(mbs_sess, "42", "set-amf-owner");
    ogs_sbi_nf_instance_remove(owner);
    takeover_updates = 0;
    context_creates = 0;
    CHECK(smf_mbs_amf_instance_lost("set-amf-owner") == 1);
    CHECK(takeover_updates == 1 && context_creates == 0);
    CHECK_STR("set-amf-257", amf->nf_instance_id);

    smf_mbs_set_context_update_sender(NULL);
    smf_mbs_set_amf_available_check(NULL);
    smf_mbs_set_context_create_sender(NULL);
    smf_mbs_sess_release(mbs_sess);
    ogs_sbi_nf_instance_remove(same_low_bits);
    ogs_sbi_nf_instance_remove(same_set);
}

/*
 * The AMFs of a broadcast MBS session are discovered from its MBS service area.
 */
static int tai_creates;
static bool tai_create_has_tai;
static ogs_5gs_tai_t tai_create_tai;
static smf_mbs_amf_t *tai_create_entry;
static int tai_create_result;

/* The ContextCreate sender of the real MB-SMF adds the entry that waits for the answer, for the TAI it discovers for */
static int record_tai_create(smf_mbs_sess_t *mbs_sess)
{
    ogs_5gs_tai_t tai;

    tai_creates++;
    tai_create_has_tai = mbs_sess->has_create_tai;
    tai_create_tai = mbs_sess->create_tai;
    CHECK(smf_sbi_mbs_create_tai(mbs_sess, &tai));
    CHECK(tai.tac.v == mbs_sess->create_tai.tac.v);
    if (tai_create_result != OGS_OK)
        return tai_create_result;
    tai_create_entry = smf_mbs_sess_amf_add(mbs_sess);
    tai_create_entry->has_tai = true;
    tai_create_entry->tai = tai;
    return OGS_OK;
}

static ogs_sbi_nf_instance_t *add_amf_for_tacs(const char *id, const char *tac1, const char *tac2)
{
    ogs_sbi_nf_instance_t *nf_instance = add_amf_instance(id, 4, 3, "01", OpenAPI_nf_status_REGISTERED);
    ogs_sbi_nf_info_t *nf_info = ogs_list_first(&nf_instance->nf_info_list);
    const char *tacs[2] = { tac1, tac2 };
    int i;

    for (i = 0; i < 2; i++) {
        if (!tacs[i]) continue;
        ogs_plmn_id_build(&nf_info->amf.nr_tai[nf_info->amf.num_of_nr_tai].plmn_id, 1, 1, 2);
        nf_info->amf.nr_tai[nf_info->amf.num_of_nr_tai].tac = ogs_uint24_from_string_hexadecimal(tacs[i]);
        nf_info->amf.num_of_nr_tai++;
    }
    return nf_instance;
}

/* The entry of a Create that the AMF answered with 201 Created */
static smf_mbs_amf_t *answered_entry(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf, const char *ref, const char *instance)
{
    if (!amf)
        amf = smf_mbs_sess_amf_add(mbs_sess);
    amf->mbs_context_ref = ogs_strdup(ref);
    amf->nf_instance_id = ogs_strdup(instance);
    smf_mbs_amf_note_set(amf);
    return amf;
}

static smf_mbs_sess_t *session_for_tacs(const char *tac1, const char *tac2)
{
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();

    if (mbs_sess)
        mbs_sess->mbs_service_area = area_of_tacs(tac1, tac2);
    return mbs_sess;
}

/* The first Create is for the first TAI of the area.
 *
 * TS 23.247 V19.3.0 clause 7.3.1: “2. The MB-SMF may use NRF to discover the AMF(s) supporting MBS based on the MBS service area and select the appropriate one(s).”
 */
static void test_1dfc6f56ec12_the_amf_is_discovered_for_a_tai_of_the_service_area(void)
{
    smf_mbs_sess_t *mbs_sess = session_for_tacs("000007", "000008");
    smf_mbs_sess_t *no_area = new_broadcast_session();
    ogs_5gs_tai_t tai;

    CHECK(mbs_sess != NULL && no_area != NULL);
    if (!mbs_sess || !no_area) return;

    /* the first TAI of the TAI list of the area */
    CHECK(smf_mbs_sess_first_area_tai(mbs_sess, &tai));
    CHECK(tai.tac.v == 7);
    CHECK(smf_sbi_mbs_create_tai(mbs_sess, &tai) && tai.tac.v == 7);
    /* the TAI of a Create for another one is that one */
    mbs_sess->has_create_tai = true;
    mbs_sess->create_tai.tac.v = 8;
    CHECK(smf_sbi_mbs_create_tai(mbs_sess, &tai) && tai.tac.v == 8);
    mbs_sess->has_create_tai = false;
    /* a session whose area has no TAI has none: the AMF is not discovered for a TAI */
    CHECK(!smf_mbs_sess_first_area_tai(no_area, &tai));
    CHECK(!smf_sbi_mbs_create_tai(no_area, &tai));

    /* the TAIs of the NCGI TAI list are TAIs of the area too, after those of the TAI list */
    {
        ogs_mbs_service_area_t *area = mbs_sess->mbs_service_area;
        ogs_ncgi_tai_t *ncgi_tai = ogs_calloc(1, sizeof(*ncgi_tai));

        ogs_plmn_id_build(&ncgi_tai->tai.plmn_id, 1, 1, 2);
        ncgi_tai->tai.tac = ogs_strdup("000009");
        area->ncgi_tai_list = ogs_calloc(1, sizeof(*area->ncgi_tai_list));
        ogs_list_add(area->ncgi_tai_list, ncgi_tai);
        CHECK(smf_mbs_sess_first_area_tai(mbs_sess, &tai) && tai.tac.v == 7);
        while (!ogs_list_empty(area->tai_list)) {
            ogs_tai_t *first = ogs_list_first(area->tai_list);
            ogs_list_remove(area->tai_list, first);
            ogs_tai_free(first);
        }
        CHECK(smf_mbs_sess_first_area_tai(mbs_sess, &tai) && tai.tac.v == 9);
    }

    smf_mbs_sess_release(mbs_sess);
    smf_mbs_sess_release(no_area);
}

/* A TAI of the area that the AMF of the session does not serve is asked of the AMF that serves it, one Create at a time.
 *
 * TS 23.247 V19.3.0 clause 7.3.1: “The MB-SMF may use NRF to discover the AMF(s) supporting MBS based on the MBS service area and select the appropriate one(s).”
 *
 * TS 23.247 V19.3.0 clause 7.3.1: “to the selected AMF(s) in parallel if the service type is broadcast service.”
 */
static void test_1dfc6f56ec12_a_tai_that_no_amf_of_the_session_serves_gets_a_create(void)
{
    smf_mbs_sess_t *mbs_sess = session_for_tacs("000001", "000002");
    smf_mbs_amf_t *a, *pending, *any, *unbound, *unknown;
    ogs_sbi_nf_instance_t *amf_one, *amf_two, *amf_any;
    ogs_5gs_tai_t tai;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    smf_mbs_set_context_create_sender(record_tai_create);
    tai_creates = 0;
    tai_create_result = OGS_OK;
    amf_one = add_amf_for_tacs("tai-amf-one", "000001", NULL);
    amf_two = add_amf_for_tacs("tai-amf-two", "000002", NULL);
    amf_any = add_amf_for_tacs("tai-amf-any", NULL, NULL);

    /* no entry: the first Create is the one that smf_mbs_create_first_context() sends, not one for another TAI */
    CHECK(!smf_mbs_sess_uncovered_tai(mbs_sess, &tai));
    CHECK(smf_mbs_sess_create_more_contexts(mbs_sess) == 0 && tai_creates == 0);

    /* the entry of the first Create waits for its answer: one Create at a time */
    pending = smf_mbs_sess_amf_add(mbs_sess);
    CHECK(!smf_mbs_sess_uncovered_tai(mbs_sess, &tai));
    smf_mbs_sess_amf_remove(mbs_sess, pending);

    /* the AMF of the first Create serves TAC 1 only: TAC 2 has no AMF of the session */
    a = answered_entry(mbs_sess, NULL, "31", "tai-amf-one");
    CHECK(smf_mbs_sess_uncovered_tai(mbs_sess, &tai) && tai.tac.v == 2);
    CHECK(smf_mbs_sess_create_more_contexts(mbs_sess) == 1);
    CHECK(tai_creates == 1 && tai_create_has_tai && tai_create_tai.tac.v == 2);
    CHECK(!mbs_sess->has_create_tai);
    CHECK(tai_create_entry && tai_create_entry->has_tai && tai_create_entry->tai.tac.v == 2);
    /* that Create waits for its answer: no other is sent */
    CHECK(smf_mbs_sess_create_more_contexts(mbs_sess) == 0 && tai_creates == 1);

    /* the AMF that serves TAC 2 answers: both TAIs have an AMF, nothing more is sent */
    answered_entry(mbs_sess, tai_create_entry, "32", "tai-amf-two");
    smf_mbs_amf_create_answered(mbs_sess, tai_create_entry);
    CHECK(tai_creates == 1);
    CHECK(!smf_mbs_sess_uncovered_tai(mbs_sess, &tai));
    CHECK(mbs_sess->num_unserved_tais == 0);
    CHECK(ogs_list_count(&mbs_sess->amf_list) == 2);
    smf_mbs_sess_amf_remove(mbs_sess, tai_create_entry);

    /* an AMF whose profile lists no TAI serves any: nothing is asked of another AMF */
    smf_mbs_sess_amf_remove(mbs_sess, a);
    any = answered_entry(mbs_sess, NULL, "33", "tai-amf-any");
    CHECK(!smf_mbs_sess_uncovered_tai(mbs_sess, &tai));
    smf_mbs_sess_amf_remove(mbs_sess, any);

    /* an entry that is bound to no instance, or to one that nothing is known of, is not taken to miss a TAI */
    unbound = smf_mbs_sess_amf_add(mbs_sess);
    unbound->mbs_context_ref = ogs_strdup("34");
    CHECK(!smf_mbs_sess_uncovered_tai(mbs_sess, &tai));
    smf_mbs_sess_amf_remove(mbs_sess, unbound);
    unknown = answered_entry(mbs_sess, NULL, "35", "tai-amf-unknown");
    CHECK(!smf_mbs_sess_uncovered_tai(mbs_sess, &tai));
    smf_mbs_sess_amf_remove(mbs_sess, unknown);

    smf_mbs_set_context_create_sender(NULL);
    smf_mbs_sess_release(mbs_sess);
    ogs_sbi_nf_instance_remove(amf_one);
    ogs_sbi_nf_instance_remove(amf_two);
    ogs_sbi_nf_instance_remove(amf_any);
}

/* A TAI that no AMF of the NRF serves is asked for once, and not again.
 *
 * TS 29.571 V19.8.0 clause 5.9.4.5: “The TAI may be used e.g. to discover and select an AMF that serves NG-RAN nodes supporting the corresponding cells.”
 */
static void test_1dfc6f56ec12_a_tai_that_no_amf_serves_is_not_asked_for_again(void)
{
    smf_mbs_sess_t *mbs_sess = session_for_tacs("000001", "000002");
    ogs_sbi_nf_instance_t *amf_one, *amf_other;
    ogs_5gs_tai_t tai;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    smf_mbs_set_context_create_sender(record_tai_create);
    tai_creates = 0;
    tai_create_result = OGS_OK;
    amf_one = add_amf_for_tacs("tai-amf-one", "000001", NULL);
    amf_other = add_amf_for_tacs("tai-amf-other", "000001", NULL);

    answered_entry(mbs_sess, NULL, "36", "tai-amf-one");
    CHECK(smf_mbs_sess_create_more_contexts(mbs_sess) == 1 && tai_creates == 1 && tai_create_tai.tac.v == 2);
    /* the AMF of the NRF that answers does not serve TAC 2 either: that TAI stays without an AMF and the Create is not
     * repeated for it */
    answered_entry(mbs_sess, tai_create_entry, "37", "tai-amf-other");
    smf_mbs_amf_create_answered(mbs_sess, tai_create_entry);
    CHECK(mbs_sess->num_unserved_tais == 1 && mbs_sess->unserved_tai[0].tac.v == 2);
    CHECK(tai_creates == 1);
    CHECK(!smf_mbs_sess_uncovered_tai(mbs_sess, &tai));
    CHECK(smf_mbs_sess_create_more_contexts(mbs_sess) == 0 && tai_creates == 1);
    /* a TAI is noted once */
    smf_mbs_sess_note_unserved_tai(mbs_sess, &tai_create_tai);
    CHECK(mbs_sess->num_unserved_tais == 1);

    /* a Create that cannot be sent leaves its TAI without an AMF; the TAIs after it are asked for */
    smf_mbs_sess_amf_remove(mbs_sess, tai_create_entry);
    mbs_sess->num_unserved_tais = 0;
    tai_create_result = OGS_ERROR;
    tai_creates = 0;
    CHECK(smf_mbs_sess_create_more_contexts(mbs_sess) == 0);
    CHECK(tai_creates == 1 && mbs_sess->num_unserved_tais == 1 && mbs_sess->unserved_tai[0].tac.v == 2);
    CHECK(!mbs_sess->has_create_tai);
    tai_create_result = OGS_OK;

    /* the area changes: what was left without an AMF is asked for again, and the new TAI is asked for */
    tai_creates = 0;
    smf_mbs_sess_area_changed(mbs_sess);
    CHECK(mbs_sess->num_unserved_tais == 0);
    CHECK(tai_creates == 1 && tai_create_tai.tac.v == 2);

    smf_mbs_set_context_create_sender(NULL);
    smf_mbs_sess_release(mbs_sess);
    ogs_sbi_nf_instance_remove(amf_one);
    ogs_sbi_nf_instance_remove(amf_other);
}

/* The service area is updated: the TAIs of the new area that no AMF of the session serves get a Create.
 *
 * TS 23.247 V19.3.0 clause 7.3.3: “If the broadcast area is updated, the MB-SMF may use NRF to discover the AMF(s) based on the new broadcast area and select the appropriate one(s).”
 */
static void test_1dfc6f56ec12_the_new_service_area_gets_the_amfs_that_serve_it(void)
{
    smf_mbs_sess_t *mbs_sess = session_for_tacs("000001", NULL);
    ogs_sbi_nf_instance_t *amf_one;
    ogs_mbs_service_area_t *area;
    ogs_5gs_tai_t tai;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    smf_mbs_set_context_create_sender(record_tai_create);
    tai_creates = 0;
    tai_create_result = OGS_OK;
    amf_one = add_amf_for_tacs("tai-amf-one", "000001", NULL);

    answered_entry(mbs_sess, NULL, "38", "tai-amf-one");
    /* the area has no TAI that the AMF does not serve */
    smf_mbs_sess_area_changed(mbs_sess);
    CHECK(tai_creates == 0);

    /* the new area has TAC 5, which the AMF does not serve */
    area = area_of_tacs("000001", "000005");
    ogs_mbs_service_area_free(mbs_sess->mbs_service_area);
    mbs_sess->mbs_service_area = area;
    CHECK(smf_mbs_sess_uncovered_tai(mbs_sess, &tai) && tai.tac.v == 5);
    smf_mbs_sess_area_changed(mbs_sess);
    CHECK(tai_creates == 1 && tai_create_has_tai && tai_create_tai.tac.v == 5);

    smf_mbs_set_context_create_sender(NULL);
    smf_mbs_sess_release(mbs_sess);
    ogs_sbi_nf_instance_remove(amf_one);
}

/* The service area is updated: the AMFs of the session that serve none of the TAIs of the new area get a ContextRelease, the others stay.
 *
 * TS 23.247 V19.3.0 clause 7.3.3: “Depending on the change of the MBS service area, the MB-SMF may send Namf_MBSBroadcast_ContextCreate to some AMFs in the new MBS service area, Namf_MBSBroadcast_ContextRelease to some other AMFs in the old MBS service area.”
 */
static int release_sends;
static smf_mbs_amf_t *release_entries[4];
static int release_result;

static int record_release(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf)
{
    CHECK(mbs_sess != NULL && amf != NULL);
    if (release_sends < 4)
        release_entries[release_sends] = amf;
    release_sends++;
    return release_result;
}

static void test_b6bf2313085c_the_amfs_outside_the_new_service_area_are_released(void)
{
    smf_mbs_sess_t *mbs_sess = session_for_tacs("000001", "000002");
    smf_mbs_amf_t *a, *b, *any, *unbound;
    ogs_sbi_nf_instance_t *amf_one, *amf_two, *amf_any;
    ogs_mbs_service_area_t *area;
    ogs_5gs_tai_t tai;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    smf_mbs_set_context_create_sender(record_tai_create);
    smf_mbs_set_context_release_sender(record_release);
    tai_creates = 0;
    tai_create_result = OGS_OK;
    release_sends = 0;
    release_result = OGS_OK;
    amf_one = add_amf_for_tacs("tai-amf-one", "000001", NULL);
    amf_two = add_amf_for_tacs("tai-amf-two", "000002", NULL);
    amf_any = add_amf_for_tacs("tai-amf-any", NULL, NULL);

    a = answered_entry(mbs_sess, NULL, "61", "tai-amf-one");
    b = answered_entry(mbs_sess, NULL, "62", "tai-amf-two");
    CHECK(smf_mbs_sess_release_amfs_outside_area(mbs_sess) == 0 && release_sends == 0);

    /* the new area is TAC 2 only: the AMF that serves TAC 1 only is released, the one that serves TAC 2 is kept */
    area = area_of_tacs("000002", NULL);
    ogs_mbs_service_area_free(mbs_sess->mbs_service_area);
    mbs_sess->mbs_service_area = area;
    CHECK(smf_mbs_sess_release_amfs_outside_area(mbs_sess) == 1);
    CHECK(release_sends == 1 && release_entries[0] == a && a->releasing && !b->releasing);
    /* an AMF that is being released is not released again, and it is not one that serves a TAI of the area */
    CHECK(smf_mbs_sess_release_amfs_outside_area(mbs_sess) == 0 && release_sends == 1);
    CHECK(!smf_mbs_sess_uncovered_tai(mbs_sess, &tai));

    /* the area changes to TAC 1: the AMF that is being released does not serve it for the session, so a Create is sent for it */
    area = area_of_tacs("000001", NULL);
    ogs_mbs_service_area_free(mbs_sess->mbs_service_area);
    mbs_sess->mbs_service_area = area;
    CHECK(smf_mbs_sess_release_amfs_outside_area(mbs_sess) == 1 && release_sends == 2 && release_entries[1] == b && b->releasing);
    smf_mbs_sess_area_changed(mbs_sess);
    CHECK(tai_creates == 1 && tai_create_tai.tac.v == 1);
    smf_mbs_sess_amf_remove(mbs_sess, tai_create_entry);
    smf_mbs_sess_amf_remove(mbs_sess, a);
    smf_mbs_sess_amf_remove(mbs_sess, b);

    /* a release that cannot be sent leaves the entry as it was */
    {
        smf_mbs_amf_t *kept = answered_entry(mbs_sess, NULL, "65", "tai-amf-two");

        release_result = OGS_ERROR;
        CHECK(smf_mbs_sess_release_amfs_outside_area(mbs_sess) == 0 && release_sends == 3 && !kept->releasing);
        release_result = OGS_OK;
        smf_mbs_sess_amf_remove(mbs_sess, kept);
        release_sends = 2;
    }

    /* an AMF whose profile lists no TAI serves any, and an entry bound to no instance is not taken to serve none: nothing is released */
    any = answered_entry(mbs_sess, NULL, "63", "tai-amf-any");
    unbound = smf_mbs_sess_amf_add(mbs_sess);
    unbound->mbs_context_ref = ogs_strdup("64");
    CHECK(smf_mbs_sess_release_amfs_outside_area(mbs_sess) == 0 && release_sends == 2);
    CHECK(!any->releasing && !unbound->releasing);

    /* an area that has no TAI says nothing of the AMFs: none is released */
    ogs_mbs_service_area_free(mbs_sess->mbs_service_area);
    mbs_sess->mbs_service_area = NULL;
    CHECK(smf_mbs_sess_release_amfs_outside_area(mbs_sess) == 0 && release_sends == 2);

    smf_mbs_set_context_release_sender(NULL);
    smf_mbs_set_context_create_sender(NULL);
    smf_mbs_sess_release(mbs_sess);
    ogs_sbi_nf_instance_remove(amf_one);
    ogs_sbi_nf_instance_remove(amf_two);
    ogs_sbi_nf_instance_remove(amf_any);
}

/* A Create for a TAI that another AMF of the session does not serve does not end the session when it fails: the session has
 * its context in the AMF of the first Create.
 *
 * TS 23.247 V19.3.0 clause 7.3.1: “The MB-SMF may use NRF to discover the AMF(s) supporting MBS based on the MBS service area and select the appropriate one(s).”
 */
static void test_1dfc6f56ec12_a_create_for_another_tai_that_fails_keeps_the_session(void)
{
    smf_mbs_sess_t *mbs_sess = session_for_tacs("000001", "000002");
    smf_mbs_amf_t *a, *more;
    ogs_sbi_nf_instance_t *amf_one, *amf_two;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    smf_mbs_set_context_create_sender(record_tai_create);
    smf_mbs_set_amf_available_check(fake_amf_available);
    amf_registered = true;
    tai_creates = 0;
    tai_create_result = OGS_OK;
    amf_one = add_amf_for_tacs("tai-amf-one", "000001", NULL);
    amf_two = add_amf_for_tacs("tai-amf-two", "000002", NULL);

    a = answered_entry(mbs_sess, NULL, "39", "tai-amf-one");
    CHECK(smf_mbs_sess_create_more_contexts(mbs_sess) == 1);
    more = tai_create_entry;
    CHECK(smf_mbs_amf_create_is_additional(mbs_sess, more));
    CHECK(!smf_mbs_amf_create_is_additional(mbs_sess, a));

    /* the Create is refused: its entry goes, the TAI stays without an AMF, the session does not wait for a context and no
     * Create is sent again */
    mbs_sess->broadcast_context_pending = false;
    smf_mbs_amf_create_failed(mbs_sess, more);
    CHECK(ogs_list_count(&mbs_sess->amf_list) == 1 && ogs_list_first(&mbs_sess->amf_list) == a);
    CHECK(!mbs_sess->broadcast_context_pending);
    CHECK(mbs_sess->num_unserved_tais == 1 && mbs_sess->unserved_tai[0].tac.v == 2);
    CHECK(tai_creates == 1);

    /* the same when nothing answers it */
    mbs_sess->num_unserved_tais = 0;
    CHECK(smf_mbs_sess_create_more_contexts(mbs_sess) == 1 && tai_creates == 2);
    more = tai_create_entry;
    smf_mbs_namf_request_timed_out(mbs_sess, more);
    CHECK(ogs_list_count(&mbs_sess->amf_list) == 1);
    CHECK(!mbs_sess->broadcast_context_pending);
    CHECK(mbs_sess->num_unserved_tais == 1 && tai_creates == 2);

    /* the AMF of the first Create loses its context: the context of the TAI that it served is created in another AMF */
    mbs_sess->num_unserved_tais = 0;
    more = answered_entry(mbs_sess, NULL, "40", "tai-amf-two");
    tai_creates = 0;
    CHECK(smf_mbs_amf_context_lost(mbs_sess, a) == OGS_OK);
    CHECK(tai_creates == 1 && tai_create_has_tai && tai_create_tai.tac.v == 1);
    CHECK(ogs_list_count(&mbs_sess->amf_list) == 2 && ogs_list_first(&mbs_sess->amf_list) == more);
    CHECK(!mbs_sess->broadcast_context_pending);

    /* a first Create that fails is asked for again after the operator's time, as before; one for another TAI is not */
    while (!ogs_list_empty(&mbs_sess->amf_list))
        smf_mbs_sess_amf_remove(mbs_sess, ogs_list_first(&mbs_sess->amf_list));
    smf_mbs_set_context_create_sender(count_context_create);
    smf_self()->has_mbs_context_retry_delay = true;
    smf_self()->mbs_context_retry_delay = 1;
    context_creates = 0;
    more = smf_mbs_sess_amf_add(mbs_sess);
    mbs_sess->broadcast_context_pending = true;
    smf_mbs_amf_create_failed(mbs_sess, more);
    CHECK(ogs_list_empty(&mbs_sess->amf_list));
    CHECK(smf_mbs_context_retry_scheduled());
    smf_mbs_context_retry_expired();            /* the time is over */
    CHECK(context_creates == 1);
    while (!ogs_list_empty(&mbs_sess->amf_list))
        smf_mbs_sess_amf_remove(mbs_sess, ogs_list_first(&mbs_sess->amf_list));
    mbs_sess->broadcast_context_pending = false;
    smf_self()->has_mbs_context_retry_delay = false;

    smf_mbs_set_amf_available_check(NULL);
    smf_mbs_set_context_create_sender(NULL);
    smf_mbs_sess_release(mbs_sess);
    ogs_sbi_nf_instance_remove(amf_one);
    ogs_sbi_nf_instance_remove(amf_two);
}

/* An AMF instance that offers the Namf_MBSBroadcast service and whose profile lists up to two TACs */
static ogs_sbi_nf_instance_t *add_mbs_amf_for_tacs(const char *id, const char *tac1, const char *tac2, OpenAPI_nf_status_e status,
        bool offers_mbs_broadcast)
{
    ogs_sbi_nf_instance_t *nf_instance = add_amf_for_tacs(id, tac1, tac2);
    ogs_sbi_nf_service_t *service;

    nf_instance->nf_status = status;
    if (offers_mbs_broadcast) {
        service = ogs_sbi_nf_service_add(nf_instance, (char *)"namf-mbs-bc", OpenAPI_service_name_namf_mbs_bc, OpenAPI_uri_scheme_http);
        ogs_sbi_nf_service_add_version(service, OGS_SBI_API_V1, "1.0.0", NULL);
    }
    return nf_instance;
}

#define PARALLEL_MAX 8
static int parallel_creates;
static char parallel_instance[PARALLEL_MAX][64];
static bool parallel_has_tai[PARALLEL_MAX];
static ogs_5gs_tai_t parallel_tai[PARALLEL_MAX];
static smf_mbs_amf_t *parallel_entry[PARALLEL_MAX];

/* The ContextCreate sender of the real MB-SMF as the tests see it: an entry that waits for its answer, bound to the AMF instance
 * when the MB-SMF chose one */
static int record_parallel_create(smf_mbs_sess_t *mbs_sess)
{
    int i = parallel_creates++;
    smf_mbs_amf_t *amf = NULL;

    CHECK(i < PARALLEL_MAX);
    if (i >= PARALLEL_MAX)
        return OGS_ERROR;
    parallel_instance[i][0] = '\0';
    if (mbs_sess->create_instance_id)
        snprintf(parallel_instance[i], sizeof(parallel_instance[i]), "%s", mbs_sess->create_instance_id);
    parallel_has_tai[i] = mbs_sess->has_create_tai;
    parallel_tai[i] = mbs_sess->create_tai;
    amf = smf_mbs_sess_amf_add(mbs_sess);
    amf->has_tai = mbs_sess->has_create_tai;
    if (amf->has_tai)
        amf->tai = mbs_sess->create_tai;
    if (mbs_sess->create_instance_id)
        amf->nf_instance_id = ogs_strdup(mbs_sess->create_instance_id);
    parallel_entry[i] = amf;
    return OGS_OK;
}

static void answer_parallel_create(smf_mbs_sess_t *mbs_sess, int i, const char *ref)
{
    parallel_entry[i]->mbs_context_ref = ogs_strdup(ref);
    smf_mbs_amf_create_answered(mbs_sess, parallel_entry[i]);
}

static void area_add_tac(ogs_mbs_service_area_t *area, const char *tac)
{
    ogs_tai_t *tai = ogs_calloc(1, sizeof(*tai));

    ogs_plmn_id_build(&tai->plmn_id, 1, 1, 2);
    tai->tac = ogs_strdup(tac);
    ogs_list_add(area->tai_list, tai);
}

/* The AMFs that serve the TAIs of the area are chosen from the NF profiles that the MB-SMF holds and their Creates go out together.
 *
 * TS 23.247 V19.3.0 clause 7.3.1: “to the selected AMF(s) in parallel if the service type is broadcast service.”
 */
static void test_9f3c124ab999_the_creates_of_the_amfs_that_serve_the_area_go_out_in_parallel(void)
{
    smf_mbs_sess_t *mbs_sess = session_for_tacs("000001", "000002");
    ogs_sbi_nf_instance_t *x, *y, *z, *no_service, *suspended;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    area_add_tac(mbs_sess->mbs_service_area, "000003");
    smf_mbs_set_context_create_sender(record_parallel_create);
    parallel_creates = 0;
    /* x serves TAC 1 and 2, y TAC 3, z TAC 1 (x serves it already); an AMF that does not offer the service, and one that is not
     * registered, are not chosen */
    x = add_mbs_amf_for_tacs("par-amf-x", "000001", "000002", OpenAPI_nf_status_REGISTERED, true);
    y = add_mbs_amf_for_tacs("par-amf-y", "000003", NULL, OpenAPI_nf_status_REGISTERED, true);
    z = add_mbs_amf_for_tacs("par-amf-z", "000001", NULL, OpenAPI_nf_status_REGISTERED, true);
    no_service = add_mbs_amf_for_tacs("par-amf-nosvc", "000003", NULL, OpenAPI_nf_status_REGISTERED, false);
    suspended = add_mbs_amf_for_tacs("par-amf-susp", "000003", NULL, OpenAPI_nf_status_SUSPENDED, true);

    /* the first Create of the session goes to both AMFs at once, each to its instance, neither answered yet */
    CHECK(smf_mbs_create_first_context(mbs_sess) == OGS_OK);
    CHECK(parallel_creates == 2);
    CHECK_STR("par-amf-x", parallel_instance[0]);
    CHECK_STR("par-amf-y", parallel_instance[1]);
    CHECK(parallel_has_tai[0] && parallel_tai[0].tac.v == 1 && parallel_has_tai[1] && parallel_tai[1].tac.v == 3);
    CHECK(ogs_list_count(&mbs_sess->amf_list) == 2);
    CHECK(!mbs_sess->has_create_tai && mbs_sess->create_instance_id == NULL);

    /* the answer of one AMF sends nothing more: the AMF of the other Create is on its way */
    answer_parallel_create(mbs_sess, 0, "81");
    CHECK(parallel_creates == 2);
    CHECK(mbs_sess->num_unserved_tais == 0);

    /* the Create of the other AMF is refused: the session has its context in the first AMF and goes on without the TAI of the
     * second, which is not asked for again, nor is the AMF that refused it */
    mbs_sess->broadcast_context_pending = false;
    smf_mbs_amf_create_failed(mbs_sess, parallel_entry[1]);
    CHECK(parallel_creates == 2);
    CHECK(ogs_list_count(&mbs_sess->amf_list) == 1);
    CHECK(mbs_sess->num_unserved_tais == 1 && mbs_sess->unserved_tai[0].tac.v == 3);
    CHECK(!mbs_sess->broadcast_context_pending);

    smf_mbs_set_context_create_sender(NULL);
    smf_mbs_sess_release(mbs_sess);
    ogs_sbi_nf_instance_remove(x);
    ogs_sbi_nf_instance_remove(y);
    ogs_sbi_nf_instance_remove(z);
    ogs_sbi_nf_instance_remove(no_service);
    ogs_sbi_nf_instance_remove(suspended);
}

/* The TAIs that the AMF of the first Create does not serve go to the AMFs that serve them together, and a TAI that no profile
 * lists is asked of the AMF that the NRF discovers for it, alone.
 *
 * TS 23.247 V19.3.0 clause 7.3.1: “to the selected AMF(s) in parallel if the service type is broadcast service.”
 */
static void test_9f3c124ab999_the_other_tais_of_the_area_are_asked_together_and_an_unlisted_tai_by_discovery(void)
{
    smf_mbs_sess_t *mbs_sess = session_for_tacs("000001", "000002");
    ogs_sbi_nf_instance_t *a, *b, *c;
    smf_mbs_amf_t *discovered;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    area_add_tac(mbs_sess->mbs_service_area, "000003");
    area_add_tac(mbs_sess->mbs_service_area, "000004");
    smf_mbs_set_context_create_sender(record_parallel_create);
    parallel_creates = 0;
    a = add_mbs_amf_for_tacs("par2-amf-a", "000001", NULL, OpenAPI_nf_status_REGISTERED, true);
    b = add_mbs_amf_for_tacs("par2-amf-b", "000002", NULL, OpenAPI_nf_status_REGISTERED, true);
    c = add_mbs_amf_for_tacs("par2-amf-c", "000003", NULL, OpenAPI_nf_status_REGISTERED, true);

    /* the AMF of the first Create serves TAC 1: TAC 2 and 3 go to their AMFs at once, TAC 4 (no profile lists it) to the AMF
     * that the NRF discovers for it, with no instance */
    answered_entry(mbs_sess, NULL, "82", "par2-amf-a");
    CHECK(smf_mbs_sess_create_more_contexts(mbs_sess) == 3);
    CHECK(parallel_creates == 3);
    CHECK_STR("par2-amf-b", parallel_instance[0]);
    CHECK_STR("par2-amf-c", parallel_instance[1]);
    CHECK_STR("", parallel_instance[2]);
    CHECK(parallel_tai[0].tac.v == 2 && parallel_tai[1].tac.v == 3 && parallel_tai[2].tac.v == 4);
    discovered = parallel_entry[2];
    CHECK(!discovered->nf_instance_id && discovered->has_tai);

    /* the Create that waits for the AMF the NRF discovers sends no other: what that AMF serves is not known */
    CHECK(smf_mbs_sess_create_more_contexts(mbs_sess) == 0 && parallel_creates == 3);

    /* the AMFs of the two Creates answer: nothing is asked again */
    answer_parallel_create(mbs_sess, 0, "83");
    answer_parallel_create(mbs_sess, 1, "84");
    CHECK(parallel_creates == 3);

    smf_mbs_set_context_create_sender(NULL);
    smf_mbs_sess_release(mbs_sess);
    ogs_sbi_nf_instance_remove(a);
    ogs_sbi_nf_instance_remove(b);
    ogs_sbi_nf_instance_remove(c);
}

/* An AMF instance that offers the Namf_MBSBroadcast service at \p address, for the Create that the real MB-SMF sends */
static ogs_sbi_nf_instance_t *add_reachable_mbs_amf(const char *id, const char *address, const char *tac)
{
    ogs_sbi_nf_instance_t *nf_instance = add_mbs_amf_for_tacs(id, tac, NULL, OpenAPI_nf_status_REGISTERED, true);
    ogs_sbi_nf_service_t *service = ogs_sbi_nf_service_find_by_name(nf_instance, OpenAPI_service_name_namf_mbs_bc);
    ogs_sbi_client_t *client;
    ogs_sockaddr_t *addr = NULL;

    ogs_assert(OGS_OK == ogs_getaddrinfo(&addr, AF_UNSPEC, address, 7777, 0));
    client = ogs_sbi_client_find(OpenAPI_uri_scheme_http, NULL, 7777, addr, NULL);
    if (!client)
        client = ogs_sbi_client_add(OpenAPI_uri_scheme_http, NULL, 7777, addr, NULL);
    ogs_assert(client);
    OGS_SBI_SETUP_CLIENT(service, client);
    ogs_freeaddrinfo(addr);
    return nf_instance;
}

/* The transactions of \p mbs_sess for the Namf_MBSBroadcast service that name \p nf_instance_id as the target of their discovery
 * and hold a request */
static int mbs_bc_requests_to(smf_mbs_sess_t *mbs_sess, const char *nf_instance_id)
{
    ogs_sbi_xact_t *xact = NULL;
    int count = 0;

    ogs_list_for_each(&mbs_sess->sbi.xact_list, xact)
        if (xact->service_name == OpenAPI_service_name_namf_mbs_bc && xact->request && xact->discovery_option &&
                xact->discovery_option->target_nf_instance_id && strcmp(xact->discovery_option->target_nf_instance_id, nf_instance_id) == 0)
            count++;
    return count;
}

/* The Creates that the MB-SMF sends to the AMFs it chose go out as requests of their own, each addressed to its instance.
 *
 * TS 23.247 V19.3.0 clause 7.3.1: “to the selected AMF(s) in parallel if the service type is broadcast service.”
 */
static void test_9f3c124ab999_the_creates_to_the_chosen_amfs_are_requests_of_their_own_to_each_instance(void)
{
    smf_mbs_sess_t *mbs_sess = session_for_tacs("000001", "000002");
    ogs_sbi_nf_instance_t *a, *b;
    smf_mbs_amf_t *amf;
    int bound = 0;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    a = add_reachable_mbs_amf("real-amf-a", "127.0.0.21", "000001");
    b = add_reachable_mbs_amf("real-amf-b", "127.0.0.22", "000002");

    CHECK(smf_mbs_create_first_context(mbs_sess) == OGS_OK);
    CHECK(ogs_list_count(&mbs_sess->amf_list) == 2);
    ogs_list_for_each(&mbs_sess->amf_list, amf)
        if (amf->nf_instance_id && amf->has_tai && !amf->mbs_context_ref)
            bound++;
    CHECK(bound == 2);
    CHECK(mbs_bc_requests_to(mbs_sess, "real-amf-a") == 1);
    CHECK(mbs_bc_requests_to(mbs_sess, "real-amf-b") == 1);

    ogs_sbi_xact_remove_all(&mbs_sess->sbi);
    smf_mbs_sess_release(mbs_sess);
    ogs_sbi_nf_instance_remove(a);
    ogs_sbi_nf_instance_remove(b);
}

/* TS 23.247 V18.8.0 cl. 7.1.1.2 step 11: "For broadcast communication, if no MBS FSA ID(s) have been received, the MB-SMF
 * selects MBS FSA ID(s) for the Broadcast MBS session based on local configuration." The configuration is smf.mbsFsaIds
 * (read from the test configuration: 00A001 and 00a002); TS 38.413 V18.8.0 cl. 9.3.5.3: at most 64 per MBS session. */
static void test_87a4403da91e_fsa_ids_from_configuration(void)
{
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();
    smf_mbs_fsa_id_t *fsa_id, *own;
    ogs_list_t saved = smf_self()->mbs_fsa_id_list;
    char id[8];
    int i, count;

    /* what smf.mbsFsaIds of the configuration gave, in order */
    count = 0;
    ogs_list_for_each(&smf_self()->mbs_fsa_id_list, fsa_id) {
        if (count == 0) CHECK(fsa_id->id.v == 0x00A001);
        if (count == 1) CHECK(fsa_id->id.v == 0x00A002);
        count++;
    }
    CHECK(count == 2);

    CHECK(mbs_sess != NULL);
    if (mbs_sess) {
        CHECK(ogs_list_empty(&mbs_sess->mbs_fsa_id_list));
        CHECK(smf_mbs_sess_select_fsa_ids(mbs_sess));
        count = 0;
        ogs_list_for_each(&mbs_sess->mbs_fsa_id_list, fsa_id) {
            if (count == 0) CHECK(fsa_id->id.v == 0x00A001);
            if (count == 1) CHECK(fsa_id->id.v == 0x00A002);
            count++;
        }
        CHECK(count == 2);
        /* the session's entries are its own: not the configuration's */
        fsa_id = ogs_list_first(&mbs_sess->mbs_fsa_id_list);
        CHECK(fsa_id && fsa_id != ogs_list_first(&smf_self()->mbs_fsa_id_list));

        /* a session that has some (those of the request) keeps them */
        CHECK(!smf_mbs_sess_select_fsa_ids(mbs_sess));
        CHECK(ogs_list_count(&mbs_sess->mbs_fsa_id_list) == 2);
        smf_mbs_sess_release(mbs_sess);
        mbs_sess = new_broadcast_session();
        own = ogs_calloc(1, sizeof(*own));
        own->id = ogs_uint24_from_string_hexadecimal((char *)"00ffff");
        ogs_list_add(&mbs_sess->mbs_fsa_id_list, own);
        CHECK(!smf_mbs_sess_select_fsa_ids(mbs_sess));
        CHECK(ogs_list_count(&mbs_sess->mbs_fsa_id_list) == 1 &&
                ((smf_mbs_fsa_id_t *)ogs_list_first(&mbs_sess->mbs_fsa_id_list))->id.v == 0x00ffff);
        smf_mbs_sess_release(mbs_sess);

        /* nothing configured: nothing selected */
        ogs_list_init(&smf_self()->mbs_fsa_id_list);
        mbs_sess = new_broadcast_session();
        CHECK(!smf_mbs_sess_select_fsa_ids(mbs_sess));
        CHECK(ogs_list_empty(&mbs_sess->mbs_fsa_id_list));
        smf_mbs_sess_release(mbs_sess);
        smf_self()->mbs_fsa_id_list = saved;
    }

    /* the Create handler's storing: the request's own, else the configured ones for a broadcast session only */
    {
        cJSON *json = cJSON_Parse("{\"serviceType\":\"BROADCAST\",\"mbsFsaIdList\":[\"00ffff\"]}");
        OpenAPI_ext_mbs_session_t *with_ids = OpenAPI_ext_mbs_session_parseFromJSON(json);

        cJSON_Delete(json);
        json = cJSON_Parse("{\"serviceType\":\"BROADCAST\"}");
        OpenAPI_ext_mbs_session_t *without = OpenAPI_ext_mbs_session_parseFromJSON(json);
        cJSON_Delete(json);
        CHECK(with_ids && without);
        mbs_sess = new_broadcast_session();
        if (mbs_sess && with_ids && without) {
            smf_nmbsmf_take_fsa_ids(mbs_sess, with_ids, false);
            CHECK(ogs_list_count(&mbs_sess->mbs_fsa_id_list) == 1 &&
                    ((smf_mbs_fsa_id_t *)ogs_list_first(&mbs_sess->mbs_fsa_id_list))->id.v == 0x00ffff);
            smf_nmbsmf_take_fsa_ids(mbs_sess, without, false);
            CHECK(ogs_list_count(&mbs_sess->mbs_fsa_id_list) == 2 &&
                    ((smf_mbs_fsa_id_t *)ogs_list_first(&mbs_sess->mbs_fsa_id_list))->id.v == 0x00A001);
            smf_nmbsmf_take_fsa_ids(mbs_sess, without, true);
            CHECK(ogs_list_empty(&mbs_sess->mbs_fsa_id_list));
        }
        if (mbs_sess) smf_mbs_sess_release(mbs_sess);
        if (with_ids) OpenAPI_ext_mbs_session_free(with_ids);
        if (without) OpenAPI_ext_mbs_session_free(without);
    }

    /* an entry of the configuration is six hexadecimal digits, once, and at most 64 of them */
    CHECK(!smf_mbs_fsa_id_configure(NULL));
    CHECK(!smf_mbs_fsa_id_configure("12345"));
    CHECK(!smf_mbs_fsa_id_configure("1234567"));
    CHECK(!smf_mbs_fsa_id_configure("12345g"));
    CHECK(!smf_mbs_fsa_id_configure("00A001"));
    CHECK(!smf_mbs_fsa_id_configure("00a001"));
    CHECK(ogs_list_count(&smf_self()->mbs_fsa_id_list) == 2);
    for (i = 3; i <= SMF_MBS_MAX_FSA_IDS; i++) {
        snprintf(id, sizeof(id), "00B%03X", i);
        CHECK(smf_mbs_fsa_id_configure(id));
    }
    CHECK(ogs_list_count(&smf_self()->mbs_fsa_id_list) == SMF_MBS_MAX_FSA_IDS);
    CHECK(!smf_mbs_fsa_id_configure("00C000"));
    CHECK(ogs_list_count(&smf_self()->mbs_fsa_id_list) == SMF_MBS_MAX_FSA_IDS);
    /* back to the two of the configuration */
    for (i = SMF_MBS_MAX_FSA_IDS; i > 2; i--) {
        fsa_id = ogs_list_last(&smf_self()->mbs_fsa_id_list);
        ogs_list_remove(&smf_self()->mbs_fsa_id_list, fsa_id);
        ogs_free(fsa_id);
    }
    CHECK(ogs_list_count(&smf_self()->mbs_fsa_id_list) == 2);
}

/* Case 003f02f96f38 (the TMGI of another MB-SMF is accepted), from these two clauses.
 * TS 29.532 V18.6.0 cl. 5.3.2.2.1: "For a location dependent broadcast MBS session, based on operator's
 * policy, the MB-SMF shall accept a TMGI value allocated by another MB-SMF."; TS 23.247 V19.3.0 cl. 7.3.4: "an MB-SMF shall
 * accept TMGIs allocated by other MB-SMF." The policy is smf.mbsAcceptForeignTmgi; the test configuration has no such key,
 * so the MB-SMF accepts by default and the operator may refuse. */
static void test_7aa3b372431f_7ef87193ede2_foreign_tmgi(void)
{
    static const char loc_dep[] = "{\"serviceType\":\"BROADCAST\",\"locationDependent\":true}";
    static const char not_loc_dep[] = "{\"serviceType\":\"BROADCAST\"}";
    OpenAPI_ext_mbs_session_t *dep, *plain;
    ogs_tmgi_t received, *tmgi = NULL, *found, *filler[2048];
    ogs_plmn_id_t plmn;
    cJSON *json;
    int count = smf_tmgi_count(), nfill = 0, i;
    bool invalid = false;

    json = cJSON_Parse(loc_dep);
    dep = OpenAPI_ext_mbs_session_parseFromJSON(json);
    cJSON_Delete(json);
    json = cJSON_Parse(not_loc_dep);
    plain = OpenAPI_ext_mbs_session_parseFromJSON(json);
    cJSON_Delete(json);
    CHECK(dep && plain);
    if (!dep || !plain) return;

    ogs_plmn_id_build(&plmn, 1, 1, 2);
    memset(&received, 0, sizeof(received));
    received.mbs_service_id = (char *)"0dEaD1";
    memcpy(&received.plmn_id, &plmn, sizeof(plmn));

    /* the configuration of the test has no key: the default is to accept */
    CHECK(smf_mbs_accepts_foreign_tmgi());
    CHECK(smf_tmgi_find_by_tmgi(&received) == NULL);

    /* not for a session that is not location dependent, nor a multicast one, nor with the policy off */
    CHECK(smf_nmbsmf_accept_foreign_tmgi(plain, &received, false, &tmgi) == SMF_NMBSMF_FOREIGN_TMGI_NOT_ACCEPTED);
    CHECK(smf_nmbsmf_accept_foreign_tmgi(dep, &received, true, &tmgi) == SMF_NMBSMF_FOREIGN_TMGI_NOT_ACCEPTED);
    CHECK(smf_mbs_foreign_tmgi_configure("false") && !smf_mbs_accepts_foreign_tmgi());
    CHECK(smf_nmbsmf_accept_foreign_tmgi(dep, &received, false, &tmgi) == SMF_NMBSMF_FOREIGN_TMGI_NOT_ACCEPTED);
    CHECK(tmgi == NULL && smf_tmgi_count() == count && smf_tmgi_find_by_tmgi(&received) == NULL);
    CHECK(!smf_mbs_foreign_tmgi_configure("yes") && !smf_mbs_foreign_tmgi_configure(NULL) &&
            !smf_mbs_accepts_foreign_tmgi());
    CHECK(smf_mbs_foreign_tmgi_configure("true") && smf_mbs_accepts_foreign_tmgi());

    /* accepted: the TMGI is one of this MB-SMF's, with the service ID and PLMN received and no expiration time */
    CHECK(smf_nmbsmf_accept_foreign_tmgi(dep, &received, false, &tmgi) == SMF_NMBSMF_FOREIGN_TMGI_ACCEPTED);
    CHECK(tmgi && smf_tmgi_count() == count + 1);
    found = smf_tmgi_find_by_tmgi(&received);
    CHECK(found == tmgi);
    if (tmgi) {
        CHECK_STR("0dEaD1", tmgi->mbs_service_id);
        CHECK(tmgi->mbs_service_id != received.mbs_service_id);
        CHECK(ogs_plmn_id_mcc(&tmgi->plmn_id) == 1 && ogs_plmn_id_mnc(&tmgi->plmn_id) == 1 &&
                ogs_plmn_id_mnc_len(&tmgi->plmn_id) == 2);
        CHECK(tmgi->expiration_time == NULL && !smf_tmgi_is_expired(tmgi));
        /* a TMGI of this MB-SMF is not picked again for another allocation */
        {
            char *id = smf_tmgi_pick_mbs_service_id(&smf_self()->tmgi_list, &plmn, 0x0DEAD1);
            CHECK_STR("0DEAD2", id);
            if (id) ogs_free(id);
        }
        smf_tmgi_deallocate(tmgi);
    }
    CHECK(smf_tmgi_count() == count && smf_tmgi_find_by_tmgi(&received) == NULL);

    /* it goes with the session made with it (the Create takes it as allocated for the session) */
    CHECK(smf_nmbsmf_accept_foreign_tmgi(dep, &received, false, &tmgi) == SMF_NMBSMF_FOREIGN_TMGI_ACCEPTED);
    if (tmgi) {
        smf_mbs_sess_create_result_e result;
        smf_mbs_sess_t *sess = smf_mbs_sess_create(tmgi, true, NULL, "BROADCAST", NULL, NULL, true, &result);

        CHECK(sess != NULL);
        CHECK(smf_tmgi_count() == count + 1 && smf_tmgi_find_by_tmgi(&received) == tmgi);
        if (sess) smf_mbs_sess_release(sess);
        else smf_tmgi_deallocate(tmgi);
    }
    CHECK(smf_tmgi_count() == count && smf_tmgi_find_by_tmgi(&received) == NULL);

    /* a service ID that is not six hexadecimal digits */
    received.mbs_service_id = (char *)"0dEaD";
    CHECK(smf_nmbsmf_accept_foreign_tmgi(dep, &received, false, &tmgi) == SMF_NMBSMF_FOREIGN_TMGI_INVALID);
    received.mbs_service_id = (char *)"0dEaD1F";
    CHECK(smf_nmbsmf_accept_foreign_tmgi(dep, &received, false, &tmgi) == SMF_NMBSMF_FOREIGN_TMGI_INVALID);
    received.mbs_service_id = (char *)"0dEaDg";
    CHECK(smf_nmbsmf_accept_foreign_tmgi(dep, &received, false, &tmgi) == SMF_NMBSMF_FOREIGN_TMGI_INVALID);
    CHECK(smf_tmgi_add_foreign(&received, &invalid) == NULL && invalid);
    CHECK(smf_tmgi_count() == count);

    /* the pool of TMGIs is full */
    received.mbs_service_id = (char *)"0dEaD1";
    while (nfill < 2048) {
        char *expiration = smf_tmgi_gen_expiration_time(60);
        filler[nfill] = smf_tmgi_allocate(expiration);
        ogs_free(expiration);
        if (!filler[nfill]) break;
        nfill++;
    }
    CHECK(nfill > 0 && nfill < 2048);
    CHECK(smf_nmbsmf_accept_foreign_tmgi(dep, &received, false, &tmgi) == SMF_NMBSMF_FOREIGN_TMGI_NO_ROOM);
    CHECK(smf_tmgi_add_foreign(&received, &invalid) == NULL && !invalid);
    for (i = 0; i < nfill; i++)
        smf_tmgi_deallocate(filler[i]);
    CHECK(smf_tmgi_count() == count);

    OpenAPI_ext_mbs_session_free(dep);
    OpenAPI_ext_mbs_session_free(plain);
}

/*
 * TS 23.247 V19.3.0 clause 6.18: “The MB-SMF should be able to accept MBS session creation with TMGIs without prior allocation of those TMGIs.”
 * The NOTE 3 of that clause:
 * TS 23.247 V19.3.0 clause 6.18: “The AFs are configured with TMGIs that are mapped to each other in NG-RAN, and the MB-SMF includes those TMGIs in the NF profile it registers at the NRF, and does not allocate those TMGIs to other MBS services.”
 * The TMGIs are those of smf.mbsAssociatedTmgi. A Create of a broadcast MBS session, location dependent or not, with one of them is
 * accepted without allocation; they are never allocated to other services; any other TMGI that no allocation made is still unknown
 * to a session that is not location dependent (TS 29.532 V19.3.0 clause 6.2.7.3: UNKNOWN_TMGI).
 */
static void test_24e53bf210ef_a_configured_tmgi_is_accepted_without_allocation(void)
{
    static const char loc_dep[] = "{\"serviceType\":\"BROADCAST\",\"locationDependent\":true}";
    static const char not_loc_dep[] = "{\"serviceType\":\"BROADCAST\"}";
    OpenAPI_ext_mbs_session_t *dep, *plain;
    ogs_tmgi_t received, other, *tmgi = NULL;
    ogs_plmn_id_t plmn;
    cJSON *json;
    int count = smf_tmgi_count();
    char *id;

    json = cJSON_Parse(loc_dep);
    dep = OpenAPI_ext_mbs_session_parseFromJSON(json);
    cJSON_Delete(json);
    json = cJSON_Parse(not_loc_dep);
    plain = OpenAPI_ext_mbs_session_parseFromJSON(json);
    cJSON_Delete(json);
    CHECK(dep && plain);
    if (!dep || !plain) return;

    ogs_plmn_id_build(&plmn, 1, 1, 2);
    memset(&received, 0, sizeof(received));
    received.mbs_service_id = (char *)"0A0B0C";
    memcpy(&received.plmn_id, &plmn, sizeof(plmn));
    other = received;
    other.mbs_service_id = (char *)"0A0B0D";

    /* none is configured: the TMGI of a session that is not location dependent is not accepted (the policy is on) */
    CHECK(smf_mbs_accepts_foreign_tmgi());
    CHECK(!smf_mbs_tmgi_is_associated(&received));
    CHECK(smf_nmbsmf_accept_foreign_tmgi(plain, &received, false, &tmgi) == SMF_NMBSMF_FOREIGN_TMGI_NOT_ACCEPTED);

    /* what the configuration takes: the service ID alone (the PLMN of the MB-SMF), or the PLMN, a dash and the service ID */
    CHECK(!smf_mbs_associated_tmgi_configure(NULL) && !smf_mbs_associated_tmgi_configure("") &&
            !smf_mbs_associated_tmgi_configure("0A0B0") && !smf_mbs_associated_tmgi_configure("0A0B0CD") &&
            !smf_mbs_associated_tmgi_configure("0A0B0G") && !smf_mbs_associated_tmgi_configure("0101-0A0B0C") &&
            !smf_mbs_associated_tmgi_configure("0010x-0A0B0C") && !smf_mbs_associated_tmgi_configure("00101-0A0B0"));
    CHECK(smf_mbs_associated_tmgi_configure("0a0b0c"));
    CHECK(!smf_mbs_associated_tmgi_configure("0A0B0C"));           /* the same one twice */
    CHECK(smf_mbs_associated_tmgi_configure("99999-000001"));
    CHECK(smf_mbs_associated_tmgi_configure("310260-000002"));

    CHECK(smf_mbs_tmgi_is_associated(&received));
    received.mbs_service_id = (char *)"0a0b0C";                   /* the case of the digits makes no difference */
    CHECK(smf_mbs_tmgi_is_associated(&received));
    received.mbs_service_id = (char *)"0A0B0C";
    other.mbs_service_id = (char *)"0A0B0D";
    CHECK(!smf_mbs_tmgi_is_associated(&other));
    received.mbs_service_id = (char *)"000001";
    CHECK(!smf_mbs_tmgi_is_associated(&received));                 /* the PLMN is 001 01, the entry has 999 99 */
    ogs_plmn_id_build(&received.plmn_id, 999, 99, 2);
    CHECK(smf_mbs_tmgi_is_associated(&received));
    received.mbs_service_id = (char *)"000002";
    ogs_plmn_id_build(&received.plmn_id, 310, 260, 3);
    CHECK(smf_mbs_tmgi_is_associated(&received));
    ogs_plmn_id_build(&received.plmn_id, 310, 26, 2);
    CHECK(!smf_mbs_tmgi_is_associated(&received));                 /* the length of the MNC tells the PLMNs apart */
    received.mbs_service_id = (char *)"000001";
    ogs_plmn_id_build(&received.plmn_id, 999, 99, 2);
    CHECK(smf_mbs_tmgi_is_associated(&received));
    CHECK(smf_mbs_associated_tmgi_configure("00101-000003"));      /* PLMN 001 01 (two digits) */
    received.mbs_service_id = (char *)"000003";
    ogs_plmn_id_build(&received.plmn_id, 1, 1, 2);
    CHECK(smf_mbs_tmgi_is_associated(&received));
    ogs_plmn_id_build(&received.plmn_id, 1, 1, 3);                 /* PLMN 001 001 (three digits) has the same MNC value */
    CHECK(!smf_mbs_tmgi_is_associated(&received));
    received.mbs_service_id = (char *)"0A0B0C";
    memcpy(&received.plmn_id, &plmn, sizeof(plmn));

    /* accepted for a session that is not location dependent, and for one that is, whatever the policy of the foreign TMGIs */
    CHECK(smf_nmbsmf_accept_foreign_tmgi(plain, &received, false, &tmgi) == SMF_NMBSMF_FOREIGN_TMGI_ACCEPTED);
    CHECK(tmgi != NULL && smf_tmgi_count() == count + 1);
    if (tmgi) {
        CHECK_STR("0A0B0C", tmgi->mbs_service_id);
        CHECK(tmgi->expiration_time == NULL && !smf_tmgi_is_expired(tmgi));
        smf_tmgi_deallocate(tmgi);
    }
    tmgi = NULL;
    CHECK(smf_mbs_foreign_tmgi_configure("false"));
    CHECK(smf_nmbsmf_accept_foreign_tmgi(plain, &received, false, &tmgi) == SMF_NMBSMF_FOREIGN_TMGI_ACCEPTED);
    if (tmgi) smf_tmgi_deallocate(tmgi);
    tmgi = NULL;
    CHECK(smf_nmbsmf_accept_foreign_tmgi(dep, &received, false, &tmgi) == SMF_NMBSMF_FOREIGN_TMGI_ACCEPTED);
    if (tmgi) smf_tmgi_deallocate(tmgi);
    tmgi = NULL;
    CHECK(smf_mbs_foreign_tmgi_configure("true"));
    CHECK(smf_tmgi_count() == count);

    /* not for a multicast session (the sentence is about broadcast MBS sessions), and not for a TMGI that is not configured */
    CHECK(smf_nmbsmf_accept_foreign_tmgi(plain, &received, true, &tmgi) == SMF_NMBSMF_FOREIGN_TMGI_NOT_ACCEPTED);
    CHECK(smf_nmbsmf_accept_foreign_tmgi(plain, &other, false, &tmgi) == SMF_NMBSMF_FOREIGN_TMGI_NOT_ACCEPTED);
    CHECK(tmgi == NULL && smf_tmgi_count() == count);

    /* a configured TMGI is not allocated to another service */
    id = smf_tmgi_pick_mbs_service_id(&smf_self()->tmgi_list, &plmn, 0x0A0B0C);
    CHECK_STR("0A0B0D", id);
    if (id) ogs_free(id);
    id = smf_tmgi_pick_mbs_service_id(&smf_self()->tmgi_list, &plmn, 0x0A0B0D);
    CHECK_STR("0A0B0D", id);
    if (id) ogs_free(id);
    /* the one of another PLMN does not hold the ID of this PLMN back (an entry names its PLMN) */
    id = smf_tmgi_pick_mbs_service_id(&smf_self()->tmgi_list, &plmn, 0x000001);
    CHECK_STR("000001", id);
    if (id) ogs_free(id);
    ogs_plmn_id_build(&plmn, 999, 99, 2);
    id = smf_tmgi_pick_mbs_service_id(&smf_self()->tmgi_list, &plmn, 0x000001);
    CHECK_STR("000002", id);                                        /* 000001 is held back here, 000002 is of the other PLMN */
    if (id) ogs_free(id);

    smf_mbs_associated_tmgi_reset();
    ogs_plmn_id_build(&plmn, 1, 1, 2);
    CHECK(!smf_mbs_tmgi_is_associated(&received));
    id = smf_tmgi_pick_mbs_service_id(&smf_self()->tmgi_list, &plmn, 0x0A0B0C);
    CHECK_STR("0A0B0C", id);
    if (id) ogs_free(id);

    /* the number of TMGIs that the profile at the NRF has room for */
    {
        char text[16];
        int i, added = 0;

        for (i = 0; i < 20; i++) {
            snprintf(text, sizeof(text), "99999-%06X", i + 16);
            if (smf_mbs_associated_tmgi_configure(text))
                added++;
        }
        CHECK(added == SMF_MBS_MAX_ASSOCIATED_TMGI);
        smf_mbs_associated_tmgi_reset();
    }

    OpenAPI_ext_mbs_session_free(dep);
    OpenAPI_ext_mbs_session_free(plain);
}

/* TS 29.571 V18.12.0 MbsFsaId, pattern '^[A-Fa-f0-9]{6}$' (Create and Update check the entries alike) */
static void test_33237fddcb41_fsa_id_pattern(void)
{
    CHECK(smf_mbs_fsa_id_is_valid("000001") && smf_mbs_fsa_id_is_valid("aBcDeF") && smf_mbs_fsa_id_is_valid("0A1b2C"));
    CHECK(!smf_mbs_fsa_id_is_valid(NULL) && !smf_mbs_fsa_id_is_valid("") && !smf_mbs_fsa_id_is_valid("00001") &&
            !smf_mbs_fsa_id_is_valid("0000001") && !smf_mbs_fsa_id_is_valid("00000g") &&
            !smf_mbs_fsa_id_is_valid("0000 1") && !smf_mbs_fsa_id_is_valid("0x0001"));
}

/* TS 29.244 V18.10.0 clause 8.2.209: flags (bit 1 V4, bit 2 V6, bit 3 CH), UDP Port, the address the set flag names */
static void test_local_ingress_tunnel_answer(void)
{
    static const uint8_t v4[] = { 0x01, 0x0f, 0xa0, 10, 9, 9, 9 };
    static const uint8_t v6[] = { 0x02, 0x0f, 0xa0, 0x20, 0x01, 0xd, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 };
    static const uint8_t both[] = { 0x03, 0x0f, 0xa0, 10, 9, 9, 9, 0x20, 0x01, 0xd, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 };
    static const uint8_t short_v4[] = { 0x01, 0x0f, 0xa0, 10, 9 };
    static const uint8_t long_v4[] = { 0x01, 0x0f, 0xa0, 10, 9, 9, 9, 0 };
    static const uint8_t no_addr[] = { 0x04, 0x0f, 0xa0 };
    static const uint8_t flags_only[] = { 0x01 };
    ogs_tlv_octet_t ie;

    memset(&ie, 0, sizeof(ie));
    ie.presence = 1;
    ie.data = (void *)v4; ie.len = sizeof(v4);
    CHECK(smf_n4mb_local_ingress_tunnel_is_valid(&ie));
    ie.data = (void *)v6; ie.len = sizeof(v6);
    CHECK(smf_n4mb_local_ingress_tunnel_is_valid(&ie));
    ie.data = (void *)both; ie.len = sizeof(both);
    CHECK(!smf_n4mb_local_ingress_tunnel_is_valid(&ie)); /* "Only one of the V4 and V6 flags shall be set" */
    ie.data = (void *)short_v4; ie.len = sizeof(short_v4);
    CHECK(!smf_n4mb_local_ingress_tunnel_is_valid(&ie));
    ie.data = (void *)long_v4; ie.len = sizeof(long_v4);
    CHECK(!smf_n4mb_local_ingress_tunnel_is_valid(&ie));
    ie.data = (void *)no_addr; ie.len = sizeof(no_addr);
    CHECK(!smf_n4mb_local_ingress_tunnel_is_valid(&ie));
    ie.data = (void *)flags_only; ie.len = sizeof(flags_only);
    CHECK(!smf_n4mb_local_ingress_tunnel_is_valid(&ie));
    ie.data = NULL; ie.len = 0;
    CHECK(!smf_n4mb_local_ingress_tunnel_is_valid(&ie) && !smf_n4mb_local_ingress_tunnel_is_valid(NULL));
}

/* TS 38.413 V18.10.0 clause 9.3.2.15: location independent: Shared NG-U Multicast TNL Information; location
 * dependent: a list whose item has the MBS Area Session ID and the Shared NG-U Multicast TNL Information */
static void test_session_tnl_info_arms(void)
{
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();
    int pass;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    mbs_sess->ll_ssm.dest_ip_addr.ipv4 = 1;
    mbs_sess->ll_ssm.dest_ip_addr.len = OGS_IPV4_LEN;
    mbs_sess->ll_ssm.dest_ip_addr.addr = htonl(0xe8010203);
    mbs_sess->ll_ssm.src_ip_addr.ipv4 = 1;
    mbs_sess->ll_ssm.src_ip_addr.len = OGS_IPV4_LEN;
    mbs_sess->ll_ssm.src_ip_addr.addr = htonl(0x0a000001);
    mbs_sess->c_teid = 0x01020304;

    for (pass = 0; pass < 2; pass++) {
        ogs_pkbuf_t *pkbuf;
        NGAP_MBSSessionSetupOrModRequestTransfer_t message;
        int i, found = 0;

        if (pass == 1) {
            mbs_sess->location_dependent = true;
            mbs_sess->area_session_id = 9;
        }
        pkbuf = ngap_build_mbs_session_setup_or_modification_request_transfer(mbs_sess);
        CHECK(pkbuf != NULL);
        if (!pkbuf) continue;
        memset(&message, 0, sizeof(message));
        CHECK(ogs_asn_decode(&asn_DEF_NGAP_MBSSessionSetupOrModRequestTransfer, &message, sizeof(message), pkbuf) ==
                OGS_OK);
        for (i = 0; i < OGS_ASN_LIST_COUNT(message.protocolIEs); i++) {
            NGAP_MBSSessionSetupOrModRequestTransferIEs_t *ie = OGS_ASN_LIST_GET(message.protocolIEs, i);
            NGAP_MBS_SessionTNLInfo5GC_t *tnl;
            NGAP_SharedNGU_MulticastTNLInformation_t *shared = NULL;

            if (ie->id != NGAP_ProtocolIE_ID_id_MBS_SessionTNLInfo5GC)
                continue;
            found++;
            tnl = ie->value.choice.MBS_SessionTNLInfo5GC;
            if (pass == 0) {
                CHECK(tnl->present == NGAP_MBS_SessionTNLInfo5GC_PR_locationindependent);
                shared = tnl->choice.locationindependent;
            } else {
                CHECK(tnl->present == NGAP_MBS_SessionTNLInfo5GC_PR_locationdependent);
                CHECK(tnl->choice.locationdependent && tnl->choice.locationdependent->list.count == 1);
                if (tnl->choice.locationdependent && tnl->choice.locationdependent->list.count == 1) {
                    CHECK(tnl->choice.locationdependent->list.array[0]->mBS_AreaSessionID == 9);
                    shared = tnl->choice.locationdependent->list.array[0]->sharedNGU_MulticastTNLInformation;
                }
            }
            CHECK(shared != NULL);
            if (shared) {
                CHECK(shared->gTP_TEID.size == 4 && shared->gTP_TEID.buf[3] == 0x04 && shared->gTP_TEID.buf[0] == 0x01);
                CHECK(shared->iP_MulticastAddress.size == 4 && shared->iP_MulticastAddress.buf[0] == 0xe8);
            }
        }
        CHECK(found == 1);
        ogs_asn_free(&asn_DEF_NGAP_MBSSessionSetupOrModRequestTransfer, &message);
        ogs_pkbuf_free(pkbuf);
    }

    mbs_sess->location_dependent = false;
    smf_mbs_sess_release(mbs_sess);
}

/* TS 23.247 V18.8.0 clause 7.1.3, MB-UPF selection: the round robin advances over the associated PFCP peers, and a
 * peer that serves the DNN of the session is preferred (the DNN criterion of the UPF selection of PDU sessions) */
static void test_mb_upf_selection(void)
{
    ogs_pfcp_node_t n[3];
    char *dnn_b = (char *)"mbs-b";
    smf_mbs_sess_t *a = new_broadcast_session(), *b = new_broadcast_session();
    ogs_pfcp_node_t *saved = ogs_pfcp_self()->pfcp_node;
    int i, round;
    ogs_pfcp_node_t *picked[6];

    CHECK(a != NULL && b != NULL);
    if (!a || !b) return;
    memset(n, 0, sizeof(n));
    for (i = 0; i < 3; i++) {
        n[i].sm.state = (ogs_fsm_handler_t)smf_pfcp_state_associated;
        ogs_list_add(&ogs_pfcp_self()->pfcp_peer_list, &n[i]);
    }
    n[1].num_of_dnn = 1;
    n[1].dnn[0] = dnn_b;
    ogs_pfcp_self()->pfcp_node = NULL;

    /* no DNN: the peers in turn, round and round */
    for (round = 0; round < 6; round++) {
        smf_mbs_sess_select_upf(a);
        picked[round] = a->pfcp_node;
    }
    CHECK(picked[0] != picked[1] && picked[1] != picked[2] && picked[0] != picked[2]);
    CHECK(picked[0] == picked[3] && picked[1] == picked[4] && picked[2] == picked[5]);

    /* a DNN a peer serves: that peer, every time */
    if (b->dnn) ogs_free(b->dnn);
    b->dnn = ogs_strdup("MBS-B");
    for (round = 0; round < 3; round++) {
        smf_mbs_sess_select_upf(b);
        CHECK(b->pfcp_node == &n[1]);
    }

    /* a node that is not associated is passed over */
    n[1].sm.state = NULL;
    smf_mbs_sess_select_upf(b);
    CHECK(b->pfcp_node != &n[1]);

    for (i = 0; i < 3; i++)
        ogs_list_remove(&ogs_pfcp_self()->pfcp_peer_list, &n[i]);
    ogs_pfcp_self()->pfcp_node = saved;
    a->pfcp_node = NULL;
    b->pfcp_node = NULL;
    smf_mbs_sess_release(a);
    smf_mbs_sess_release(b);
}

/*
 * The MB-UPF is selected by the MBS service area too: a UPF whose configuration has TACs or NR cell IDs of the area is preferred, round
 * robin among them, and a session whose area no UPF configuration names is selected as before.
 *
 * TS 23.247 V19.3.0 clause 7.3.4: “The MB-SMF may select the MB-UPF based on the MBS service area.”
 *
 * TS 23.247 V19.3.0 clause 7.2.4.2.0: “The MB-SMF may select the MB-UPF based on the MBS service area.”
 */
static void test_50541ee9eb58_mb_upf_is_selected_by_the_service_area(void)
{
    ogs_pfcp_node_t n[3];
    ogs_pfcp_node_t *saved = ogs_pfcp_self()->pfcp_node;
    smf_mbs_sess_t *by_tac = make_session(NULL, "{\"taiList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"000002\"}]}");
    smf_mbs_sess_t *by_cell = make_session(NULL, "{\"ncgiList\":[{\"tai\":{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},"
            "\"tac\":\"000007\"},\"cellList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"nrCellId\":\"000000010\"}]}]}");
    smf_mbs_sess_t *elsewhere = make_session(NULL, "{\"taiList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"000063\"}]}");
    int i, round, others = 0;

    CHECK(by_tac && by_cell && elsewhere);
    if (!by_tac || !by_cell || !elsewhere) return;
    memset(n, 0, sizeof(n));
    for (i = 0; i < 3; i++) {
        n[i].sm.state = (ogs_fsm_handler_t)smf_pfcp_state_associated;
        ogs_list_add(&ogs_pfcp_self()->pfcp_peer_list, &n[i]);
    }
    n[0].num_of_tac = 1;
    n[0].tac[0] = 5;
    n[1].num_of_tac = 1;
    n[1].tac[0] = 2;
    n[2].num_of_nr_cell_id = 1;
    n[2].nr_cell_id[0] = 0x10;
    ogs_pfcp_self()->pfcp_node = NULL;

    /* a TAC of the area: the UPF with that TAC, every time; a cell of the area: the UPF with that cell */
    for (round = 0; round < 3; round++) {
        smf_mbs_sess_select_upf(by_tac);
        CHECK(by_tac->pfcp_node == &n[1]);
        smf_mbs_sess_select_upf(by_cell);
        CHECK(by_cell->pfcp_node == &n[2]);
    }

    /* an area that no UPF names: any associated UPF, in turn as before */
    for (round = 0; round < 6; round++) {
        smf_mbs_sess_select_upf(elsewhere);
        others += (elsewhere->pfcp_node == &n[0]) + (elsewhere->pfcp_node == &n[1]) + (elsewhere->pfcp_node == &n[2]);
    }
    CHECK(others == 6);

    for (i = 0; i < 3; i++)
        ogs_list_remove(&ogs_pfcp_self()->pfcp_peer_list, &n[i]);
    ogs_pfcp_self()->pfcp_node = saved;
    by_tac->pfcp_node = NULL;
    by_cell->pfcp_node = NULL;
    elsewhere->pfcp_node = NULL;
    smf_mbs_sess_release(by_tac);
    smf_mbs_sess_release(by_cell);
    smf_mbs_sess_release(elsewhere);
}

/* The MBS service area of the session: the TAIs (hexadecimal TACs, as the MbsServiceArea has them) and cells of the JSON */
static void select_area_set(smf_mbs_sess_t *mbs_sess, const char *text)
{
    cJSON *json = cJSON_Parse(text);
    OpenAPI_mbs_service_area_t *api_area = OpenAPI_mbs_service_area_parseFromJSON(json);

    cJSON_Delete(json);
    if (mbs_sess->mbs_service_area) {
        ogs_mbs_service_area_free(mbs_sess->mbs_service_area);
        mbs_sess->mbs_service_area = NULL;
    }
    CHECK(api_area != NULL && smf_mbs_service_area_from_openapi(api_area, &mbs_sess->mbs_service_area));
    OpenAPI_mbs_service_area_free(api_area);
}

/* How often each of the nodes is the selected one in \p rounds selections for the session */
static void select_area_count(smf_mbs_sess_t *mbs_sess, ogs_pfcp_node_t *nodes, int num_nodes, int rounds, int *picked)
{
    int i, round;

    memset(picked, 0, num_nodes * sizeof(*picked));
    for (round = 0; round < rounds; round++) {
        smf_mbs_sess_select_upf(mbs_sess);
        for (i = 0; i < num_nodes; i++)
            if (mbs_sess->pfcp_node == &nodes[i])
                picked[i]++;
    }
}

/*
 * Case 7ba40fb27217.
 * TS 23.247 V19.3.0 clause 7.1.3: “For the local Broadcast/Multicast MBS session and location dependent MBS session, the service area is taken into consideration for MB-UPF selection.”
 * TS 29.571 V19.8.0 clause 5.9.4.6: “In a scenario where an MB-UPF covers a small service area (i.e. a list of TAIs that is a subset of the MBS service area), the MB-SMF needs to find other MB-UPF(s) to cover the whole MBS service area for the MBS session.”
 *
 * The TACs and the NR cells of a node of the UPF configuration are what the MB-UPF serves (a node with none serves any area): a session is given
 * a node that serves every TAI of its service area (the TAIs and those of the cells), the one that has TACs or cells before the one that has
 * none, and the one that serves the DNN as well first of all; then a node that serves a part of the area (a TAC or NR cell of it, case
 * 50541ee9eb58); then any associated node as before.
 */
static void test_7ba40fb27217_a89ff14a84fb_mb_upf_selection_by_service_area(void)
{
    static const char *area_tac_1_2 = "{\"taiList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"1\"},"
        "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"2\"}]}";
    static const char *area_tac_3 = "{\"taiList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"3\"}]}";
    static const char *area_tac_1_3 = "{\"taiList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"1\"},"
        "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"3\"}]}";
    static const char *area_tac_7 = "{\"taiList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"7\"}]}";
    static const char *area_cell_tac_3 = "{\"ncgiList\":[{\"tai\":{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"3\"},"
        "\"cellList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"nrCellId\":\"000000001\"}]}]}";
    static const char *area_cell_tac_8 = "{\"ncgiList\":[{\"tai\":{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"8\"},"
        "\"cellList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"nrCellId\":\"000000020\"}]}]}";
    ogs_pfcp_node_t n[3];
    char *dnn_x = (char *)"mbs-x";
    smf_mbs_sess_t *s = new_broadcast_session();
    ogs_pfcp_node_t *saved = ogs_pfcp_self()->pfcp_node;
    int i, picked[3];

    CHECK(s != NULL);
    if (!s) return;
    memset(n, 0, sizeof(n));
    for (i = 0; i < 3; i++) {
        n[i].sm.state = (ogs_fsm_handler_t)smf_pfcp_state_associated;
        ogs_list_add(&ogs_pfcp_self()->pfcp_peer_list, &n[i]);
    }
    /* the first serves TAC 1 and 2, the second TAC 3, the third has no TAC */
    n[0].num_of_tac = 2; n[0].tac[0] = 1; n[0].tac[1] = 2;
    n[1].num_of_tac = 1; n[1].tac[0] = 3;
    ogs_pfcp_self()->pfcp_node = NULL;
    if (s->dnn) ogs_free(s->dnn);
    s->dnn = ogs_strdup("mbs-x");

    /* TAC 1 and 2: the first node, not the second, and not the one without TAC before it */
    select_area_set(s, area_tac_1_2);
    select_area_count(s, n, 3, 6, picked);
    CHECK(picked[0] == 6 && picked[1] == 0 && picked[2] == 0);

    /* TAC 3, also as the TAC of the cell of a cell list: the second node */
    select_area_set(s, area_tac_3);
    select_area_count(s, n, 3, 6, picked);
    CHECK(picked[0] == 0 && picked[1] == 6 && picked[2] == 0);
    select_area_set(s, area_cell_tac_3);
    select_area_count(s, n, 3, 6, picked);
    CHECK(picked[0] == 0 && picked[1] == 6 && picked[2] == 0);

    /* TAC 1 and 3: no node with TACs serves both, the one without TAC does */
    select_area_set(s, area_tac_1_3);
    select_area_count(s, n, 3, 6, picked);
    CHECK(picked[0] == 0 && picked[1] == 0 && picked[2] == 6);

    /* the third serves TAC 9 only now: no node serves TAC 1 and 3, those that serve one of them are taken in turn (case 50541ee9eb58) */
    n[2].num_of_tac = 1; n[2].tac[0] = 9;
    select_area_count(s, n, 3, 6, picked);
    CHECK(picked[0] == 3 && picked[1] == 3 && picked[2] == 0);
    /* and an area that no node names at all is given to any associated node in turn, as before */
    select_area_set(s, area_tac_7);
    select_area_count(s, n, 3, 6, picked);
    CHECK(picked[0] == 2 && picked[1] == 2 && picked[2] == 2);

    /* the cells of a TAI that the node does not have the TAC of: the node that has all of them serves the area */
    n[2].num_of_tac = 0; n[2].num_of_nr_cell_id = 1; n[2].nr_cell_id[0] = 0x20;
    select_area_set(s, area_cell_tac_8);
    select_area_count(s, n, 3, 6, picked);
    CHECK(picked[0] == 0 && picked[1] == 0 && picked[2] == 6);
    n[2].num_of_nr_cell_id = 0;

    /* the node that serves the DNN as well comes first of all: the third serves the DNN, and any area as it has no TAC */
    n[2].num_of_dnn = 1; n[2].dnn[0] = dnn_x;
    select_area_set(s, area_tac_1_2);
    select_area_count(s, n, 3, 6, picked);
    CHECK(picked[0] == 0 && picked[1] == 0 && picked[2] == 6);
    /* the first serves the DNN and the area too: the nodes that serve the DNN and the whole area in turn */
    n[0].num_of_dnn = 1; n[0].dnn[0] = dnn_x;
    select_area_count(s, n, 3, 6, picked);
    CHECK(picked[0] == 3 && picked[1] == 0 && picked[2] == 3);

    /* a session without a service area is served by any node, as before */
    ogs_mbs_service_area_free(s->mbs_service_area);
    s->mbs_service_area = NULL;
    n[0].num_of_dnn = 0;
    n[2].num_of_dnn = 0;
    n[0].num_of_tac = n[1].num_of_tac = 0;
    select_area_count(s, n, 3, 6, picked);
    CHECK(picked[0] == 2 && picked[1] == 2 && picked[2] == 2);

    for (i = 0; i < 3; i++)
        ogs_list_remove(&ogs_pfcp_self()->pfcp_peer_list, &n[i]);
    ogs_pfcp_self()->pfcp_node = saved;
    s->pfcp_node = NULL;
    smf_mbs_sess_release(s);
}

/*
 * Case 7ba40fb27217, the second part: the MB-UPFs that together serve the MBS service area.
 * TS 29.571 V19.8.0 clause 5.9.4.6: “In a scenario where an MB-UPF covers a small service area (i.e. a list of TAIs that is a subset of the MBS service area), the MB-SMF needs to find other MB-UPF(s) to cover the whole MBS service area for the MBS session.”
 *
 * The MB-UPF that serves the most of the tracking areas that no part has is taken again and again; a tracking area is in one part only; a
 * tracking area that no UPF serves is counted and in no part; the UPFs that serve the DNN are the ones taken when there are some.
 */
static void test_7ba40fb27217_the_mb_upfs_that_serve_the_whole_area(void)
{
    static const char *area_1_2_3 = "{\"taiList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"1\"},"
        "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"2\"},{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"3\"}]}";
    static const char *area_1_3_5 = "{\"taiList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"1\"},"
        "{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"3\"},{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"5\"}]}";
    static const char *area_cell = "{\"taiList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"3\"}],"
        "\"ncgiList\":[{\"tai\":{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"8\"},"
        "\"cellList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"nrCellId\":\"000000020\"}]}]}";
    ogs_pfcp_node_t n[3];
    smf_mbs_upf_part_t parts[SMF_MBS_MAX_UPF_PARTS];
    smf_mbs_sess_t *s = new_broadcast_session();
    char *dnn_x = (char *)"mbs-x";
    int i, num, uncovered;

    CHECK(s != NULL);
    if (!s) return;
    memset(n, 0, sizeof(n));
    for (i = 0; i < 3; i++) {
        n[i].sm.state = (ogs_fsm_handler_t)smf_pfcp_state_associated;
        ogs_list_add(&ogs_pfcp_self()->pfcp_peer_list, &n[i]);
    }
    /* the first serves TAC 1 and 2, the second TAC 3, the third has no TAC */
    n[0].num_of_tac = 2; n[0].tac[0] = 1; n[0].tac[1] = 2;
    n[1].num_of_tac = 1; n[1].tac[0] = 3;

    /* no area, no part */
    num = smf_mbs_sess_select_upf_cover(s, parts, SMF_MBS_MAX_UPF_PARTS, &uncovered);
    CHECK(num == 0 && uncovered == 0);

    /* TAC 1, 2 and 3: the first serves two of them, the second the other; the one that serves any is taken for none */
    select_area_set(s, area_1_2_3);
    num = smf_mbs_sess_select_upf_cover(s, parts, SMF_MBS_MAX_UPF_PARTS, &uncovered);
    CHECK(num == 1 && uncovered == 0);          /* the third serves all three, as it has no TAC */
    CHECK(num == 1 && parts[0].node == &n[2] && parts[0].num_unit == 3);
    smf_mbs_upf_parts_free(parts, num);

    /* the third serves TAC 9 only: now two parts, the first with two tracking areas and the second with one */
    n[2].num_of_tac = 1; n[2].tac[0] = 9;
    num = smf_mbs_sess_select_upf_cover(s, parts, SMF_MBS_MAX_UPF_PARTS, &uncovered);
    CHECK(num == 2 && uncovered == 0);
    CHECK(num == 2 && parts[0].node == &n[0] && parts[0].num_unit == 2 && parts[1].node == &n[1] && parts[1].num_unit == 1);
    CHECK(num == 2 && parts[0].tai[0]->tac && strcmp(parts[0].tai[0]->tac, "1") == 0 && strcmp(parts[0].tai[1]->tac, "2") == 0 &&
            strcmp(parts[1].tai[0]->tac, "3") == 0);
    smf_mbs_upf_parts_free(parts, num);

    /* TAC 1, 3 and 5: nobody serves 5, which is counted; one tracking area for each of the first two nodes */
    select_area_set(s, area_1_3_5);
    num = smf_mbs_sess_select_upf_cover(s, parts, SMF_MBS_MAX_UPF_PARTS, &uncovered);
    CHECK(num == 2 && uncovered == 1);
    CHECK(num == 2 && parts[0].node == &n[0] && parts[0].num_unit == 1 && parts[1].node == &n[1] && parts[1].num_unit == 1);
    smf_mbs_upf_parts_free(parts, num);

    /* the part count is limited: the rest is not covered */
    select_area_set(s, area_1_2_3);
    num = smf_mbs_sess_select_upf_cover(s, parts, 1, &uncovered);
    CHECK(num == 1 && parts[0].node == &n[0] && uncovered == 1);
    smf_mbs_upf_parts_free(parts, num);

    /* a cell list: the cells of a TAI that no UPF has the TAC of are served by the UPF that has them */
    n[2].num_of_tac = 0; n[2].num_of_nr_cell_id = 1; n[2].nr_cell_id[0] = 0x20;
    select_area_set(s, area_cell);
    num = smf_mbs_sess_select_upf_cover(s, parts, SMF_MBS_MAX_UPF_PARTS, &uncovered);
    CHECK(num == 2 && uncovered == 0);
    CHECK(num == 2 && parts[0].node == &n[1] && parts[0].num_unit == 1 && parts[1].node == &n[2] && parts[1].num_unit == 1);
    smf_mbs_upf_parts_free(parts, num);
    n[2].num_of_nr_cell_id = 0;
    n[2].num_of_tac = 1; n[2].tac[0] = 9;

    /* a node that is not associated is not taken; the UPFs that serve the DNN are the candidates */
    n[0].sm.state = NULL;
    select_area_set(s, area_1_2_3);
    num = smf_mbs_sess_select_upf_cover(s, parts, SMF_MBS_MAX_UPF_PARTS, &uncovered);
    CHECK(num == 1 && parts[0].node == &n[1] && parts[0].num_unit == 1 && uncovered == 2);
    smf_mbs_upf_parts_free(parts, num);
    n[0].sm.state = (ogs_fsm_handler_t)smf_pfcp_state_associated;
    n[1].num_of_dnn = 1; n[1].dnn[0] = dnn_x;
    if (s->dnn) ogs_free(s->dnn);
    s->dnn = ogs_strdup("mbs-x");
    num = smf_mbs_sess_select_upf_cover(s, parts, SMF_MBS_MAX_UPF_PARTS, &uncovered);
    CHECK(num == 1 && parts[0].node == &n[1] && parts[0].num_unit == 1 && uncovered == 2);
    smf_mbs_upf_parts_free(parts, num);

    for (i = 0; i < 3; i++)
        ogs_list_remove(&ogs_pfcp_self()->pfcp_peer_list, &n[i]);
    s->pfcp_node = NULL;
    smf_mbs_sess_release(s);
}

/* TS 23.247 V18.8.0 cl. 7.1.1.3: "Deployment of dynamic PCC is optional." The MB-SMF contacts a PCF only when the
 * operator enables it, and the action for MBS_POLICY_CONTEXT_DENIED has no default (TS 29.537 cl. 5.2.2.2.2: "based
 * on the internally configured failure actions"). */
static void test_0ba1128ca3ca_mbs_policy_control_config(void)
{
    smf_mbs_pcf_failure_action_e action = SMF_MBS_PCF_FAILURE_ACTION_ALLOW;

    CHECK(!smf_mbs_policy_control_enabled(&action));
    CHECK(action == SMF_MBS_PCF_FAILURE_ACTION_NONE);

    CHECK(!smf_mbs_policy_control_configure("true", NULL));
    CHECK(!smf_mbs_policy_control_configure("true", "retry"));
    CHECK(!smf_mbs_policy_control_configure("yes", "reject"));
    CHECK(!smf_mbs_policy_control_enabled(NULL));

    CHECK(smf_mbs_policy_control_configure("true", "reject"));
    CHECK(smf_mbs_policy_control_enabled(&action) && action == SMF_MBS_PCF_FAILURE_ACTION_REJECT);
    CHECK(!smf_mbs_policy_control_configure("true", NULL));
    CHECK(smf_mbs_policy_control_enabled(&action) && action == SMF_MBS_PCF_FAILURE_ACTION_REJECT);
    CHECK(smf_mbs_policy_control_configure("true", "allow"));
    CHECK(smf_mbs_policy_control_enabled(&action) && action == SMF_MBS_PCF_FAILURE_ACTION_ALLOW);
    CHECK(smf_mbs_policy_control_configure("false", NULL));
    CHECK(!smf_mbs_policy_control_enabled(NULL));
    CHECK(smf_mbs_policy_control_configure(NULL, NULL));
    CHECK(!smf_mbs_policy_control_enabled(NULL));
}

/* The Npcf_MBSPolicyControl service (TS 29.537 clause 6.1): its service type is a PCF service named "npcf-mbspolicycontrol",
 * MbsPolicyCtxtData and MbsPolicyCtxtDataUpdate are what the MB-SMF sends, MbsPolicyData what the 201 and 200 answers
 * carry, and the body of a 403 may carry the AcceptableMbsServInfo. */
static ogs_sbi_response_t *pcf_response(int status, const char *method, const char *path, const char *content_type,
        const char *body, const char *location)
{
    ogs_sbi_response_t *response = ogs_sbi_response_new();
    char uri[200];

    ogs_assert(response);
    response->status = status;
    response->h.method = ogs_strdup(method);
    snprintf(uri, sizeof(uri), "http://127.0.93.20:7777/npcf-mbspolicycontrol/v1%s", path);
    response->h.uri = ogs_strdup(uri);
    if (content_type)
        ogs_sbi_header_set(response->http.headers, "Content-Type", content_type);
    if (location)
        ogs_sbi_header_set(response->http.headers, "Location", location);
    if (body)
        response->http.content = ogs_strdup(body);
    return response;
}

static void test_npcf_mbspolicycontrol_messages(void)
{
    OpenAPI_service_name_e type = ogs_sbi_service_name_id_from_string("npcf-mbspolicycontrol");
    ogs_sbi_message_t message;
    ogs_sbi_response_t *response;
    ogs_sbi_request_t *request;
    OpenAPI_mbs_policy_ctxt_data_t *ctxt;
    OpenAPI_mbs_policy_ctxt_data_update_t *update;
    OpenAPI_mbs_session_id_t *session_id;
    OpenAPI_list_t *pcrts;
    cJSON *json;
    int rv;

    CHECK(type == OpenAPI_service_name_npcf_mbspolicycontrol);
    CHECK(type != OpenAPI_service_name_NULL &&
            ogs_sbi_service_name_to_nf_type(type) == OpenAPI_nf_type_PCF &&
            !strcmp(OpenAPI_service_name_ToString(type), "npcf-mbspolicycontrol"));

    /* MbsPolicyCtxtData: mbsSessionId is required; dnn, snssai, areaSessPolId, mbsServInfo, suppFeat are the others */
    session_id = OpenAPI_mbs_session_id_create(
            OpenAPI_tmgi_create(ogs_strdup("000001"), OpenAPI_plmn_id_create(ogs_strdup("001"), ogs_strdup("01"))),
            NULL, NULL);
    ctxt = OpenAPI_mbs_policy_ctxt_data_create(session_id, ogs_strdup("internet"),
            OpenAPI_snssai_create(1, ogs_strdup("000001")), true, 7, NULL, ogs_strdup("1"));
    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.h.service.name = (char *)"npcf-mbspolicycontrol";
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_MBS_POLICIES;
    message.MbsPolicyCtxtData = ctxt;
    request = ogs_sbi_build_request(&message);
    CHECK(request != NULL);
    if (request) {
        CHECK(request->http.content && strstr(request->http.content, "\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000001\"") != NULL);
        CHECK(request->http.content && strstr(request->http.content, "\"dnn\":\"internet\"") != NULL);
        CHECK(request->http.content && strstr(request->http.content, "\"areaSessPolId\":7") != NULL);
        CHECK(request->http.content && strstr(request->http.content, "\"suppFeat\":\"1\"") != NULL);
        CHECK(request->h.resource.component[0] && !strcmp(request->h.resource.component[0], "mbs-policies"));
        json = cJSON_Parse(request->http.content);
        if (json) {
            OpenAPI_mbs_policy_ctxt_data_t *back = OpenAPI_mbs_policy_ctxt_data_parseFromJSON(json);

            CHECK(back && back->is_area_sess_pol_id && back->area_sess_pol_id == 7 && back->snssai &&
                    back->snssai->sst == 1 && back->mbs_session_id && back->mbs_session_id->tmgi);
            OpenAPI_mbs_policy_ctxt_data_free(back);
            cJSON_Delete(json);
        }
        ogs_sbi_request_free(request);
    }
    OpenAPI_mbs_policy_ctxt_data_free(ctxt);

    /* MbsPolicyCtxtDataUpdate: the trigger MBS_SESSION_UPDATE */
    pcrts = OpenAPI_list_create();
    OpenAPI_list_add(pcrts, (void *)(intptr_t)OpenAPI_mbs_pcrt_MBS_SESSION_UPDATE);
    update = OpenAPI_mbs_policy_ctxt_data_update_create(NULL, pcrts, NULL);
    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.h.service.name = (char *)"npcf-mbspolicycontrol";
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_MBS_POLICIES;
    message.h.resource.component[1] = (char *)"42";
    message.h.resource.component[2] = (char *)OGS_SBI_RESOURCE_NAME_UPDATE;
    message.MbsPolicyCtxtDataUpdate = update;
    request = ogs_sbi_build_request(&message);
    CHECK(request != NULL);
    if (request) {
        CHECK(request->http.content && !strcmp(request->http.content, "{\"mbsPcrts\":[\"MBS_SESSION_UPDATE\"]}"));
        CHECK(request->h.resource.component[1] && !strcmp(request->h.resource.component[1], "42") &&
                request->h.resource.component[2] && !strcmp(request->h.resource.component[2], "update"));
        ogs_sbi_request_free(request);
    }
    OpenAPI_mbs_policy_ctxt_data_update_free(update);

    /* the 201 of Create: MbsPolicyData with the policy decision as it came, and the Location */
    response = pcf_response(201, "POST", "/mbs-policies", "application/json",
            "{\"mbsPolicyCtxtData\":{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"001\","
            "\"mnc\":\"01\"}}}},\"mbsPolicies\":{\"authMbsSessAmbr\":\"1 Mbps\"},\"suppFeat\":\"1\"}",
            "http://127.0.93.20:7777/npcf-mbspolicycontrol/v1/mbs-policies/42");
    rv = ogs_sbi_parse_response(&message, response);
    CHECK(rv == OGS_OK);
    CHECK(message.MbsPolicyData && message.MbsPolicyData->mbs_policy_ctxt_data &&
            message.MbsPolicyData->mbs_policies &&
            message.MbsPolicyData->mbs_policies->auth_mbs_sess_ambr &&
            !strcmp(message.MbsPolicyData->mbs_policies->auth_mbs_sess_ambr, "1 Mbps") &&
            message.MbsPolicyData->supp_feat && !strcmp(message.MbsPolicyData->supp_feat, "1"));
    CHECK(message.http.location && strstr(message.http.location, "/mbs-policies/42"));
    ogs_sbi_message_free(&message);
    ogs_sbi_response_free(response);

    /* the 200 of Update */
    response = pcf_response(200, "POST", "/mbs-policies/42/update", "application/json",
            "{\"mbsPolicyCtxtData\":{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"001\","
            "\"mnc\":\"01\"}}}}}", NULL);
    rv = ogs_sbi_parse_response(&message, response);
    CHECK(rv == OGS_OK && message.MbsPolicyData && !message.MbsPolicyData->mbs_policies);
    ogs_sbi_message_free(&message);
    ogs_sbi_response_free(response);

    /* the 403 of Create: cause and AcceptableMbsServInfo */
    response = pcf_response(403, "POST", "/mbs-policies", "application/problem+json",
            "{\"status\":403,\"cause\":\"MBS_SERVICE_INFO_NOT_AUTHORIZED\",\"accMaxMbsBw\":\"2 Mbps\"}", NULL);
    rv = ogs_sbi_parse_response(&message, response);
    CHECK(rv == OGS_OK && message.ProblemDetails && message.ProblemDetails->cause &&
            !strcmp(message.ProblemDetails->cause, "MBS_SERVICE_INFO_NOT_AUTHORIZED"));
    CHECK(message.AcceptableMbsServInfo &&
            cJSON_GetObjectItemCaseSensitive(message.AcceptableMbsServInfo, "accMaxMbsBw"));
    ogs_sbi_message_free(&message);
    ogs_sbi_response_free(response);

    /*
     * TS 29.537 V19.4.0 clause 6.1.3.3.3.1: “This method enables an NF service consumer (e.g. MB-SMF) to retrieve an existing "Individual MBS Policy" resource at the PCF.” (case c64f90fdfbb2)
     */
    /* the 200 of Get: the Individual MBS Policy resource, as MbsPolicyData, whose policy decision is the one now in force */
    response = pcf_response(200, "GET", "/mbs-policies/42", "application/json",
            "{\"mbsPolicyCtxtData\":{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"001\","
            "\"mnc\":\"01\"}}}},\"mbsPolicies\":{\"authMbsSessAmbr\":\"2 Mbps\"},\"suppFeat\":\"1\"}", NULL);
    rv = ogs_sbi_parse_response(&message, response);
    CHECK(rv == OGS_OK);
    CHECK(message.MbsPolicyData && message.MbsPolicyData->mbs_policy_ctxt_data && message.MbsPolicyData->mbs_policies &&
            message.MbsPolicyData->mbs_policies->auth_mbs_sess_ambr &&
            !strcmp(message.MbsPolicyData->mbs_policies->auth_mbs_sess_ambr, "2 Mbps"));
    ogs_sbi_message_free(&message);
    ogs_sbi_response_free(response);

    /* a problem without it */
    response = pcf_response(403, "POST", "/mbs-policies", "application/problem+json",
            "{\"status\":403,\"cause\":\"MBS_POLICY_CONTEXT_DENIED\"}", NULL);
    rv = ogs_sbi_parse_response(&message, response);
    CHECK(rv == OGS_OK && message.ProblemDetails && !message.AcceptableMbsServInfo);
    ogs_sbi_message_free(&message);
    ogs_sbi_response_free(response);

    /* the 204 of Delete has no body */
    response = pcf_response(204, "DELETE", "/mbs-policies/42", NULL, NULL, NULL);
    rv = ogs_sbi_parse_response(&message, response);
    CHECK(rv == OGS_OK && message.res_status == 204);
    ogs_sbi_message_free(&message);
    ogs_sbi_response_free(response);
}

/* TS 29.537 cl. 5.2.2.2.2 and TS 29.532 V18.6.0 tables 6.2.3.2.3.1-3 and 6.2.3.3.3.1-3: what the consumer is told when
 * the PCF refuses, and what MBS_POLICY_CONTEXT_DENIED leaves to "the internally configured failure actions" */
static void check_answer(smf_mbs_pcf_op_e op, int status, const char *cause, smf_mbs_pcf_failure_action_e action,
        smf_mbs_pcf_outcome_e outcome, int answer_status, const char *answer_cause)
{
    smf_mbs_pcf_answer_t answer;

    smf_mbs_pcf_classify(op, status, cause, action, &answer);
    CHECK(answer.outcome == outcome);
    if (outcome == SMF_MBS_PCF_OUTCOME_REJECT) {
        CHECK(answer.status == answer_status);
        CHECK(answer.cause && !strcmp(answer.cause, answer_cause));
        CHECK(answer.title != NULL);
    }
}

static void test_17086d750472_208316a7279c_45627c03d488_mbs_pcf_classify(void)
{
    const smf_mbs_pcf_op_e c = SMF_MBS_PCF_OP_CREATE, u = SMF_MBS_PCF_OP_UPDATE, d = SMF_MBS_PCF_OP_DELETE;
    const smf_mbs_pcf_failure_action_e rej = SMF_MBS_PCF_FAILURE_ACTION_REJECT, all = SMF_MBS_PCF_FAILURE_ACTION_ALLOW;
    const smf_mbs_pcf_outcome_e ok = SMF_MBS_PCF_OUTCOME_OK, rjt = SMF_MBS_PCF_OUTCOME_REJECT,
            alw = SMF_MBS_PCF_OUTCOME_ALLOW;

    /* the success of each operation */
    check_answer(c, 201, NULL, rej, ok, 0, NULL);
    check_answer(u, 200, NULL, rej, ok, 0, NULL);
    check_answer(d, 204, NULL, rej, ok, 0, NULL);
    check_answer(c, 200, NULL, rej, rjt, 500, "SYSTEM_FAILURE");      /* not the status of Create */
    check_answer(SMF_MBS_PCF_OP_GET, 200, NULL, rej, ok, 0, NULL);
    check_answer(SMF_MBS_PCF_OP_GET, 404, NULL, rej, rjt, 500, "SYSTEM_FAILURE");

    /* the errors of the PCF with the same cause for the consumer, for Create and Update */
    check_answer(c, 400, "INVALID_MBS_SERVICE_INFO", rej, rjt, 400, "INVALID_MBS_SERVICE_INFO");
    check_answer(c, 400, "FILTER_RESTRICTIONS_NOT_RESPECTED", rej, rjt, 400, "FILTER_RESTRICTIONS_NOT_RESPECTED");
    check_answer(u, 400, "ERROR_INPUT_PARAMETERS", all, rjt, 400, "ERROR_INPUT_PARAMETERS");
    check_answer(c, 403, "MBS_SERVICE_INFO_NOT_AUTHORIZED", all, rjt, 403, "MBS_SERVICE_INFO_NOT_AUTHORIZED");
    check_answer(u, 403, "MBS_SERVICE_INFO_NOT_AUTHORIZED", rej, rjt, 403, "MBS_SERVICE_INFO_NOT_AUTHORIZED");

    /* MBS_POLICY_CONTEXT_DENIED: the configured failure action */
    check_answer(c, 403, "MBS_POLICY_CONTEXT_DENIED", rej, rjt, 403, "MBS_POLICY_CONTEXT_DENIED");
    check_answer(c, 403, "MBS_POLICY_CONTEXT_DENIED", all, alw, 0, NULL);
    check_answer(u, 403, "MBS_POLICY_CONTEXT_DENIED", rej, rjt, 403, "MBS_POLICY_CONTEXT_DENIED");
    check_answer(u, 403, "MBS_POLICY_CONTEXT_DENIED", all, alw, 0, NULL);
    check_answer(c, 403, "MBS_POLICY_CONTEXT_DENIED", SMF_MBS_PCF_FAILURE_ACTION_NONE, rjt, 403,
            "MBS_POLICY_CONTEXT_DENIED");

    /* what no clause maps */
    check_answer(u, 404, "MBS_POLICY_ASSOCIATION_NOT_FOUND", rej, rjt, 500, "SYSTEM_FAILURE");
    check_answer(c, 500, NULL, rej, rjt, 502, "INBOUND_SERVER_ERROR");     /* case 49820d437860: a 5xx of the PCF */
    check_answer(u, 503, NULL, rej, rjt, 502, "INBOUND_SERVER_ERROR");
    check_answer(d, 429, "NF_SERVICE_CONGESTION_RISK", rej, rjt, 502, "INBOUND_SERVER_ERROR");
    check_answer(c, 504, NULL, all, rjt, 502, "INBOUND_SERVER_ERROR");
    check_answer(c, 400, "SOMETHING_ELSE", rej, rjt, 500, "SYSTEM_FAILURE");
    check_answer(c, 403, NULL, all, rjt, 500, "SYSTEM_FAILURE");
    check_answer(c, 308, NULL, rej, rjt, 500, "SYSTEM_FAILURE");
}

/*
 * TS 29.537 V19.3.0 Table 6.1.6.2.2-1: “mbsSessionId | MbsSessionId | M | 1 | Represents the identifier of the MBS Session. |” (case bf838b7df7d5)
 * TS 29.537 V19.3.0 Table 6.1.6.2.2-1: “mbsServInfo | MbsServiceInfo | C | 0..1 | Represents the MBS Service Information. This attribute shall be provided, if available. |” (case b40ceb2f58eb)
 * TS 29.537 V19.3.0 Table 6.1.6.2.2-1: “suppFeat | SupportedFeatures | C | 0..1 | Contains the list of the supported features defined in clause 6.1.8. This attribute shall be present when feature negotiation needs to take place. |” (case 0ca6996498ec)
 * TS 29.537 V19.3.0 Table 6.1.6.2.2-1: “areaSessPolId | AreaSessionPolicyId | C | 0..1 | Represents the Area Session Policy ID. This attribute shall be present if available. | AreaSessPolicy” (case f530d3e1e1b3)
 * TS 29.537 V19.3.0 Table 6.1.6.2.2-1: “dnn | Dnn | O | 0..1 | Represents the DNN of the MBS session. |” (case af58fda20ab4)
 * TS 29.537 V19.3.0 Table 6.1.6.2.2-1: “snssai | Snssai | O | 0..1 | Represents the S-NSSAI of the MBS session. |” (case b4a198bb10d3)
 * The request of the Create carries the mbsSessionId always, the mbsServInfo when the MB-SMF has the service information, the
 * suppFeat and the areaSessPolId for a session that is an instance of a location-dependent service, and the dnn and the snssai when the
 * session has them; the request has no mbsServInfo, suppFeat, areaSessPolId or dnn when the session has nothing of it.
 */
/* TS 29.537 cl. 5.2.2.2.2 step 1: mbsSessionId, mbsServInfo "if available", suppFeat and areaSessPolId for an MBS session
 * of a location-dependent service, dnn and snssai */
static void test_68a9af2222f6_a6b377930429_e8a02b7d782a_d7f3c9cfe0a0_24d45c685c3e_bf838b7df7d5_b40ceb2f58eb_0ca6996498ec_f530d3e1e1b3_af58fda20ab4_b4a198bb10d3_0396391c690c_mbs_pcf_create_request(void)
{
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();
    ogs_sbi_request_t *request;
    cJSON *json, *member;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    request = smf_npcf_mbspolicycontrol_build_create(mbs_sess, NULL);
    CHECK(request != NULL);
    if (request) {
        CHECK(request->h.method && !strcmp(request->h.method, "POST"));
        CHECK(request->h.service.name && !strcmp(request->h.service.name, "npcf-mbspolicycontrol"));
        CHECK(request->h.resource.component[0] && !strcmp(request->h.resource.component[0], "mbs-policies") &&
                !request->h.resource.component[1]);
        json = cJSON_Parse(request->http.content);
        CHECK(json != NULL);
        if (json) {
            member = cJSON_GetObjectItemCaseSensitive(json, "mbsSessionId");
            CHECK(member && cJSON_GetObjectItemCaseSensitive(member, "tmgi"));
            CHECK(!cJSON_GetObjectItemCaseSensitive(json, "mbsServInfo"));
            CHECK(!cJSON_GetObjectItemCaseSensitive(json, "areaSessPolId"));
            CHECK(!cJSON_GetObjectItemCaseSensitive(json, "suppFeat"));
            CHECK(!cJSON_GetObjectItemCaseSensitive(json, "dnn"));
            cJSON_Delete(json);
        }
        ogs_sbi_request_free(request);
    }

    mbs_sess->dnn = ogs_strdup("internet");
    mbs_sess->has_s_nssai = true;
    mbs_sess->s_nssai.sst = 1;
    mbs_sess->s_nssai.sd.v = 0x000001;
    mbs_sess->mbs_serv_info_json = ogs_strdup("{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9}}}}");
    mbs_sess->location_dependent = true;
    mbs_sess->area_session_id = 5;
    request = smf_npcf_mbspolicycontrol_build_create(mbs_sess, NULL);
    CHECK(request != NULL);
    if (request) {
        json = cJSON_Parse(request->http.content);
        CHECK(json != NULL);
        if (json) {
            CHECK(cJSON_GetObjectItemCaseSensitive(json, "mbsServInfo") != NULL);
            member = cJSON_GetObjectItemCaseSensitive(json, "areaSessPolId");
            CHECK(member && (int)member->valuedouble == 5);
            member = cJSON_GetObjectItemCaseSensitive(json, "suppFeat");
            CHECK(member && cJSON_IsString(member) && !strcmp(member->valuestring, "1"));
            member = cJSON_GetObjectItemCaseSensitive(json, "dnn");
            CHECK(member && cJSON_IsString(member) && !strcmp(member->valuestring, "internet"));
            CHECK(cJSON_GetObjectItemCaseSensitive(json, "snssai") != NULL);
            cJSON_Delete(json);
        }
        ogs_sbi_request_free(request);
    }

    mbs_sess->pcf_policy_id = ogs_strdup("42");
    request = smf_npcf_mbspolicycontrol_build_delete(mbs_sess, NULL);
    CHECK(request != NULL);
    if (request) {
        CHECK(request->h.method && !strcmp(request->h.method, "DELETE"));
        CHECK(request->h.resource.component[0] && !strcmp(request->h.resource.component[0], "mbs-policies"));
        CHECK(request->h.resource.component[1] && !strcmp(request->h.resource.component[1], "42"));
        CHECK(request->http.content == NULL);
        ogs_sbi_request_free(request);
    }

    smf_mbs_sess_release(mbs_sess);
}

/* TS 29.532 V18.6.0 table 6.2.6.2.4-1 (MbsSessionExtension), areaSessionPolicyId: "When present, it shall contain the
 * Area Session Policy ID assigned by the PCF to the location-dependent MBS session." TS 23.247 V18.8.0 cl. 7.1.1.3 step
 * 22: the MB-SMF "provides that received Area Session Policy ID" to the PCF, and without one "uses its assigned Area
 * Session ID as Area Session Policy ID". */
static void test_area_session_policy_id(void)
{
    cJSON *json = cJSON_Parse("{\"serviceType\":\"BROADCAST\",\"locationDependent\":true,\"areaSessionPolicyId\":9}");
    OpenAPI_ext_mbs_session_t *session = OpenAPI_ext_mbs_session_parseFromJSON(json);
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();
    ogs_sbi_request_t *request;
    cJSON *back = NULL, *member = NULL;

    cJSON_Delete(json);
    CHECK(session && session->is_area_session_policy_id && session->area_session_policy_id == 9);
    back = session ? OpenAPI_ext_mbs_session_convertToJSON(session) : NULL;
    member = back ? cJSON_GetObjectItemCaseSensitive(back, "areaSessionPolicyId") : NULL;
    CHECK(member && cJSON_IsNumber(member) && (int)member->valuedouble == 9);
    if (back) cJSON_Delete(back);
    CHECK(session && smf_nmbsmf_area_session_policy_id_is_valid(session));

    CHECK(mbs_sess != NULL);
    if (mbs_sess && session) {
        CHECK(!mbs_sess->has_area_session_policy_id);
        smf_nmbsmf_take_area_session_policy_id(mbs_sess, session);
        CHECK(mbs_sess->has_area_session_policy_id && mbs_sess->area_session_policy_id == 9);

        /* the PCF is given the received Area Session Policy ID, not the Area Session ID */
        mbs_sess->location_dependent = true;
        mbs_sess->area_session_id = 5;
        request = smf_npcf_mbspolicycontrol_build_create(mbs_sess, NULL);
        CHECK(request != NULL);
        if (request) {
            json = cJSON_Parse(request->http.content);
            member = json ? cJSON_GetObjectItemCaseSensitive(json, "areaSessPolId") : NULL;
            CHECK(member && (int)member->valuedouble == 9);
            if (json) cJSON_Delete(json);
            ogs_sbi_request_free(request);
        }

        /* without one, as before: the MB-SMF's own Area Session ID */
        mbs_sess->has_area_session_policy_id = false;
        request = smf_npcf_mbspolicycontrol_build_create(mbs_sess, NULL);
        CHECK(request != NULL);
        if (request) {
            json = cJSON_Parse(request->http.content);
            member = json ? cJSON_GetObjectItemCaseSensitive(json, "areaSessPolId") : NULL;
            CHECK(member && (int)member->valuedouble == 5);
            if (json) cJSON_Delete(json);
            ogs_sbi_request_free(request);
        }
    }
    if (session) OpenAPI_ext_mbs_session_free(session);

    /* a request without the attribute leaves the session as it was; one outside Uint16 is refused */
    json = cJSON_Parse("{\"serviceType\":\"BROADCAST\"}");
    session = OpenAPI_ext_mbs_session_parseFromJSON(json);
    cJSON_Delete(json);
    CHECK(session && !session->is_area_session_policy_id && smf_nmbsmf_area_session_policy_id_is_valid(session));
    if (mbs_sess && session) {
        smf_nmbsmf_take_area_session_policy_id(mbs_sess, session);
        CHECK(!mbs_sess->has_area_session_policy_id);
    }
    if (session) OpenAPI_ext_mbs_session_free(session);
    json = cJSON_Parse("{\"serviceType\":\"BROADCAST\",\"areaSessionPolicyId\":65536}");
    session = OpenAPI_ext_mbs_session_parseFromJSON(json);
    cJSON_Delete(json);
    CHECK(session && !smf_nmbsmf_area_session_policy_id_is_valid(session));
    if (session) OpenAPI_ext_mbs_session_free(session);
    json = cJSON_Parse("{\"serviceType\":\"BROADCAST\",\"areaSessionPolicyId\":-1}");
    session = OpenAPI_ext_mbs_session_parseFromJSON(json);
    cJSON_Delete(json);
    CHECK(session && !smf_nmbsmf_area_session_policy_id_is_valid(session));
    if (session) OpenAPI_ext_mbs_session_free(session);
    json = cJSON_Parse("{\"serviceType\":\"BROADCAST\",\"areaSessionPolicyId\":65535}");
    session = OpenAPI_ext_mbs_session_parseFromJSON(json);
    cJSON_Delete(json);
    CHECK(session && smf_nmbsmf_area_session_policy_id_is_valid(session));
    if (session) OpenAPI_ext_mbs_session_free(session);

    if (mbs_sess) smf_mbs_sess_release(mbs_sess);
}

/* TS 29.532 V18.6.0 cl. 5.3.2.2.1, Create request of a broadcast MBS session: "Associated Session ID to enable NG-RAN
 * to identify multiple MBS sessions delivering the same content when an AF creates multiple broadcast MBS Sessions
 * via different Core Networks in network sharing scenarios"; TS 29.571 V18.12.0 cl. 5.9.4.21.1: AssociatedSessionId
 * is "encoded as an SSM" or "encoded as a string"; TS 29.518 V18.14.0 table 6.5.6.2.2-1: ContextCreateReqData
 * associatedSessionId (O, 0..1); TS 23.247 V18.8.0 cl. 7.3.1a: "The MB-SMF includes Associated Session ID in the N2 SM
 * information in Namf_MBSBroadcast_ContextCreate." */
static void test_3e51f0c4c4d3_a00ffb3c7884_e08cd0b9dbaf_associated_session_id(void)
{
    cJSON *json = cJSON_Parse("{\"serviceType\":\"BROADCAST\",\"associatedSessionId\":\"mocn-7\"}");
    OpenAPI_ext_mbs_session_t *session = OpenAPI_ext_mbs_session_parseFromJSON(json);
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();
    ogs_sbi_request_t *request;
    cJSON *back = NULL, *member = NULL;

    cJSON_Delete(json);
    CHECK(session && session->associated_session_id && session->associated_session_id->string &&
            !session->associated_session_id->ssm && !strcmp(session->associated_session_id->string, "mocn-7"));
    back = session ? OpenAPI_ext_mbs_session_convertToJSON(session) : NULL;
    member = back ? cJSON_GetObjectItemCaseSensitive(back, "associatedSessionId") : NULL;
    CHECK(member && cJSON_IsString(member) && !strcmp(member->valuestring, "mocn-7"));
    if (back) cJSON_Delete(back);

    CHECK(mbs_sess != NULL);
    if (mbs_sess && session) {
        CHECK(mbs_sess->associated_session_id == NULL);
        request = smf_namf_build_mbs_broadcast_context_create_request(mbs_sess, NULL);
        CHECK(request != NULL);
        if (request) {
            /* none given: the attribute is left out */
            CHECK(request->http.content && strstr(request->http.content, "associatedSessionId") == NULL);
            ogs_sbi_request_free(request);
        }

        smf_nmbsmf_take_associated_session_id(mbs_sess, session);
        CHECK(mbs_sess->associated_session_id && mbs_sess->associated_session_id != session->associated_session_id &&
                mbs_sess->associated_session_id->string &&
                !strcmp(mbs_sess->associated_session_id->string, "mocn-7"));
        /* taken again (the same request handled twice): replaced, not added */
        smf_nmbsmf_take_associated_session_id(mbs_sess, session);
        CHECK(mbs_sess->associated_session_id && !strcmp(mbs_sess->associated_session_id->string, "mocn-7"));

        request = smf_namf_build_mbs_broadcast_context_create_request(mbs_sess, NULL);
        CHECK(request != NULL);
        if (request) {
            CHECK(request->http.content && strstr(request->http.content, "\"associatedSessionId\":\"mocn-7\"") != NULL);
            ogs_sbi_request_free(request);
        }
    }
    if (session) OpenAPI_ext_mbs_session_free(session);

    /* encoded as an SSM */
    json = cJSON_Parse("{\"serviceType\":\"BROADCAST\",\"associatedSessionId\":"
            "{\"sourceIpAddr\":{\"ipv4Addr\":\"10.1.2.3\"},\"destIpAddr\":{\"ipv4Addr\":\"232.1.1.1\"}}}");
    session = OpenAPI_ext_mbs_session_parseFromJSON(json);
    cJSON_Delete(json);
    CHECK(session && session->associated_session_id && session->associated_session_id->ssm &&
            !session->associated_session_id->string);
    if (mbs_sess && session) {
        smf_nmbsmf_take_associated_session_id(mbs_sess, session);
        CHECK(mbs_sess->associated_session_id && mbs_sess->associated_session_id->ssm &&
                !mbs_sess->associated_session_id->string);
        request = smf_namf_build_mbs_broadcast_context_create_request(mbs_sess, NULL);
        CHECK(request != NULL);
        if (request) {
            CHECK(request->http.content && strstr(request->http.content, "\"associatedSessionId\":{") != NULL &&
                    strstr(request->http.content, "232.1.1.1") != NULL && strstr(request->http.content, "10.1.2.3") != NULL);
            ogs_sbi_request_free(request);
        }
    }
    if (session) OpenAPI_ext_mbs_session_free(session);

    /* a request without one leaves the session as it was; a value that is neither a string nor an SSM is refused */
    json = cJSON_Parse("{\"serviceType\":\"BROADCAST\"}");
    session = OpenAPI_ext_mbs_session_parseFromJSON(json);
    cJSON_Delete(json);
    CHECK(session && !session->associated_session_id);
    if (mbs_sess && session) {
        smf_nmbsmf_take_associated_session_id(mbs_sess, session);
        CHECK(mbs_sess->associated_session_id != NULL);
    }
    if (session) OpenAPI_ext_mbs_session_free(session);
    json = cJSON_Parse("{\"serviceType\":\"BROADCAST\",\"associatedSessionId\":5}");
    session = OpenAPI_ext_mbs_session_parseFromJSON(json);
    cJSON_Delete(json);
    CHECK(session == NULL);
    json = cJSON_Parse("{\"serviceType\":\"BROADCAST\",\"associatedSessionId\":{\"sourceIpAddr\":{\"ipv4Addr\":\"10.1.2.3\"}}}");
    session = OpenAPI_ext_mbs_session_parseFromJSON(json);
    cJSON_Delete(json);
    CHECK(session == NULL);

    if (mbs_sess) smf_mbs_sess_release(mbs_sess);
}

/* The NR NTN Intended Service Area (TS 29.571 V19.8.0 clause 5.9.4.4, intendedServAreaList, "the MB-SMF and AMF shall
 * transfer this information transparently"; TS 23.247 V19.3.0 clauses 6.21 and 7.3.1): the MB-SMF keeps the list of an
 * Nmbsmf request and forwards it, as received, in the mbsServiceArea of the Namf_MBSBroadcast ContextCreate. */
static void test_intended_service_area(void)
{
    static const char *with_isa = "{\"taiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}],"
        "\"intendedServAreaList\":[\"AQIDBA==\",\"BQY=\"]}";
    cJSON *json = cJSON_Parse(with_isa);
    OpenAPI_mbs_service_area_t *api = OpenAPI_mbs_service_area_parseFromJSON(json);
    ogs_mbs_service_area_t *area = NULL;
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();
    ogs_sbi_request_t *request;
    ogs_intended_service_area_t *isa;

    cJSON_Delete(json);
    CHECK(api != NULL && smf_mbs_service_area_from_openapi(api, &area) && area != NULL);
    CHECK(ogs_mbs_service_area_intended_count(area) == 2);
    if (ogs_mbs_service_area_intended_count(area) == 2) {
        isa = ogs_list_first(area->intended_area_list);
        CHECK(!strcmp(isa->bytes, "AQIDBA=="));
        isa = ogs_list_next(isa);
        CHECK(!strcmp(isa->bytes, "BQY="));
    }
    if (api) OpenAPI_mbs_service_area_free(api);

    if (mbs_sess && area) {
        mbs_sess->mbs_service_area = area;
        area = NULL;
        mbs_sess->location_dependent = false;
        request = smf_namf_build_mbs_broadcast_context_create_request(mbs_sess, NULL);
        CHECK(request != NULL);
        if (request) {
            CHECK(request->http.content && strstr(request->http.content, "\"intendedServAreaList\":[\"AQIDBA==\",\"BQY=\"]"));
            ogs_sbi_request_free(request);
        }

        /* a location dependent MBS service over NR NTN is not supported: not forwarded */
        mbs_sess->location_dependent = true;
        request = smf_namf_build_mbs_broadcast_context_create_request(mbs_sess, NULL);
        CHECK(request != NULL);
        if (request) {
            CHECK(request->http.content && !strstr(request->http.content, "intendedServAreaList"));
            ogs_sbi_request_free(request);
        }
        mbs_sess->location_dependent = false;
    }
    if (area) ogs_mbs_service_area_free(area);

    /* an empty IntendedServiceArea, and more entries than the NGAP list has room for, are refused */
    json = cJSON_Parse("{\"taiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}],"
            "\"intendedServAreaList\":[\"\"]}");
    api = OpenAPI_mbs_service_area_parseFromJSON(json);
    cJSON_Delete(json);
    area = NULL;
    CHECK(api != NULL && !smf_mbs_service_area_from_openapi(api, &area) && area == NULL);
    if (api) OpenAPI_mbs_service_area_free(api);

    {
        cJSON *doc = cJSON_CreateObject(), *tais = cJSON_AddArrayToObject(doc, "taiList"), *tai = cJSON_CreateObject();
        cJSON *list = cJSON_AddArrayToObject(doc, "intendedServAreaList");
        int i;

        cJSON_AddItemToArray(tais, tai);
        cJSON_AddItemToObject(tai, "plmnId", cJSON_Parse("{\"mcc\":\"999\",\"mnc\":\"70\"}"));
        cJSON_AddStringToObject(tai, "tac", "000001");
        for (i = 0; i < OGS_MAX_NUM_OF_INTENDED_SERVICE_AREA; i++)
            cJSON_AddItemToArray(list, cJSON_CreateString("AQ=="));
        api = OpenAPI_mbs_service_area_parseFromJSON(doc);
        area = NULL;
        CHECK(api != NULL && smf_mbs_service_area_from_openapi(api, &area) &&
                ogs_mbs_service_area_intended_count(area) == OGS_MAX_NUM_OF_INTENDED_SERVICE_AREA);
        if (area) ogs_mbs_service_area_free(area);
        if (api) OpenAPI_mbs_service_area_free(api);

        cJSON_AddItemToArray(list, cJSON_CreateString("AQ=="));
        api = OpenAPI_mbs_service_area_parseFromJSON(doc);
        area = NULL;
        CHECK(api != NULL && !smf_mbs_service_area_from_openapi(api, &area) && area == NULL);
        if (api) OpenAPI_mbs_service_area_free(api);
        cJSON_Delete(doc);
    }

    if (mbs_sess) smf_mbs_sess_release(mbs_sess);
}

/* TS 23.247 V18.8.0 clause 7.1.1.7 step 8: with an MBS Policy Association the MB-SMF sends the Update to the PCF
 * when told "that the PCF has to be contacted" or when it has new MBS service information; contactPcfInd "false"
 * means that the PCF shall not be contacted (TS 29.532 V18.6.0 table 6.2.6.2.4-1) */
static bool wanted_with(smf_mbs_sess_t *mbs_sess, const char *path1, const char *value1, const char *path2,
        const char *value2)
{
    OpenAPI_list_t *items = OpenAPI_list_create();
    bool wanted;

    OpenAPI_list_add(items, patch_item(OpenAPI_patch_operation_replace, path1, NULL, value1));
    if (path2)
        OpenAPI_list_add(items, patch_item(OpenAPI_patch_operation_replace, path2, NULL, value2));
    wanted = smf_mbs_pcf_update_wanted(mbs_sess, items);
    free_patch_items(items);
    return wanted;
}

/*
 * TS 29.537 V19.3.0 Table 6.1.3.3.4.1-1: “Update | /mbs-policies/{mbsPolicyId}/update | Update (POST) | Request the update of an existing MBS Policy Association.” (case 7fadbae3253b)
 * TS 29.537 V19.3.0 clause 6.1.6.2.11: “mbsServInfo | MbsServiceInfo | O | 0..1 | Represents the updated MBS Service Information. |” (case 8aff7e79d1f8)
 * TS 29.537 V19.3.0 clause 6.1.6.2.11: “mbsPcrts | array(MbsPcrt) | O | 1..N | Represents the list of MBS Policy Control Request Triggers that are met. |” (case ab344dec3a29)
 * The Update goes to the custom operation update of the association (POST of mbs-policies, the identifier and update), carries the
 * updated service information in mbsServInfo and the trigger that is met in mbsPcrts, and with no service information the request has
 * the trigger only.
 */
static void test_2349af78bb4a_291ed2f61516_7fadbae3253b_8aff7e79d1f8_ab344dec3a29_mbs_pcf_update(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(serv_info_2_text, area_1_text);
    const char *new_info = "{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9}}}}";
    smf_mbs_update_t update;
    const char *detail = NULL;
    OpenAPI_list_t *items;
    ogs_sbi_request_t *request;
    char *before;
    cJSON *json;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    /* no PCF configured, or no association: never */
    CHECK(!wanted_with(mbs_sess, "/contactPcfInd", "true", NULL, NULL));
    CHECK(smf_mbs_policy_control_configure("true", "reject"));
    CHECK(!wanted_with(mbs_sess, "/contactPcfInd", "true", NULL, NULL));

    mbs_sess->pcf_policy_id = ogs_strdup("42");
    CHECK(wanted_with(mbs_sess, "/contactPcfInd", "true", NULL, NULL));
    CHECK(!wanted_with(mbs_sess, "/contactPcfInd", "false", NULL, NULL));
    CHECK(wanted_with(mbs_sess, "/mbsServInfo", new_info, NULL, NULL));
    CHECK(wanted_with(mbs_sess, "/mbsServInfo/mbsMediaComps", "{}", NULL, NULL));
    CHECK(!wanted_with(mbs_sess, "/mbsServInfo", new_info, "/contactPcfInd", "false"));
    CHECK(wanted_with(mbs_sess, "/mbsServInfo", new_info, "/contactPcfInd", "true"));
    CHECK(!wanted_with(mbs_sess, "/mbsServiceArea", area_1_text, NULL, NULL));
    CHECK(!wanted_with(mbs_sess, "/mbsFsaIdList", "[\"00000A\"]", NULL, NULL));
    CHECK(smf_mbs_policy_control_configure("false", NULL));
    CHECK(!wanted_with(mbs_sess, "/contactPcfInd", "true", NULL, NULL));
    CHECK(smf_mbs_policy_control_configure("true", "reject"));

    /* a check only: nothing of the session changes, the service information the Update leaves is given */
    before = ogs_strdup(mbs_sess->mbs_serv_info_json);
    items = OpenAPI_list_create();
    OpenAPI_list_add(items, patch_item(OpenAPI_patch_operation_replace, "/mbsServInfo", NULL, new_info));
    memset(&update, 0, sizeof(update));
    CHECK(smf_mbs_sess_update_check(mbs_sess, items, &update, &detail, true) == SMF_MBS_UPDATE_OK);
    CHECK(update.service_info_changed && update.serv_info_json && strstr(update.serv_info_json, "\"5qi\":9") &&
            !strstr(update.serv_info_json, "\"5qi\":5"));
    CHECK(count_flows(mbs_sess) == 2 && !strcmp(mbs_sess->mbs_serv_info_json, before));
    CHECK(!update.flow_change.num_removed && !update.area_changed);
    request = smf_npcf_mbspolicycontrol_build_update(mbs_sess, update.serv_info_json);
    CHECK(request != NULL);
    if (request) {
        CHECK(request->h.method && !strcmp(request->h.method, "POST"));
        CHECK(request->h.resource.component[0] && !strcmp(request->h.resource.component[0], "mbs-policies"));
        CHECK(request->h.resource.component[1] && !strcmp(request->h.resource.component[1], "42"));
        CHECK(request->h.resource.component[2] && !strcmp(request->h.resource.component[2], "update"));
        json = cJSON_Parse(request->http.content);
        CHECK(json && cJSON_GetObjectItemCaseSensitive(json, "mbsServInfo") &&
                cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(json, "mbsPcrts")) == 1);
        if (json) cJSON_Delete(json);
        ogs_sbi_request_free(request);
    }
    ogs_free(update.serv_info_json);
    /* the same Update applied: now the flows change */
    memset(&update, 0, sizeof(update));
    CHECK(smf_mbs_sess_update_check(mbs_sess, items, &update, &detail, false) == SMF_MBS_UPDATE_OK);
    CHECK(count_flows(mbs_sess) == 1 && update.service_info_changed && update.flow_change.num_removed == 1);
    free_patch_items(items);

    /* no service information: the request has only the trigger */
    request = smf_npcf_mbspolicycontrol_build_update(mbs_sess, NULL);
    CHECK(request != NULL);
    if (request) {
        CHECK(request->http.content && !strcmp(request->http.content, "{\"mbsPcrts\":[\"MBS_SESSION_UPDATE\"]}"));
        ogs_sbi_request_free(request);
    }
    ogs_free(before);
    CHECK(smf_mbs_policy_control_configure(NULL, NULL));
    smf_mbs_sess_release(mbs_sess);
}

/* TS 23.247 V18.8.0 clause 7.1.1.5: the release of the MBS session goes on after the Npcf_MBSPolicyControl_Delete,
 * also when the consumer that asked for it is gone (no stream to answer) */
static void test_be059d2097c4_mbs_pcf_release_continue(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(serv_info_2_text, area_1_text);
    ogs_pool_id_t id;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    id = mbs_sess->id;
    mbs_sess->pfcp_node = NULL;
    mbs_sess->pcf_policy_id = ogs_strdup("42");
    mbs_sess->release_triggered = true;
    CHECK(smf_mbs_sess_find_by_id(id) == mbs_sess);
    smf_nmbsmf_mbs_session_release_continue(mbs_sess, NULL);
    CHECK(smf_mbs_sess_find_by_id(id) == NULL);
}

/* TS 29.532 V18.6.0 clause 5.3.2.2.1 step 2b: the reduced area is the part of the requested area that is within the
 * MB-SMF service area: a cell list is within it when the TAI it belongs to is (TS 29.571 NcgiTai) */
static void test_reduced_area_cells(void)
{
    ogs_mbs_service_area_t *saved = smf_self()->mbs_service_area;
    ogs_mbs_service_area_t *coverage = area_of_tacs("1", "2");
    ogs_mbs_service_area_t *requested, *reduced = NULL;
    ogs_ncgi_tai_t *nt;
    ogs_ncgi_t *cell;
    ogs_tai_t *tai;
    OpenAPI_mbs_service_area_t *api;
    int i;

    smf_self()->mbs_service_area = coverage;

    /* TAIs 1 (covered) and 9, cells of TAI 1 and of TAI 9 */
    requested = area_of_tacs("1", "9");
    requested->ncgi_tai_list = ogs_calloc(1, sizeof(*requested->ncgi_tai_list));
    for (i = 0; i < 2; i++) {
        nt = ogs_calloc(1, sizeof(*nt));
        ogs_plmn_id_build(&nt->tai.plmn_id, 1, 1, 2);
        nt->tai.tac = ogs_strdup(i == 0 ? "1" : "9");
        cell = ogs_calloc(1, sizeof(*cell));
        ogs_plmn_id_build(&cell->plmn_id, 1, 1, 2);
        cell->nr_cell_id = ogs_strdup(i == 0 ? "000000001" : "000000009");
        ogs_list_add(&nt->cell_list, cell);
        ogs_list_add(requested->ncgi_tai_list, nt);
    }
    CHECK(smf_mbs_service_area_reduce(requested, &reduced) && reduced);
    if (reduced) {
        CHECK(reduced->tai_list && ogs_list_count(reduced->tai_list) == 1);
        tai = reduced->tai_list ? ogs_list_first(reduced->tai_list) : NULL;
        CHECK(tai && strcmp(tai->tac, "1") == 0);
        /* the cells of the covered TAI stay, those of the other go: both lists are in the answer */
        CHECK(reduced->ncgi_tai_list && ogs_list_count(reduced->ncgi_tai_list) == 1);
        nt = reduced->ncgi_tai_list ? ogs_list_first(reduced->ncgi_tai_list) : NULL;
        CHECK(nt && strcmp(nt->tai.tac, "1") == 0 && ogs_list_count(&nt->cell_list) == 1);
        cell = nt ? ogs_list_first(&nt->cell_list) : NULL;
        CHECK(cell && strcmp(cell->nr_cell_id, "000000001") == 0);
        api = ogs_sbi_build_mbs_service_area(reduced);
        CHECK(api && api->tai_list && api->tai_list->count == 1 && api->ncgi_list && api->ncgi_list->count == 1);
        if (api) OpenAPI_mbs_service_area_free(api);
        ogs_mbs_service_area_free(reduced);
        reduced = NULL;
    }
    ogs_mbs_service_area_free(requested);

    /* only cells, one of them of an uncovered TAI: reduced to the covered TAI's cells, no TAI list entry */
    requested = ogs_calloc(1, sizeof(*requested));
    requested->ncgi_tai_list = ogs_calloc(1, sizeof(*requested->ncgi_tai_list));
    nt = ogs_calloc(1, sizeof(*nt));
    ogs_plmn_id_build(&nt->tai.plmn_id, 1, 1, 2);
    nt->tai.tac = ogs_strdup("9");
    ogs_list_add(requested->ncgi_tai_list, nt);
    CHECK(smf_mbs_service_area_reduce(requested, &reduced) && reduced);
    CHECK(reduced && !reduced->ncgi_tai_list);
    if (reduced) ogs_mbs_service_area_free(reduced);
    ogs_mbs_service_area_free(requested);

    smf_self()->mbs_service_area = saved;
    ogs_mbs_service_area_free(coverage);
}

/* TS 29.244 V18.10.0 clause 5.34.2.2: "the Area Session ID, for a location dependent MBS service", in the MBS Session
 * N4mb Control Information; clause 8.2.213: two octets */
static void test_a48a76df9c63_area_session_id_in_establishment(void)
{
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();
    ogs_pfcp_message_t *msg;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    msg = build_and_parse_establishment(mbs_sess);
    CHECK(msg && !msg->pfcp_session_establishment_request.mbs_session_n4mb_control_information.area_session_id.presence);

    mbs_sess->location_dependent = true;
    mbs_sess->area_session_id = 0x0102;
    msg = build_and_parse_establishment(mbs_sess);
    CHECK(msg != NULL);
    if (msg) {
        ogs_tlv_octet_t *ie = &msg->pfcp_session_establishment_request.mbs_session_n4mb_control_information
                .area_session_id;

        CHECK(ie->presence && ie->len == 2 && ((uint8_t *)ie->data)[0] == 0x01 && ((uint8_t *)ie->data)[1] == 0x02);
    }
    mbs_sess->location_dependent = false;
    smf_mbs_sess_release(mbs_sess);
}

/* TS 29.244 V18.10.0 clause 5.34.2.2: the Apply Action is "DROP", "if only unicast transport is used over N3mb or N19mb
 * and N3mb/N19mb DL F-TEIDs are not known yet"; clause 8.2.26: one and only one of DROP and (FSSM and/or MBSU) */
static void test_apply_action_drop(void)
{
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();
    ogs_pfcp_far_t *far;
    smf_mbs_tunnel_changes_t changes;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    far = ogs_list_first(&mbs_sess->pfcp.far_list);
    CHECK(far != NULL);
    if (!far) return;

    /* unicast only (no LL SSM): the first tunnel gives MBSU, the last one's removal gives DROP, a tunnel again MBSU */
    memset(&changes, 0, sizeof(changes));
    changes.count = 1;
    changes.change[0].has_add = true;
    changes.change[0].add_id = 1;
    far->apply_action = OGS_PFCP_APPLY_ACTION_DROP;
    smf_mbs_sess_send_tunnel_changes(mbs_sess, &changes);
    CHECK(far->apply_action == OGS_PFCP_APPLY_ACTION_MBSU);

    memset(&changes, 0, sizeof(changes));
    changes.count = 1;
    changes.change[0].has_remove = true;
    changes.change[0].remove_id = 1;
    smf_mbs_sess_send_tunnel_changes(mbs_sess, &changes);
    CHECK(far->apply_action == OGS_PFCP_APPLY_ACTION_DROP);

    /* with an LL SSM the session still goes by multicast: FSSM stays, MBSU goes */
    mbs_sess->ll_ssm.dest_ip_addr.ipv4 = 1;
    far->apply_action = OGS_PFCP_APPLY_ACTION_FSSM | OGS_PFCP_APPLY_ACTION_MBSU;
    smf_mbs_sess_send_tunnel_changes(mbs_sess, &changes);
    CHECK(far->apply_action == OGS_PFCP_APPLY_ACTION_FSSM);

    smf_mbs_sess_release(mbs_sess);
}

/* the Session Report Request as the MB-UPF sends it (src/upf/mbs-report.c: ogs_pfcp_build_session_report_request(), the
 * header carrying the SEID of the MB-SMF), parsed again */
static ogs_pfcp_message_t *parse_session_report(ogs_pkbuf_t *pkbuf)
{
    ogs_pfcp_header_t h;

    memset(&h, 0, sizeof(h));
    h.version = 1;
    h.seid_presence = 1;
    h.type = OGS_PFCP_SESSION_REPORT_REQUEST_TYPE;
    h.length = htobe16(pkbuf->len + OGS_PFCP_HEADER_LEN - 4);
    ogs_pkbuf_push(pkbuf, OGS_PFCP_HEADER_LEN);
    memcpy(pkbuf->data, &h, OGS_PFCP_HEADER_LEN);
    return ogs_pfcp_parse_msg(pkbuf);
}

/* TS 29.244 V18.10.0 clause 5.34.2.3 and table 7.5.8.1-1 (Report Type "M", Downlink Data Report with "PDR ID | M") */
static void test_session_report_request(void)
{
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();
    ogs_pfcp_user_plane_report_t report;
    ogs_pfcp_message_t *msg;
    ogs_pkbuf_t *pkbuf;
    uint16_t offending = 0;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    /* a Downlink Data Report with the PDR and the QFI, as the MB-UPF sends it */
    memset(&report, 0, sizeof(report));
    report.type.downlink_data_report = 1;
    report.downlink_data.pdr_id = 3;
    report.downlink_data.qfi = 5;
    pkbuf = ogs_pfcp_build_session_report_request(OGS_PFCP_SESSION_REPORT_REQUEST_TYPE, &report);
    CHECK(pkbuf != NULL);
    msg = pkbuf ? parse_session_report(pkbuf) : NULL;
    CHECK(msg && msg->pfcp_session_report_request.report_type.u8 == 0x01);
    if (msg) {
        CHECK(smf_n4mb_handle_session_report_request(mbs_sess, &msg->pfcp_session_report_request, &offending) ==
                OGS_PFCP_CAUSE_REQUEST_ACCEPTED && offending == 0);
        ogs_pfcp_message_free(msg);
    }

    /* a User Plane Inactivity Report */
    memset(&report, 0, sizeof(report));
    report.type.user_plane_inactivity_report = 1;
    pkbuf = ogs_pfcp_build_session_report_request(OGS_PFCP_SESSION_REPORT_REQUEST_TYPE, &report);
    msg = pkbuf ? parse_session_report(pkbuf) : NULL;
    CHECK(msg && msg->pfcp_session_report_request.report_type.u8 == 0x08);
    if (msg) {
        CHECK(smf_n4mb_handle_session_report_request(mbs_sess, &msg->pfcp_session_report_request, &offending) ==
                OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
        ogs_pfcp_message_free(msg);
    }

    /* malformed: no Report Type; DLDR without the Downlink Data Report; one without PDR ID */
    {
        ogs_pfcp_session_report_request_t req;

        memset(&req, 0, sizeof(req));
        CHECK(smf_n4mb_handle_session_report_request(mbs_sess, &req, &offending) ==
                OGS_PFCP_CAUSE_MANDATORY_IE_MISSING && offending == OGS_PFCP_REPORT_TYPE_TYPE);
        req.report_type.presence = 1;
        req.report_type.u8 = 0x01;
        CHECK(smf_n4mb_handle_session_report_request(mbs_sess, &req, &offending) ==
                OGS_PFCP_CAUSE_MANDATORY_IE_MISSING && offending == OGS_PFCP_DOWNLINK_DATA_REPORT_TYPE);
        req.downlink_data_report.presence = 1;
        CHECK(smf_n4mb_handle_session_report_request(mbs_sess, &req, &offending) ==
                OGS_PFCP_CAUSE_MANDATORY_IE_MISSING && offending == OGS_PFCP_PDR_ID_TYPE);
        /* another type (an error indication report): accepted, nothing done */
        req.report_type.u8 = 0x04;
        CHECK(smf_n4mb_handle_session_report_request(mbs_sess, &req, &offending) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    }

    smf_mbs_sess_release(mbs_sess);
}

/* TS 29.244 V18.10.0 clause 5.34.2.5: with MBS charging "the MB-SMF shall provision URR(s) ... no charging quotas ... Only
 * volume-based measurement"; the MB-UPF "shall set the MBSCH feature flag"; the URR is as src/upf/mbs-charging.c checks it
 * (Measurement Method volume 0x02, Reporting Triggers octet 5 PERIO 0x01 and VOLTH 0x02, Measurement Period, Volume
 * Threshold) */
static void test_bc611374a04e_20ec79dbc58c_4438111d1461_ad4ec137c460_mbs_charging_urr(void)
{
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();
    ogs_pfcp_node_t node;
    ogs_pfcp_message_t *msg;
    uint64_t volume = 0;
    uint32_t period = 0;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    memset(&node, 0, sizeof(node));
    mbs_sess->pfcp_node = &node;

    /* the configuration: off by default; with enabled both values are required and positive */
    CHECK(!smf_mbs_charging_enabled(&volume, &period));
    CHECK(smf_mbs_charging_configure(NULL, NULL, NULL) && !smf_mbs_charging_enabled(NULL, NULL));
    CHECK(smf_mbs_charging_configure("false", NULL, NULL) && !smf_mbs_charging_enabled(NULL, NULL));
    CHECK(!smf_mbs_charging_configure("true", NULL, NULL) && !smf_mbs_charging_enabled(NULL, NULL));
    CHECK(!smf_mbs_charging_configure("true", "1000", NULL));
    CHECK(!smf_mbs_charging_configure("true", NULL, "60"));
    CHECK(!smf_mbs_charging_configure("true", "0", "60") && !smf_mbs_charging_configure("true", "1000", "0"));
    CHECK(!smf_mbs_charging_configure("true", "-5", "60") && !smf_mbs_charging_configure("true", "10x", "60"));
    CHECK(!smf_mbs_charging_configure("yes", "1000", "60"));
    CHECK(!smf_mbs_charging_enabled(NULL, NULL));

    /* off: no URR, whatever the MB-UPF says */
    node.up_function_features.mbsch = 1;
    msg = build_and_parse_establishment(mbs_sess);
    CHECK(msg && !msg->pfcp_session_establishment_request.create_urr[0].presence);
    CHECK(ogs_list_empty(&mbs_sess->pfcp.urr_list));

    CHECK(smf_mbs_charging_configure("true", "123456789012", "3600"));
    CHECK(smf_mbs_charging_enabled(&volume, &period) && volume == 123456789012ULL && period == 3600);

    /* on, MB-UPF without MBSCH: no URR (logged) */
    node.up_function_features.mbsch = 0;
    msg = build_and_parse_establishment(mbs_sess);
    CHECK(msg && !msg->pfcp_session_establishment_request.create_urr[0].presence);
    CHECK(ogs_list_empty(&mbs_sess->pfcp.urr_list));

    /* on, MB-UPF with MBSCH: the Create URR */
    node.up_function_features.mbsch = 1;
    msg = build_and_parse_establishment(mbs_sess);
    CHECK(msg != NULL);
    if (msg) {
        ogs_pfcp_tlv_create_urr_t *urr = &msg->pfcp_session_establishment_request.create_urr[0];
        ogs_pfcp_volume_threshold_t vt;

        CHECK(urr->presence && urr->urr_id.presence && urr->urr_id.u32 == 1);
        CHECK(urr->measurement_method.presence && urr->measurement_method.u8 == 0x02);
        CHECK(urr->reporting_triggers.presence && urr->reporting_triggers.u24 == 0x030000);
        CHECK(urr->measurement_period.presence && urr->measurement_period.u32 == 3600);
        CHECK(urr->volume_threshold.presence);
        memset(&vt, 0, sizeof(vt));
        CHECK(ogs_pfcp_parse_volume(&vt, &urr->volume_threshold) > 0 && vt.tovol && !vt.dlvol && !vt.ulvol &&
                vt.total_volume == 123456789012ULL);
        /* no quota, no time or event: nothing else of the URR */
        CHECK(!urr->volume_quota.presence && !urr->time_quota.presence && !urr->time_threshold.presence &&
                !urr->event_quota.presence && !urr->event_threshold.presence && !urr->linked_urr_id.presence);
        CHECK(!msg->pfcp_session_establishment_request.create_urr[1].presence);
    }
    CHECK(ogs_list_count(&mbs_sess->pfcp.urr_list) == 1);
    /* the same URR for a restoration or a move */
    msg = build_and_parse_establishment(mbs_sess);
    CHECK(msg && msg->pfcp_session_establishment_request.create_urr[0].urr_id.u32 == 1);
    CHECK(ogs_list_count(&mbs_sess->pfcp.urr_list) == 1);

    CHECK(smf_mbs_charging_configure("false", NULL, NULL));
    mbs_sess->pfcp_node = NULL;
    smf_mbs_sess_release(mbs_sess);
}

/* TS 29.244 V18.10.0 clause 5.34.2.5 and tables 7.5.8.3-1, 7.5.7.2-1, 7.5.5.2-1: the usage reports as the MB-UPF sends
 * them (ogs_pfcp_build_session_report_request(), the builder src/upf uses): "URR ID | M", "UR-SEQN | M", "Usage Report
 * Trigger | M" and the Volume Measurement */
static void test_usage_reports(void)
{
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();
    ogs_pfcp_node_t node;
    ogs_pfcp_user_plane_report_t report;
    ogs_pfcp_message_t *msg;
    ogs_pkbuf_t *pkbuf;
    ogs_pfcp_urr_t *urr;
    uint16_t offending = 0;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    memset(&node, 0, sizeof(node));
    node.up_function_features.mbsch = 1;
    mbs_sess->pfcp_node = &node;
    CHECK(smf_mbs_charging_configure("true", "1000", "60"));
    urr = smf_mbs_sess_charging_urr(mbs_sess);
    CHECK(urr != NULL);
    if (!urr) return;

    /* a Session Report Request, Report Type USAR (bit 2) with a report of the periodic trigger */
    memset(&report, 0, sizeof(report));
    report.type.usage_report = 1;
    report.num_of_usage_report = 2;
    report.usage_report[0].id = urr->id;
    report.usage_report[0].seqn = 7;
    report.usage_report[0].rep_trigger.periodic_reporting = 1;
    report.usage_report[0].start_time = 1000;
    report.usage_report[0].end_time = 1060;
    report.usage_report[0].vol_measurement.tovol = 1;
    report.usage_report[0].vol_measurement.dlvol = 1;
    report.usage_report[0].vol_measurement.total_volume = 600;
    report.usage_report[0].vol_measurement.downlink_volume = 600;
    report.usage_report[1] = report.usage_report[0];
    report.usage_report[1].seqn = 8;
    report.usage_report[1].vol_measurement.total_volume = 400;
    report.usage_report[1].vol_measurement.downlink_volume = 400;
    pkbuf = ogs_pfcp_build_session_report_request(OGS_PFCP_SESSION_REPORT_REQUEST_TYPE, &report);
    CHECK(pkbuf != NULL);
    msg = pkbuf ? parse_session_report(pkbuf) : NULL;
    CHECK(msg && msg->pfcp_session_report_request.report_type.u8 == 0x02);
    if (msg) {
        CHECK(smf_n4mb_handle_session_report_request(mbs_sess, &msg->pfcp_session_report_request, &offending) ==
                OGS_PFCP_CAUSE_REQUEST_ACCEPTED && offending == 0);
        CHECK(mbs_sess->usage_reports == 2 && mbs_sess->usage_total_volume == 1000 &&
                mbs_sess->usage_downlink_volume == 1000);
        ogs_pfcp_message_free(msg);
    }

    /* USAR without a Usage Report; a report without UR-SEQN; one for a URR the MB-SMF did not provision (ignored) */
    {
        ogs_pfcp_session_report_request_t req;

        memset(&req, 0, sizeof(req));
        req.report_type.presence = 1;
        req.report_type.u8 = 0x02;
        CHECK(smf_n4mb_handle_session_report_request(mbs_sess, &req, &offending) ==
                OGS_PFCP_CAUSE_MANDATORY_IE_MISSING && offending == OGS_PFCP_USAGE_REPORT_SESSION_REPORT_REQUEST_TYPE);
        req.usage_report[0].presence = 1;
        CHECK(smf_n4mb_handle_session_report_request(mbs_sess, &req, &offending) ==
                OGS_PFCP_CAUSE_MANDATORY_IE_MISSING && offending == OGS_PFCP_URR_ID_TYPE);
        req.usage_report[0].urr_id.presence = 1;
        req.usage_report[0].urr_id.u32 = urr->id;
        CHECK(smf_n4mb_handle_session_report_request(mbs_sess, &req, &offending) ==
                OGS_PFCP_CAUSE_MANDATORY_IE_MISSING && offending == OGS_PFCP_UR_SEQN_TYPE);
        req.usage_report[0].ur_seqn.presence = 1;
        CHECK(smf_n4mb_handle_session_report_request(mbs_sess, &req, &offending) ==
                OGS_PFCP_CAUSE_MANDATORY_IE_MISSING && offending == OGS_PFCP_USAGE_REPORT_TRIGGER_TYPE);
        req.usage_report[0].usage_report_trigger.presence = 1;
        req.usage_report[0].usage_report_trigger.u24 = 0x800000;
        /* no Volume Measurement: nothing to add, accepted */
        CHECK(smf_n4mb_handle_session_report_request(mbs_sess, &req, &offending) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
        CHECK(mbs_sess->usage_reports == 3 && mbs_sess->usage_total_volume == 1000);
        req.usage_report[0].urr_id.u32 = urr->id + 5;
        CHECK(smf_n4mb_handle_session_report_request(mbs_sess, &req, &offending) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
        CHECK(mbs_sess->usage_reports == 3);
    }

    /* the Session Deletion Response (TERMR) and the Session Modification Response (IMMER) carry the same IEs */
    {
        ogs_pfcp_session_deletion_response_t del;
        ogs_pfcp_session_modification_response_t mod;
        ogs_pfcp_volume_measurement_t vm;
        uint8_t vmbuf[64];

        memset(&vm, 0, sizeof(vm));
        vm.tovol = 1;
        vm.dlvol = 1;
        vm.total_volume = 50;
        vm.downlink_volume = 50;
        memset(&del, 0, sizeof(del));
        del.usage_report[0].presence = 1;
        del.usage_report[0].urr_id.presence = 1;
        del.usage_report[0].urr_id.u32 = urr->id;
        del.usage_report[0].ur_seqn.presence = 1;
        del.usage_report[0].usage_report_trigger.presence = 1;
        del.usage_report[0].usage_report_trigger.u24 = 0x000800;
        del.usage_report[0].volume_measurement.presence = 1;
        ogs_pfcp_build_volume_measurement(&del.usage_report[0].volume_measurement, &vm, vmbuf, sizeof(vmbuf));
        CHECK(smf_mbs_sess_take_usage_reports_of_deletion_response(mbs_sess, &del, &offending) ==
                OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
        CHECK(mbs_sess->usage_reports == 4 && mbs_sess->usage_total_volume == 1050);

        memset(&mod, 0, sizeof(mod));
        mod.usage_report[0].presence = 1;
        mod.usage_report[0].urr_id.presence = 1;
        mod.usage_report[0].urr_id.u32 = urr->id;
        mod.usage_report[0].ur_seqn.presence = 1;
        mod.usage_report[0].usage_report_trigger.presence = 1;
        mod.usage_report[0].usage_report_trigger.u24 = 0x800000;
        mod.usage_report[0].volume_measurement.presence = 1;
        ogs_pfcp_build_volume_measurement(&mod.usage_report[0].volume_measurement, &vm, vmbuf, sizeof(vmbuf));
        CHECK(smf_mbs_sess_take_usage_reports_of_modification_response(mbs_sess, &mod, &offending) ==
                OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
        CHECK(mbs_sess->usage_reports == 5 && mbs_sess->usage_total_volume == 1100);
        /* a Volume Measurement that cannot be read */
        mod.usage_report[0].volume_measurement.len = 1;
        CHECK(smf_mbs_sess_take_usage_reports_of_modification_response(mbs_sess, &mod, &offending) ==
                OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT && offending == OGS_PFCP_VOLUME_MEASUREMENT_TYPE);
    }

    CHECK(smf_mbs_charging_configure("false", NULL, NULL));
    mbs_sess->pfcp_node = NULL;
    smf_mbs_sess_release(mbs_sess);
}

/* TS 29.244 V18.10.0 clause 5.34.2.5: the MB-SMF may request the report of the volume measurement "by setting the QAURR
 * (Query All URRs) flag" when a chargeable event occurs (TS 32.279 V18.1.0 table 5.2.1.2-2: Connection established with
 * NG-RAN, Connection released with NG-RAN: close the counts and start new counts) */
static void test_query_all_urrs(void)
{
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();
    ogs_pfcp_node_t node;
    smf_n4mb_modification_t mod;
    smf_mbs_tunnel_change_t change;
    ogs_pfcp_message_t *msg;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    memset(&node, 0, sizeof(node));
    mbs_sess->pfcp_node = &node;
    node.up_function_features.mbsch = 1;

    memset(&change, 0, sizeof(change));
    change.has_add = true;
    change.add_addr.ipv4 = 1;
    change.add_addr.len = OGS_IPV4_LEN;
    change.add_addr.addr = htonl(0x0a141e28);
    change.add_teid = 0x11;
    change.add_id = 1;
    memset(&mod, 0, sizeof(mod));
    mod.tunnel = &change;

    /* the flag is the one of the modification: PFCPSMReq-Flags, QAURR is bit 3 */
    msg = build_and_parse_modification_of(mbs_sess, &mod);
    CHECK(msg && !msg->pfcp_session_modification_request.pfcpsmreq_flags.presence);
    mod.query_all_urrs = true;
    msg = build_and_parse_modification_of(mbs_sess, &mod);
    CHECK(msg && msg->pfcp_session_modification_request.pfcpsmreq_flags.presence &&
            msg->pfcp_session_modification_request.pfcpsmreq_flags.u8 == 0x04);

    /* the chargeable event asks for it only with a URR at the MB-UPF */
    CHECK(!smf_mbs_sess_has_charging_urr(mbs_sess));
    CHECK(smf_mbs_charging_configure("true", "1000", "60"));
    CHECK(!smf_mbs_sess_has_charging_urr(mbs_sess));       /* on, no URR yet */
    CHECK(smf_mbs_sess_charging_urr(mbs_sess) != NULL);
    CHECK(smf_mbs_sess_has_charging_urr(mbs_sess));
    node.up_function_features.mbsch = 0;
    CHECK(!smf_mbs_sess_has_charging_urr(mbs_sess));       /* the MB-UPF of the session cannot */
    node.up_function_features.mbsch = 1;
    CHECK(smf_mbs_charging_configure("false", NULL, NULL));
    CHECK(!smf_mbs_sess_has_charging_urr(mbs_sess));       /* off again */

    mbs_sess->pfcp_node = NULL;
    smf_mbs_sess_release(mbs_sess);
}

/* The MBS subscription data that the SMF fetches from the UDM at the establishment of a PDU session (Nudm_SDM_Get of
 * "5mbs-data", TS 23.247 V19.3.0 clause 6.4.1: "The MBS subscription data is provided by the UDM to the SMF during or after
 * the establishment procedure of PDU Session") is cached whenever the answer comes: in any state of the PDU session, and
 * whether or not the CreateSMContext stream of the AMF is still there. The fetch is independent of that stream, so its
 * transaction has none. The tests drive the real entry of the SMF's event handler, smf_state_operational(), with the SBI
 * client event of the answer. */
#define MBS_DATA_BODY "{\"mbsAllowed\":true,\"mbsSessionIdList\":[{\"tmgi\":{\"mbsServiceId\":\"AF0ECE\"," \
        "\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}]}"

/* Hand the answer to the SMF as the SBI client does: the event carries the response and the id of the transaction */
static void deliver_mbs_data_answer(ogs_pool_id_t xact_id, int status, const char *body)
{
    smf_event_t e;
    ogs_fsm_t fsm;
    ogs_sbi_response_t *response = ogs_sbi_response_new();

    ogs_assert(response);
    response->status = status;
    response->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_GET);
    response->h.uri = ogs_strdup("http://127.0.0.12:7777/nudm-sdm/v2/imsi-001011234567892/5mbs-data");
    if (body) {
        ogs_sbi_header_set(response->http.headers, "Content-Type", "application/json");
        response->http.content = ogs_strdup(body);
    }

    memset(&e, 0, sizeof(e));
    memset(&fsm, 0, sizeof(fsm));
    e.h.id = OGS_EVENT_SBI_CLIENT;
    e.h.sbi.response = response;
    e.h.sbi.data = OGS_UINT_TO_POINTER(xact_id);
    smf_state_operational(&fsm, &e);
}

static smf_sess_t *new_unicast_session(ogs_fsm_handler_t state)
{
    smf_ue_t *smf_ue = smf_ue_add_by_supi((char *)"imsi-001011234567892");
    smf_sess_t *sess;

    ogs_assert(smf_ue);
    sess = smf_sess_add_by_psi(smf_ue, 1);
    ogs_assert(sess);
    sess->sm.state = state;
    return sess;
}

static void mbs_data_answer_in_state(ogs_fsm_handler_t state)
{
    smf_sess_t *sess = new_unicast_session(state);
    smf_ue_t *smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_sbi_xact_t *xact;

    xact = ogs_sbi_xact_add(sess->id, &sess->sbi, OpenAPI_service_name_nudm_sdm, NULL, smf_nudm_sdm_build_get, sess,
            (void *)OGS_SBI_RESOURCE_NAME_5MBS_DATA);
    CHECK(xact != NULL);
    if (!xact) {
        smf_ue_remove(smf_ue);
        return;
    }
    CHECK(xact->assoc_stream_id == OGS_INVALID_POOL_ID); /* the fetch is bound to no stream */
    CHECK(!smf_ue->mbs_subscription_data_valid);

    deliver_mbs_data_answer(xact->id, OGS_SBI_HTTP_STATUS_OK, MBS_DATA_BODY);

    CHECK(smf_ue->mbs_subscription_data_valid);
    CHECK(smf_ue->mbs_subscription_data != NULL && smf_ue->mbs_subscription_data->is_mbs_allowed &&
            smf_ue->mbs_subscription_data->mbs_allowed &&
            smf_ue->mbs_subscription_data->mbs_session_id_list &&
            smf_ue->mbs_subscription_data->mbs_session_id_list->count == 1);
    CHECK(sess->sm.state == state); /* the answer never moves the PDU session on */
    smf_ue_remove(smf_ue);
}

static void test_mbs_data_answer_in_every_session_state(void)
{
    mbs_data_answer_in_state((ogs_fsm_handler_t)smf_gsm_state_wait_5gc_sm_policy_association);
    mbs_data_answer_in_state((ogs_fsm_handler_t)smf_gsm_state_wait_pfcp_establishment);
    mbs_data_answer_in_state((ogs_fsm_handler_t)smf_gsm_state_operational);
    mbs_data_answer_in_state((ogs_fsm_handler_t)smf_gsm_state_5gc_n1_n2_reject);
    mbs_data_answer_in_state((ogs_fsm_handler_t)smf_gsm_state_wait_pfcp_deletion);
    mbs_data_answer_in_state((ogs_fsm_handler_t)smf_gsm_state_wait_5gc_n1_n2_release);
    mbs_data_answer_in_state((ogs_fsm_handler_t)smf_gsm_state_5gc_session_will_deregister);
}

/* A failed answer caches nothing and leaves the PDU session as it is; an answer for a session that is gone is dropped and
 * ends its transaction */
static void test_mbs_data_answer_failed_or_late(void)
{
    smf_sess_t *sess = new_unicast_session((ogs_fsm_handler_t)smf_gsm_state_operational);
    smf_ue_t *smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_sbi_xact_t *xact;
    ogs_pool_id_t xact_id;

    xact = ogs_sbi_xact_add(sess->id, &sess->sbi, OpenAPI_service_name_nudm_sdm, NULL, smf_nudm_sdm_build_get, sess,
            (void *)OGS_SBI_RESOURCE_NAME_5MBS_DATA);
    CHECK(xact != NULL);
    if (!xact) {
        smf_ue_remove(smf_ue);
        return;
    }
    deliver_mbs_data_answer(xact->id, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, NULL);
    CHECK(!smf_ue->mbs_subscription_data_valid && smf_ue->mbs_subscription_data == NULL);
    CHECK(sess->sm.state == (ogs_fsm_handler_t)smf_gsm_state_operational);

    xact = ogs_sbi_xact_add(sess->id, &sess->sbi, OpenAPI_service_name_nudm_sdm, NULL, smf_nudm_sdm_build_get, sess,
            (void *)OGS_SBI_RESOURCE_NAME_5MBS_DATA);
    CHECK(xact != NULL);
    if (!xact) {
        smf_ue_remove(smf_ue);
        return;
    }
    xact_id = xact->id;
    smf_ue_remove(smf_ue); /* the session is gone, its transaction is not: it ends with its answer */
    CHECK(ogs_sbi_xact_find_by_id(xact_id) == xact);
    deliver_mbs_data_answer(xact_id, OGS_SBI_HTTP_STATUS_OK, MBS_DATA_BODY);
    CHECK(ogs_sbi_xact_find_by_id(xact_id) == NULL);
}

/* ------------------------------------------------------------------------------------------------------------------
 * The subscription for a change of the MBS subscription data (TS 23.247 V18.8.0 clause 7.2.1.2 step 4: "and subscribes to be
 * notified when this subscription data is modified using Nudm_SDM_Subscribe"), its answer, its removal, and the notification.
 * The answers and the notification enter as the SBI client and the SBI server hand them to the SMF; the requests the SMF
 * sends are read from its transactions (a UDM NF instance with a client makes the discovery succeed; nothing is polled, so
 * nothing reaches a peer).
 */
#define MBS_SUPI "imsi-001011234567892"
#define MBS_SUBS_URI "http://127.0.0.12:7777/nudm-sdm/v2/" MBS_SUPI "/sdm-subscriptions/7"

/* The requests that were handed to the client of \p nf's nudm-sdm service and are not answered: nothing is polled, so a request
 * that was sent stays in the connection list of its client. */
static int udm_requests(ogs_sbi_nf_instance_t *nf)
{
    ogs_sbi_client_t *client = ogs_sbi_client_find_by_service(nf, OpenAPI_service_name_nudm_sdm);

    ogs_assert(client);
    return (int)ogs_list_count(&client->connection_list);
}

static ogs_sbi_nf_instance_t *add_udm_instance(void)
{
    ogs_sbi_nf_instance_t *nf = ogs_sbi_nf_instance_add();
    ogs_sbi_nf_service_t *service;
    ogs_sbi_client_t *client;
    ogs_sockaddr_t *addr = NULL;

    ogs_sbi_nf_instance_set_id(nf, (char *)"udm-of-the-subscription-test");
    ogs_sbi_nf_instance_set_type(nf, OpenAPI_nf_type_UDM);
    nf->nf_status = OpenAPI_nf_status_REGISTERED;
    service = ogs_sbi_nf_service_add(nf, (char *)"nudm-sdm", OpenAPI_service_name_nudm_sdm, OpenAPI_uri_scheme_http);
    ogs_sbi_nf_service_add_version(service, OGS_SBI_API_V2, "2.0.0", NULL);
    ogs_assert(OGS_OK == ogs_getaddrinfo(&addr, AF_UNSPEC, "127.0.0.12", 7777, 0));
    /* one client for the address, as the SMF finds it by the Location of a subscription */
    client = ogs_sbi_client_find(OpenAPI_uri_scheme_http, NULL, 7777, addr, NULL);
    if (!client)
        client = ogs_sbi_client_add(OpenAPI_uri_scheme_http, NULL, 7777, addr, NULL);
    ogs_assert(client);
    OGS_SBI_SETUP_CLIENT(service, client);
    ogs_freeaddrinfo(addr);
    return nf;
}

static void remove_udm_instance(ogs_sbi_nf_instance_t *nf)
{
    ogs_sbi_nf_instance_remove(nf);
}

static smf_sess_t *new_session_with_slice(ogs_fsm_handler_t state)
{
    smf_sess_t *sess = new_unicast_session(state);

    sess->session.name = ogs_strdup("internet");
    sess->s_nssai.sst = 1;
    sess->s_nssai.sd.v = 1;
    ogs_plmn_id_build(&sess->serving_plmn_id, 1, 1, 2);
    return sess;
}

static int count_subscribe_xacts(smf_sess_t *sess)
{
    int n = 0;
    ogs_sbi_xact_t *xact = NULL;

    ogs_list_for_each(&sess->sbi.xact_list, xact)
        if (xact->service_name == OpenAPI_service_name_nudm_sdm && xact->state == SMF_SDM_STATE_MBS_SUBSCRIBE)
            n++;
    return n;
}

static ogs_sbi_xact_t *find_subscribe_xact(smf_sess_t *sess)
{
    ogs_sbi_xact_t *xact = NULL;

    ogs_list_for_each(&sess->sbi.xact_list, xact)
        if (xact->service_name == OpenAPI_service_name_nudm_sdm && xact->state == SMF_SDM_STATE_MBS_SUBSCRIBE)
            return xact;
    return NULL;
}

static int count_get_xacts(smf_sess_t *sess)
{
    int n = 0;
    ogs_sbi_xact_t *xact = NULL;

    ogs_list_for_each(&sess->sbi.xact_list, xact)
        if (xact->service_name == OpenAPI_service_name_nudm_sdm && xact->request &&
                strcmp(xact->request->h.method, OGS_SBI_HTTP_METHOD_GET) == 0)
            n++;
    return n;
}

/* The fetch of the data (a GET of 5mbs-data) is in flight for the session: its transaction */
static ogs_sbi_xact_t *fetch_xact(smf_sess_t *sess)
{
    return ogs_sbi_xact_add(sess->id, &sess->sbi, OpenAPI_service_name_nudm_sdm, NULL, smf_nudm_sdm_build_get, sess,
            (void *)OGS_SBI_RESOURCE_NAME_5MBS_DATA);
}

/* Hand an answer to the SMF as the SBI client does */
static void deliver_answer(ogs_pool_id_t xact_id, const char *method, const char *uri, int status, const char *location,
        const char *body)
{
    smf_event_t e;
    ogs_fsm_t fsm;
    ogs_sbi_response_t *response = ogs_sbi_response_new();

    ogs_assert(response);
    response->status = status;
    response->h.method = ogs_strdup(method);
    response->h.uri = ogs_strdup(uri);
    if (location)
        ogs_sbi_header_set(response->http.headers, "Location", location);
    if (body) {
        ogs_sbi_header_set(response->http.headers, "Content-Type", "application/json");
        response->http.content = ogs_strdup(body);
    }

    memset(&e, 0, sizeof(e));
    memset(&fsm, 0, sizeof(fsm));
    e.h.id = OGS_EVENT_SBI_CLIENT;
    e.h.sbi.response = response;
    e.h.sbi.data = OGS_UINT_TO_POINTER(xact_id);
    smf_state_operational(&fsm, &e);
}

#define SUBSCRIBE_URI "http://127.0.0.12:7777/nudm-sdm/v2/" MBS_SUPI "/sdm-subscriptions"
#define SUBSCRIPTION_BODY "{\"nfInstanceId\":\"2e1cf1f2-4d5e-41ee-b6a3-5e3c8e1b6d11\"," \
        "\"callbackReference\":\"http://127.0.0.4:7777/nsmf-callback/v1/sdmsubscription-notify/" MBS_SUPI "/5mbs-data\"," \
        "\"monitoredResourceUris\":[\"/" MBS_SUPI "/5mbs-data\"]}"

static void deliver_subscribe_answer(ogs_pool_id_t xact_id, int status, const char *location)
{
    deliver_answer(xact_id, OGS_SBI_HTTP_METHOD_POST, SUBSCRIBE_URI, status, location,
            status == OGS_SBI_HTTP_STATUS_CREATED ? SUBSCRIPTION_BODY : NULL);
}

static void deliver_fetch_answer(smf_sess_t *sess, int status)
{
    ogs_sbi_xact_t *xact = fetch_xact(sess);

    CHECK(xact != NULL);
    if (!xact)
        return;
    deliver_answer(xact->id, OGS_SBI_HTTP_METHOD_GET, "http://127.0.0.12:7777/nudm-sdm/v2/" MBS_SUPI "/5mbs-data", status, NULL,
            status == OGS_SBI_HTTP_STATUS_OK ? MBS_DATA_BODY : NULL);
}

/* The request: TS 23.247 V18.8.0 clause 7.2.1.2 step 4, "Nudm_SDM_Subscribe (SUPI, MBS subscription data, selected DNN, S-NSSAI
 * of the HPLMN or SNPN, Serving PLMN ID (or PLMN ID and NID))": the ueId of the URI, monitoredResourceUris, dnn, singleNssai,
 * plmnId. TS 29.503 V19.7.0 table 6.1.6.2.3-1: the monitored URI is "an absolute URI or an absolute-path reference";
 * table 6.1.6.2.21-1: "it should use distinct callback URIs for each subscription". */
static void test_mbs_data_subscription_request(void)
{
    smf_sess_t *sess = new_session_with_slice((ogs_fsm_handler_t)smf_gsm_state_operational);
    smf_ue_t *smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_sbi_request_t *request, *sm_request;
    cJSON *json, *item;
    char *sm_callback;

    ogs_sbi_nf_instance_set_id(ogs_sbi_self()->nf_instance, (char *)"2e1cf1f2-4d5e-41ee-b6a3-5e3c8e1b6d11");

    request = smf_nudm_sdm_build_mbs_data_subscription(sess, NULL);
    CHECK(request != NULL);
    if (!request) {
        smf_ue_remove(smf_ue);
        return;
    }
    CHECK_STR("POST", request->h.method);
    CHECK_STR("nudm-sdm", request->h.service.name);
    CHECK_STR("v2", request->h.api.version);
    CHECK_STR(MBS_SUPI, request->h.resource.component[0]);
    CHECK_STR("sdm-subscriptions", request->h.resource.component[1]);
    CHECK(request->h.resource.component[2] == NULL);

    json = request->http.content ? cJSON_Parse(request->http.content) : NULL;
    CHECK(json != NULL);
    if (json) {
        item = cJSON_GetObjectItemCaseSensitive(json, "monitoredResourceUris");
        CHECK(cJSON_IsArray(item) && cJSON_GetArraySize(item) == 1);
        CHECK(cJSON_IsString(cJSON_GetArrayItem(item, 0)) &&
                strcmp(cJSON_GetArrayItem(item, 0)->valuestring, "/" MBS_SUPI "/5mbs-data") == 0);
        item = cJSON_GetObjectItemCaseSensitive(json, "callbackReference");
        CHECK(cJSON_IsString(item) && strstr(item->valuestring,
                    "/nsmf-callback/v1/sdmsubscription-notify/" MBS_SUPI "/5mbs-data") != NULL);
        item = cJSON_GetObjectItemCaseSensitive(json, "nfInstanceId");
        CHECK(cJSON_IsString(item) && strcmp(item->valuestring, "2e1cf1f2-4d5e-41ee-b6a3-5e3c8e1b6d11") == 0);
        item = cJSON_GetObjectItemCaseSensitive(json, "implicitUnsubscribe");
        CHECK(cJSON_IsTrue(item));
        item = cJSON_GetObjectItemCaseSensitive(json, "dnn");
        CHECK(cJSON_IsString(item) && strcmp(item->valuestring, "internet") == 0);
        item = cJSON_GetObjectItemCaseSensitive(json, "singleNssai");
        CHECK(cJSON_IsObject(item) && cJSON_GetObjectItemCaseSensitive(item, "sst") &&
                cJSON_GetObjectItemCaseSensitive(item, "sst")->valueint == 1);
        item = cJSON_GetObjectItemCaseSensitive(json, "plmnId");
        CHECK(cJSON_IsObject(item) && cJSON_GetObjectItemCaseSensitive(item, "mcc") &&
                strcmp(cJSON_GetObjectItemCaseSensitive(item, "mcc")->valuestring, "001") == 0);
        /* the IE of the LimitedSubscriptions feature, which the request does not claim */
        CHECK(cJSON_GetObjectItemCaseSensitive(json, "uniqueSubscription") == NULL);
        CHECK(cJSON_GetObjectItemCaseSensitive(json, "supportedFeatures") == NULL);
        cJSON_Delete(json);
    }

    /* the callback of the subscription of the session management data is another one */
    sm_request = smf_nudm_sdm_build_subscription(sess, (void *)OGS_SBI_RESOURCE_NAME_SM_DATA);
    CHECK(sm_request != NULL);
    if (sm_request) {
        json = cJSON_Parse(sm_request->http.content);
        sm_callback = json && cJSON_GetObjectItemCaseSensitive(json, "callbackReference") ?
            cJSON_GetObjectItemCaseSensitive(json, "callbackReference")->valuestring : NULL;
        CHECK(sm_callback != NULL && strstr(sm_callback, "/5mbs-data") == NULL);
        if (json)
            cJSON_Delete(json);
        ogs_sbi_request_free(sm_request);
    }
    ogs_sbi_request_free(request);

    /* TS 29.503 V19.7.0 clause 5.2.2.4.2: "a DELETE request to the resource identified by the URI previously received during
     * subscription creation" */
    request = smf_nudm_sdm_build_mbs_data_unsubscription(MBS_SUBS_URI);
    CHECK(request != NULL);
    if (request) {
        CHECK_STR("DELETE", request->h.method);
        CHECK_STR(MBS_SUBS_URI, request->h.uri);
        CHECK(request->http.content == NULL);
        ogs_sbi_request_free(request);
    }
    smf_ue_remove(smf_ue);
}

/* The monitored URI of a subscription made at the UDM is an absolute-path reference: TS 29.503 V19.7.0 table 6.1.6.2.3-1 asks for
 * "either an absolute URI or an absolute-path reference"; a reference that begins with a single slash is an absolute-path
 * reference, one that does not begin with a slash is a relative-path reference (IETF RFC 3986 clause 4.2). */
static bool is_absolute_path_reference(const char *uri)
{
    return uri && uri[0] == '/' && uri[1] != '/' && uri[1] != '\0';
}

static void test_sm_data_subscription_monitored_uri(void)
{
    smf_sess_t *sess = new_session_with_slice((ogs_fsm_handler_t)smf_gsm_state_operational);
    smf_ue_t *smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_sbi_request_t *request;
    cJSON *json, *item;

    ogs_sbi_nf_instance_set_id(ogs_sbi_self()->nf_instance, (char *)"2e1cf1f2-4d5e-41ee-b6a3-5e3c8e1b6d11");

    /* the subscription of the session management data of the UE, made when the PDU session is established */
    request = smf_nudm_sdm_build_subscription(sess, (void *)OGS_SBI_RESOURCE_NAME_SM_DATA);
    CHECK(request != NULL);
    if (request) {
        CHECK_STR("POST", request->h.method);
        CHECK_STR(MBS_SUPI, request->h.resource.component[0]);
        CHECK_STR("sdm-subscriptions", request->h.resource.component[1]);

        json = request->http.content ? cJSON_Parse(request->http.content) : NULL;
        CHECK(json != NULL);
        if (json) {
            item = cJSON_GetObjectItemCaseSensitive(json, "monitoredResourceUris");
            CHECK(cJSON_IsArray(item) && cJSON_GetArraySize(item) == 1);
            CHECK(cJSON_IsString(cJSON_GetArrayItem(item, 0)));
            if (cJSON_IsString(cJSON_GetArrayItem(item, 0))) {
                CHECK(is_absolute_path_reference(cJSON_GetArrayItem(item, 0)->valuestring));
                CHECK_STR("/" MBS_SUPI "/sm-data", cJSON_GetArrayItem(item, 0)->valuestring);
            }
            /* what else the request says is not touched by the form of the monitored URI */
            item = cJSON_GetObjectItemCaseSensitive(json, "callbackReference");
            CHECK(cJSON_IsString(item) && strstr(item->valuestring,
                        "/nsmf-callback/v1/sdmsubscription-notify/" MBS_SUPI) != NULL);
            item = cJSON_GetObjectItemCaseSensitive(json, "nfInstanceId");
            CHECK(cJSON_IsString(item) && strcmp(item->valuestring, "2e1cf1f2-4d5e-41ee-b6a3-5e3c8e1b6d11") == 0);
            item = cJSON_GetObjectItemCaseSensitive(json, "implicitUnsubscribe");
            CHECK(cJSON_IsTrue(item));
            item = cJSON_GetObjectItemCaseSensitive(json, "uniqueSubscription");
            CHECK(cJSON_IsTrue(item));
            item = cJSON_GetObjectItemCaseSensitive(json, "dnn");
            CHECK(cJSON_IsString(item) && strcmp(item->valuestring, "internet") == 0);
            cJSON_Delete(json);
        }
        ogs_sbi_request_free(request);
    }

    /* the subscription of the MBS subscription data has the same form, with its own resource name */
    request = smf_nudm_sdm_build_mbs_data_subscription(sess, NULL);
    CHECK(request != NULL);
    if (request) {
        json = request->http.content ? cJSON_Parse(request->http.content) : NULL;
        CHECK(json != NULL);
        if (json) {
            item = cJSON_GetObjectItemCaseSensitive(json, "monitoredResourceUris");
            CHECK(cJSON_IsArray(item) && cJSON_GetArraySize(item) == 1);
            CHECK(cJSON_IsString(cJSON_GetArrayItem(item, 0)));
            if (cJSON_IsString(cJSON_GetArrayItem(item, 0)))
                CHECK(is_absolute_path_reference(cJSON_GetArrayItem(item, 0)->valuestring));
            cJSON_Delete(json);
        }
        ogs_sbi_request_free(request);
    }

    smf_ue_remove(smf_ue);
}

/* The GET of the MBS subscription data has one query parameter, supported-features (TS 29.503 V19.7.0 table 6.1.3.31.3.1-1), and
 * the SMF claims no feature: the request has none. The GET of the session management data keeps single-nssai, plmn-id and dnn. */
static void test_96295fd0155a_mbs_data_get_has_no_undefined_query_parameter(void)
{
    smf_sess_t *sess = new_session_with_slice((ogs_fsm_handler_t)smf_gsm_state_operational);
    smf_ue_t *smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_sbi_request_t *request;

    request = smf_nudm_sdm_build_get(sess, (void *)OGS_SBI_RESOURCE_NAME_5MBS_DATA);
    CHECK(request != NULL);
    if (request) {
        CHECK_STR("GET", request->h.method);
        CHECK_STR("nudm-sdm", request->h.service.name);
        CHECK_STR("v2", request->h.api.version);
        CHECK_STR(MBS_SUPI, request->h.resource.component[0]);
        CHECK_STR("5mbs-data", request->h.resource.component[1]);
        CHECK(ogs_sbi_header_get(request->http.params, OGS_SBI_PARAM_SINGLE_NSSAI) == NULL);
        CHECK(ogs_sbi_header_get(request->http.params, OGS_SBI_PARAM_PLMN_ID) == NULL);
        CHECK(ogs_sbi_header_get(request->http.params, OGS_SBI_PARAM_DNN) == NULL);
        CHECK(ogs_hash_count(request->http.params) == 0);
        ogs_sbi_request_free(request);
    }

    request = smf_nudm_sdm_build_get(sess, (void *)OGS_SBI_RESOURCE_NAME_SM_DATA);
    CHECK(request != NULL);
    if (request) {
        CHECK_STR("GET", request->h.method);
        CHECK_STR("sm-data", request->h.resource.component[1]);
        CHECK(ogs_sbi_header_get(request->http.params, OGS_SBI_PARAM_SINGLE_NSSAI) != NULL);
        CHECK(ogs_sbi_header_get(request->http.params, OGS_SBI_PARAM_PLMN_ID) != NULL);
        CHECK_STR("internet", ogs_sbi_header_get(request->http.params, OGS_SBI_PARAM_DNN));
        CHECK(ogs_hash_count(request->http.params) == 3);
        ogs_sbi_request_free(request);
    }

    smf_ue_remove(smf_ue);
}

/* The subscription follows the fetch: made once the data is cached, one for the UE, bound to no stream; a failed fetch makes
 * none. */
static void test_mbs_data_subscribes_after_the_fetch(void)
{
    ogs_sbi_nf_instance_t *udm = add_udm_instance();
    smf_sess_t *sess = new_session_with_slice((ogs_fsm_handler_t)smf_gsm_state_operational);
    smf_ue_t *smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    smf_sess_t *other;
    ogs_sbi_xact_t *xact;
    ogs_pool_id_t xact_id;
    int sent;

    ogs_sbi_nf_instance_set_id(ogs_sbi_self()->nf_instance, (char *)"2e1cf1f2-4d5e-41ee-b6a3-5e3c8e1b6d11");

    /* a fetch that failed: no data, so no subscription */
    sent = udm_requests(udm);
    deliver_fetch_answer(sess, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);
    CHECK(count_subscribe_xacts(sess) == 0 && !smf_ue->mbs_data_subscription.pending);
    CHECK(udm_requests(udm) == sent);                       /* nothing was sent: no data to subscribe for */

    /* a fetch that answered: the request is out (one more at the client), and no stream is waiting for it */
    sent = udm_requests(udm);
    deliver_fetch_answer(sess, OGS_SBI_HTTP_STATUS_OK);
    CHECK(smf_ue->mbs_subscription_data_valid);
    CHECK(count_subscribe_xacts(sess) == 1 && smf_ue->mbs_data_subscription.pending);
    CHECK(udm_requests(udm) == sent + 1);                   /* the subscription went out */
    xact = find_subscribe_xact(sess);
    CHECK(xact != NULL);
    if (!xact) {
        smf_ue_remove(smf_ue);
        remove_udm_instance(udm);
        return;
    }
    xact_id = xact->id;
    CHECK(xact->assoc_stream_id == OGS_INVALID_POOL_ID);
    CHECK(xact->request && strcmp(xact->request->h.method, OGS_SBI_HTTP_METHOD_POST) == 0 &&
            xact->request->http.content && strstr(xact->request->http.content, "/" MBS_SUPI "/5mbs-data") != NULL);

    /* the data is fetched again (a second PDU session, or the same one): no second subscription while one is out */
    other = smf_sess_add_by_psi(smf_ue, 2);
    CHECK(other != NULL);
    other->sm.state = (ogs_fsm_handler_t)smf_gsm_state_operational;
    other->session.name = ogs_strdup("internet");
    other->s_nssai.sst = 1;
    sent = udm_requests(udm);
    deliver_fetch_answer(other, OGS_SBI_HTTP_STATUS_OK);
    CHECK(count_subscribe_xacts(other) == 0 && count_subscribe_xacts(sess) == 1);
    CHECK(udm_requests(udm) == sent);                       /* no second subscription */

    /* the answer: the subscription is the UE's */
    deliver_subscribe_answer(xact_id, OGS_SBI_HTTP_STATUS_CREATED, MBS_SUBS_URI);
    CHECK(ogs_sbi_xact_find_by_id(xact_id) == NULL);
    CHECK(!smf_ue->mbs_data_subscription.pending && smf_ue->mbs_data_subscription.id != NULL &&
            strcmp(smf_ue->mbs_data_subscription.id, "7") == 0);
    CHECK(smf_ue->mbs_data_subscription.resource_uri != NULL &&
            strcmp(smf_ue->mbs_data_subscription.resource_uri, MBS_SUBS_URI) == 0);
    CHECK(smf_ue->mbs_data_subscription.client != NULL);
    CHECK(sess->sm.state == (ogs_fsm_handler_t)smf_gsm_state_operational);

    /* a later fetch finds the subscription: none again */
    sent = udm_requests(udm);
    deliver_fetch_answer(sess, OGS_SBI_HTTP_STATUS_OK);
    CHECK(count_subscribe_xacts(sess) == 0 && count_subscribe_xacts(other) == 0 && smf_ue->mbs_data_subscription.id != NULL);
    CHECK(udm_requests(udm) == sent);

    /* the removal, as the last PDU session of the UE goes: the DELETE is sent, the UE holds nothing, a second removal sends
     * nothing */
    sent = udm_requests(udm);
    CHECK(smf_nudm_sdm_unsubscribe_mbs_data(smf_ue));
    CHECK(smf_ue->mbs_data_subscription.id == NULL && smf_ue->mbs_data_subscription.resource_uri == NULL);
    CHECK(udm_requests(udm) == sent + 1);
    CHECK(!smf_nudm_sdm_unsubscribe_mbs_data(smf_ue));
    CHECK(udm_requests(udm) == sent + 1);

    smf_ue_remove(smf_ue);
    remove_udm_instance(udm);
}

/* A subscription that is not made leaves the PDU session and the cached data as they are, and the UE may ask again. TS 29.503
 * V19.7.0 clause 5.2.2.3.2: "404 Not Found" (no data of the UE), "501 Not Implemented" (a resource that cannot be monitored). */
static void test_mbs_data_subscription_not_made(void)
{
    ogs_sbi_nf_instance_t *udm = add_udm_instance();
    smf_sess_t *sess = new_session_with_slice((ogs_fsm_handler_t)smf_gsm_state_operational);
    smf_ue_t *smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_sbi_xact_t *xact;
    ogs_pool_id_t xact_id;
    static const int statuses[] = { OGS_SBI_HTTP_STATUS_NOT_FOUND, OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED,
        OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR };
    size_t i;

    ogs_sbi_nf_instance_set_id(ogs_sbi_self()->nf_instance, (char *)"2e1cf1f2-4d5e-41ee-b6a3-5e3c8e1b6d11");

    deliver_fetch_answer(sess, OGS_SBI_HTTP_STATUS_OK);
    for (i = 0; i < sizeof(statuses) / sizeof(statuses[0]); i++) {
        xact = find_subscribe_xact(sess);
        CHECK(xact != NULL);
        if (!xact)
            break;
        xact_id = xact->id;
        deliver_subscribe_answer(xact_id, statuses[i], NULL);
        CHECK(ogs_sbi_xact_find_by_id(xact_id) == NULL);
        CHECK(!smf_ue->mbs_data_subscription.pending && smf_ue->mbs_data_subscription.id == NULL);
        CHECK(smf_ue->mbs_subscription_data_valid && smf_ue->mbs_subscription_data != NULL);
        CHECK(sess->sm.state == (ogs_fsm_handler_t)smf_gsm_state_operational);
        /* the next fetch asks again */
        deliver_fetch_answer(sess, OGS_SBI_HTTP_STATUS_OK);
    }

    /* a 201 with no Location, or one that names no subscription, makes none */
    xact = find_subscribe_xact(sess);
    CHECK(xact != NULL);
    if (xact) {
        xact_id = xact->id;
        deliver_subscribe_answer(xact_id, OGS_SBI_HTTP_STATUS_CREATED, NULL);
        CHECK(!smf_ue->mbs_data_subscription.pending && smf_ue->mbs_data_subscription.id == NULL);
    }
    deliver_fetch_answer(sess, OGS_SBI_HTTP_STATUS_OK);
    xact = find_subscribe_xact(sess);
    CHECK(xact != NULL);
    if (xact) {
        xact_id = xact->id;
        deliver_subscribe_answer(xact_id, OGS_SBI_HTTP_STATUS_CREATED,
                "http://127.0.0.12:7777/nudm-sdm/v2/" MBS_SUPI "/sdm-subscriptions");
        CHECK(!smf_ue->mbs_data_subscription.pending && smf_ue->mbs_data_subscription.id == NULL);
    }

    /* nothing answers: the timer of the transaction ends it, the UE may ask again */
    deliver_fetch_answer(sess, OGS_SBI_HTTP_STATUS_OK);
    xact = find_subscribe_xact(sess);
    CHECK(xact != NULL && smf_ue->mbs_data_subscription.pending);
    if (xact) {
        smf_event_t e;
        ogs_fsm_t fsm;

        xact_id = xact->id;
        memset(&e, 0, sizeof(e));
        memset(&fsm, 0, sizeof(fsm));
        e.h.id = OGS_EVENT_SBI_TIMER;
        e.h.timer_id = OGS_TIMER_SBI_CLIENT_WAIT;
        e.h.sbi.data = OGS_UINT_TO_POINTER(xact_id);
        smf_state_operational(&fsm, &e);
        CHECK(ogs_sbi_xact_find_by_id(xact_id) == NULL);
        CHECK(!smf_ue->mbs_data_subscription.pending && smf_ue->mbs_data_subscription.id == NULL);
        CHECK(sess->sm.state == (ogs_fsm_handler_t)smf_gsm_state_operational);
    }

    /* the request cannot be sent (no UDM to discover): logged, the session and the data stay */
    remove_udm_instance(udm);
    udm = NULL;
    sess->sbi.service_name_array[OpenAPI_service_name_nudm_sdm].nf_instance_id = NULL;
    deliver_fetch_answer(sess, OGS_SBI_HTTP_STATUS_OK);
    CHECK(count_subscribe_xacts(sess) == 0 && !smf_ue->mbs_data_subscription.pending &&
            smf_ue->mbs_subscription_data_valid);

    smf_ue_remove(smf_ue);
}

/* The answer belongs to the UE: it is taken when the PDU session that asked is gone (its transaction is not, as the test of the
 * fetch shows), and when the UE is gone too the subscription is removed at once. */
static void test_mbs_data_subscription_answer_after_the_session(void)
{
    ogs_sbi_nf_instance_t *udm = add_udm_instance();
    smf_sess_t *sess = new_session_with_slice((ogs_fsm_handler_t)smf_gsm_state_operational);
    smf_ue_t *smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    smf_sess_t *other = smf_sess_add_by_psi(smf_ue, 2);
    ogs_sbi_xact_t *xact;
    ogs_pool_id_t xact_id;
    ogs_sockaddr_t *addr = NULL;

    ogs_sbi_nf_instance_set_id(ogs_sbi_self()->nf_instance, (char *)"2e1cf1f2-4d5e-41ee-b6a3-5e3c8e1b6d11");
    CHECK(other != NULL);

    /* the session that asked goes, another one of the UE stays: the answer is the UE's */
    deliver_fetch_answer(sess, OGS_SBI_HTTP_STATUS_OK);
    xact = find_subscribe_xact(sess);
    CHECK(xact != NULL);
    if (!xact) {
        smf_ue_remove(smf_ue);
        remove_udm_instance(udm);
        return;
    }
    xact_id = xact->id;
    smf_sess_remove(sess);
    CHECK(ogs_sbi_xact_find_by_id(xact_id) == xact && smf_ue->mbs_data_subscription.pending);
    deliver_subscribe_answer(xact_id, OGS_SBI_HTTP_STATUS_CREATED, MBS_SUBS_URI);
    CHECK(ogs_sbi_xact_find_by_id(xact_id) == NULL);
    CHECK(!smf_ue->mbs_data_subscription.pending && smf_ue->mbs_data_subscription.id != NULL &&
            strcmp(smf_ue->mbs_data_subscription.id, "7") == 0);
    CHECK(smf_nudm_sdm_unsubscribe_mbs_data(smf_ue));
    smf_ue_remove(smf_ue);

    /* the UE goes while the request is out: the answer finds no UE and removes the subscription. The Location names an address
     * no client exists for; the client that the answer makes for it shows that the answer took the path of the removal. */
    sess = new_session_with_slice((ogs_fsm_handler_t)smf_gsm_state_operational);
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    deliver_fetch_answer(sess, OGS_SBI_HTTP_STATUS_OK);
    xact = find_subscribe_xact(sess);
    CHECK(xact != NULL);
    if (xact) {
        xact_id = xact->id;
        smf_ue_remove(smf_ue);
        CHECK(ogs_sbi_xact_find_by_id(xact_id) == xact);
        ogs_assert(OGS_OK == ogs_getaddrinfo(&addr, AF_UNSPEC, "127.0.0.13", 7781, 0));
        CHECK(ogs_sbi_client_find(OpenAPI_uri_scheme_http, NULL, 7781, addr, NULL) == NULL);
        deliver_subscribe_answer(xact_id, OGS_SBI_HTTP_STATUS_CREATED,
                "http://127.0.0.13:7781/nudm-sdm/v2/" MBS_SUPI "/sdm-subscriptions/9");
        CHECK(ogs_sbi_xact_find_by_id(xact_id) == NULL);
        {
            ogs_sbi_client_t *client = ogs_sbi_client_find(OpenAPI_uri_scheme_http, NULL, 7781, addr, NULL);

            CHECK(client != NULL);
            CHECK(client && ogs_list_count(&client->connection_list) == 1);        /* the DELETE */
        }
        ogs_freeaddrinfo(addr);
    } else {
        smf_ue_remove(smf_ue);
    }
    remove_udm_instance(udm);
}

/* The notification: TS 29.503 V19.7.0 clause 5.2.2.5.2 (ModificationNotification of NotifyItem and ChangeItem, TS 29.571
 * V19.8.0 clauses 5.2.3.3, 5.2.4.8, 5.2.4.9), read as the SMF reads it from the wire: ogs_sbi_parse_request() of a POST to its
 * callback resource, then the status the handler answers with. */
static int deliver_notification(const char *resource_uri_path, const char *json)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    ogs_sbi_message_t parsed;
    int status;

    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_POST);
    request->h.uri = ogs_strdup(resource_uri_path);
    request->http.content = ogs_strdup(json);
    request->http.content_length = strlen(json);
    ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
    memset(&parsed, 0, sizeof(parsed));
    CHECK(ogs_sbi_parse_request(&parsed, request) == OGS_OK);
    status = smf_nsmf_callback_sdm_data_change_notify_status(&parsed);
    ogs_sbi_message_free(&parsed);
    ogs_sbi_request_free(request);
    return status;
}

#define MBS_NOTIFY_PATH "/nsmf-callback/v1/sdmsubscription-notify/" MBS_SUPI "/5mbs-data"

static void make_tmgi_for_test(ogs_tmgi_t *tmgi, const char *service_id)
{
    memset(tmgi, 0, sizeof(*tmgi));
    tmgi->mbs_service_id = (char *)service_id;
    ogs_plmn_id_build(&tmgi->plmn_id, 1, 1, 2);
}

static char *change_of(const char *resource_id, const char *changes, const char *subscription_id)
{
    char *text = ogs_msprintf("{\"notifyItems\":[{\"resourceId\":\"%s\",\"changes\":%s}]%s%s%s}", resource_id, changes,
            subscription_id ? ",\"subscriptionId\":\"" : "", subscription_id ? subscription_id : "",
            subscription_id ? "\"" : "");
    ogs_assert(text);
    return text;
}

static int notify(const char *resource_id, const char *changes, const char *subscription_id)
{
    char *text = change_of(resource_id, changes, subscription_id);
    int status = deliver_notification(MBS_NOTIFY_PATH, text);

    ogs_free(text);
    return status;
}

static smf_ue_t *ue_with_subscription(ogs_sbi_nf_instance_t *udm, smf_sess_t **out_sess)
{
    smf_sess_t *sess = new_session_with_slice((ogs_fsm_handler_t)smf_gsm_state_operational);
    smf_ue_t *smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_sbi_xact_t *xact;

    deliver_fetch_answer(sess, OGS_SBI_HTTP_STATUS_OK);
    xact = find_subscribe_xact(sess);
    CHECK(xact != NULL);
    if (xact)
        deliver_subscribe_answer(xact->id, OGS_SBI_HTTP_STATUS_CREATED, MBS_SUBS_URI);
    CHECK(smf_ue->mbs_data_subscription.id != NULL);
    *out_sess = sess;
    return smf_ue;
}

static void test_mbs_data_change_notification(void)
{
    ogs_sbi_nf_instance_t *udm = add_udm_instance();
    smf_sess_t *sess = NULL;
    smf_ue_t *smf_ue;
    ogs_tmgi_t af0ece, af0ecf;
    const char *rid = "/" MBS_SUPI "/5mbs-data";
    int sent;

    ogs_sbi_nf_instance_set_id(ogs_sbi_self()->nf_instance, (char *)"2e1cf1f2-4d5e-41ee-b6a3-5e3c8e1b6d11");
    make_tmgi_for_test(&af0ece, "AF0ECE");
    make_tmgi_for_test(&af0ecf, "AF0ECF");
    smf_ue = ue_with_subscription(udm, &sess);
    CHECK(smf_ue_mbs_join_authorized(smf_ue, &af0ece, NULL, false));
    CHECK(!smf_ue_mbs_join_authorized(smf_ue, &af0ecf, NULL, false));

    /* an item added to a list that the notification replaces: applied once, the later join is decided on it */
    CHECK(notify(rid, "[{\"op\":\"ADD\",\"path\":\"/mbsSessionIdList/-\",\"newValue\":{\"tmgi\":{\"mbsServiceId\":\"AF0ECF\","
                "\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}}]", "7") == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(smf_ue->mbs_subscription_data->mbs_session_id_list->count == 2);
    CHECK(smf_ue_mbs_join_authorized(smf_ue, &af0ecf, NULL, false) && smf_ue_mbs_join_authorized(smf_ue, &af0ece, NULL, false));

    /* the item taken out again */
    CHECK(notify(rid, "[{\"op\":\"REMOVE\",\"path\":\"/mbsSessionIdList/1\"}]", NULL) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(smf_ue->mbs_subscription_data->mbs_session_id_list->count == 1);
    CHECK(!smf_ue_mbs_join_authorized(smf_ue, &af0ecf, NULL, false) && smf_ue_mbs_join_authorized(smf_ue, &af0ece, NULL, false));

    /* the multicast authorization revoked: the TMGI is in the list, the UE may not use the service */
    CHECK(notify(rid, "[{\"op\":\"REPLACE\",\"path\":\"/mbsAllowed\",\"origValue\":true,\"newValue\":false}]", "7") ==
            OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(smf_ue->mbs_subscription_data_valid && smf_ue->mbs_subscription_data->is_mbs_allowed &&
            !smf_ue->mbs_subscription_data->mbs_allowed);
    CHECK(!smf_ue_mbs_join_authorized(smf_ue, &af0ece, NULL, false));

    /* the whole resource replaced (path "": clause 5.2.4.8 of TS 29.571), and deleted */
    CHECK(notify(rid, "[{\"op\":\"REPLACE\",\"path\":\"\",\"newValue\":{\"mbsAllowed\":true,\"mbsSessionIdList\":"
                "[{\"tmgi\":{\"mbsServiceId\":\"AF0ECF\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}]}}]", NULL) ==
            OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(smf_ue_mbs_join_authorized(smf_ue, &af0ecf, NULL, false) && !smf_ue_mbs_join_authorized(smf_ue, &af0ece, NULL, false));
    CHECK(notify(rid, "[{\"op\":\"REMOVE\",\"path\":\"\"}]", NULL) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(smf_ue->mbs_subscription_data_valid && smf_ue->mbs_subscription_data != NULL);
    CHECK(!smf_ue_mbs_join_authorized(smf_ue, &af0ecf, NULL, false));
    CHECK(notify(rid, "[{\"op\":\"ADD\",\"path\":\"\",\"newValue\":{\"mbsAllowed\":true}}]", NULL) ==
            OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(smf_ue_mbs_join_authorized(smf_ue, &af0ecf, NULL, true));       /* the Any UE indication */

    /* several changes of one notification, in order; a move */
    CHECK(notify(rid, "[{\"op\":\"ADD\",\"path\":\"/mbsSessionIdList\",\"newValue\":[{\"tmgi\":{\"mbsServiceId\":\"AF0ECE\","
                "\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}]},{\"op\":\"MOVE\",\"from\":\"/mbsSessionIdList\","
                "\"path\":\"/ueMbsAssistanceInfo\"}]", NULL) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(smf_ue->mbs_subscription_data->ue_mbs_assistance_info != NULL &&
            smf_ue->mbs_subscription_data->mbs_session_id_list == NULL);

    /* the forms of the resource id: without the leading slash, and as an absolute URI with the API root */
    CHECK(notify(MBS_SUPI "/5mbs-data", "[{\"op\":\"REPLACE\",\"path\":\"/mbsAllowed\",\"newValue\":false}]", NULL) ==
            OGS_SBI_HTTP_STATUS_NO_CONTENT && !smf_ue->mbs_subscription_data->mbs_allowed);
    CHECK(notify("http://127.0.0.12:7777/nudm-sdm/v2/" MBS_SUPI "/5mbs-data",
                "[{\"op\":\"REPLACE\",\"path\":\"/mbsAllowed\",\"newValue\":true}]", NULL) == OGS_SBI_HTTP_STATUS_NO_CONTENT &&
            smf_ue->mbs_subscription_data->mbs_allowed);

    /* a change that cannot be applied: the cache is emptied (every join is rejected rather than decided on data known to be
     * out of date), the data is fetched again, and the notification is answered as received */
    CHECK(count_get_xacts(sess) == 0);
    sent = udm_requests(udm);
    CHECK(notify(rid, "[{\"op\":\"REPLACE\",\"path\":\"/mbsSessionIdList/3/tmgi\",\"newValue\":{}}]", NULL) ==
            OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(udm_requests(udm) == sent + 1);                           /* the fetch of the data */
    CHECK(!smf_ue->mbs_subscription_data_valid && smf_ue->mbs_subscription_data == NULL);
    CHECK(!smf_ue_mbs_join_authorized(smf_ue, &af0ece, NULL, true));
    CHECK(count_get_xacts(sess) == 1);
    deliver_fetch_answer(sess, OGS_SBI_HTTP_STATUS_OK);             /* the answer of the fetch restores it */
    CHECK(smf_ue->mbs_subscription_data_valid && smf_ue_mbs_join_authorized(smf_ue, &af0ece, NULL, false));
    CHECK(count_subscribe_xacts(sess) == 0);                         /* and does not subscribe again */
    {
        ogs_sbi_xact_t *get = NULL, *xact;

        ogs_list_for_each(&sess->sbi.xact_list, xact)
            if (xact->request && strcmp(xact->request->h.method, OGS_SBI_HTTP_METHOD_GET) == 0)
                get = xact;
        CHECK(get != NULL && get->assoc_stream_id == OGS_INVALID_POOL_ID);
    }

    /* a change for data the UE does not hold, and one that is no object: the same */
    CHECK(notify(rid, "[{\"op\":\"REPLACE\",\"path\":\"\",\"newValue\":[1]}]", NULL) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(!smf_ue->mbs_subscription_data_valid);

    /* the context: TS 29.503 V19.7.0 table 6.1.7.3-1, CONTEXT_NOT_FOUND, 404 "It is used when no corresponding context
     * exists": another subscription of the UE, a UE that has none, a UE the SMF does not know */
    deliver_fetch_answer(sess, OGS_SBI_HTTP_STATUS_OK);
    CHECK(notify(rid, "[{\"op\":\"REPLACE\",\"path\":\"/mbsAllowed\",\"newValue\":false}]", "8") == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK(smf_ue->mbs_subscription_data->mbs_allowed);
    CHECK(notify("/imsi-001019999999999/5mbs-data", "[{\"op\":\"REPLACE\",\"path\":\"/mbsAllowed\",\"newValue\":false}]",
                NULL) == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    smf_nudm_sdm_unsubscribe_mbs_data(smf_ue);
    CHECK(notify(rid, "[{\"op\":\"REPLACE\",\"path\":\"/mbsAllowed\",\"newValue\":false}]", NULL) == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    CHECK(smf_ue->mbs_subscription_data->mbs_allowed);

    /* the notification of the session management data and a resource the SMF did not subscribe to are as before */
    CHECK(notify(MBS_SUPI "/sm-data", "[{\"op\":\"REPLACE\",\"path\":\"/x\",\"newValue\":1}]", NULL) ==
            OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(notify(MBS_SUPI "/am-data", "[{\"op\":\"REPLACE\",\"path\":\"/x\",\"newValue\":1}]", NULL) ==
            OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(notify("5mbs-data", "[{\"op\":\"REPLACE\",\"path\":\"/x\",\"newValue\":1}]", NULL) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);

    smf_ue_remove(smf_ue);
    remove_udm_instance(udm);
}

/* The subscription goes with the last PDU session of the UE (SMF_SESS_CLEAR, which ends every release of a PDU session):
 * not with a session that is not the last. */
static void test_mbs_data_subscription_goes_with_the_last_session(void)
{
    ogs_sbi_nf_instance_t *udm = add_udm_instance();
    smf_sess_t *sess = NULL, *other;
    smf_ue_t *smf_ue;
    ogs_pool_id_t ue_id;
    int sent;

    ogs_sbi_nf_instance_set_id(ogs_sbi_self()->nf_instance, (char *)"2e1cf1f2-4d5e-41ee-b6a3-5e3c8e1b6d11");
    smf_ue = ue_with_subscription(udm, &sess);
    ue_id = smf_ue->id;
    other = smf_sess_add_by_psi(smf_ue, 2);
    CHECK(other != NULL && smf_ue->mbs_data_subscription.id != NULL);

    sent = udm_requests(udm);
    SMF_SESS_CLEAR(sess);                                   /* one of two: the subscription stays */
    CHECK(smf_ue_find_by_id(ue_id) == smf_ue && smf_ue->mbs_data_subscription.id != NULL);
    CHECK(udm_requests(udm) == sent);

    SMF_SESS_CLEAR(other);                                  /* the last: the DELETE goes, and the UE with it */
    CHECK(smf_ue_find_by_id(ue_id) == NULL);
    CHECK(udm_requests(udm) == sent + 1);

    /* a UE that holds no subscription, and one whose request is still out, send nothing */
    sess = new_session_with_slice((ogs_fsm_handler_t)smf_gsm_state_operational);
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ue_id = smf_ue->id;
    sent = udm_requests(udm);
    SMF_SESS_CLEAR(sess);
    CHECK(smf_ue_find_by_id(ue_id) == NULL && udm_requests(udm) == sent);

    sess = new_session_with_slice((ogs_fsm_handler_t)smf_gsm_state_operational);
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ue_id = smf_ue->id;
    deliver_fetch_answer(sess, OGS_SBI_HTTP_STATUS_OK);
    CHECK(smf_ue->mbs_data_subscription.pending);
    sent = udm_requests(udm);
    SMF_SESS_CLEAR(sess);
    CHECK(smf_ue_find_by_id(ue_id) == NULL && udm_requests(udm) == sent);

    remove_udm_instance(udm);
}

/* ------------------------------------------------------------------------------------------------------------------
 * A join of the UE that the SMF refuses leaves the PDU session as it is.
 *
 * The UE's PDU SESSION MODIFICATION REQUEST with a Requested MBS container is handled by gsm_handle_pdu_session_modification_
 * request(), the function that the state of the PDU session calls for the message (gsm-sm.c, SMF_EVT_5GSM_MESSAGE); the state
 * machine moves the PDU session to its exception state, which clears it, when the function does not return OGS_OK. The stream
 * of the request belongs to the HTTP backend that received it and cannot be made outside of it, so the tests hand the function a
 * stream of their own (the header that every backend stream starts with, and a server whose send action keeps the answer): the
 * answer that the AMF would receive is parsed as the AMF parses it, and its N1 SM container is decoded as the UE decodes it.
 */
#define MBS_JOIN_PSI 1
#define MBS_JOIN_PTI 7
#define MBS_JOIN_TMGI_A "AF0ECE"
#define MBS_JOIN_TMGI_B "AF0ECF"
#define MBS_JOIN_TMGI_UNKNOWN "BADBAD"

/* a TMGI of the request: type TMGI and the operation in the header octet, the length octet of the TMGI, its six octets (TS 24.501
 * V19.8.0 clause 9.11.4.30) */
#define MBS_JOIN_ENTRY_LEN 8
#define MBS_JOIN_OPERATION_JOIN 1
#define MBS_JOIN_OPERATION_LEAVE 2

static struct {
    ogs_sbi_stream_common_t common;
} join_stream;
static ogs_sbi_server_t join_server;
static ogs_sbi_server_actions_t join_server_actions;

static struct {
    int count;              /* answers sent on the stream */
    int status;             /* HTTP status of the last one */
    ogs_pkbuf_t *n1;        /* its N1 SM container, kept for the checks */
    bool has_n2;            /* it carries N2 SM information */
    ogs_pkbuf_t *n2;        /* which is kept for the checks */
} join_answer;

static void join_answer_reset(void)
{
    if (join_answer.n1)
        ogs_pkbuf_free(join_answer.n1);
    if (join_answer.n2)
        ogs_pkbuf_free(join_answer.n2);
    memset(&join_answer, 0, sizeof(join_answer));
}

/* What the server does with an answer: the AMF's view of it */
static bool join_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    ogs_sbi_message_t message;
    ogs_pkbuf_t *part;

    join_answer.count++;
    join_answer.status = response->status;
    if (join_answer.n1) {
        ogs_pkbuf_free(join_answer.n1);
        join_answer.n1 = NULL;
    }
    join_answer.has_n2 = false;
    if (join_answer.n2) {
        ogs_pkbuf_free(join_answer.n2);
        join_answer.n2 = NULL;
    }

    response->h.uri = ogs_strdup("/nsmf-pdusession/v1/sm-contexts/1/modify");
    if (ogs_sbi_parse_response(&message, response) == OGS_OK) {
        part = ogs_sbi_find_part_by_content_id(&message, (char *)OGS_SBI_CONTENT_5GNAS_SM_ID);
        if (part)
            join_answer.n1 = ogs_pkbuf_copy(part);
        part = ogs_sbi_find_part_by_content_id(&message, (char *)OGS_SBI_CONTENT_NGAP_SM_ID);
        join_answer.has_n2 = part != NULL;
        if (part)
            join_answer.n2 = ogs_pkbuf_copy(part);
        ogs_sbi_message_free(&message);
    } else {
        CHECK(!"the answer of the SMF cannot be parsed");
    }
    ogs_sbi_response_free(response);
    return true;
}

static void join_stream_init(void)
{
    memset(&join_server, 0, sizeof(join_server));
    memset(&join_server_actions, 0, sizeof(join_server_actions));
    join_server_actions.send_response = join_send_response;
    join_server.actions = &join_server_actions;
    memset(&join_stream, 0, sizeof(join_stream));
    join_stream.common.server = &join_server;
    join_answer_reset();
}

/* One TMGI of the Requested MBS container */
static int join_entry(uint8_t *out, const char *service_id, uint8_t operation)
{
    ogs_tmgi_t tmgi;
    NGAP_TMGI_t asn_tmgi;

    memset(&asn_tmgi, 0, sizeof(asn_tmgi));
    make_tmgi_for_test(&tmgi, service_id);
    ogs_ngap_5gs_tmgi_to_ASN(&tmgi, &asn_tmgi);
    out[0] = (uint8_t)(0x1 | ((operation & 0x03) << 2));
    out[1] = 6;
    memcpy(out + 2, asn_tmgi.buf, 6);
    ogs_free(asn_tmgi.buf);
    return MBS_JOIN_ENTRY_LEN;
}

/* The request of the UE, as the state machine hands it to the handler, and the handler's return value */
static int join_request(smf_sess_t *sess, uint8_t operation, const char *service_id_1, const char *service_id_2)
{
    ogs_nas_5gs_pdu_session_modification_request_t request;
    uint8_t container[2 * MBS_JOIN_ENTRY_LEN];
    int length = join_entry(container, service_id_1, operation);

    if (service_id_2)
        length += join_entry(container + length, service_id_2, operation);

    memset(&request, 0, sizeof(request));
    request.presencemask |= OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_REQUESTED_MBS_CONTAINER_PRESENT;
    request.requested_mbs_container.length = (uint16_t)length;
    request.requested_mbs_container.buffer = container;

    sess->pti = MBS_JOIN_PTI;
    join_answer_reset();
    return gsm_handle_pdu_session_modification_request(sess, (ogs_sbi_stream_t *)&join_stream, &request);
}

static smf_mbs_sess_t *join_mbs_session(ogs_tmgi_t *tmgi, const char *service_id)
{
    smf_mbs_sess_create_result_e result;
    smf_mbs_sess_t *mbs_sess;

    make_tmgi_for_test(tmgi, service_id);
    mbs_sess = smf_mbs_sess_create(tmgi, false, NULL, "MULTICAST", NULL, NULL, false, &result);
    CHECK(mbs_sess != NULL && result == SMF_MBS_SESS_CREATE_OK);
    return mbs_sess;
}

static void join_mbs_session_release(smf_mbs_sess_t *mbs_sess)
{
    if (!mbs_sess)
        return;
    mbs_sess->pfcp_node = NULL;
    smf_mbs_sess_release(mbs_sess);
}

/* The MBS subscription data of the UE, cached as the answer of the UDM gives it */
static void join_cache_subscription(smf_sess_t *sess, const char *body)
{
    smf_ue_t *smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_sbi_xact_t *xact;

    xact = ogs_sbi_xact_add(sess->id, &sess->sbi, OpenAPI_service_name_nudm_sdm, NULL, smf_nudm_sdm_build_get, sess,
            (void *)OGS_SBI_RESOURCE_NAME_5MBS_DATA);
    CHECK(xact != NULL);
    if (!xact)
        return;
    if (smf_ue->mbs_subscription_data) {
        OpenAPI_mbs_subscription_data_free(smf_ue->mbs_subscription_data);
        smf_ue->mbs_subscription_data = NULL;
        smf_ue->mbs_subscription_data_valid = false;
    }
    deliver_mbs_data_answer(xact->id, OGS_SBI_HTTP_STATUS_OK, body);
}

#define JOIN_DATA_A_ONLY "{\"mbsAllowed\":true,\"mbsSessionIdList\":[{\"tmgi\":{\"mbsServiceId\":\"" MBS_JOIN_TMGI_A \
        "\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}]}"
#define JOIN_DATA_A_AND_B "{\"mbsAllowed\":true,\"mbsSessionIdList\":[{\"tmgi\":{\"mbsServiceId\":\"" MBS_JOIN_TMGI_A \
        "\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}},{\"tmgi\":{\"mbsServiceId\":\"" MBS_JOIN_TMGI_B \
        "\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}]}"
#define JOIN_DATA_REVOKED "{\"mbsAllowed\":false,\"mbsSessionIdList\":[{\"tmgi\":{\"mbsServiceId\":\"" MBS_JOIN_TMGI_A \
        "\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}}]}"

/* The answer is a PDU SESSION MODIFICATION REJECT of the PDU session and the PTI of the request, 5GSM cause #29 "user
 * authentication or authorization failed" (TS 24.501 V19.8.0 clause 6.4.2.4.1), in the HTTP status 403 that the SMF uses for a
 * refusal by the subscription, with no N2 SM information (TS 23.247 V18.8.0 clause 7.2.1.3 step 5) */
static void join_check_refusal(int rv)
{
    ogs_nas_5gs_message_t nas;
    ogs_pkbuf_t *copy = NULL;

    CHECK(rv == OGS_OK);    /* the state machine ends the PDU session on any other value */
    CHECK(join_answer.count == 1);
    CHECK(join_answer.status == OGS_SBI_HTTP_STATUS_FORBIDDEN);
    CHECK(!join_answer.has_n2);
    CHECK(join_answer.n1 != NULL);
    if (!join_answer.n1)
        return;
    copy = ogs_pkbuf_copy(join_answer.n1);
    memset(&nas, 0, sizeof(nas));
    CHECK(ogs_nas_5gsm_decode(&nas, copy) == OGS_OK);
    CHECK(nas.gsm.h.message_type == OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REJECT);
    CHECK(nas.gsm.h.pdu_session_identity == MBS_JOIN_PSI);
    CHECK(nas.gsm.h.procedure_transaction_identity == MBS_JOIN_PTI);
    CHECK(nas.gsm.pdu_session_modification_reject.gsm_cause == OGS_5GSM_CAUSE_USER_AUTHENTICATION_OR_AUTHORIZATION_FAILED);
    ogs_pkbuf_free(copy);
}

typedef struct {
    smf_sess_t *sess;
    smf_ue_t *smf_ue;
    ogs_pool_id_t sess_id, smf_ue_id;
    ogs_tmgi_t tmgi_a, tmgi_b;
    smf_mbs_sess_t *mbs_a, *mbs_b;
    int xacts;      /* SBI transactions of the PDU session when the request is made */
} join_fixture_t;

/* The PDU session is where it was: the SMF context of the UE holds it, in its state, nothing is pending for it (no QoS flow to
 * modify, no transaction started) */
static void join_check_session_kept(join_fixture_t *f)
{
    CHECK(smf_ue_find_by_id(f->smf_ue_id) != NULL);
    CHECK(smf_sess_find_by_id(f->sess_id) == f->sess);
    CHECK(f->sess->sm.state == (ogs_fsm_handler_t)smf_gsm_state_operational);
    CHECK(ogs_list_empty(&f->sess->qos_flow_to_modify_list));
    CHECK((int)ogs_list_count(&f->sess->sbi.xact_list) == f->xacts);
}

/* What the COMMAND of an accepted request says: the decision and the Rejection cause (octet 4 of the Received MBS information,
 * TS 24.501 V19.8.0 clause 9.11.4.31) of the TMGI in position \p index */
static int join_command_decision(int index, uint8_t *octet4)
{
    ogs_nas_5gs_message_t nas;
    ogs_pkbuf_t *copy;
    int ok = 0;

    if (!join_answer.n1)
        return 0;
    copy = ogs_pkbuf_copy(join_answer.n1);
    memset(&nas, 0, sizeof(nas));
    if (ogs_nas_5gsm_decode(&nas, copy) == OGS_OK &&
            nas.gsm.h.message_type == OGS_NAS_5GS_PDU_SESSION_MODIFICATION_COMMAND &&
            (nas.gsm.pdu_session_modification_command.presencemask &
                OGS_NAS_5GS_PDU_SESSION_MODIFICATION_COMMAND_RECEIVED_MBS_CONTAINER_PRESENT) &&
            nas.gsm.pdu_session_modification_command.received_mbs_container.length >= (index + 1) * 9) {
        *octet4 = ((const uint8_t *)nas.gsm.pdu_session_modification_command.received_mbs_container.buffer)[index * 9];
        ok = 1;
    }
    ogs_pkbuf_free(copy);
    return ok;
}

#define JOIN_DECISION_ACCEPTED 0x2
#define JOIN_DECISION_REMOVE 0x4
#define JOIN_DECISION_REJECTED_NO_CONTEXT ((5 << 5) | 0x3)

static void join_fixture_init(join_fixture_t *f, const char *data, bool with_b)
{
    memset(f, 0, sizeof(*f));
    join_stream_init();
    f->sess = new_session_with_slice((ogs_fsm_handler_t)smf_gsm_state_operational);
    f->smf_ue = smf_ue_find_by_id(f->sess->smf_ue_id);
    f->sess_id = f->sess->id;
    f->smf_ue_id = f->sess->smf_ue_id;
    f->mbs_a = join_mbs_session(&f->tmgi_a, MBS_JOIN_TMGI_A);
    if (with_b)
        f->mbs_b = join_mbs_session(&f->tmgi_b, MBS_JOIN_TMGI_B);
    if (data)
        join_cache_subscription(f->sess, data);
    f->xacts = (int)ogs_list_count(&f->sess->sbi.xact_list);
}

static void join_fixture_final(join_fixture_t *f)
{
    join_answer_reset();
    join_mbs_session_release(f->mbs_b);
    join_mbs_session_release(f->mbs_a);
    smf_ue_remove(f->smf_ue);
}

/* A join of a TMGI that the data of the UE does not allow: refused, and the PDU session stays */
static void test_refused_join_keeps_the_pdu_session(void)
{
    join_fixture_t f;
    int rv;

    /* the authorization is revoked (mbsAllowed false) */
    join_fixture_init(&f, JOIN_DATA_REVOKED, false);
    rv = join_request(f.sess, MBS_JOIN_OPERATION_JOIN, MBS_JOIN_TMGI_A, NULL);
    join_check_refusal(rv);
    join_check_session_kept(&f);
    CHECK(ogs_list_empty(&f.mbs_a->joined_sess_list));      /* the UE was not added to the session */
    join_fixture_final(&f);

    /* the TMGI is not in the list of the UE */
    join_fixture_init(&f, JOIN_DATA_A_ONLY, true);
    rv = join_request(f.sess, MBS_JOIN_OPERATION_JOIN, MBS_JOIN_TMGI_B, NULL);
    join_check_refusal(rv);
    join_check_session_kept(&f);
    CHECK(ogs_list_empty(&f.mbs_b->joined_sess_list));
    join_fixture_final(&f);

    /* no subscription data of the UE is cached: refused, not allowed */
    join_fixture_init(&f, NULL, false);
    rv = join_request(f.sess, MBS_JOIN_OPERATION_JOIN, MBS_JOIN_TMGI_A, NULL);
    join_check_refusal(rv);
    join_check_session_kept(&f);
    CHECK(ogs_list_empty(&f.mbs_a->joined_sess_list));
    join_fixture_final(&f);
}

/* One request with a TMGI the UE may join and one it may not: the form of the answer is a labelled choice of the SMF (the text is
 * silent, S109), the whole request is refused; none is joined and the PDU session stays. One with a TMGI the SMF holds no MBS
 * Session for next to a refused one is refused the same way. */
static void test_refused_join_in_a_request_of_several_tmgis(void)
{
    join_fixture_t f;
    int rv;

    join_fixture_init(&f, JOIN_DATA_A_ONLY, true);
    rv = join_request(f.sess, MBS_JOIN_OPERATION_JOIN, MBS_JOIN_TMGI_A, MBS_JOIN_TMGI_B);
    join_check_refusal(rv);
    join_check_session_kept(&f);
    CHECK(ogs_list_empty(&f.mbs_a->joined_sess_list));      /* nor the TMGI that alone would be accepted */
    CHECK(ogs_list_empty(&f.mbs_b->joined_sess_list));
    join_fixture_final(&f);

    join_fixture_init(&f, JOIN_DATA_REVOKED, false);
    rv = join_request(f.sess, MBS_JOIN_OPERATION_JOIN, MBS_JOIN_TMGI_A, MBS_JOIN_TMGI_UNKNOWN);
    join_check_refusal(rv);
    join_check_session_kept(&f);
    CHECK(ogs_list_empty(&f.mbs_a->joined_sess_list));
    join_fixture_final(&f);
}

/* The Received MBS container of the COMMAND, as the UE decodes it; 0 when there is none */
static int join_command_container(uint8_t *out, int size)
{
    ogs_nas_5gs_message_t nas;
    ogs_pkbuf_t *copy;
    int length = 0;

    if (!join_answer.n1)
        return 0;
    copy = ogs_pkbuf_copy(join_answer.n1);
    memset(&nas, 0, sizeof(nas));
    if (ogs_nas_5gsm_decode(&nas, copy) == OGS_OK &&
            nas.gsm.h.message_type == OGS_NAS_5GS_PDU_SESSION_MODIFICATION_COMMAND &&
            (nas.gsm.pdu_session_modification_command.presencemask &
                OGS_NAS_5GS_PDU_SESSION_MODIFICATION_COMMAND_RECEIVED_MBS_CONTAINER_PRESENT) &&
            nas.gsm.pdu_session_modification_command.received_mbs_container.length <= size) {
        length = nas.gsm.pdu_session_modification_command.received_mbs_container.length;
        memcpy(out, nas.gsm.pdu_session_modification_command.received_mbs_container.buffer, length);
    }
    ogs_pkbuf_free(copy);
    return length;
}

/* TS 24.501 V19.8.0 clause 6.3.2.2: the SMF "may include in the Received MBS container IE the MBS service area for each
 * multicast MBS session and include in it the MBS TAI list, the NR CGI list or both, that identify the service area(s) for
 * the local MBS service;". The accepted join of a session with an area gets it as an MBS TAI list (MSAI 01); a location
 * dependent session, whose areas are given by the service announcement (NOTE 2), gets none. */
static void test_be39466b7c7d_97a3139cff41_join_gives_the_service_area(void)
{
    static const uint8_t area_octets[] = { 0x07, 0x40, 0x00, 0xf1, 0x10, 0x00, 0x00, 0x01 };
    join_fixture_t f;
    uint8_t container[64];
    int length;
    cJSON *json = cJSON_Parse(area_1_text);
    OpenAPI_mbs_service_area_t *api_area = OpenAPI_mbs_service_area_parseFromJSON(json);

    cJSON_Delete(json);
    join_fixture_init(&f, JOIN_DATA_A_ONLY, false);
    CHECK(smf_mbs_service_area_from_openapi(api_area, &f.mbs_a->mbs_service_area));
    OpenAPI_mbs_service_area_free(api_area);

    /* the UE is in the area of the session */
    ogs_plmn_id_build(&f.sess->nr_tai.plmn_id, 1, 1, 2);
    f.sess->nr_tai.tac.v = 1;
    CHECK(join_request(f.sess, MBS_JOIN_OPERATION_JOIN, MBS_JOIN_TMGI_A, NULL) == OGS_OK);
    length = join_command_container(container, sizeof(container));
    CHECK(length == 9 + (int)sizeof(area_octets));
    CHECK(length > 0 && container[0] == ((0x1 << 3) | JOIN_DECISION_ACCEPTED));
    CHECK(length == 9 + (int)sizeof(area_octets) && memcmp(container + 9, area_octets, sizeof(area_octets)) == 0);

    f.mbs_a->location_dependent = true;
    /* the UE is in the area of the part */
    ogs_plmn_id_build(&f.sess->nr_tai.plmn_id, 1, 1, 2);
    f.sess->nr_tai.tac.v = 1;
    CHECK(join_request(f.sess, MBS_JOIN_OPERATION_JOIN, MBS_JOIN_TMGI_A, NULL) == OGS_OK);
    length = join_command_container(container, sizeof(container));
    CHECK(length == 9 && container[0] == JOIN_DECISION_ACCEPTED);
    f.mbs_a->location_dependent = false;

    join_fixture_final(&f);
}

/* TS 24.501 V19.8.0 clause 9.11.4.30: "The purpose of the Requested MBS container information element is for UE to
 * request to join or leave one or more multicast MBS sessions." A join of a broadcast MBS session, even one that any UE may
 * join, is rejected as one of no session context (cause 5) and the UE does not join it. */
static void test_join_of_a_broadcast_session_is_rejected(void)
{
    smf_mbs_sess_create_result_e result;
    smf_mbs_sess_t *broadcast;
    ogs_tmgi_t tmgi;
    uint8_t octet4 = 0;
    join_fixture_t f;

    join_fixture_init(&f, JOIN_DATA_A_ONLY, false);
    make_tmgi_for_test(&tmgi, "B0ADCA");
    broadcast = smf_mbs_sess_create(&tmgi, false, NULL, "BROADCAST", NULL, NULL, false, &result);
    CHECK(broadcast != NULL && result == SMF_MBS_SESS_CREATE_OK);
    if (broadcast)
        broadcast->any_ue_ind = true;

    CHECK(join_request(f.sess, MBS_JOIN_OPERATION_JOIN, "B0ADCA", NULL) == OGS_OK);
    CHECK(join_answer.count == 1 && join_answer.status == OGS_SBI_HTTP_STATUS_OK);
    CHECK(join_command_decision(0, &octet4) && octet4 == JOIN_DECISION_REJECTED_NO_CONTEXT);
    CHECK(broadcast && ogs_list_empty(&broadcast->joined_sess_list));
    join_check_session_kept(&f);

    join_mbs_session_release(broadcast);
    join_fixture_final(&f);
}

/* What the PDU Session Resource Setup Request Transfer of \p sess needs: its type, the N3 address of the UPF and a QoS flow */
static void setup_transfer_ready(smf_sess_t *sess)
{
    smf_bearer_t *qos_flow = NULL;

    if (!sess->session.name)
        sess->session.name = ogs_strdup("internet");
    qos_flow = smf_qos_flow_add(sess);
    ogs_assert(qos_flow);
    qos_flow->qos.index = 9;
    qos_flow->qos.arp.priority_level = 8;
    sess->session.session_type = OGS_PDU_SESSION_TYPE_IPV4;
    ogs_assert(ogs_getaddrinfo(&sess->local_ul_addr, AF_INET, "127.0.0.7", OGS_GTPV1_U_UDP_PORT, 0) == OGS_OK);
}

/* The MBS Session Setup Request List of a PDU Session Resource Setup Request Transfer: the number of items, -1 when it
 * cannot be decoded; the MBS Service ID of item i goes to ids[i] (up to max) */
static int setup_transfer_mbs_items(ogs_pkbuf_t *pkbuf, char ids[][7], int max)
{
    NGAP_PDUSessionResourceSetupRequestTransfer_t message;
    int i, j, count = -1;

    if (!pkbuf)
        return -1;
    memset(&message, 0, sizeof(message));
    if (ogs_asn_decode(&asn_DEF_NGAP_PDUSessionResourceSetupRequestTransfer, &message, sizeof(message), pkbuf) == OGS_OK) {
        count = 0;
        for (i = 0; i < OGS_ASN_LIST_COUNT(message.protocolIEs); i++) {
            NGAP_PDUSessionResourceSetupRequestTransferIEs_t *ie = OGS_ASN_LIST_GET(message.protocolIEs, i);
            NGAP_MBSSessionSetupRequestList_t *list;

            if (ie->id != NGAP_ProtocolIE_ID_id_MBSSessionSetupRequestList)
                continue;
            list = ie->value.choice.MBSSessionSetupRequestList;
            count = list->list.count;
            for (j = 0; j < count && j < max; j++) {
                ogs_tmgi_t tmgi;

                ogs_ngap_ASN_to_5gs_tmgi(&list->list.array[j]->mBS_SessionID->tMGI, &tmgi);
                ogs_cpystrn(ids[j], tmgi.mbs_service_id, 7);
                ogs_free(tmgi.mbs_service_id);
            }
        }
        ogs_asn_free(&asn_DEF_NGAP_PDUSessionResourceSetupRequestTransfer, &message);
    }
    return count;
}

/* The same, of the transfer that the SMF builds for \p sess; -1 when it cannot be built */
static int setup_transfer_mbs_sessions(smf_sess_t *sess, char ids[][7], int max)
{
    ogs_pkbuf_t *pkbuf = ngap_build_pdu_session_resource_setup_request_transfer(sess);
    int count = setup_transfer_mbs_items(pkbuf, ids, max);

    if (pkbuf)
        ogs_pkbuf_free(pkbuf);
    return count;
}

/* TS 23.247 V19.3.0 clause 7.2.8: "When the service request procedure is executed, the SMF provides the MBS session
 * information indicating that the UE joined the MBS session to the NG-RAN within N2 SM container for the associated PDU
 * Session." The PDU Session Resource Setup Request Transfer of a PDU session names, in its MBS Session Setup Request List
 * (TS 38.413 V19.4.0 clause 9.3.1.211), the MBS sessions the PDU session joined and no other. */
static void test_setup_transfer_names_the_joined_mbs_sessions(void)
{
    join_fixture_t f;
    smf_ue_t *other_ue;
    smf_sess_t *other;
    char ids[2][7];

    join_fixture_init(&f, JOIN_DATA_A_AND_B, true);
    setup_transfer_ready(f.sess);
    other_ue = smf_ue_add_by_supi((char *)"imsi-001011234567804");
    other = other_ue ? smf_sess_add_by_psi(other_ue, 1) : NULL;
    CHECK(other != NULL);
    if (!other) {
        join_fixture_final(&f);
        return;
    }

    /* joined to none */
    CHECK(setup_transfer_mbs_sessions(f.sess, ids, 2) == 0);

    /* joined to B by its Requested MBS container; another PDU session joined to A */
    CHECK(join_request(f.sess, MBS_JOIN_OPERATION_JOIN, MBS_JOIN_TMGI_B, NULL) == OGS_OK);
    smf_mbs_sess_add_joined_ue(f.mbs_a, other->id);
    CHECK(setup_transfer_mbs_sessions(f.sess, ids, 2) == 1 && strcmp(ids[0], MBS_JOIN_TMGI_B) == 0);

    /* joined to both */
    CHECK(join_request(f.sess, MBS_JOIN_OPERATION_JOIN, MBS_JOIN_TMGI_A, NULL) == OGS_OK);
    CHECK(setup_transfer_mbs_sessions(f.sess, ids, 2) == 2);

    /* left both */
    CHECK(join_request(f.sess, MBS_JOIN_OPERATION_LEAVE, MBS_JOIN_TMGI_A, MBS_JOIN_TMGI_B) == OGS_OK);
    CHECK(setup_transfer_mbs_sessions(f.sess, ids, 2) == 0);

    smf_ue_remove(other_ue);
    join_fixture_final(&f);
}

/* The number of items of the MBS Session Setup or Modify Request List and of the MBS Session To Release List in the N2 SM
 * information of the answer; -1 when it cannot be decoded */
static void join_n2_mbs_items(int *setup, int *release)
{
    NGAP_PDUSessionResourceModifyRequestTransfer_t message;
    ogs_pkbuf_t *copy;
    int i;

    *setup = *release = -1;
    if (!join_answer.n2)
        return;
    copy = ogs_pkbuf_copy(join_answer.n2);
    memset(&message, 0, sizeof(message));
    if (ogs_asn_decode(&asn_DEF_NGAP_PDUSessionResourceModifyRequestTransfer, &message, sizeof(message), copy) == OGS_OK) {
        *setup = *release = 0;
        for (i = 0; i < OGS_ASN_LIST_COUNT(message.protocolIEs); i++) {
            NGAP_PDUSessionResourceModifyRequestTransferIEs_t *ie = OGS_ASN_LIST_GET(message.protocolIEs, i);

            if (ie->id == NGAP_ProtocolIE_ID_id_MBSSessionSetuporModifyRequestList)
                *setup = ie->value.choice.MBSSessionSetuporModifyRequestList->list.count;
            if (ie->id == NGAP_ProtocolIE_ID_id_MBSSessionToReleaseList)
                *release = ie->value.choice.MBSSessionToReleaseList->list.count;
        }
        ogs_asn_free(&asn_DEF_NGAP_PDUSessionResourceModifyRequestTransfer, &message);
    }
    ogs_pkbuf_free(copy);
}

#define JOIN_MANY 33
#define JOIN_DECISION_REJECTED_NO_RESOURCES ((1 << 5) | 0x3)

/* A Requested MBS container of n entries, entry i naming the MBS session of service ID ids[i % JOIN_MANY] with the
 * operation op[i] */
static int join_request_many(smf_sess_t *sess, char ids[][7], const uint8_t *op, int n)
{
    ogs_nas_5gs_pdu_session_modification_request_t request;
    uint8_t container[2 * 2 * JOIN_MANY * MBS_JOIN_ENTRY_LEN];
    int i, length = 0;

    for (i = 0; i < n; i++)
        length += join_entry(container + length, ids[i % JOIN_MANY], op[i]);
    memset(&request, 0, sizeof(request));
    request.presencemask |= OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_REQUESTED_MBS_CONTAINER_PRESENT;
    request.requested_mbs_container.length = (uint16_t)length;
    request.requested_mbs_container.buffer = container;

    sess->pti = MBS_JOIN_PTI;
    join_answer_reset();
    return gsm_handle_pdu_session_modification_request(sess, (ogs_sbi_stream_t *)&join_stream, &request);
}

/* The MBS sessions of one PDU session, TS 38.413 V19.4.0 clause 9.3.1.212: "Maximum no. of MBS sessions allowed within one
 * PDU session. Value is 32." The lists of the N2 SM information have at most 32 items, and the Received MBS container of the
 * COMMAND answers each MBS session once (TS 24.501 V19.8.0 clause 6.3.2.2). */
static void test_join_more_mbs_sessions_than_a_pdu_session_takes(void)
{
    char ids[JOIN_MANY][7];
    smf_mbs_sess_t *mbs[JOIN_MANY];
    ogs_tmgi_t tmgi[JOIN_MANY];
    uint8_t op[2 * 2 * JOIN_MANY];
    uint8_t octet4 = 0;
    join_fixture_t f;
    int i, setup, release, joined;
    uint8_t reject_cause;

    join_fixture_init(&f, JOIN_DATA_A_ONLY, false);
    for (i = 0; i < JOIN_MANY; i++) {
        snprintf(ids[i], sizeof(ids[i]), "B000%02X", i);
        mbs[i] = join_mbs_session(&tmgi[i], ids[i]);
        if (mbs[i])
            mbs[i]->any_ue_ind = true;
    }

    /* 33 joins: 32 taken, the last one rejected with "Insufficient resources" (Rejection cause 1, clause 9.11.4.31) */
    for (i = 0; i < JOIN_MANY; i++)
        op[i] = MBS_JOIN_OPERATION_JOIN;
    CHECK(join_request_many(f.sess, ids, op, JOIN_MANY) == OGS_OK);
    CHECK(join_answer.count == 1 && join_answer.status == OGS_SBI_HTTP_STATUS_OK);
    join_n2_mbs_items(&setup, &release);
    CHECK(setup == 32 && release == 0);
    CHECK(join_command_decision(31, &octet4) && octet4 == JOIN_DECISION_ACCEPTED);
    CHECK(join_command_decision(32, &octet4) && octet4 == JOIN_DECISION_REJECTED_NO_RESOURCES);
    for (i = 0, joined = 0; i < JOIN_MANY; i++)
        joined += mbs[i] && smf_mbs_sess_has_joined_ue(mbs[i], f.sess_id);
    CHECK(joined == 32 && smf_mbs_num_sessions_joined_by(f.sess_id) == 32);
    CHECK(!smf_mbs_sess_has_joined_ue(mbs[32], f.sess_id));

    /* the joins again: the 32 joined are taken, the last one is rejected again */
    CHECK(join_request_many(f.sess, ids, op, JOIN_MANY) == OGS_OK);
    join_n2_mbs_items(&setup, &release);
    CHECK(setup == 32);
    CHECK(join_command_decision(32, &octet4) && octet4 == JOIN_DECISION_REJECTED_NO_RESOURCES);

    /* the same MBS session named 33 times: answered once */
    {
        char same[JOIN_MANY][7];

        for (i = 0; i < JOIN_MANY; i++)
            memcpy(same[i], ids[0], sizeof(same[i]));
        CHECK(join_request_many(f.sess, same, op, JOIN_MANY) == OGS_OK);
    }
    join_n2_mbs_items(&setup, &release);
    CHECK(setup == 1 && release == 0);
    CHECK(join_command_decision(0, &octet4) && octet4 == JOIN_DECISION_ACCEPTED);
    CHECK(!join_command_decision(1, &octet4));

    /* 33 leaves: each answered, the 32 joined released at NG-RAN, not the one the PDU session did not join */
    for (i = 0; i < JOIN_MANY; i++)
        op[i] = MBS_JOIN_OPERATION_LEAVE;
    CHECK(join_request_many(f.sess, ids, op, JOIN_MANY) == OGS_OK);
    CHECK(join_answer.count == 1 && join_answer.status == OGS_SBI_HTTP_STATUS_OK);
    join_n2_mbs_items(&setup, &release);
    CHECK(setup == 0 && release == 32);
    CHECK(join_command_decision(32, &octet4) && octet4 == JOIN_DECISION_REMOVE);
    CHECK(smf_mbs_num_sessions_joined_by(f.sess_id) == 0);

    /* more entries than twice maxnoofMBSSessions: the request is refused with #26 and nothing is applied */
    for (i = 0; i < 2 * 32 + 1; i++)
        op[i] = MBS_JOIN_OPERATION_JOIN;
    CHECK(join_request_many(f.sess, ids, op, 2 * 32 + 1) == OGS_OK);
    CHECK(join_answer.count == 1 && join_answer.status == OGS_SBI_HTTP_STATUS_BAD_REQUEST && !join_answer.has_n2);
    reject_cause = 0;
    if (join_answer.n1) {
        ogs_nas_5gs_message_t nas;
        ogs_pkbuf_t *copy = ogs_pkbuf_copy(join_answer.n1);

        memset(&nas, 0, sizeof(nas));
        if (ogs_nas_5gsm_decode(&nas, copy) == OGS_OK &&
                nas.gsm.h.message_type == OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REJECT)
            reject_cause = nas.gsm.pdu_session_modification_reject.gsm_cause;
        ogs_pkbuf_free(copy);
    }
    CHECK(reject_cause == OGS_5GSM_CAUSE_INSUFFICIENT_RESOURCES);
    CHECK(smf_mbs_num_sessions_joined_by(f.sess_id) == 0);
    join_check_session_kept(&f);

    for (i = 0; i < JOIN_MANY; i++)
        join_mbs_session_release(mbs[i]);
    join_fixture_final(&f);
}

/* The same PDU session is used after the refusal: a join of a TMGI that is allowed is accepted, the leave of it is answered, a join
 * of a TMGI the SMF holds no MBS Session for is rejected in the COMMAND (cause 5), and the answers of these are not those of a
 * refusal */
static void test_pdu_session_is_used_after_a_refused_join(void)
{
    join_fixture_t f;
    uint8_t octet4 = 0;
    int rv;

    join_fixture_init(&f, JOIN_DATA_A_ONLY, true);

    rv = join_request(f.sess, MBS_JOIN_OPERATION_JOIN, MBS_JOIN_TMGI_B, NULL);              /* refused */
    join_check_refusal(rv);
    join_check_session_kept(&f);

    rv = join_request(f.sess, MBS_JOIN_OPERATION_JOIN, MBS_JOIN_TMGI_A, NULL);              /* allowed */
    CHECK(rv == OGS_OK);
    CHECK(join_answer.count == 1 && join_answer.status == OGS_SBI_HTTP_STATUS_OK);
    CHECK(join_answer.has_n2);
    CHECK(join_command_decision(0, &octet4) && octet4 == JOIN_DECISION_ACCEPTED);
    CHECK(ogs_list_count(&f.mbs_a->joined_sess_list) == 1);
    join_check_session_kept(&f);

    rv = join_request(f.sess, MBS_JOIN_OPERATION_JOIN, MBS_JOIN_TMGI_UNKNOWN, NULL);       /* no MBS Session: cause 5 */
    CHECK(rv == OGS_OK);
    CHECK(join_answer.count == 1 && join_answer.status == OGS_SBI_HTTP_STATUS_OK);
    CHECK(join_command_decision(0, &octet4) && octet4 == JOIN_DECISION_REJECTED_NO_CONTEXT);
    join_check_session_kept(&f);

    rv = join_request(f.sess, MBS_JOIN_OPERATION_LEAVE, MBS_JOIN_TMGI_A, NULL);             /* leave */
    CHECK(rv == OGS_OK);
    CHECK(join_answer.count == 1 && join_answer.status == OGS_SBI_HTTP_STATUS_OK);
    CHECK(join_command_decision(0, &octet4) && octet4 == JOIN_DECISION_REMOVE);
    CHECK(ogs_list_empty(&f.mbs_a->joined_sess_list));
    join_check_session_kept(&f);

    join_fixture_final(&f);
}

/* ------------------------------------------------------------------------------------------------------------------
 * A Requested QoS rules or Requested QoS flow descriptions IE that is syntactically incorrect is treated as not present.
 *
 * TS 24.501 V19.8.0 clause 7.7.1: "The UE shall treat all optional IEs that are syntactically incorrect in a message as not present
 * in the message." and "The network shall take the same approach." The requests enter at gsm_handle_pdu_session_modification_request(),
 * as above; each carries a join of a TMGI that the UE may join, and the IE bytes below. A request whose IE is syntactically incorrect
 * is processed without it: the join gets its COMMAND, the PDU session is not ended. A request whose IE the parser rejects for a reason
 * that the text does not make a syntax error (an implementation limit, a value that the SMF does not support, an IE of length 0, octets
 * after the last complete rule) is answered as before: PDU SESSION MODIFICATION REJECT with cause #96, HTTP 400, OGS_ERROR.
 */
static int qos_request(smf_sess_t *sess, const uint8_t *rules, int rules_length, const uint8_t *descriptions, int descriptions_length,
        const char *join_service_id)
{
    ogs_nas_5gs_message_t message;
    uint8_t container[MBS_JOIN_ENTRY_LEN];
    uint8_t wire[256];
    ogs_pkbuf_t *pkbuf;
    int n = 0, rv;

    /* the 5GSM message as the UE sends it, decoded as the SMF decodes it (smf-sm.c): the IEs are TLV-E */
    wire[n++] = OGS_NAS_EXTENDED_PROTOCOL_DISCRIMINATOR_5GSM;
    wire[n++] = MBS_JOIN_PSI;
    wire[n++] = MBS_JOIN_PTI;
    wire[n++] = OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST;
    if (join_service_id) {
        join_entry(container, join_service_id, MBS_JOIN_OPERATION_JOIN);
        wire[n++] = OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_REQUESTED_MBS_CONTAINER_TYPE;
        wire[n++] = 0; wire[n++] = MBS_JOIN_ENTRY_LEN;
        memcpy(wire + n, container, MBS_JOIN_ENTRY_LEN); n += MBS_JOIN_ENTRY_LEN;
    }
    if (rules) {
        wire[n++] = OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_REQUESTED_QOS_RULES_TYPE;
        wire[n++] = (uint8_t)(rules_length >> 8); wire[n++] = (uint8_t)rules_length;
        memcpy(wire + n, rules, (size_t)rules_length); n += rules_length;
    }
    if (descriptions) {
        wire[n++] = OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_REQUESTED_QOS_FLOW_DESCRIPTIONS_TYPE;
        wire[n++] = (uint8_t)(descriptions_length >> 8); wire[n++] = (uint8_t)descriptions_length;
        memcpy(wire + n, descriptions, (size_t)descriptions_length); n += descriptions_length;
    }
    ogs_assert(n <= (int)sizeof(wire));
    pkbuf = ogs_pkbuf_alloc(NULL, OGS_MAX_SDU_LEN);
    ogs_assert(pkbuf);
    ogs_pkbuf_put(pkbuf, OGS_MAX_SDU_LEN);
    ogs_pkbuf_trim(pkbuf, n);
    memcpy(pkbuf->data, wire, (size_t)n);
    rv = ogs_nas_5gsm_decode(&message, pkbuf);
    ogs_assert(rv == OGS_OK);

    sess->pti = MBS_JOIN_PTI;
    join_answer_reset();
    rv = gsm_handle_pdu_session_modification_request(sess, (ogs_sbi_stream_t *)&join_stream,
            &message.gsm.pdu_session_modification_request);
    ogs_pkbuf_free(pkbuf);
    return rv;
}

/* The IE was treated as not present: the join of the request is answered with a COMMAND that accepts it, with N2 SM information,
 * the UE is joined and the PDU session is as it was */
static void qos_check_join_answered(join_fixture_t *f, int rv)
{
    uint8_t octet4 = 0;

    CHECK(rv == OGS_OK);
    CHECK(join_answer.count == 1 && join_answer.status == OGS_SBI_HTTP_STATUS_OK);
    CHECK(join_answer.has_n2);
    CHECK(join_command_decision(0, &octet4) && octet4 == JOIN_DECISION_ACCEPTED);
    CHECK(ogs_list_count(&f->mbs_a->joined_sess_list) == 1);
    join_check_session_kept(f);
}

/* The answer is a PDU SESSION MODIFICATION REJECT of the PDU session and the PTI of the request with the cause and the HTTP status */
static void qos_check_rejected(int status, int cause)
{
    ogs_nas_5gs_message_t nas;
    ogs_pkbuf_t *copy;

    CHECK(join_answer.count == 1);
    CHECK(join_answer.status == status);
    CHECK(!join_answer.has_n2);
    CHECK(join_answer.n1 != NULL);
    if (!join_answer.n1)
        return;
    copy = ogs_pkbuf_copy(join_answer.n1);
    memset(&nas, 0, sizeof(nas));
    CHECK(ogs_nas_5gsm_decode(&nas, copy) == OGS_OK);
    CHECK(nas.gsm.h.message_type == OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REJECT);
    CHECK(nas.gsm.h.pdu_session_identity == MBS_JOIN_PSI);
    CHECK(nas.gsm.h.procedure_transaction_identity == MBS_JOIN_PTI);
    CHECK(nas.gsm.pdu_session_modification_reject.gsm_cause == cause);
    ogs_pkbuf_free(copy);
}

#define QOS_NINE_DELETE_RULES \
    0x30, 0x00, 0x01, 0x40, 0x31, 0x00, 0x01, 0x40, 0x32, 0x00, 0x01, 0x40, 0x33, 0x00, 0x01, 0x40, 0x34, 0x00, 0x01, 0x40, \
    0x35, 0x00, 0x01, 0x40, 0x36, 0x00, 0x01, 0x40, 0x37, 0x00, 0x01, 0x40, 0x38, 0x00, 0x01, 0x40

static void test_syntactically_incorrect_qos_rules_are_treated_as_not_present(void)
{
    /* each: a QoS rules IE (the value part) that violates the rules of TS 24.501 V19.8.0 clause 9.11.4.13 */
    static const uint8_t rule_beyond_ie[] = { 0x01, 0x00, 0x09 };                    /* the rule announces 9 octets, none follow */
    static const uint8_t rule_length_0[] = { 0x01, 0x00, 0x00 };                     /* no octet 7 */
    static const uint8_t reserved_code_0[] = { 0x01, 0x00, 0x01, 0x00 };             /* rule operation code 000 */
    static const uint8_t reserved_code_7[] = { 0x01, 0x00, 0x01, 0xE0 };             /* rule operation code 111 */
    static const uint8_t delete_with_filters[] = { 0x01, 0x00, 0x01, 0x41 };         /* delete, number of packet filters 1 */
    static const uint8_t delete_with_precedence[] = { 0x01, 0x00, 0x02, 0x40, 0x10 };    /* delete, precedence included */
    static const uint8_t create_without_qfi[] = { 0x01, 0x00, 0x01, 0x20 };          /* create, no precedence, no QFI */
    static const uint8_t length_beyond_contents[] = { 0x01, 0x00, 0x04, 0x20, 0x10, 0x01, 0xFF };    /* create, one octet too many */
    static const uint8_t filter_without_component[] = { 0x01, 0x00, 0x05, 0x21, 0x30, 0x00, 0x10, 0x01 };
    static const uint8_t reserved_component[] = { 0x01, 0x00, 0x06, 0x21, 0x30, 0x01, 0x77, 0x10, 0x01 };    /* type 0x77 */
    static const uint8_t component_value_short[] = { 0x01, 0x00, 0x09, 0x21, 0x30, 0x04, 0x10, 0x01, 0x02, 0x03, 0x10, 0x01 };
    static const uint8_t delete_identifiers_short[] = { 0x01, 0x00, 0x02, 0xA3, 0x00 };   /* delete packet filters, 3 identifiers */
    static const struct { const uint8_t *ie; int length; } syntactic[] = {
        { rule_beyond_ie, sizeof(rule_beyond_ie) }, { rule_length_0, sizeof(rule_length_0) },
        { reserved_code_0, sizeof(reserved_code_0) }, { reserved_code_7, sizeof(reserved_code_7) },
        { delete_with_filters, sizeof(delete_with_filters) }, { delete_with_precedence, sizeof(delete_with_precedence) },
        { create_without_qfi, sizeof(create_without_qfi) }, { length_beyond_contents, sizeof(length_beyond_contents) },
        { filter_without_component, sizeof(filter_without_component) }, { reserved_component, sizeof(reserved_component) },
        { component_value_short, sizeof(component_value_short) }, { delete_identifiers_short, sizeof(delete_identifiers_short) },
    };
    /* a QoS rules IE that the parser rejects and that the text does not make a syntax error */
    static const uint8_t length_0_ie[] = { 0x00 };                                      /* the value part has 0 octets */
    static const uint8_t trailing_octets[] = { 0x30, 0x00, 0x01, 0x40, 0xAA, 0xBB };    /* a rule, then two octets */
    static const uint8_t nine_rules[] = { QOS_NINE_DELETE_RULES };                      /* more rules than the SMF holds */
    static const uint8_t assigned_component[] = { 0x01, 0x00, 0x0A, 0x21, 0x30, 0x05, 0x60, 0x00, 0x00, 0x00, 0x01, 0x10, 0x01 };
    static const struct { const uint8_t *ie; int length; } undecided[] = {
        { length_0_ie, 0 }, { trailing_octets, sizeof(trailing_octets) }, { nine_rules, sizeof(nine_rules) },
        { assigned_component, sizeof(assigned_component) },       /* security parameter index: assigned, not supported by the SMF */
    };
    /* a well-formed rule, not touched: a delete of a QoS rule of a QoS flow that the PDU session does not have */
    static const uint8_t well_formed[] = { 0x3F, 0x00, 0x01, 0x40 };
    join_fixture_t f;
    size_t i;
    int rv;

    for (i = 0; i < sizeof(syntactic) / sizeof(syntactic[0]); i++) {
        join_fixture_init(&f, JOIN_DATA_A_ONLY, false);
        rv = qos_request(f.sess, syntactic[i].ie, syntactic[i].length, NULL, 0, MBS_JOIN_TMGI_A);
        qos_check_join_answered(&f, rv);
        join_fixture_final(&f);
    }

    for (i = 0; i < sizeof(undecided) / sizeof(undecided[0]); i++) {
        join_fixture_init(&f, JOIN_DATA_A_ONLY, false);
        rv = qos_request(f.sess, undecided[i].ie, undecided[i].length, NULL, 0, MBS_JOIN_TMGI_A);
        CHECK(rv == OGS_OK);                                        /* the REJECT leaves the PDU session */
        qos_check_rejected(OGS_SBI_HTTP_STATUS_BAD_REQUEST, OGS_5GSM_CAUSE_INVALID_MANDATORY_INFORMATION);
        join_fixture_final(&f);
    }

    /* a well-formed IE is not treated as absent: the join is not answered with a COMMAND, the request is the one that names no QoS
     * flow of the PDU session (REJECT #83, as before) */
    join_fixture_init(&f, JOIN_DATA_A_ONLY, false);
    rv = qos_request(f.sess, well_formed, sizeof(well_formed), NULL, 0, MBS_JOIN_TMGI_A);
    CHECK(rv == OGS_OK);
    qos_check_rejected(OGS_SBI_HTTP_STATUS_BAD_REQUEST, OGS_5GSM_CAUSE_SEMANTIC_ERROR_IN_THE_QOS_OPERATION);
    join_fixture_final(&f);

    /* without a join, a syntactically incorrect IE leaves a request with nothing to modify: the answer of a request that names no
     * QoS flow (REJECT #83, OGS_OK, the PDU session stays), and no longer REJECT #96 with OGS_ERROR */
    join_fixture_init(&f, JOIN_DATA_A_ONLY, false);
    rv = qos_request(f.sess, rule_beyond_ie, sizeof(rule_beyond_ie), NULL, 0, NULL);
    CHECK(rv == OGS_OK);
    qos_check_rejected(OGS_SBI_HTTP_STATUS_BAD_REQUEST, OGS_5GSM_CAUSE_SEMANTIC_ERROR_IN_THE_QOS_OPERATION);
    join_check_session_kept(&f);
    join_fixture_final(&f);

    /* the same PDU session is used after it: the leave of the TMGI is answered with a COMMAND */
    {
        uint8_t octet4 = 0;

        join_fixture_init(&f, JOIN_DATA_A_ONLY, false);
        rv = qos_request(f.sess, rule_beyond_ie, sizeof(rule_beyond_ie), NULL, 0, MBS_JOIN_TMGI_A);
        qos_check_join_answered(&f, rv);
        rv = join_request(f.sess, MBS_JOIN_OPERATION_LEAVE, MBS_JOIN_TMGI_A, NULL);
        CHECK(rv == OGS_OK);
        CHECK(join_command_decision(0, &octet4) && octet4 == JOIN_DECISION_REMOVE);
        CHECK(ogs_list_empty(&f.mbs_a->joined_sess_list));
        join_check_session_kept(&f);
        join_fixture_final(&f);
    }
}

static void test_syntactically_incorrect_qos_flow_descriptions_are_treated_as_not_present(void)
{
    /* each: a QoS flow descriptions IE (the value part) that violates the rules of TS 24.501 V19.8.0 clause 9.11.4.12 */
    static const uint8_t qci_length_2[] = { 0x01, 0x20, 0x41, 0x01, 0x02, 0x09, 0x09 };  /* 5QI whose contents are two octets */
    static const uint8_t parameter_missing[] = { 0x01, 0x20, 0x41, 0x01 };               /* one parameter announced, none follows */
    static const uint8_t contents_short[] = { 0x01, 0x20, 0x41, 0x02, 0x03, 0x00 };      /* GFBR of three octets, one follows */
    static const uint8_t gfbr_length_2[] = { 0x01, 0x20, 0x41, 0x02, 0x02, 0x01, 0x05 };
    static const struct { const uint8_t *ie; int length; } syntactic[] = {
        { qci_length_2, sizeof(qci_length_2) }, { parameter_missing, sizeof(parameter_missing) },
        { contents_short, sizeof(contents_short) }, { gfbr_length_2, sizeof(gfbr_length_2) },
    };
    /* rejected by the parser, not a syntax error by the text: more descriptions than the SMF holds, octets after the last one */
    static const uint8_t nine_descriptions[] = {
        0x01, 0x40, 0x00, 0x02, 0x40, 0x00, 0x03, 0x40, 0x00, 0x04, 0x40, 0x00, 0x05, 0x40, 0x00, 0x06, 0x40, 0x00,
        0x07, 0x40, 0x00, 0x08, 0x40, 0x00, 0x09, 0x40, 0x00 };
    static const uint8_t trailing_octets[] = { 0x01, 0x40, 0x00, 0xAA, 0xBB };
    static const struct { const uint8_t *ie; int length; } undecided[] = {
        { nine_descriptions, sizeof(nine_descriptions) }, { trailing_octets, sizeof(trailing_octets) },
    };
    /* parsed, TS 24.501 V19.8.0 clause 9.11.4.12: a bit rate unit that the table does not assign is interpreted, 0 as multiples of
     * 1 kbps (NOTE 2), above 25 as multiples of 256 Pbps; a parameter whose identifier the receiver does not support is discarded,
     * the averaging window (06H) and the EPS bearer identity (07H) among them; the QoS flow of the IE (QFI 63) is not one of the
     * PDU session */
    static const uint8_t averaging_window[] = { 0x3F, 0x20, 0x41, 0x06, 0x02, 0x00, 0x64 };
    static const uint8_t eps_bearer_identity[] = { 0x3F, 0x20, 0x41, 0x07, 0x01, 0x50 };
    static const uint8_t unknown_parameter[] = { 0x3F, 0x20, 0x41, 0x08, 0x01, 0x05 };
    static const uint8_t unit_0[] = { 0x3F, 0x20, 0x41, 0x02, 0x03, 0x00, 0x00, 0x0A };
    static const uint8_t unit_26[] = { 0x3F, 0x20, 0x41, 0x05, 0x03, 0x1A, 0x00, 0x0A };
    static const struct { const uint8_t *ie; int length; } interpreted[] = {
        { unit_0, sizeof(unit_0) }, { unknown_parameter, sizeof(unknown_parameter) },
        { averaging_window, sizeof(averaging_window) }, { eps_bearer_identity, sizeof(eps_bearer_identity) },
    };
    static const uint8_t rule_beyond_ie[] = { 0x01, 0x00, 0x09 };
    join_fixture_t f;
    size_t i;
    int rv;

    for (i = 0; i < sizeof(syntactic) / sizeof(syntactic[0]); i++) {
        join_fixture_init(&f, JOIN_DATA_A_ONLY, false);
        rv = qos_request(f.sess, NULL, 0, syntactic[i].ie, syntactic[i].length, MBS_JOIN_TMGI_A);
        qos_check_join_answered(&f, rv);
        join_fixture_final(&f);
    }

    for (i = 0; i < sizeof(undecided) / sizeof(undecided[0]); i++) {
        join_fixture_init(&f, JOIN_DATA_A_ONLY, false);
        rv = qos_request(f.sess, NULL, 0, undecided[i].ie, undecided[i].length, MBS_JOIN_TMGI_A);
        CHECK(rv == OGS_OK);                                        /* the REJECT leaves the PDU session */
        qos_check_rejected(OGS_SBI_HTTP_STATUS_BAD_REQUEST, OGS_5GSM_CAUSE_INVALID_MANDATORY_INFORMATION);
        join_fixture_final(&f);
    }

    for (i = 0; i < sizeof(interpreted) / sizeof(interpreted[0]); i++) {
        join_fixture_init(&f, JOIN_DATA_A_ONLY, false);
        rv = qos_request(f.sess, NULL, 0, interpreted[i].ie, interpreted[i].length, MBS_JOIN_TMGI_A);
        CHECK(rv == OGS_OK);
        qos_check_rejected(OGS_SBI_HTTP_STATUS_BAD_REQUEST, OGS_5GSM_CAUSE_SEMANTIC_ERROR_IN_THE_QOS_OPERATION);
        join_check_session_kept(&f);
        join_fixture_final(&f);
    }

    /*
     * unit 26 is interpreted as multiples of 256 Pbps (see above), a rate above the range of the N2 interface
     * (TS 38.413 V19.4.0 clause 9.3.1.4): the request is refused with the 5GSM cause #37 before the QoS flow is looked up,
     * and the PDU session is kept
     */
    join_fixture_init(&f, JOIN_DATA_A_ONLY, false);
    rv = qos_request(f.sess, NULL, 0, unit_26, sizeof(unit_26), MBS_JOIN_TMGI_A);
    CHECK(rv == OGS_OK);
    qos_check_rejected(OGS_SBI_HTTP_STATUS_BAD_REQUEST, OGS_5GSM_CAUSE_5GS_QOS_NOT_ACCEPTED);
    join_check_session_kept(&f);
    join_fixture_final(&f);

    /* both IEs syntactically incorrect, in one request with the join */
    join_fixture_init(&f, JOIN_DATA_A_ONLY, false);
    rv = qos_request(f.sess, rule_beyond_ie, sizeof(rule_beyond_ie), qci_length_2, sizeof(qci_length_2), MBS_JOIN_TMGI_A);
    qos_check_join_answered(&f, rv);
    join_fixture_final(&f);

    /* the join that the SMF refuses is refused as it is without the IE (REJECT #29, 403, OGS_OK) */
    join_fixture_init(&f, JOIN_DATA_REVOKED, false);
    rv = qos_request(f.sess, rule_beyond_ie, sizeof(rule_beyond_ie), NULL, 0, MBS_JOIN_TMGI_A);
    join_check_refusal(rv);
    join_check_session_kept(&f);
    CHECK(ogs_list_empty(&f.mbs_a->joined_sess_list));
    join_fixture_final(&f);
}

/* A PDU SESSION MODIFICATION REQUEST with a Requested MBS container (the join of \p join_id, then the leave of \p leave_id;
 * either NULL) and the Requested QoS rules and QoS flow descriptions given (NULL: absent) */
static int mixed_request(smf_sess_t *sess, const char *join_id, const char *leave_id, const uint8_t *rules, int rules_length,
        const uint8_t *descriptions, int descriptions_length)
{
    ogs_nas_5gs_pdu_session_modification_request_t request;
    uint8_t container[2 * MBS_JOIN_ENTRY_LEN];
    int length = 0;

    if (join_id)
        length += join_entry(container + length, join_id, MBS_JOIN_OPERATION_JOIN);
    if (leave_id)
        length += join_entry(container + length, leave_id, MBS_JOIN_OPERATION_LEAVE);

    memset(&request, 0, sizeof(request));
    if (length) {
        request.presencemask |= OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_REQUESTED_MBS_CONTAINER_PRESENT;
        request.requested_mbs_container.length = (uint16_t)length;
        request.requested_mbs_container.buffer = container;
    }
    if (rules) {
        request.presencemask |= OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_REQUESTED_QOS_RULES_PRESENT;
        request.requested_qos_rules.length = (uint16_t)rules_length;
        request.requested_qos_rules.buffer = (void *)rules;
    }
    if (descriptions) {
        request.presencemask |= OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_REQUESTED_QOS_FLOW_DESCRIPTIONS_PRESENT;
        request.requested_qos_flow_descriptions.length = (uint16_t)descriptions_length;
        request.requested_qos_flow_descriptions.buffer = (void *)descriptions;
    }

    sess->pti = MBS_JOIN_PTI;
    join_answer_reset();
    return gsm_handle_pdu_session_modification_request(sess, (ogs_sbi_stream_t *)&join_stream, &request);
}

/* TS 24.501 V19.8.0 clause 6.4.2.4.1: "If the PDU SESSION MODIFICATION REQUEST message was sent with the Requested MBS
 * container IE included and the MBS operation set to "Join MBS session", and the UE receives a PDU SESSION MODIFICATION REJECT
 * message, then the UE shall consider the requested MBS join as rejected." and "If the PDU SESSION MODIFICATION REQUEST
 * message was sent with the Requested MBS container IE included and the MBS operation set to "Leave MBS session", and the UE
 * receives a PDU SESSION MODIFICATION REJECT message, then the UE shall locally leave the multicast MBS session(s)
 * corresponding to the TMGI(s) in the Requested MBS container IE of the PDU SESSION MODIFICATION REQUEST message." A request
 * is decided before its joins and leaves are applied: after a REJECT, for its QoS, for a rate or for a join that the UE may
 * not make, the PDU session has not joined and has left. */
static void test_rejected_request_applies_the_leaves_and_no_join(void)
{
    /* a delete of a QoS rule of a QoS flow that the PDU session does not have: REJECT #83 */
    static const uint8_t no_such_flow[] = { 0x3F, 0x00, 0x01, 0x40 };
    /* a rate above the range of the N2 interface: REJECT #37 */
    static const uint8_t unit_26[] = { 0x3F, 0x20, 0x41, 0x05, 0x03, 0x1A, 0x00, 0x0A };
    join_fixture_t f;
    int rv;

    /* the join of A and the leave of B, with a QoS operation that is rejected */
    join_fixture_init(&f, JOIN_DATA_A_AND_B, true);
    smf_mbs_sess_add_joined_ue(f.mbs_b, f.sess->id);
    rv = mixed_request(f.sess, MBS_JOIN_TMGI_A, MBS_JOIN_TMGI_B, no_such_flow, sizeof(no_such_flow), NULL, 0);
    CHECK(rv == OGS_OK);
    qos_check_rejected(OGS_SBI_HTTP_STATUS_BAD_REQUEST, OGS_5GSM_CAUSE_SEMANTIC_ERROR_IN_THE_QOS_OPERATION);
    CHECK(ogs_list_empty(&f.mbs_a->joined_sess_list));
    CHECK(ogs_list_empty(&f.mbs_b->joined_sess_list));
    join_check_session_kept(&f);
    join_fixture_final(&f);

    /* the leave of A, with a rate that is rejected */
    join_fixture_init(&f, JOIN_DATA_A_ONLY, false);
    smf_mbs_sess_add_joined_ue(f.mbs_a, f.sess->id);
    rv = mixed_request(f.sess, NULL, MBS_JOIN_TMGI_A, NULL, 0, unit_26, sizeof(unit_26));
    CHECK(rv == OGS_OK);
    qos_check_rejected(OGS_SBI_HTTP_STATUS_BAD_REQUEST, OGS_5GSM_CAUSE_5GS_QOS_NOT_ACCEPTED);
    CHECK(ogs_list_empty(&f.mbs_a->joined_sess_list));
    join_fixture_final(&f);

    /* the join of B, which the UE may not make, and the leave of A: REJECT #29 */
    join_fixture_init(&f, JOIN_DATA_A_ONLY, true);
    smf_mbs_sess_add_joined_ue(f.mbs_a, f.sess->id);
    rv = mixed_request(f.sess, MBS_JOIN_TMGI_B, MBS_JOIN_TMGI_A, NULL, 0, NULL, 0);
    join_check_refusal(rv);
    CHECK(ogs_list_empty(&f.mbs_a->joined_sess_list));
    CHECK(ogs_list_empty(&f.mbs_b->joined_sess_list));
    join_fixture_final(&f);
}

/* TS 32.279 V19.0.0 clause 5.1.5 (the CHF selection, "in the order of the operator's policy"), TS 32.290 V19.5.0 clause 5.5.1.1
 * (the failure handling "may be locally configured") and the rating group: smf.mbsCharging.chf holds what these leave to the
 * operator, and all of it is required. */
static void test_mbs_chf_config(void)
{
    uint32_t rg = 0;

    CHECK(!smf_mbs_chf_enabled(&rg));
    CHECK(!smf_mbs_chf_configure(NULL, NULL, "1", "TERMINATE"));
    CHECK(!smf_mbs_chf_configure("", NULL, "1", "TERMINATE"));
    CHECK(!smf_mbs_chf_configure("dns", NULL, "1", "TERMINATE"));
    CHECK(!smf_mbs_chf_configure("nrf,nrf", NULL, "1", "TERMINATE"));
    CHECK(!smf_mbs_chf_configure("nrf,local,nrf", "http://127.0.0.1:1", "1", "TERMINATE"));
    CHECK(!smf_mbs_chf_configure("local", NULL, "1", "TERMINATE"));      /* local needs the apiRoot */
    CHECK(!smf_mbs_chf_configure("nrf", NULL, NULL, "TERMINATE"));
    CHECK(!smf_mbs_chf_configure("nrf", NULL, "0", "TERMINATE"));
    CHECK(!smf_mbs_chf_configure("nrf", NULL, "-1", "TERMINATE"));
    CHECK(!smf_mbs_chf_configure("nrf", NULL, "4294967296", "TERMINATE"));
    CHECK(!smf_mbs_chf_configure("nrf", NULL, "7x", "TERMINATE"));
    CHECK(!smf_mbs_chf_configure("nrf", NULL, "7", NULL));
    CHECK(!smf_mbs_chf_configure("nrf", NULL, "7", "terminate"));
    CHECK(!smf_mbs_chf_configure("nrf", NULL, "7", "RETRY"));
    CHECK(!smf_mbs_chf_enabled(&rg));       /* nothing changed by the refusals */
    CHECK(smf_mbs_chf_configure("local,nrf", "http://127.0.0.1:7790", "4294967295", "RETRY_AND_TERMINATE"));
    CHECK(smf_mbs_chf_enabled(&rg) && rg == 4294967295u);
    CHECK(smf_mbs_chf_configure("nrf", NULL, "7", "CONTINUE"));
    CHECK(smf_mbs_chf_enabled(&rg) && rg == 7);
}

/* TS 32.291 V19.7.0 table 6.1.7.3-1 and the status of the success of each operation (tables 6.1.3.2.3.1-3,
 * 6.1.3.3.4.2.2-2 and 6.1.3.3.4.3.2-2) */
static void test_mbs_chf_classify(void)
{
    CHECK(smf_mbs_chf_classify(SMF_MBS_CHF_OP_CREATE, 201, NULL) == SMF_MBS_CHF_OUTCOME_OK);
    CHECK(smf_mbs_chf_classify(SMF_MBS_CHF_OP_UPDATE, 200, NULL) == SMF_MBS_CHF_OUTCOME_OK);
    CHECK(smf_mbs_chf_classify(SMF_MBS_CHF_OP_RELEASE, 204, NULL) == SMF_MBS_CHF_OUTCOME_OK);
    CHECK(smf_mbs_chf_classify(SMF_MBS_CHF_OP_CREATE, 200, NULL) == SMF_MBS_CHF_OUTCOME_FAILED);
    CHECK(smf_mbs_chf_classify(SMF_MBS_CHF_OP_UPDATE, 201, NULL) == SMF_MBS_CHF_OUTCOME_FAILED);
    CHECK(smf_mbs_chf_classify(SMF_MBS_CHF_OP_CREATE, 403, "CHARGING_NOT_APPLICABLE") == SMF_MBS_CHF_OUTCOME_NOT_APPLICABLE);
    CHECK(smf_mbs_chf_classify(SMF_MBS_CHF_OP_CREATE, 403, "END_USER_REQUEST_DENIED") == SMF_MBS_CHF_OUTCOME_DENIED);
    CHECK(smf_mbs_chf_classify(SMF_MBS_CHF_OP_CREATE, 403, "END_USER REQUEST_DENIED") == SMF_MBS_CHF_OUTCOME_DENIED);
    CHECK(smf_mbs_chf_classify(SMF_MBS_CHF_OP_CREATE, 403, "QUOTA_LIMIT_REACHED") == SMF_MBS_CHF_OUTCOME_DENIED);
    CHECK(smf_mbs_chf_classify(SMF_MBS_CHF_OP_CREATE, 403, "END_USER_REQUEST_REJECTED") == SMF_MBS_CHF_OUTCOME_DENIED);
    /* the status is part of the application error: the same cause with another status is not that error */
    CHECK(smf_mbs_chf_classify(SMF_MBS_CHF_OP_CREATE, 400, "CHARGING_NOT_APPLICABLE") == SMF_MBS_CHF_OUTCOME_FAILED);
    CHECK(smf_mbs_chf_classify(SMF_MBS_CHF_OP_CREATE, 400, "CHARGING_FAILED") == SMF_MBS_CHF_OUTCOME_FAILED);
    CHECK(smf_mbs_chf_classify(SMF_MBS_CHF_OP_CREATE, 404, "USER_UNKNOWN") == SMF_MBS_CHF_OUTCOME_FAILED);
    CHECK(smf_mbs_chf_classify(SMF_MBS_CHF_OP_CREATE, 504, "NRF_NOT_REACHABLE") == SMF_MBS_CHF_OUTCOME_FAILED);
}

/* The CHF of the tests: the requests the MB-SMF sends are built and parsed, never sent */
static struct {
    int sends;                  /* of the session in test */
    smf_mbs_chf_op_e op;
    cJSON *body;
    char *ref;                  /* the ChargingDataRef component of the path, or NULL */
    char *operation;            /* the custom operation component of the path, or NULL */
    char *method;
    bool refuse;                /* the next send cannot be made */
    int continued;
    smf_mbs_sess_t *continued_sess;
} chf_test;

static bool chf_test_sender(smf_mbs_sess_t *mbs_sess, smf_mbs_chf_op_e op,
        ogs_sbi_request_t *(*build)(smf_mbs_sess_t *mbs_sess, void *data), void *data)
{
    ogs_sbi_request_t *request;

    if (chf_test.refuse) {
        chf_test.refuse = false;
        return false;
    }
    request = build(mbs_sess, data);
    if (!request)
        return false;
    chf_test.sends++;
    chf_test.op = op;
    if (chf_test.body)
        cJSON_Delete(chf_test.body);
    chf_test.body = request->http.content ? cJSON_Parse(request->http.content) : NULL;
    if (chf_test.ref) ogs_free(chf_test.ref);
    if (chf_test.operation) ogs_free(chf_test.operation);
    if (chf_test.method) ogs_free(chf_test.method);
    chf_test.ref = request->h.resource.component[1] ? ogs_strdup(request->h.resource.component[1]) : NULL;
    chf_test.operation = request->h.resource.component[2] ? ogs_strdup(request->h.resource.component[2]) : NULL;
    chf_test.method = ogs_strdup(request->h.method);
    CHECK_STR("nchf-convergedcharging", request->h.service.name);
    CHECK_STR("v3", request->h.api.version);
    CHECK_STR("chargingdata", request->h.resource.component[0]);
    ogs_sbi_request_free(request);
    return true;
}

static void chf_test_continue(smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream)
{
    chf_test.continued++;
    chf_test.continued_sess = mbs_sess;
}

static cJSON *jget(cJSON *o, const char *name)
{
    return o ? cJSON_GetObjectItemCaseSensitive(o, name) : NULL;
}

/* the first used unit container of the first Multiple Unit Usage of the last request, or NULL */
static cJSON *chf_test_container(int index)
{
    cJSON *usage = jget(chf_test.body, "multipleUnitUsage");
    cJSON *mu = usage ? cJSON_GetArrayItem(usage, 0) : NULL;

    return cJSON_GetArrayItem(jget(mu, "usedUnitContainer"), index);
}

static void chf_test_answer(smf_mbs_sess_t *mbs_sess, smf_mbs_chf_op_e op, int status, const char *location,
        const char *features, const char *triggers_json, const char *cause)
{
    ogs_sbi_message_t msg;
    cJSON *json = NULL;

    memset(&msg, 0, sizeof(msg));
    msg.res_status = status;
    msg.http.location = (char *)location;
    if (cause) {
        OpenAPI_problem_details_t *problem = ogs_calloc(1, sizeof(*problem));

        problem->is_status = true;
        problem->status = status;
        problem->cause = ogs_strdup(cause);
        msg.ProblemDetails = problem;
    } else if (status != 204) {
        char *text;

        text = ogs_msprintf("{\"invocationTimeStamp\":\"2026-12-01T10:00:00Z\",\"invocationSequenceNumber\":1%s%s%s%s%s}",
                features ? ",\"supportedFeatures\":\"" : "", features ? features : "", features ? "\"" : "",
                triggers_json ? ",\"triggers\":" : "", triggers_json ? triggers_json : "");
        json = cJSON_Parse(text);
        ogs_free(text);
        msg.ChargingDataResponse = OpenAPI_charging_data_response_parseFromJSON(json);
        cJSON_Delete(json);
        CHECK(msg.ChargingDataResponse != NULL);
    }
    smf_mbs_chf_handle_response(mbs_sess, (int)op, &msg);
    if (msg.ProblemDetails) {
        ogs_free(msg.ProblemDetails->cause);
        ogs_free(msg.ProblemDetails);
    }
    if (msg.ChargingDataResponse)
        OpenAPI_charging_data_response_free(msg.ChargingDataResponse);
}

#define RAN1 "{\"gNbId\":{\"bitLength\":22,\"gNBValue\":\"000001\"},\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}"
#define RAN2 "{\"gNbId\":{\"bitLength\":22,\"gNBValue\":\"000002\"},\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}"
#define LOC "http://chf.example:7790/nchf-convergedcharging/v3/chargingdata/42"

/* A session whose charging is open at the CHF of the tests */
static smf_mbs_sess_t *chf_test_open(const char *answer_features, const char *answer_triggers)
{
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();
    bool go_on = false;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return NULL;
    chf_test.sends = 0;
    chf_test.continued = 0;
    CHECK(smf_mbs_chf_create_send(mbs_sess, NULL, &go_on) && go_on);
    CHECK(smf_mbs_chf_pending(mbs_sess) == SMF_MBS_CHF_OP_CREATE);
    CHECK(chf_test.op == SMF_MBS_CHF_OP_CREATE && chf_test.sends == 1);
    CHECK(chf_test.continued == 0);     /* the Create of the MBS session waits for the CHF */
    chf_test_answer(mbs_sess, SMF_MBS_CHF_OP_CREATE, 201, LOC, answer_features, answer_triggers, NULL);
    CHECK(smf_mbs_chf_pending(mbs_sess) == SMF_MBS_CHF_OP_NONE);
    return mbs_sess;
}

/* TS 32.279 V19.0.0 clauses 5.2.2.2.2 (the Initial at the start of the MBS session) and 5.2.2.2.3 (the Termination at its end)
 * and tables 6.1.1.2-1 and 6.2.2-1 (what they carry) */
static void test_2fe696366072_32a08739cb0f_6e8c0ea8475a_7c57cc2607c0_c304b8820fd4_d349ce2aeb3a_d77816e2d1a1_mbs_chf_create_release(void)
{
    smf_mbs_sess_t *mbs_sess;
    ogs_pool_id_t id;
    cJSON *info, *nf, *c;
    bool go_on = false;

    CHECK(smf_mbs_chf_configure("nrf", NULL, "7", "TERMINATE"));
    smf_mbs_chf_set_sender(chf_test_sender);
    smf_mbs_chf_set_continue(chf_test_continue);

    mbs_sess = new_broadcast_session();
    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    id = mbs_sess->id;
    chf_test.sends = 0;
    chf_test.continued = 0;
    CHECK(smf_mbs_chf_create_send(mbs_sess, NULL, &go_on) && go_on);

    /* Charging Data Request [Initial] */
    CHECK(chf_test.sends == 1 && chf_test.op == SMF_MBS_CHF_OP_CREATE);
    CHECK_STR("POST", chf_test.method);
    CHECK(chf_test.ref == NULL && chf_test.operation == NULL);
    nf = jget(chf_test.body, "nfConsumerIdentification");
    CHECK_STR("MB_SMF", jget(nf, "nodeFunctionality") ? jget(nf, "nodeFunctionality")->valuestring : NULL);
    CHECK(jget(nf, "nFName") != NULL);
    CHECK(jget(chf_test.body, "invocationTimeStamp") != NULL);
    CHECK(jget(chf_test.body, "invocationSequenceNumber") && jget(chf_test.body, "invocationSequenceNumber")->valueint == 1);
    CHECK(jget(chf_test.body, "chargingId") && jget(chf_test.body, "chargingId")->valueint > 0);
    CHECK_STR("400000", jget(chf_test.body, "supportedFeatures") ? jget(chf_test.body, "supportedFeatures")->valuestring : NULL);
    /* not fields of 5G MBS session charging (TS 32.290 V19.5.0 clause 7: "only common IEs ... which are applicable to the
     * particular middle tier TS are present") */
    CHECK(jget(chf_test.body, "subscriberIdentifier") == NULL);
    CHECK(jget(chf_test.body, "oneTimeEvent") == NULL);
    CHECK(jget(chf_test.body, "multipleUnitUsage") == NULL);       /* nothing used yet */
    info = jget(chf_test.body, "mBSSessionChargingInformation");
    CHECK(jget(info, "mBSSessionID") != NULL);
    CHECK_STR("BROADCAST", jget(info, "mBSServiceType") ? jget(info, "mBSServiceType")->valuestring : NULL);
    CHECK(jget(info, "mBSStartTime") != NULL);                     /* "I---" */
    CHECK(jget(info, "mBSEndTime") == NULL);

    /* "201 Created" with the Location of the charging data resource: the Create of the MBS session goes on */
    chf_test_answer(mbs_sess, SMF_MBS_CHF_OP_CREATE, 201, LOC, "400000", NULL, NULL);
    CHECK(smf_mbs_chf_active(mbs_sess));
    CHECK(chf_test.continued == 1 && chf_test.continued_sess == mbs_sess);

    /* the NG-RAN triggers are "Deferred" by default (table 5.2.1.2-1): the counts close and wait */
    {
        OpenAPI_trigger_category_e category = OpenAPI_trigger_category_NULL;

        CHECK(smf_mbs_chf_trigger_enabled(mbs_sess, SMF_MBS_CHF_TRIGGER_NGRAN_ESTABLISHED, &category) &&
                category == OpenAPI_trigger_category_DEFERRED_REPORT);
        CHECK(smf_mbs_chf_trigger_enabled(mbs_sess, SMF_MBS_CHF_TRIGGER_NGRAN_RELEASED, &category) &&
                category == OpenAPI_trigger_category_DEFERRED_REPORT);
    }
    smf_mbs_chf_take_volume(mbs_sess, 3000000000ULL);               /* more than 2 GiB */
    smf_mbs_chf_take_volume(mbs_sess, 5);
    smf_mbs_chf_connection_event(mbs_sess, true, RAN1, false);
    CHECK(chf_test.sends == 1);                                     /* no request: a deferred report */
    CHECK(smf_mbs_chf_containers_waiting(mbs_sess) == 1);
    smf_mbs_chf_take_volume(mbs_sess, 7);
    smf_mbs_chf_connection_event(mbs_sess, false, RAN1, false);
    CHECK(chf_test.sends == 1 && smf_mbs_chf_containers_waiting(mbs_sess) == 2);
    smf_mbs_chf_take_volume(mbs_sess, 11);

    /* Charging Data Request [Termination]: the deferred counts and the last ones, trigger FINAL, with the stop time */
    CHECK(smf_mbs_chf_release_send(mbs_sess));
    CHECK(chf_test.sends == 2 && chf_test.op == SMF_MBS_CHF_OP_RELEASE);
    CHECK_STR("42", chf_test.ref);
    CHECK_STR("release", chf_test.operation);
    CHECK(jget(chf_test.body, "invocationSequenceNumber") && jget(chf_test.body, "invocationSequenceNumber")->valueint == 2);
    info = jget(chf_test.body, "mBSSessionChargingInformation");
    CHECK(jget(info, "mBSEndTime") != NULL);                        /* "--T-" */
    CHECK(jget(info, "mBSStartTime") == NULL);
    CHECK(jget(jget(chf_test.body, "triggers") ? cJSON_GetArrayItem(jget(chf_test.body, "triggers"), 0) : NULL, "triggerType") &&
            !strcmp(jget(cJSON_GetArrayItem(jget(chf_test.body, "triggers"), 0), "triggerType")->valuestring, "FINAL"));
    {
        cJSON *mu = cJSON_GetArrayItem(jget(chf_test.body, "multipleUnitUsage"), 0);

        CHECK(mu && jget(mu, "ratingGroup") && jget(mu, "ratingGroup")->valueint == 7);
        CHECK(cJSON_GetArraySize(jget(mu, "usedUnitContainer")) == 3);
    }
    c = chf_test_container(0);          /* the connection established with an NG-RAN */
    CHECK(jget(c, "localSequenceNumber") && jget(c, "localSequenceNumber")->valueint == 1);
    CHECK(jget(c, "downlinkVolume") && (long long)jget(c, "downlinkVolume")->valuedouble == 3000000005LL);
    CHECK(jget(c, "time") != NULL && jget(c, "triggerTimestamp") != NULL);
    CHECK(jget(c, "quotaManagementIndicator") == NULL);             /* without quota management */
    CHECK_STR("MBS_CONNECTION_ESTABLISHED_WITH_NG-RAN", jget(cJSON_GetArrayItem(jget(c, "triggers"), 0), "triggerType")->valuestring);
    CHECK_STR("DEFERRED_REPORT", jget(cJSON_GetArrayItem(jget(c, "triggers"), 0), "triggerCategory")->valuestring);
    CHECK(cJSON_GetArraySize(jget(jget(jget(c, "mBSContainerInformation"), "establishedConnectionInfo"), "ranNodeIDs")) == 1);
    c = chf_test_container(1);          /* the connection released */
    CHECK(jget(c, "localSequenceNumber") && jget(c, "localSequenceNumber")->valueint == 2);
    CHECK(jget(c, "downlinkVolume") && jget(c, "downlinkVolume")->valueint == 7);
    CHECK_STR("MBS_CONNECTION_RELEASED_WITH_NG-RAN", jget(cJSON_GetArrayItem(jget(c, "triggers"), 0), "triggerType")->valuestring);
    CHECK(jget(jget(c, "mBSContainerInformation"), "establishedConnectionInfo") == NULL);
    c = chf_test_container(2);          /* the end */
    CHECK(jget(c, "localSequenceNumber") && jget(c, "localSequenceNumber")->valueint == 3);
    CHECK(jget(c, "downlinkVolume") && jget(c, "downlinkVolume")->valueint == 11);
    CHECK_STR("FINAL", jget(cJSON_GetArrayItem(jget(c, "triggers"), 0), "triggerType")->valuestring);

    /* "204 No Content": the session is released */
    CHECK(smf_mbs_sess_find_by_id(id) != NULL);
    chf_test_answer(mbs_sess, SMF_MBS_CHF_OP_RELEASE, 204, NULL, NULL, NULL, NULL);
    CHECK(smf_mbs_sess_find_by_id(id) == NULL);
}

/* The CHF changes the category of the trigger to "immediate report": the Update goes out at once, with the counts of the
 * event, its trigger and the NG-RAN node (TS 32.279 clause 5.2.2.2.4, step 8ch-a); with a Query URR the counts close when
 * its usage report is in (TS 29.244 V19.6.0 clause 5.34.2.5) */
static void test_mbs_chf_update(void)
{
    smf_mbs_sess_t *mbs_sess;
    cJSON *c, *trig;
    OpenAPI_trigger_category_e category = OpenAPI_trigger_category_NULL;

    smf_mbs_chf_set_sender(chf_test_sender);
    smf_mbs_chf_set_continue(chf_test_continue);
    mbs_sess = chf_test_open("400000",
            "[{\"triggerType\":\"MBS_CONNECTION_ESTABLISHED_WITH_NG-RAN\",\"triggerCategory\":\"IMMEDIATE_REPORT\"}]");
    if (!mbs_sess) return;

    /* the Triggers element enables the triggers it holds and disables the others (TS 32.290 clause 5.4.5) */
    CHECK(smf_mbs_chf_trigger_enabled(mbs_sess, SMF_MBS_CHF_TRIGGER_NGRAN_ESTABLISHED, &category) &&
            category == OpenAPI_trigger_category_IMMEDIATE_REPORT);
    CHECK(!smf_mbs_chf_trigger_enabled(mbs_sess, SMF_MBS_CHF_TRIGGER_NGRAN_RELEASED, &category));

    /* a connection released is not a chargeable event now */
    smf_mbs_chf_connection_event(mbs_sess, false, RAN1, false);
    CHECK(chf_test.sends == 1 && smf_mbs_chf_containers_waiting(mbs_sess) == 0);

    /* with a Query URR: the event waits for the usage report */
    smf_mbs_chf_take_volume(mbs_sess, 100);
    smf_mbs_chf_connection_event(mbs_sess, true, RAN1, true);
    CHECK(chf_test.sends == 1 && smf_mbs_chf_containers_waiting(mbs_sess) == 0);
    smf_mbs_chf_take_volume(mbs_sess, 23);                          /* the usage report of the Query URR */
    smf_mbs_chf_reports_taken(mbs_sess);
    CHECK(chf_test.sends == 2 && chf_test.op == SMF_MBS_CHF_OP_UPDATE);
    CHECK_STR("42", chf_test.ref);
    CHECK_STR("update", chf_test.operation);
    CHECK(smf_mbs_chf_pending(mbs_sess) == SMF_MBS_CHF_OP_UPDATE);
    CHECK(jget(chf_test.body, "invocationSequenceNumber") && jget(chf_test.body, "invocationSequenceNumber")->valueint == 2);
    CHECK(jget(chf_test.body, "supportedFeatures") == NULL);        /* the features are negotiated with the Initial */
    CHECK(jget(jget(chf_test.body, "mBSSessionChargingInformation"), "mBSStartTime") == NULL);
    CHECK(jget(jget(chf_test.body, "mBSSessionChargingInformation"), "mBSEndTime") == NULL);
    trig = cJSON_GetArrayItem(jget(chf_test.body, "triggers"), 0);
    CHECK_STR("MBS_CONNECTION_ESTABLISHED_WITH_NG-RAN", jget(trig, "triggerType") ? jget(trig, "triggerType")->valuestring : NULL);
    CHECK_STR("IMMEDIATE_REPORT", jget(trig, "triggerCategory") ? jget(trig, "triggerCategory")->valuestring : NULL);
    c = chf_test_container(0);
    CHECK(jget(c, "downlinkVolume") && jget(c, "downlinkVolume")->valueint == 123);   /* with the report of the query */
    CHECK(jget(c, "localSequenceNumber") && jget(c, "localSequenceNumber")->valueint == 1);

    /* another event while the Update is in flight waits for its answer: one request at a time */
    smf_mbs_chf_connection_event(mbs_sess, true, RAN2, false);
    CHECK(chf_test.sends == 2 && smf_mbs_chf_containers_waiting(mbs_sess) == 1);
    chf_test_answer(mbs_sess, SMF_MBS_CHF_OP_UPDATE, 200, NULL, NULL, NULL, NULL);
    CHECK(chf_test.sends == 3 && chf_test.op == SMF_MBS_CHF_OP_UPDATE);
    CHECK(jget(chf_test.body, "invocationSequenceNumber") && jget(chf_test.body, "invocationSequenceNumber")->valueint == 3);
    c = chf_test_container(0);
    CHECK(jget(c, "localSequenceNumber") && jget(c, "localSequenceNumber")->valueint == 2);
    CHECK(cJSON_GetArraySize(jget(jget(jget(c, "mBSContainerInformation"), "establishedConnectionInfo"), "ranNodeIDs")) == 1);

    /* a failed Update keeps its counts for the next request; the answer without Triggers leaves them as they were */
    chf_test_answer(mbs_sess, SMF_MBS_CHF_OP_UPDATE, 500, NULL, NULL, NULL, "CHARGING_FAILED");
    CHECK(smf_mbs_chf_pending(mbs_sess) == SMF_MBS_CHF_OP_NONE && smf_mbs_chf_containers_waiting(mbs_sess) == 1);
    CHECK(chf_test.sends == 3);
    CHECK(smf_mbs_chf_trigger_enabled(mbs_sess, SMF_MBS_CHF_TRIGGER_NGRAN_ESTABLISHED, &category));

    /* the Termination takes them */
    CHECK(smf_mbs_chf_release_send(mbs_sess));
    CHECK(chf_test.sends == 4 && chf_test.op == SMF_MBS_CHF_OP_RELEASE);
    CHECK(cJSON_GetArraySize(jget(cJSON_GetArrayItem(jget(chf_test.body, "multipleUnitUsage"), 0), "usedUnitContainer")) == 2);
    chf_test_answer(mbs_sess, SMF_MBS_CHF_OP_RELEASE, 204, NULL, NULL, NULL, NULL);

    /* the Termination of a session that is waiting for an Update's answer follows it */
    mbs_sess = chf_test_open("400000",
            "[{\"triggerType\":\"MBS_CONNECTION_ESTABLISHED_WITH_NG-RAN\",\"triggerCategory\":\"IMMEDIATE_REPORT\"}]");
    if (!mbs_sess) return;
    smf_mbs_chf_connection_event(mbs_sess, true, RAN1, false);
    CHECK(chf_test.sends == 2 && smf_mbs_chf_pending(mbs_sess) == SMF_MBS_CHF_OP_UPDATE);
    CHECK(smf_mbs_chf_release_send(mbs_sess));
    CHECK(chf_test.sends == 2);
    chf_test_answer(mbs_sess, SMF_MBS_CHF_OP_UPDATE, 200, NULL, NULL, NULL, NULL);
    CHECK(chf_test.sends == 3 && chf_test.op == SMF_MBS_CHF_OP_RELEASE);
    {
        ogs_pool_id_t id = mbs_sess->id;

        smf_mbs_chf_timeout(id, 3);     /* no answer to the Termination: nothing is left to wait for */
        CHECK(smf_mbs_sess_find_by_id(id) == NULL);
    }

    /* a Triggers element with no trigger disables all of them (TS 32.290 clause 5.4.5) */
    mbs_sess = chf_test_open("400000", "[]");
    if (!mbs_sess) return;
    CHECK(!smf_mbs_chf_trigger_enabled(mbs_sess, SMF_MBS_CHF_TRIGGER_NGRAN_ESTABLISHED, &category));
    smf_mbs_chf_connection_event(mbs_sess, true, RAN1, false);
    CHECK(chf_test.sends == 1 && smf_mbs_chf_containers_waiting(mbs_sess) == 0);
    CHECK(smf_mbs_chf_release_send(mbs_sess));
    chf_test_answer(mbs_sess, SMF_MBS_CHF_OP_RELEASE, 204, NULL, NULL, NULL, NULL);
}

/* The service area of the MBS session in the charging information.
 * TS 32.279 V19.0.0 clause 5.1.3: “service area: the charging information describes the area over which the MBS session data is distributed. MBS service area provided by AF (clause 6.2 of TS 23.247 [9]), or a list of gNBs and UPFs that have established tunnels with MB-UPFs (clause 6.9 of TS 23.247 [9]).”
 * TS 32.279 V19.0.0 table 6.2.2-1: “MBS Service Area | IUT-”
 * TS 32.291 V19.7.0 table 6.1.6.2.14.6-1: “serviceArea | ServiceArea | OC | 0..1 | MBS Service Area or a list of gNBs and UPFs.”
 * TS 32.291 V19.7.0 table 6.1.6.2.14.7-1: “mBSServiceArea | MbsServiceArea | OC | 0..1 | MBS Service Area.” */
static void test_7972570cf296_f0951780b0d2_mbs_chf_service_area(void)
{
    static const char *area_json = "{\"taiList\":[{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"000001\"}]}";
    cJSON *json = cJSON_Parse(area_json);
    OpenAPI_mbs_service_area_t *api = OpenAPI_mbs_service_area_parseFromJSON(json);
    ogs_mbs_service_area_t *area = NULL;
    smf_mbs_sess_t *mbs_sess;
    cJSON *info, *service_area, *tai;
    bool go_on = false;

    cJSON_Delete(json);
    CHECK(api != NULL && smf_mbs_service_area_from_openapi(api, &area) && area != NULL);
    if (api) OpenAPI_mbs_service_area_free(api);

    CHECK(smf_mbs_chf_configure("nrf", NULL, "7", "TERMINATE"));
    smf_mbs_chf_set_sender(chf_test_sender);
    smf_mbs_chf_set_continue(chf_test_continue);

    /* a session with no MBS service area: the information has no serviceArea */
    mbs_sess = new_broadcast_session();
    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    chf_test.sends = 0;
    CHECK(smf_mbs_chf_create_send(mbs_sess, NULL, &go_on) && go_on);
    info = jget(chf_test.body, "mBSSessionChargingInformation");
    CHECK(jget(info, "mBSSessionID") != NULL);
    CHECK(jget(info, "serviceArea") == NULL);
    chf_test_answer(mbs_sess, SMF_MBS_CHF_OP_CREATE, 201, LOC, "400000", NULL, NULL);

    /* the AF gave an MBS service area: it goes in the Termination as well as in the Initial ("IUT-") */
    mbs_sess->mbs_service_area = area;
    area = NULL;
    CHECK(smf_mbs_chf_release_send(mbs_sess));
    CHECK(chf_test.sends == 2 && chf_test.op == SMF_MBS_CHF_OP_RELEASE);
    info = jget(chf_test.body, "mBSSessionChargingInformation");
    service_area = jget(info, "serviceArea");
    CHECK(service_area != NULL);
    tai = cJSON_GetArrayItem(jget(jget(service_area, "mBSServiceArea"), "taiList"), 0);
    CHECK_STR("000001", jget(tai, "tac") ? jget(tai, "tac")->valuestring : NULL);
    CHECK_STR("999", jget(jget(tai, "plmnId"), "mcc") ? jget(jget(tai, "plmnId"), "mcc")->valuestring : NULL);
    CHECK(jget(service_area, "ranNodeIDs") == NULL && jget(service_area, "uPFIDs") == NULL);
    chf_test_answer(mbs_sess, SMF_MBS_CHF_OP_RELEASE, 204, NULL, NULL, NULL, NULL);

    /* the Initial of a session that has one */
    mbs_sess = new_broadcast_session();
    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    json = cJSON_Parse(area_json);
    api = OpenAPI_mbs_service_area_parseFromJSON(json);
    cJSON_Delete(json);
    CHECK(api != NULL && smf_mbs_service_area_from_openapi(api, &area) && area != NULL);
    if (api) OpenAPI_mbs_service_area_free(api);
    mbs_sess->mbs_service_area = area;
    chf_test.sends = 0;
    go_on = false;
    CHECK(smf_mbs_chf_create_send(mbs_sess, NULL, &go_on) && go_on);
    CHECK(chf_test.sends == 1 && chf_test.op == SMF_MBS_CHF_OP_CREATE);
    info = jget(chf_test.body, "mBSSessionChargingInformation");
    CHECK(jget(jget(info, "serviceArea"), "mBSServiceArea") != NULL);
    chf_test_answer(mbs_sess, SMF_MBS_CHF_OP_CREATE, 201, LOC, "400000", NULL, NULL);
    CHECK(smf_mbs_chf_release_send(mbs_sess));
    chf_test_answer(mbs_sess, SMF_MBS_CHF_OP_RELEASE, 204, NULL, NULL, NULL, NULL);
}

/* TS 29.500 V19.7.1 clause 6.6.2: an attribute that relates to a feature "shall only be sent ... if the corresponding
 * feature is supported": the CHF that does not answer with 5MBS_CH gets no MBS attributes after the Initial */
static void test_mbs_chf_feature_negotiation(void)
{
    smf_mbs_sess_t *mbs_sess;

    smf_mbs_chf_set_sender(chf_test_sender);
    smf_mbs_chf_set_continue(chf_test_continue);
    mbs_sess = chf_test_open("0", "[{\"triggerType\":\"MBS_CONNECTION_ESTABLISHED_WITH_NG-RAN\","
            "\"triggerCategory\":\"IMMEDIATE_REPORT\"}]");
    if (!mbs_sess) return;
    CHECK(smf_mbs_chf_active(mbs_sess));
    smf_mbs_chf_take_volume(mbs_sess, 9);
    smf_mbs_chf_connection_event(mbs_sess, true, RAN1, false);
    CHECK(chf_test.sends == 2 && chf_test.op == SMF_MBS_CHF_OP_UPDATE);
    CHECK(jget(chf_test.body, "mBSSessionChargingInformation") == NULL);
    CHECK(chf_test_container(0) && jget(chf_test_container(0), "mBSContainerInformation") == NULL);
    CHECK(jget(chf_test_container(0), "downlinkVolume") && jget(chf_test_container(0), "downlinkVolume")->valueint == 9);
    chf_test_answer(mbs_sess, SMF_MBS_CHF_OP_UPDATE, 200, NULL, NULL, NULL, NULL);
    CHECK(smf_mbs_chf_release_send(mbs_sess));
    chf_test_answer(mbs_sess, SMF_MBS_CHF_OP_RELEASE, 204, NULL, NULL, NULL, NULL);
}

/* The answers to the Initial that are not the "201 Created" of an accepted charging session (TS 32.291 table 6.1.7.3-1,
 * TS 32.290 clause 5.5.1.1 on the failure handling) */
static void test_mbs_chf_create_failures(void)
{
    smf_mbs_sess_t *mbs_sess;
    ogs_pool_id_t id;
    bool go_on;

    smf_mbs_chf_set_sender(chf_test_sender);
    smf_mbs_chf_set_continue(chf_test_continue);

    /* CHARGING_NOT_APPLICABLE: the service is allowed without charging */
    CHECK(smf_mbs_chf_configure("nrf", NULL, "7", "TERMINATE"));
    mbs_sess = new_broadcast_session();
    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    chf_test.continued = 0;
    CHECK(smf_mbs_chf_create_send(mbs_sess, NULL, &go_on));
    chf_test_answer(mbs_sess, SMF_MBS_CHF_OP_CREATE, 403, NULL, NULL, NULL, "CHARGING_NOT_APPLICABLE");
    CHECK(chf_test.continued == 1 && !smf_mbs_chf_active(mbs_sess));
    CHECK(!smf_mbs_chf_release_send(mbs_sess));                     /* nothing to terminate */
    smf_mbs_chf_connection_event(mbs_sess, true, RAN1, false);      /* nothing is counted */
    CHECK(smf_mbs_chf_containers_waiting(mbs_sess) == 0);
    smf_mbs_sess_release(mbs_sess);

    /* the CHF does not authorize the start: the MBS session is not started and is released */
    mbs_sess = new_broadcast_session();
    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    id = mbs_sess->id;
    chf_test.continued = 0;
    CHECK(smf_mbs_chf_create_send(mbs_sess, NULL, &go_on));
    chf_test_answer(mbs_sess, SMF_MBS_CHF_OP_CREATE, 403, NULL, NULL, NULL, "END_USER_REQUEST_DENIED");
    CHECK(chf_test.continued == 0 && smf_mbs_sess_find_by_id(id) == NULL);

    /* an error answer of another kind: the failure handling TERMINATE does not start the session */
    mbs_sess = new_broadcast_session();
    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    id = mbs_sess->id;
    chf_test.continued = 0;
    CHECK(smf_mbs_chf_create_send(mbs_sess, NULL, &go_on));
    chf_test_answer(mbs_sess, SMF_MBS_CHF_OP_CREATE, 400, NULL, NULL, NULL, "CHARGING_FAILED");
    CHECK(chf_test.continued == 0 && smf_mbs_sess_find_by_id(id) == NULL);

    /* no answer: TERMINATE and RETRY_AND_TERMINATE (no alternative CHF) end the Create, CONTINUE goes on */
    mbs_sess = new_broadcast_session();
    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    id = mbs_sess->id;
    chf_test.continued = 0;
    chf_test.sends = 0;
    CHECK(smf_mbs_chf_create_send(mbs_sess, NULL, &go_on));
    smf_mbs_chf_timeout(id, 1);
    CHECK(chf_test.continued == 0 && smf_mbs_sess_find_by_id(id) == NULL);

    CHECK(smf_mbs_chf_configure("nrf", NULL, "7", "RETRY_AND_TERMINATE"));
    mbs_sess = new_broadcast_session();
    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    id = mbs_sess->id;
    chf_test.refuse = true;                                         /* the request cannot even be sent */
    CHECK(!smf_mbs_chf_create_send(mbs_sess, NULL, &go_on) && !go_on);
    smf_mbs_sess_release(mbs_sess);

    CHECK(smf_mbs_chf_configure("nrf", NULL, "7", "CONTINUE"));
    mbs_sess = new_broadcast_session();
    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    id = mbs_sess->id;
    chf_test.continued = 0;
    CHECK(smf_mbs_chf_create_send(mbs_sess, NULL, &go_on));
    smf_mbs_chf_timeout(id, 1);
    CHECK(chf_test.continued == 1 && !smf_mbs_chf_active(mbs_sess));
    smf_mbs_sess_release(mbs_sess);
    mbs_sess = new_broadcast_session();
    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    chf_test.refuse = true;
    CHECK(!smf_mbs_chf_create_send(mbs_sess, NULL, &go_on) && go_on);   /* CONTINUE: the session starts */
    smf_mbs_sess_release(mbs_sess);

    /* after the failures, an accepted charging session is terminated as usual */
    CHECK(smf_mbs_chf_configure("nrf", NULL, "7", "TERMINATE"));
    mbs_sess = new_broadcast_session();
    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(smf_mbs_chf_create_send(mbs_sess, NULL, &go_on));
    chf_test_answer(mbs_sess, SMF_MBS_CHF_OP_CREATE, 201, LOC, "400000", NULL, NULL);
    CHECK(smf_mbs_chf_active(mbs_sess));
    CHECK(smf_mbs_chf_release_send(mbs_sess));
    chf_test_answer(mbs_sess, SMF_MBS_CHF_OP_RELEASE, 204, NULL, NULL, NULL, NULL);

    /* the 201 without a Location cannot be updated or terminated later */
    mbs_sess = new_broadcast_session();
    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    id = mbs_sess->id;
    chf_test.continued = 0;
    CHECK(smf_mbs_chf_create_send(mbs_sess, NULL, &go_on));
    chf_test_answer(mbs_sess, SMF_MBS_CHF_OP_CREATE, 201, NULL, "400000", NULL, NULL);
    CHECK(chf_test.continued == 0 && smf_mbs_sess_find_by_id(id) == NULL);
}

/* TS 32.279 V19.0.0 clause 5.1.4: a Charging Identifier of its own for each MBS session, the same in all its messages */
static void test_mbs_chf_charging_id(void)
{
    smf_mbs_sess_t *a, *b;
    int id_a, id_b, id_a_update;

    CHECK(smf_mbs_chf_configure("nrf", NULL, "7", "TERMINATE"));
    smf_mbs_chf_set_sender(chf_test_sender);
    smf_mbs_chf_set_continue(chf_test_continue);
    a = chf_test_open("400000", "[{\"triggerType\":\"MBS_CONNECTION_ESTABLISHED_WITH_NG-RAN\","
            "\"triggerCategory\":\"IMMEDIATE_REPORT\"}]");
    CHECK(a != NULL);
    if (!a) return;
    smf_mbs_chf_connection_event(a, true, RAN1, false);
    id_a_update = jget(chf_test.body, "chargingId") ? jget(chf_test.body, "chargingId")->valueint : 0;
    b = chf_test_open("400000", NULL);
    CHECK(b != NULL);
    if (!b) return;
    id_b = jget(chf_test.body, "chargingId") ? jget(chf_test.body, "chargingId")->valueint : -1;
    CHECK(smf_mbs_chf_release_send(b));
    chf_test_answer(b, SMF_MBS_CHF_OP_RELEASE, 204, NULL, NULL, NULL, NULL);
    id_a = id_a_update;
    CHECK(id_a > 0 && id_b > 0 && id_a != id_b);
    chf_test_answer(a, SMF_MBS_CHF_OP_UPDATE, 200, NULL, NULL, NULL, NULL);
    CHECK(smf_mbs_chf_release_send(a));
    CHECK(jget(chf_test.body, "chargingId") && jget(chf_test.body, "chargingId")->valueint == id_a);
    chf_test_answer(a, SMF_MBS_CHF_OP_RELEASE, 204, NULL, NULL, NULL, NULL);
}

/* The abort notification of the CHF for a session, answered on the test stream: the status of the answer */
static int chf_test_abort(smf_mbs_sess_t *mbs_sess)
{
    OpenAPI_charging_notify_request_t notify;
    ogs_sbi_message_t message;

    memset(&tmgi_server_actions, 0, sizeof(tmgi_server_actions));
    tmgi_server_actions.send_response = tmgi_send_response;
    memset(&tmgi_server, 0, sizeof(tmgi_server));
    tmgi_server.actions = &tmgi_server_actions;
    memset(&tmgi_stream, 0, sizeof(tmgi_stream));
    tmgi_stream.common.server = &tmgi_server;
    tmgi_answer_status = 0;

    memset(&notify, 0, sizeof(notify));
    notify.notification_type = OpenAPI_charging_notification_type_ABORT_CHARGING;
    memset(&message, 0, sizeof(message));
    message.h.resource.component[1] = mbs_sess->mbs_session_ref;
    message.ChargingNotifyRequest = &notify;
    smf_mbs_chf_handle_notify((ogs_sbi_stream_t *)&tmgi_stream, &message);
    return tmgi_answer_status;
}

/* TS 32.290 V19.5.0 clause 5.4.4: "On reception of an abort notification, the NF consumer shall terminate the associated
 * charging session by sending a Nchf_ConvergedCharging_Release." The abort ends the charging, the MBS session goes on; the
 * release of the MBS session (TS 29.532 V19.3.0 clause 5.3.2.4.1) ends it whichever of the two comes first. */
static void test_mbs_chf_abort_and_release(void)
{
    smf_mbs_sess_t *mbs_sess;
    ogs_pool_id_t id;
    ogs_tmgi_t tmgi;

    CHECK(smf_mbs_chf_configure("nrf", NULL, "7", "TERMINATE"));
    smf_mbs_chf_set_sender(chf_test_sender);
    smf_mbs_chf_set_continue(chf_test_continue);

    /* the abort alone: Termination, and the MBS session stays without a charging session */
    mbs_sess = chf_test_open("400000", NULL);
    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    id = mbs_sess->id;
    CHECK(chf_test_abort(mbs_sess) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(chf_test.sends == 2 && chf_test.op == SMF_MBS_CHF_OP_RELEASE);
    chf_test_answer(mbs_sess, SMF_MBS_CHF_OP_RELEASE, 204, NULL, NULL, NULL, NULL);
    CHECK(smf_mbs_sess_find_by_id(id) == mbs_sess && !smf_mbs_chf_active(mbs_sess));
    smf_mbs_sess_release(mbs_sess);

    /* the abort, then the release of the MBS session while the Termination is in flight */
    mbs_sess = chf_test_open("400000", NULL);
    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    id = mbs_sess->id;
    tmgi = *mbs_sess->tmgi;
    CHECK(chf_test_abort(mbs_sess) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(chf_test.sends == 2 && chf_test.op == SMF_MBS_CHF_OP_RELEASE);
    CHECK(smf_mbs_chf_release_send(mbs_sess));                      /* the session waits for the answer */
    CHECK(chf_test.sends == 2);                                     /* one Termination */
    chf_test_answer(mbs_sess, SMF_MBS_CHF_OP_RELEASE, 204, NULL, NULL, NULL, NULL);
    CHECK(smf_mbs_sess_find_by_id(id) == NULL);
    CHECK(smf_mbs_sess_find_by_tmgi(&tmgi) == NULL);

    /* the release of the MBS session, then the abort while its Termination is in flight */
    mbs_sess = chf_test_open("400000", NULL);
    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    id = mbs_sess->id;
    tmgi = *mbs_sess->tmgi;
    CHECK(smf_mbs_chf_release_send(mbs_sess));
    CHECK(chf_test.sends == 2 && chf_test.op == SMF_MBS_CHF_OP_RELEASE);
    CHECK(chf_test_abort(mbs_sess) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(chf_test.sends == 2);
    chf_test_answer(mbs_sess, SMF_MBS_CHF_OP_RELEASE, 204, NULL, NULL, NULL, NULL);
    CHECK(smf_mbs_sess_find_by_id(id) == NULL);
    CHECK(smf_mbs_sess_find_by_tmgi(&tmgi) == NULL);

    /* the abort while an Update is in flight, then the release of the MBS session: one Termination after the Update */
    mbs_sess = chf_test_open("400000", "[{\"triggerType\":\"MBS_CONNECTION_ESTABLISHED_WITH_NG-RAN\","
            "\"triggerCategory\":\"IMMEDIATE_REPORT\"}]");
    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    id = mbs_sess->id;
    smf_mbs_chf_connection_event(mbs_sess, true, RAN1, false);
    CHECK(chf_test.sends == 2 && chf_test.op == SMF_MBS_CHF_OP_UPDATE);
    CHECK(chf_test_abort(mbs_sess) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(smf_mbs_chf_release_send(mbs_sess));
    CHECK(chf_test.sends == 2);
    chf_test_answer(mbs_sess, SMF_MBS_CHF_OP_UPDATE, 200, NULL, NULL, NULL, NULL);
    CHECK(chf_test.sends == 3 && chf_test.op == SMF_MBS_CHF_OP_RELEASE);
    chf_test_answer(mbs_sess, SMF_MBS_CHF_OP_RELEASE, 204, NULL, NULL, NULL, NULL);
    CHECK(smf_mbs_sess_find_by_id(id) == NULL);
}

static void test_mbs_chf_off(void)
{
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    /* no charging session: the events and the usage are of no concern of the CHF client, and nothing is allocated */
    smf_mbs_chf_take_volume(mbs_sess, 10);
    smf_mbs_chf_connection_event(mbs_sess, true, RAN1, false);
    smf_mbs_chf_reports_taken(mbs_sess);
    CHECK(!smf_mbs_chf_release_send(mbs_sess));
    CHECK(!smf_mbs_chf_active(mbs_sess) && smf_mbs_chf_pending(mbs_sess) == SMF_MBS_CHF_OP_NONE);
    smf_mbs_sess_release(mbs_sess);
    smf_mbs_chf_set_sender(NULL);
    smf_mbs_chf_set_continue(NULL);
}

/* The chargeable events and the usage of the MB-UPF reach the CHF client through the handlers that see them: the N3mb DL
 * tunnel of an NG-RAN node that comes ("Connection established with NG-RAN") or goes ("Connection released with NG-RAN", TS 32.279
 * V19.0.0 table 5.2.1.2-1) and the usage reports of a Session Report Request (TS 29.244 V19.6.0 clause 5.34.2.5) */
static void test_mbs_chf_wiring(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(NULL, area_1_text);
    smf_mbs_amf_t *amf;
    smf_mbs_tunnel_changes_t ch;
    ogs_sbi_message_t answer;
    OpenAPI_list_t *list;
    OpenAPI_lnode_t *node;
    ogs_pkbuf_t *rsp_a, *fail;
    ogs_pfcp_node_t pnode;
    ogs_pfcp_user_plane_report_t report;
    ogs_pfcp_message_t *msg;
    ogs_pkbuf_t *pkbuf;
    ogs_pfcp_urr_t *urr;
    uint16_t offending = 0;
    cJSON *trig, *c;
    bool go_on = false;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(smf_mbs_chf_configure("nrf", NULL, "7", "TERMINATE"));
    smf_mbs_chf_set_sender(chf_test_sender);
    smf_mbs_chf_set_continue(chf_test_continue);
    chf_test.sends = 0;
    CHECK(smf_mbs_chf_create_send(mbs_sess, NULL, &go_on) && go_on);
    chf_test_answer(mbs_sess, SMF_MBS_CHF_OP_CREATE, 201, LOC, "400000",
            "[{\"triggerType\":\"MBS_CONNECTION_ESTABLISHED_WITH_NG-RAN\",\"triggerCategory\":\"IMMEDIATE_REPORT\"},"
            "{\"triggerType\":\"MBS_CONNECTION_RELEASED_WITH_NG-RAN\",\"triggerCategory\":\"IMMEDIATE_REPORT\"}]", NULL);
    CHECK(smf_mbs_chf_active(mbs_sess) && chf_test.sends == 1);

    amf = smf_mbs_sess_amf_add(mbs_sess);
    amf->mbs_context_ref = ogs_strdup("1");
    rsp_a = encode_response_transfer(true, "10.20.30.40", 0xabcd0001);
    fail = encode_failure_transfer(NGAP_CauseRadioNetwork_unspecified);
    CHECK(rsp_a && fail);
    if (!rsp_a || !fail) return;
    memset(&answer, 0, sizeof(answer));
    answer.part[0].pkbuf = rsp_a;
    answer.part[0].content_id = (char *)"n2-a";
    answer.part[1].pkbuf = fail;
    answer.part[1].content_id = (char *)"n2-fail";
    answer.num_of_part = 2;

    /* the tunnel of an NG-RAN node: an Update with the trigger and the node */
    list = OpenAPI_list_create();
    OpenAPI_list_add(list, n2_info(OpenAPI_ngap_ie_type_MBS_SES_RSP, "n2-a", ran_a_text));
    CHECK(smf_mbs_sess_take_amf_answer(mbs_sess, amf, OpenAPI_operation_status_NULL, list, &answer, &ch) == 1);
    CHECK(chf_test.sends == 2 && chf_test.op == SMF_MBS_CHF_OP_UPDATE);
    trig = cJSON_GetArrayItem(jget(chf_test.body, "triggers"), 0);
    CHECK_STR("MBS_CONNECTION_ESTABLISHED_WITH_NG-RAN", jget(trig, "triggerType") ? jget(trig, "triggerType")->valuestring : NULL);
    c = chf_test_container(0);
    CHECK(cJSON_GetArraySize(jget(jget(jget(c, "mBSContainerInformation"), "establishedConnectionInfo"), "ranNodeIDs")) == 1);
    chf_test_answer(mbs_sess, SMF_MBS_CHF_OP_UPDATE, 200, NULL, NULL, NULL, NULL);
    /* the same tunnel again is no event */
    CHECK(smf_mbs_sess_take_amf_answer(mbs_sess, amf, OpenAPI_operation_status_NULL, list, &answer, &ch) == 0);
    CHECK(chf_test.sends == 2);
    OpenAPI_list_for_each(list, node)
        OpenAPI_n2_mbs_sm_info_free(node->data);
    OpenAPI_list_free(list);

    /* its failure takes the tunnel away: the connection is released */
    list = OpenAPI_list_create();
    OpenAPI_list_add(list, n2_info(OpenAPI_ngap_ie_type_MBS_SES_FAIL, "n2-fail", ran_a_text));
    CHECK(smf_mbs_sess_take_amf_answer(mbs_sess, amf, OpenAPI_operation_status_NULL, list, &answer, &ch) == 1);
    CHECK(chf_test.sends == 3 && chf_test.op == SMF_MBS_CHF_OP_UPDATE);
    trig = cJSON_GetArrayItem(jget(chf_test.body, "triggers"), 0);
    CHECK_STR("MBS_CONNECTION_RELEASED_WITH_NG-RAN", jget(trig, "triggerType") ? jget(trig, "triggerType")->valuestring : NULL);
    chf_test_answer(mbs_sess, SMF_MBS_CHF_OP_UPDATE, 200, NULL, NULL, NULL, NULL);
    OpenAPI_list_for_each(list, node)
        OpenAPI_n2_mbs_sm_info_free(node->data);
    OpenAPI_list_free(list);

    /* the usage of the MB-UPF (a Session Report Request with two reports) is counted into the counts that close with the
     * end of the MBS session, the volume of downlink octets */
    memset(&pnode, 0, sizeof(pnode));
    pnode.up_function_features.mbsch = 1;
    mbs_sess->pfcp_node = &pnode;
    CHECK(smf_mbs_charging_configure("true", "1000", "60"));
    urr = smf_mbs_sess_charging_urr(mbs_sess);
    CHECK(urr != NULL);
    if (urr) {
        memset(&report, 0, sizeof(report));
        report.type.usage_report = 1;
        report.num_of_usage_report = 2;
        report.usage_report[0].id = urr->id;
        report.usage_report[0].seqn = 1;
        report.usage_report[0].rep_trigger.periodic_reporting = 1;
        report.usage_report[0].start_time = 1000;
        report.usage_report[0].end_time = 1060;
        report.usage_report[0].vol_measurement.tovol = 1;
        report.usage_report[0].vol_measurement.dlvol = 1;
        report.usage_report[0].vol_measurement.total_volume = 600;
        report.usage_report[0].vol_measurement.downlink_volume = 600;
        report.usage_report[1] = report.usage_report[0];
        report.usage_report[1].seqn = 2;
        report.usage_report[1].vol_measurement.total_volume = 400;
        report.usage_report[1].vol_measurement.downlink_volume = 400;
        pkbuf = ogs_pfcp_build_session_report_request(OGS_PFCP_SESSION_REPORT_REQUEST_TYPE, &report);
        msg = pkbuf ? parse_session_report(pkbuf) : NULL;
        CHECK(msg != NULL);
        if (msg) {
            CHECK(smf_n4mb_handle_session_report_request(mbs_sess, &msg->pfcp_session_report_request, &offending) ==
                    OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
            ogs_pfcp_message_free(msg);
        }
        /* with a URR at the MB-UPF the event of an NG-RAN waits for the usage report of the Query URR */
        list = OpenAPI_list_create();
        OpenAPI_list_add(list, n2_info(OpenAPI_ngap_ie_type_MBS_SES_RSP, "n2-a", ran_a_text));
        CHECK(smf_mbs_sess_take_amf_answer(mbs_sess, amf, OpenAPI_operation_status_NULL, list, &answer, &ch) == 1);
        CHECK(chf_test.sends == 3 && smf_mbs_chf_containers_waiting(mbs_sess) == 0);
        smf_mbs_chf_reports_taken(mbs_sess);
        CHECK(chf_test.sends == 4 && chf_test.op == SMF_MBS_CHF_OP_UPDATE);
        c = chf_test_container(0);
        CHECK(jget(c, "downlinkVolume") && jget(c, "downlinkVolume")->valueint == 1000);
        OpenAPI_list_for_each(list, node)
            OpenAPI_n2_mbs_sm_info_free(node->data);
        OpenAPI_list_free(list);
        chf_test_answer(mbs_sess, SMF_MBS_CHF_OP_UPDATE, 200, NULL, NULL, NULL, NULL);
    }
    mbs_sess->pfcp_node = NULL;
    CHECK(smf_mbs_charging_configure("false", NULL, NULL));

    CHECK(smf_mbs_chf_release_send(mbs_sess));
    chf_test_answer(mbs_sess, SMF_MBS_CHF_OP_RELEASE, 204, NULL, NULL, NULL, NULL);
    ogs_pkbuf_free(rsp_a);
    ogs_pkbuf_free(fail);
    smf_mbs_chf_set_sender(NULL);
    smf_mbs_chf_set_continue(NULL);
}

static struct {
    int count;
    OpenAPI_mbs_ngap_ie_type_e ngap_ie_type;
    bool area;
    bool flows;
    int num_added, num_removed, num_modified;
} n2_transfer_sent;

int __wrap_smf_sbi_send_mbs_multicast_n2_message_transfer(smf_mbs_sess_t *mbs_sess, OpenAPI_mbs_ngap_ie_type_e ngap_ie_type,
        bool area, const smf_mbs_flow_change_t *flows);
int __wrap_smf_sbi_send_mbs_multicast_n2_message_transfer(smf_mbs_sess_t *mbs_sess, OpenAPI_mbs_ngap_ie_type_e ngap_ie_type,
        bool area, const smf_mbs_flow_change_t *flows)
{
    n2_transfer_sent.count++;
    n2_transfer_sent.ngap_ie_type = ngap_ie_type;
    n2_transfer_sent.area = area;
    n2_transfer_sent.flows = flows != NULL;
    n2_transfer_sent.num_added = flows ? flows->num_added : 0;
    n2_transfer_sent.num_removed = flows ? flows->num_removed : 0;
    n2_transfer_sent.num_modified = flows ? flows->num_modified : 0;
    return 0;
}

/* The PATCH of the service area of a session, answered on the test stream */
static bool patch_area(smf_mbs_sess_t *mbs_sess, const char *tac)
{
    OpenAPI_list_t *items = OpenAPI_list_create();
    ogs_sbi_message_t message;
    char *value = ogs_msprintf("{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"%s\"}", tac);
    bool applied;

    memset(&message, 0, sizeof(message));
    OpenAPI_list_add(items, patch_item(OpenAPI_patch_operation_replace, "/mbsServiceArea/taiList/0", NULL, value));
    applied = smf_nmbsmf_mbs_session_patch_apply(mbs_sess, (ogs_sbi_stream_t *)&join_stream, &message, items, true);
    free_patch_items(items);
    ogs_free(value);
    return applied;
}

/* The status of the answer of the MB-SMF to a PATCH of \p mbs_sess with \p items, which are freed */
static int patch_answer_status(smf_mbs_sess_t *mbs_sess, OpenAPI_list_t *items)
{
    ogs_sbi_message_t message;

    memset(&tmgi_server_actions, 0, sizeof(tmgi_server_actions));
    tmgi_server_actions.send_response = tmgi_send_response;
    memset(&tmgi_server, 0, sizeof(tmgi_server));
    tmgi_server.actions = &tmgi_server_actions;
    memset(&tmgi_stream, 0, sizeof(tmgi_stream));
    tmgi_stream.common.server = &tmgi_server;
    tmgi_answer_status = 0;
    memset(&message, 0, sizeof(message));
    message.PatchItemList = items;
    smf_nmbsmf_handle_mbs_session_patch(mbs_sess, (ogs_sbi_stream_t *)&tmgi_stream, &message);
    free_patch_items(items);
    return tmgi_answer_status;
}

/* TS 23.247 V19.3.0 clause 7.2.5.3: "If the MB-SMF finds out there are shared tunnel established over N3mb interface, the
 * MB-SMF sends Namf_MBSCommunication_N2MessageTransfer Request (TMGI, N2 SM information (Deactivation, TMGI)) to the AMFs."
 * TS 29.532 V19.3.0 clause 5.3.2.3.1: "On failure or redirection, one of the HTTP status code listed in Table
 * 6.2.3.3.3.1-3 shall be returned." The activity status of a PATCH is taken with the rest of the Update: a refused PATCH
 * leaves it, so that the same deactivation sent again is done; an Update applied after the PCF takes it too; a value that
 * is not ACTIVE or INACTIVE is refused with 400. */
static void test_activity_status_is_taken_with_the_update(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(serv_info_2_text, area_1_text);
    const char *new_info = "{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9}}}}";
    OpenAPI_list_t *items;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    ogs_free(mbs_sess->service_type);
    mbs_sess->service_type = ogs_strdup("MULTICAST");
    mbs_sess->activity_status = OpenAPI_mbs_session_activity_status_ACTIVE;
    memset(&n2_transfer_sent, 0, sizeof(n2_transfer_sent));

    /* refused for the other item: the session stays active */
    items = OpenAPI_list_create();
    OpenAPI_list_add(items, patch_item(OpenAPI_patch_operation_replace, "/activityStatus", NULL, "\"INACTIVE\""));
    OpenAPI_list_add(items, patch_item(OpenAPI_patch_operation_replace, "/dnn", NULL, "\"internet\""));
    CHECK(patch_answer_status(mbs_sess, items) == OGS_SBI_HTTP_STATUS_FORBIDDEN);
    CHECK(mbs_sess->activity_status == OpenAPI_mbs_session_activity_status_ACTIVE);
    CHECK(n2_transfer_sent.count == 0);

    /* the deactivation alone: done, and the AMFs are told */
    items = OpenAPI_list_create();
    OpenAPI_list_add(items, patch_item(OpenAPI_patch_operation_replace, "/activityStatus", NULL, "\"INACTIVE\""));
    CHECK(patch_answer_status(mbs_sess, items) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(mbs_sess->activity_status == OpenAPI_mbs_session_activity_status_INACTIVE);
    CHECK(n2_transfer_sent.count == 1 && n2_transfer_sent.ngap_ie_type == OpenAPI_mbs_ngap_ie_type_MBS_SES_DEACT_REQ);

    /* an Update applied after the answer of the PCF: the deactivation goes with the new service information */
    mbs_sess->activity_status = OpenAPI_mbs_session_activity_status_ACTIVE;
    memset(&n2_transfer_sent, 0, sizeof(n2_transfer_sent));
    items = OpenAPI_list_create();
    OpenAPI_list_add(items, patch_item(OpenAPI_patch_operation_replace, "/activityStatus", NULL, "\"INACTIVE\""));
    OpenAPI_list_add(items, patch_item(OpenAPI_patch_operation_replace, "/mbsServInfo", NULL, new_info));
    CHECK(smf_nmbsmf_mbs_session_patch_apply(mbs_sess, (ogs_sbi_stream_t *)&tmgi_stream, NULL, items, true));
    free_patch_items(items);
    CHECK(mbs_sess->activity_status == OpenAPI_mbs_session_activity_status_INACTIVE);
    CHECK(n2_transfer_sent.ngap_ie_type == OpenAPI_mbs_ngap_ie_type_MBS_SES_DEACT_REQ);

    /* no value, a value that is not a string, a removal: 400, nothing changes */
    memset(&n2_transfer_sent, 0, sizeof(n2_transfer_sent));
    items = OpenAPI_list_create();
    OpenAPI_list_add(items, patch_item(OpenAPI_patch_operation_replace, "/activityStatus", NULL, "\"ACTIVATED\""));
    CHECK(patch_answer_status(mbs_sess, items) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    items = OpenAPI_list_create();
    OpenAPI_list_add(items, patch_item(OpenAPI_patch_operation_replace, "/activityStatus", NULL, NULL));
    CHECK(patch_answer_status(mbs_sess, items) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    items = OpenAPI_list_create();
    OpenAPI_list_add(items, patch_item(OpenAPI_patch_operation_replace, "/activityStatus", NULL, "5"));
    CHECK(patch_answer_status(mbs_sess, items) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    items = OpenAPI_list_create();
    OpenAPI_list_add(items, patch_item(OpenAPI_patch_operation__remove, "/activityStatus", NULL, NULL));
    CHECK(patch_answer_status(mbs_sess, items) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(mbs_sess->activity_status == OpenAPI_mbs_session_activity_status_INACTIVE && n2_transfer_sent.count == 0);

    mbs_sess->pfcp_node = NULL;
    smf_mbs_sess_release(mbs_sess);
}

/* TS 29.571 V19.8.0 clause 5.9.4.6, activityStatus of MbsSession: “This IE may be provided if the "serviceType" attribute
 * indicates a multicast MBS session.” It has no default: a multicast MBS session created without it is active for all,
 * the MB-UPF that is not told to drop, the NG-RAN (MBS Session Status "activated") and the representation. */
static void test_multicast_session_created_without_activity_status_is_active(void)
{
    static const char *const body =
        "{\"mbsSession\":{\"tmgiAllocReq\":true,\"serviceType\":\"MULTICAST\",\"snssai\":{\"sst\":1},"
        "\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9}}}}}}";
    cJSON *json = cJSON_Parse(body);
    OpenAPI_create_req_data_t *req = OpenAPI_create_req_data_parseFromJSON(json);
    int sessions = ogs_list_count(&smf_self()->smf_mbs_sess_list);
    ogs_sbi_message_t message;
    smf_mbs_sess_t *mbs_sess;
    OpenAPI_ext_mbs_session_t *representation;
    NGAP_MBS_DistributionSetupResponseTransfer_t transfer;
    ogs_pkbuf_t *pkbuf;

    cJSON_Delete(json);
    CHECK(req != NULL);
    if (!req)
        return;
    /* the N4mb Session Establishment Request is made; without a PFCP socket it goes nowhere */
    ogs_pfcp_xact_init();
    memset(&tmgi_server_actions, 0, sizeof(tmgi_server_actions));
    tmgi_server_actions.send_response = tmgi_send_response;
    memset(&tmgi_server, 0, sizeof(tmgi_server));
    tmgi_server.actions = &tmgi_server_actions;
    memset(&tmgi_stream, 0, sizeof(tmgi_stream));
    tmgi_stream.common.server = &tmgi_server;
    tmgi_answer_status = 0;
    memset(&message, 0, sizeof(message));
    message.CreateReqData = req;

    smf_nmbsmf_handle_mbs_session_create((ogs_sbi_stream_t *)&tmgi_stream, &message);
    OpenAPI_create_req_data_free(req);
    /* the Create waits for the MB-UPF */
    CHECK(tmgi_answer_status == 0);
    CHECK(ogs_list_count(&smf_self()->smf_mbs_sess_list) == sessions + 1);
    mbs_sess = ogs_list_last(&smf_self()->smf_mbs_sess_list);
    CHECK(mbs_sess && mbs_sess->service_type && !strcmp(mbs_sess->service_type, "MULTICAST"));
    if (mbs_sess && ogs_list_count(&smf_self()->smf_mbs_sess_list) == sessions + 1) {
        CHECK(mbs_sess->activity_status == OpenAPI_mbs_session_activity_status_ACTIVE);
        /* the answer of the MB-UPF sends no DROP */
        CHECK(!smf_mbs_sess_forwarding_stopped(mbs_sess));

        /* the representation of the 201 Created */
        representation = smf_mbs_sess_build_representation(mbs_sess, NULL, NULL);
        CHECK(representation && representation->activity_status == OpenAPI_mbs_session_activity_status_ACTIVE);
        if (representation)
            OpenAPI_ext_mbs_session_free(representation);

        /* the LL SSM and the C-TEID that the MB-UPF gives */
        mbs_sess->ll_ssm.dest_ip_addr.ipv4 = 1;
        mbs_sess->ll_ssm.dest_ip_addr.len = OGS_IPV4_LEN;
        mbs_sess->ll_ssm.dest_ip_addr.addr = htonl(0xe8010203);
        mbs_sess->ll_ssm.src_ip_addr.ipv4 = 1;
        mbs_sess->ll_ssm.src_ip_addr.len = OGS_IPV4_LEN;
        mbs_sess->ll_ssm.src_ip_addr.addr = htonl(0x0a000001);
        mbs_sess->c_teid = 0x01020304;
        pkbuf = ngap_build_distribution_setup_response_transfer(mbs_sess);
        CHECK(pkbuf != NULL);
        if (pkbuf) {
            memset(&transfer, 0, sizeof(transfer));
            CHECK(ogs_asn_decode(&asn_DEF_NGAP_MBS_DistributionSetupResponseTransfer, &transfer, sizeof(transfer),
                        pkbuf) == OGS_OK);
            CHECK(transfer.mBSSessionStatus == NGAP_MBSSessionStatus_activated);
            ogs_asn_free(&asn_DEF_NGAP_MBS_DistributionSetupResponseTransfer, &transfer);
            ogs_pkbuf_free(pkbuf);
        }

        ogs_pfcp_xact_delete_all(mbs_sess->pfcp_node);
        mbs_sess->pfcp_node = NULL;
        smf_mbs_sess_release(mbs_sess);
    }
    ogs_pfcp_xact_final();
}

/* The Apply Action of the first Update FAR of the N4mb Session Modification Request of xact; 0 without one */
static uint16_t apply_action_sent(ogs_pfcp_xact_t *xact)
{
    ogs_pkbuf_t *pkbuf = ogs_pkbuf_copy(xact->seq[0].pkbuf);
    ogs_pfcp_message_t *msg = pkbuf ? ogs_pfcp_parse_msg(pkbuf) : NULL;
    uint16_t apply_action = 0;

    if (msg && msg->pfcp_session_modification_request.update_far[0].apply_action.presence)
        apply_action = msg->pfcp_session_modification_request.update_far[0].apply_action.u16;
    if (msg)
        ogs_pfcp_message_free(msg);
    if (pkbuf)
        ogs_pkbuf_free(pkbuf);
    return apply_action;
}

/* The MB-UPF answers the N4mb Session Modification Request of xact with cause, as the PFCP path hands it on */
static void answer_modification(smf_mbs_sess_t *mbs_sess, ogs_pfcp_xact_t *xact, uint8_t cause)
{
    ogs_pfcp_session_modification_response_t rsp;
    ogs_pfcp_xact_t *answered = NULL;
    ogs_pfcp_header_t h;

    memset(&h, 0, sizeof(h));
    h.type = OGS_PFCP_SESSION_MODIFICATION_RESPONSE_TYPE;
    h.sqn = OGS_PFCP_XID_TO_SQN(xact->xid);
    CHECK(ogs_pfcp_xact_receive(mbs_sess->pfcp_node, &h, &answered) == OGS_OK && answered == xact);
    if (answered != xact)
        return;
    memset(&rsp, 0, sizeof(rsp));
    rsp.cause.presence = 1;
    rsp.cause.u8 = cause;
    smf_n4mb_handle_session_modification_response(mbs_sess, answered, &rsp);
}

/* TS 29.244 V19.6.0 clause 6.3.3.3: an MB-UPF that refuses a PFCP Session Modification continues "as if the PFCP Session
 * Modification Request had not been received". The Apply Action of an activation or deactivation that the MB-UPF refuses
 * is sent once more, as the session has it then; a second refusal, "Session context not found" and a refused change of
 * the QoS flows are only logged. */
static void test_refused_apply_action_is_sent_once_more(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(serv_info_2_text, area_1_text);
    const char *new_info = "{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9}}}}";
    ogs_pfcp_node_t *node = mbs_sess ? mbs_sess->pfcp_node : NULL;
    ogs_pfcp_xact_t *xact;
    OpenAPI_list_t *items;
    uint32_t xid;

    CHECK(mbs_sess != NULL && node != NULL);
    if (!mbs_sess || !node)
        return;
    ogs_free(mbs_sess->service_type);
    mbs_sess->service_type = ogs_strdup("MULTICAST");
    mbs_sess->activity_status = OpenAPI_mbs_session_activity_status_ACTIVE;
    mbs_sess->upf_n4mb_seid = 0x1234;
    /* the requests are made; without a PFCP socket they go nowhere */
    ogs_pfcp_xact_init();
    memset(&n2_transfer_sent, 0, sizeof(n2_transfer_sent));

    /* the deactivation: the DROP is refused and sent once more */
    items = OpenAPI_list_create();
    OpenAPI_list_add(items, patch_item(OpenAPI_patch_operation_replace, "/activityStatus", NULL, "\"INACTIVE\""));
    CHECK(patch_answer_status(mbs_sess, items) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(ogs_list_count(&node->local_list) == 1);
    xact = ogs_list_last(&node->local_list);
    CHECK(xact && apply_action_sent(xact) == OGS_PFCP_APPLY_ACTION_DROP);
    if (!xact)
        goto out;
    xid = xact->xid;
    answer_modification(mbs_sess, xact, OGS_PFCP_CAUSE_REQUEST_REJECTED);
    CHECK(ogs_list_count(&node->local_list) == 1);
    xact = ogs_list_last(&node->local_list);
    CHECK(xact && xact->xid != xid && apply_action_sent(xact) == OGS_PFCP_APPLY_ACTION_DROP);
    if (!xact)
        goto out;

    /* refused again: no third one, and the session stays inactive */
    answer_modification(mbs_sess, xact, OGS_PFCP_CAUSE_REQUEST_REJECTED);
    CHECK(ogs_list_count(&node->local_list) == 0);
    CHECK(mbs_sess->activity_status == OpenAPI_mbs_session_activity_status_INACTIVE);

    /* the activation, accepted: nothing more */
    items = OpenAPI_list_create();
    OpenAPI_list_add(items, patch_item(OpenAPI_patch_operation_replace, "/activityStatus", NULL, "\"ACTIVE\""));
    CHECK(patch_answer_status(mbs_sess, items) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    xact = ogs_list_last(&node->local_list);
    CHECK(ogs_list_count(&node->local_list) == 1 && xact && apply_action_sent(xact) == OGS_PFCP_APPLY_ACTION_FSSM);
    if (xact)
        answer_modification(mbs_sess, xact, OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    CHECK(ogs_list_count(&node->local_list) == 0);

    /* "Session context not found": the MB-UPF has no session to take it */
    items = OpenAPI_list_create();
    OpenAPI_list_add(items, patch_item(OpenAPI_patch_operation_replace, "/activityStatus", NULL, "\"INACTIVE\""));
    CHECK(patch_answer_status(mbs_sess, items) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    xact = ogs_list_last(&node->local_list);
    CHECK(ogs_list_count(&node->local_list) == 1 && xact);
    if (xact)
        answer_modification(mbs_sess, xact, OGS_PFCP_CAUSE_SESSION_CONTEXT_NOT_FOUND);
    CHECK(ogs_list_count(&node->local_list) == 0);

    /* a refused change of the QoS flows (one flow less): not sent again */
    items = OpenAPI_list_create();
    OpenAPI_list_add(items, patch_item(OpenAPI_patch_operation_replace, "/mbsServInfo", NULL, new_info));
    CHECK(smf_nmbsmf_mbs_session_patch_apply(mbs_sess, (ogs_sbi_stream_t *)&tmgi_stream, NULL, items, true));
    free_patch_items(items);
    xact = ogs_list_last(&node->local_list);
    CHECK(ogs_list_count(&node->local_list) == 1 && xact && apply_action_sent(xact) == 0);
    if (xact)
        answer_modification(mbs_sess, xact, OGS_PFCP_CAUSE_REQUEST_REJECTED);
    CHECK(ogs_list_count(&node->local_list) == 0);

out:
    ogs_pfcp_xact_delete_all(node);
    ogs_pfcp_xact_final();
    mbs_sess->upf_n4mb_seid = 0;
    mbs_sess->pfcp_node = NULL;
    smf_mbs_sess_release(mbs_sess);
}

/* The identifiers of the PDRs that the N4mb Session Modification Request of xact removes; returns how many */
static int removed_pdrs_sent(ogs_pfcp_xact_t *xact, uint16_t *ids, int max)
{
    ogs_pkbuf_t *pkbuf = ogs_pkbuf_copy(xact->seq[0].pkbuf);
    ogs_pfcp_message_t *msg = pkbuf ? ogs_pfcp_parse_msg(pkbuf) : NULL;
    int n = 0;

    while (msg && n < max && n < OGS_ARRAY_SIZE(msg->pfcp_session_modification_request.remove_pdr) &&
            msg->pfcp_session_modification_request.remove_pdr[n].presence) {
        ids[n] = msg->pfcp_session_modification_request.remove_pdr[n].pdr_id.u16;
        n++;
    }
    if (msg)
        ogs_pfcp_message_free(msg);
    if (pkbuf)
        ogs_pkbuf_free(pkbuf);
    return n;
}

/*
 * TS 29.537 V19.4.0 clause 5.2.4.1: “the removal of MBS PCC rule(s) shall not fail. The NF service consumer (MB-SMF) shall retain the MBS PCC rule(s) removal request and perform the related necessary actions/procedures in the network when it is possible.”
 * The removal of the QoS flows of an MBS PCC rule that the MB-UPF refuses (a change of the flows that removes one) is retained: it is sent
 * again, with the identifiers of the rules that it removes, after smf.mbsRemovalRetry.delay, and given up after smf.mbsRemovalRetry.retries
 * refusals. The MB-UPF that has no session is not asked again (the restoration gives it the state of the MB-SMF).
 */
static void test_df607e5111ab_a_removal_that_the_mb_upf_refused_is_retained_and_sent_again(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(serv_info_2_text, area_1_text);
    const char *new_info = "{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9}}}}";
    ogs_pfcp_node_t *node = mbs_sess ? mbs_sess->pfcp_node : NULL;
    ogs_pfcp_xact_t *xact;
    OpenAPI_list_t *items;
    uint16_t first[8], again[8];
    int n_first, n_again, i;

    CHECK(mbs_sess != NULL && node != NULL);
    if (!mbs_sess || !node)
        return;
    ogs_free(mbs_sess->service_type);
    mbs_sess->service_type = ogs_strdup("MULTICAST");
    mbs_sess->activity_status = OpenAPI_mbs_session_activity_status_ACTIVE;
    mbs_sess->upf_n4mb_seid = 0x1234;
    ogs_pfcp_xact_init();
    memset(&n2_transfer_sent, 0, sizeof(n2_transfer_sent));
    CHECK(smf_mbs_retained_configure(1, 2));

    /* one flow less: the Modification removes the flow of the second media component; the MB-UPF refuses it */
    items = OpenAPI_list_create();
    OpenAPI_list_add(items, patch_item(OpenAPI_patch_operation_replace, "/mbsServInfo", NULL, new_info));
    CHECK(smf_nmbsmf_mbs_session_patch_apply(mbs_sess, (ogs_sbi_stream_t *)&tmgi_stream, NULL, items, true));
    free_patch_items(items);
    xact = ogs_list_last(&node->local_list);
    CHECK(ogs_list_count(&node->local_list) == 1 && xact);
    if (!xact)
        goto out;
    n_first = removed_pdrs_sent(xact, first, 8);
    CHECK(n_first >= 1);
    CHECK(smf_mbs_retained_count(mbs_sess) == 0);
    answer_modification(mbs_sess, xact, OGS_PFCP_CAUSE_REQUEST_REJECTED);
    CHECK(ogs_list_count(&node->local_list) == 0);
    CHECK(smf_mbs_retained_count(mbs_sess) == 1);
    CHECK(smf_mbs_retained_retry_scheduled());

    /* the wait is over: the removal goes again, the same rules */
    smf_mbs_retained_retry_expired();
    CHECK(smf_mbs_retained_count(mbs_sess) == 0);
    xact = ogs_list_last(&node->local_list);
    CHECK(ogs_list_count(&node->local_list) == 1 && xact);
    if (!xact)
        goto out;
    n_again = removed_pdrs_sent(xact, again, 8);
    CHECK(n_again == n_first);
    for (i = 0; i < n_again && i < n_first; i++)
        CHECK(again[i] == first[i]);

    /* refused again: retained again (the second refusal; two attempts to send it again are allowed) */
    answer_modification(mbs_sess, xact, OGS_PFCP_CAUSE_REQUEST_REJECTED);
    CHECK(smf_mbs_retained_count(mbs_sess) == 1);
    smf_mbs_retained_retry_expired();
    xact = ogs_list_last(&node->local_list);
    CHECK(ogs_list_count(&node->local_list) == 1 && xact);
    if (!xact)
        goto out;

    /* the third refusal gives it up: nothing is sent again */
    answer_modification(mbs_sess, xact, OGS_PFCP_CAUSE_REQUEST_REJECTED);
    CHECK(smf_mbs_retained_count(mbs_sess) == 0);
    smf_mbs_retained_retry_expired();
    CHECK(ogs_list_count(&node->local_list) == 0);

    /* accepted at the first try: nothing is retained */
    CHECK(smf_mbs_retained_configure(1, 2));
    items = OpenAPI_list_create();
    OpenAPI_list_add(items, patch_item(OpenAPI_patch_operation_replace, "/mbsServInfo", NULL, serv_info_2_text));
    CHECK(smf_nmbsmf_mbs_session_patch_apply(mbs_sess, (ogs_sbi_stream_t *)&tmgi_stream, NULL, items, true));
    free_patch_items(items);
    xact = ogs_list_last(&node->local_list);
    if (xact)
        answer_modification(mbs_sess, xact, OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    items = OpenAPI_list_create();
    OpenAPI_list_add(items, patch_item(OpenAPI_patch_operation_replace, "/mbsServInfo", NULL, new_info));
    CHECK(smf_nmbsmf_mbs_session_patch_apply(mbs_sess, (ogs_sbi_stream_t *)&tmgi_stream, NULL, items, true));
    free_patch_items(items);
    xact = ogs_list_last(&node->local_list);
    CHECK(xact != NULL);
    if (xact)
        answer_modification(mbs_sess, xact, OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    CHECK(smf_mbs_retained_count(mbs_sess) == 0);

    /* "Session context not found": the MB-UPF has no session to take it, the restoration gives it the state of the MB-SMF */
    items = OpenAPI_list_create();
    OpenAPI_list_add(items, patch_item(OpenAPI_patch_operation_replace, "/mbsServInfo", NULL, serv_info_2_text));
    CHECK(smf_nmbsmf_mbs_session_patch_apply(mbs_sess, (ogs_sbi_stream_t *)&tmgi_stream, NULL, items, true));
    free_patch_items(items);
    xact = ogs_list_last(&node->local_list);
    if (xact)
        answer_modification(mbs_sess, xact, OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    items = OpenAPI_list_create();
    OpenAPI_list_add(items, patch_item(OpenAPI_patch_operation_replace, "/mbsServInfo", NULL, new_info));
    CHECK(smf_nmbsmf_mbs_session_patch_apply(mbs_sess, (ogs_sbi_stream_t *)&tmgi_stream, NULL, items, true));
    free_patch_items(items);
    xact = ogs_list_last(&node->local_list);
    CHECK(xact != NULL);
    if (xact)
        answer_modification(mbs_sess, xact, OGS_PFCP_CAUSE_SESSION_CONTEXT_NOT_FOUND);
    CHECK(smf_mbs_retained_count(mbs_sess) == 0);

    /* a request that the MB-UPF did not answer is retained as a refused one, and a restoration drops what was retained for the old PFCP session */
    items = OpenAPI_list_create();
    OpenAPI_list_add(items, patch_item(OpenAPI_patch_operation_replace, "/mbsServInfo", NULL, serv_info_2_text));
    CHECK(smf_nmbsmf_mbs_session_patch_apply(mbs_sess, (ogs_sbi_stream_t *)&tmgi_stream, NULL, items, true));
    free_patch_items(items);
    xact = ogs_list_last(&node->local_list);
    if (xact)
        answer_modification(mbs_sess, xact, OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    items = OpenAPI_list_create();
    OpenAPI_list_add(items, patch_item(OpenAPI_patch_operation_replace, "/mbsServInfo", NULL, new_info));
    CHECK(smf_nmbsmf_mbs_session_patch_apply(mbs_sess, (ogs_sbi_stream_t *)&tmgi_stream, NULL, items, true));
    free_patch_items(items);
    xact = ogs_list_last(&node->local_list);
    CHECK(xact != NULL);
    if (xact) {
        smf_mbs_retained_answered(mbs_sess, xact->xid, SMF_MBS_RETAINED_REFUSED);     /* what the timeout of the request does */
        CHECK(smf_mbs_retained_count(mbs_sess) == 1);
        smf_mbs_retained_clear(mbs_sess, mbs_sess->smf_n4mb_seid);                   /* what the restoration does */
        CHECK(smf_mbs_retained_count(mbs_sess) == 0);
    }

out:
    ogs_pfcp_xact_delete_all(node);
    ogs_pfcp_xact_final();
    mbs_sess->upf_n4mb_seid = 0;
    mbs_sess->pfcp_node = NULL;
    smf_mbs_sess_release(mbs_sess);
}

/* TS 23.247 V19.3.0 clause 7.2.6, step 3: "The MB-SMF invokes Namf_MBSCommunication_N2MessageTransfer service operation (MBS
 * Session ID, [Area Session ID], N2 SM message container (TMGI, [QoS profile(s) for multicast MBS session], [MBS Service Area],
 * [Area Session Id])) to the AMF(s)." */
static void test_b7c8d49440d6_multicast_area_update_goes_to_the_amfs(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(NULL, area_1_text);

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    ogs_free(mbs_sess->service_type);
    mbs_sess->service_type = ogs_strdup("MULTICAST");
    smf_mbs_sess_shared_node_set(mbs_sess, "amf-1", ran_a_text);
    join_stream_init();
    memset(&n2_transfer_sent, 0, sizeof(n2_transfer_sent));

    /* another area: the update goes to the AMFs, and the consumer is answered */
    CHECK(patch_area(mbs_sess, "2"));
    CHECK(join_answer.count == 1 && join_answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(n2_transfer_sent.count == 1 && n2_transfer_sent.ngap_ie_type == OpenAPI_mbs_ngap_ie_type_MBS_SES_UPD_REQ);
    CHECK(n2_transfer_sent.area && !n2_transfer_sent.flows);

    /* the same area: nothing to tell the NG-RAN */
    CHECK(patch_area(mbs_sess, "2"));
    CHECK(join_answer.count == 2 && n2_transfer_sent.count == 1);

    /* a broadcast session is updated by the Namf_MBSBroadcast ContextUpdate instead */
    ogs_free(mbs_sess->service_type);
    mbs_sess->service_type = ogs_strdup("BROADCAST");
    CHECK(patch_area(mbs_sess, "3"));
    CHECK(join_answer.count == 3 && n2_transfer_sent.count == 1);

    join_answer_reset();
    smf_mbs_sess_release(mbs_sess);
}

/* The last N1N2MessageTransfer of a PDU session: its state, PDU session, N1 SM container and N2 SM information */
static struct {
    int count;
    int state;
    uint8_t psi;
    ogs_pkbuf_t *n1, *n2;
} n1n2_sent;

static void n1n2_sent_reset(void)
{
    if (n1n2_sent.n1)
        ogs_pkbuf_free(n1n2_sent.n1);
    if (n1n2_sent.n2)
        ogs_pkbuf_free(n1n2_sent.n2);
    memset(&n1n2_sent, 0, sizeof(n1n2_sent));
}

void __wrap_smf_namf_comm_send_n1_n2_message_transfer(
        smf_sess_t *sess, ogs_sbi_stream_t *stream, smf_n1_n2_message_transfer_param_t *param);
void __wrap_smf_namf_comm_send_n1_n2_message_transfer(
        smf_sess_t *sess, ogs_sbi_stream_t *stream, smf_n1_n2_message_transfer_param_t *param)
{
    int count = n1n2_sent.count + 1;

    n1n2_sent_reset();
    n1n2_sent.count = count;
    n1n2_sent.state = param->state;
    n1n2_sent.psi = sess->psi;
    n1n2_sent.n1 = param->n1smbuf;
    n1n2_sent.n2 = param->n2smbuf;
}

/* Whether a PDU Session Resource Modify Request Transfer names an MBS session in its MBS Session Setup or Modify Request
 * List */
static bool modify_transfer_names_mbs_session(ogs_pkbuf_t *pkbuf)
{
    NGAP_PDUSessionResourceModifyRequestTransfer_t message;
    bool found = false;
    int i;

    if (!pkbuf || ogs_asn_decode(&asn_DEF_NGAP_PDUSessionResourceModifyRequestTransfer,
                &message, sizeof(message), pkbuf) != OGS_OK)
        return false;
    for (i = 0; i < OGS_ASN_LIST_COUNT(message.protocolIEs); i++) {
        NGAP_PDUSessionResourceModifyRequestTransferIEs_t *ie = OGS_ASN_LIST_GET(message.protocolIEs, i);

        if (ie->id == NGAP_ProtocolIE_ID_id_MBSSessionSetuporModifyRequestList &&
                ie->value.choice.MBSSessionSetuporModifyRequestList &&
                ie->value.choice.MBSSessionSetuporModifyRequestList->list.count == 1)
            found = true;
    }
    ogs_asn_free(&asn_DEF_NGAP_PDUSessionResourceModifyRequestTransfer, &message);
    return found;
}

/* TS 23.247 V19.3.0 clause 7.2.6, step 12: "For MBS Service Area update, the SMF triggers the PDU Session Modification
 * procedure as defined in TS 23.502 [6] with the following enhancement:" and "Towards the UE, the SMF provides the MBS
 * service area in N1 SM container to the UE."; TS 24.501 V19.8.0 clause 6.3.2.2: "If the SMF wants to update the MBS
 * service area of an multicast MBS session that the UE has joined, the SMF shall include the corresponding multicast MBS
 * session ID and the updated MBS service area in the Received MBS container IE in the PDU SESSION MODIFICATION COMMAND
 * message, and shall set the MBS decision to "MBS service area update" in the Received MBS information." Each joined UE
 * gets a network-requested COMMAND (no PTI) with the new area and N2 SM information that names the session; an update
 * that leaves the area as it was sends none. */
static void test_57c804c9f21f_multicast_area_update_goes_to_the_joined_ues(void)
{
    static const uint8_t area_octets[] = { 0x07, 0x40, 0x00, 0xf1, 0x10, 0x00, 0x00, 0x02 };
    smf_mbs_sess_t *mbs_sess = make_session(NULL, area_1_text);
    smf_ue_t *ue1 = smf_ue_add_by_supi((char *)"imsi-001011234567801");
    smf_ue_t *ue2 = smf_ue_add_by_supi((char *)"imsi-001011234567802");
    smf_sess_t *sess1 = ue1 ? smf_sess_add_by_psi(ue1, 5) : NULL;
    smf_sess_t *sess2 = ue2 ? smf_sess_add_by_psi(ue2, 6) : NULL;
    ogs_nas_5gs_message_t nas;
    ogs_pkbuf_t *copy;

    CHECK(mbs_sess && sess1 && sess2);
    if (!mbs_sess || !sess1 || !sess2) return;
    ogs_free(mbs_sess->service_type);
    mbs_sess->service_type = ogs_strdup("MULTICAST");
    smf_mbs_sess_shared_node_set(mbs_sess, "amf-1", ran_a_text);
    smf_mbs_sess_add_joined_ue(mbs_sess, sess1->id);
    smf_mbs_sess_add_joined_ue(mbs_sess, sess2->id);
    join_stream_init();
    n1n2_sent_reset();

    CHECK(patch_area(mbs_sess, "2"));
    CHECK(n1n2_sent.count == 2 && n1n2_sent.state == SMF_NETWORK_REQUESTED_PDU_SESSION_MODIFICATION);
    CHECK(n1n2_sent.psi == 6 && n1n2_sent.n1 && n1n2_sent.n2);
    if (n1n2_sent.n1) {
        const uint8_t *container;

        copy = ogs_pkbuf_copy(n1n2_sent.n1);
        memset(&nas, 0, sizeof(nas));
        CHECK(ogs_nas_5gsm_decode(&nas, copy) == OGS_OK);
        CHECK(nas.gsm.h.message_type == OGS_NAS_5GS_PDU_SESSION_MODIFICATION_COMMAND);
        CHECK(nas.gsm.h.pdu_session_identity == 6);
        CHECK(nas.gsm.h.procedure_transaction_identity == OGS_NAS_PROCEDURE_TRANSACTION_IDENTITY_UNASSIGNED);
        CHECK(nas.gsm.pdu_session_modification_command.presencemask &
                OGS_NAS_5GS_PDU_SESSION_MODIFICATION_COMMAND_RECEIVED_MBS_CONTAINER_PRESENT);
        container = nas.gsm.pdu_session_modification_command.received_mbs_container.buffer;
        CHECK(nas.gsm.pdu_session_modification_command.received_mbs_container.length == 9 + sizeof(area_octets));
        /* MSAI "MBS TAI list", MD "MBS service area update" */
        CHECK(container && container[0] == ((0x1 << 3) | 0x1));
        CHECK(container && nas.gsm.pdu_session_modification_command.received_mbs_container.length ==
                9 + sizeof(area_octets) && memcmp(container + 9, area_octets, sizeof(area_octets)) == 0);
        ogs_pkbuf_free(copy);
    }
    CHECK(modify_transfer_names_mbs_session(n1n2_sent.n2));

    /* the same area: the UEs are not told again */
    CHECK(patch_area(mbs_sess, "2"));
    CHECK(n1n2_sent.count == 2);

    n1n2_sent_reset();
    join_answer_reset();
    mbs_sess->pfcp_node = NULL;
    smf_mbs_sess_release(mbs_sess);
    smf_ue_remove(ue1);
    smf_ue_remove(ue2);
}

/* TS 23.247 V19.3.0 clause 7.2.5.2, step 4b: "For each UE in the UE list included in step 4a, if the QoS profile(s) for
 * associated PDU Session has not yet been provided, the SMF invokes Namf_Communication_N1N2MessageTransfer (N2 SM
 * information (PDU Session ID, MBS Session ID, [QoS profile(s) for associated QoS flow(s)], [mapping information between
 * the unicast QoS flow and multicast QoS flow])) to the AMF for the UE which is identified in step 4a." A UE joined by two
 * PDU sessions, named twice in the list (once per joined PDU session), gets one transfer per PDU session. */
static void test_activation_goes_once_to_each_joined_pdu_session(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(NULL, area_1_text);
    smf_ue_t *ue = smf_ue_add_by_supi((char *)"imsi-001011234567803");
    smf_sess_t *sess1 = ue ? smf_sess_add_by_psi(ue, 5) : NULL;
    smf_sess_t *sess2 = ue ? smf_sess_add_by_psi(ue, 6) : NULL;
    OpenAPI_list_t *supi_list = OpenAPI_list_create();

    CHECK(mbs_sess && sess1 && sess2 && supi_list);
    if (!mbs_sess || !sess1 || !sess2 || !supi_list) return;
    ogs_free(mbs_sess->service_type);
    mbs_sess->service_type = ogs_strdup("MULTICAST");
    smf_mbs_sess_add_joined_ue(mbs_sess, sess1->id);
    smf_mbs_sess_add_joined_ue(mbs_sess, sess2->id);
    OpenAPI_list_add(supi_list, (char *)"imsi-001011234567803");
    OpenAPI_list_add(supi_list, (char *)"imsi-001011234567803");
    n1n2_sent_reset();

    smf_mbs_send_activation_n2_transfer(mbs_sess, supi_list);
    CHECK(n1n2_sent.count == 2 && n1n2_sent.state == SMF_MBS_SESSION_ACTIVATION);
    CHECK(modify_transfer_names_mbs_session(n1n2_sent.n2));

    n1n2_sent_reset();
    OpenAPI_list_free(supi_list);
    mbs_sess->pfcp_node = NULL;
    smf_mbs_sess_release(mbs_sess);
    smf_ue_remove(ue);
}

/* TS 23.502 V19.10.0 clause 4.2.3.3: "The SMF needs to setup N3 tunnel to deliver downlink packet to the UE for a PDU
 * Session and the UE is in CM-CONNECTED state: Step 3a contains an N2 message and Step 4a (UP reactivation) is performed."
 * A PDU Session Resource Modify Request needs the PDU session resources at NG-RAN: for a joined PDU session whose user
 * plane is deactivated, the activation of the MBS session sends a PDU Session Resource Setup Request Transfer that names
 * it, as a network triggered Service Request; a PDU session whose user plane is active gets the Modify Request Transfer. */
static void test_activation_sets_up_a_deactivated_user_plane(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(NULL, area_1_text);
    smf_ue_t *ue = smf_ue_add_by_supi((char *)"imsi-001011234567805");
    smf_sess_t *sess = ue ? smf_sess_add_by_psi(ue, 5) : NULL;
    OpenAPI_list_t *supi_list = OpenAPI_list_create();
    char ids[2][7];

    CHECK(mbs_sess && sess && supi_list);
    if (!mbs_sess || !sess || !supi_list) return;
    ogs_free(mbs_sess->service_type);
    mbs_sess->service_type = ogs_strdup("MULTICAST");
    setup_transfer_ready(sess);
    smf_mbs_sess_add_joined_ue(mbs_sess, sess->id);
    OpenAPI_list_add(supi_list, (char *)"imsi-001011234567805");
    n1n2_sent_reset();

    sess->up_cnx_state = OpenAPI_up_cnx_state_DEACTIVATED;
    smf_mbs_send_activation_n2_transfer(mbs_sess, supi_list);
    CHECK(n1n2_sent.count == 1 && n1n2_sent.state == SMF_NETWORK_TRIGGERED_SERVICE_REQUEST && n1n2_sent.n1 == NULL);
    CHECK(setup_transfer_mbs_items(n1n2_sent.n2, ids, 2) == 1 &&
            ogs_strcasecmp(ids[0], mbs_sess->tmgi->mbs_service_id) == 0);

    sess->up_cnx_state = OpenAPI_up_cnx_state_ACTIVATED;
    smf_mbs_send_activation_n2_transfer(mbs_sess, supi_list);
    CHECK(n1n2_sent.count == 2 && n1n2_sent.state == SMF_MBS_SESSION_ACTIVATION);
    CHECK(modify_transfer_names_mbs_session(n1n2_sent.n2));

    n1n2_sent_reset();
    OpenAPI_list_free(supi_list);
    mbs_sess->pfcp_node = NULL;
    smf_mbs_sess_release(mbs_sess);
    smf_ue_remove(ue);
}

/* A registered AMF that offers Namf_MT at \p address */
static ogs_sbi_nf_instance_t *add_amf_mt_instance(const char *id, const char *address)
{
    ogs_sbi_nf_instance_t *nf = ogs_sbi_nf_instance_add();
    ogs_sbi_nf_service_t *service;
    ogs_sbi_client_t *client;
    ogs_sockaddr_t *addr = NULL;

    ogs_sbi_nf_instance_set_id(nf, (char *)id);
    ogs_sbi_nf_instance_set_type(nf, OpenAPI_nf_type_AMF);
    nf->nf_status = OpenAPI_nf_status_REGISTERED;
    service = ogs_sbi_nf_service_add(nf, (char *)"namf-mt", OpenAPI_service_name_namf_mt, OpenAPI_uri_scheme_http);
    ogs_sbi_nf_service_add_version(service, OGS_SBI_API_V1, "1.0.0", NULL);
    ogs_assert(OGS_OK == ogs_getaddrinfo(&addr, AF_UNSPEC, address, 7777, 0));
    client = ogs_sbi_client_find(OpenAPI_uri_scheme_http, NULL, 7777, addr, NULL);
    if (!client)
        client = ogs_sbi_client_add(OpenAPI_uri_scheme_http, NULL, 7777, addr, NULL);
    ogs_assert(client);
    OGS_SBI_SETUP_CLIENT(service, client);
    ogs_freeaddrinfo(addr);
    return nf;
}

/* The EnableGroupReachability requests of \p mbs_sess: how many, and whether one of them names \p supi */
static int reachability_requests(smf_mbs_sess_t *mbs_sess, const char *supi, bool *names)
{
    ogs_sbi_xact_t *xact = NULL;
    int count = 0;

    *names = false;
    ogs_list_for_each(&mbs_sess->sbi.xact_list, xact) {
        if (xact->service_name != OpenAPI_service_name_namf_mt || !xact->request)
            continue;
        count++;
        if (xact->request->http.content && strstr(xact->request->http.content, supi))
            *names = true;
    }
    return count;
}

/* TS 23.247 V19.3.0 clause 7.2.5.2 step 2: "If the SMF determines the user plane of the associated PDU session(s) of the
 * UE(s) with respect to the TMGI are activated already, steps 3-8a will be skipped for those UE(s), i.e. executed from step
 * 8b." At the activation of a multicast MBS session, a joined PDU session whose user plane is active gets the N2 SM
 * information at once and is left out of the EnableGroupReachability; one whose user plane is deactivated is in it. With
 * no deactivated user plane, no EnableGroupReachability is sent. */
static void test_activation_reaches_only_the_deactivated_user_planes(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(NULL, area_1_text);
    smf_ue_t *ue1 = smf_ue_add_by_supi((char *)"imsi-001011234567806");
    smf_ue_t *ue2 = smf_ue_add_by_supi((char *)"imsi-001011234567807");
    smf_sess_t *active = ue1 ? smf_sess_add_by_psi(ue1, 5) : NULL;
    smf_sess_t *idle = ue2 ? smf_sess_add_by_psi(ue2, 6) : NULL;
    ogs_sbi_nf_instance_t *amf = add_amf_mt_instance("amf-mt-of-the-activation-test", "127.0.0.5");
    OpenAPI_list_t *items;
    bool names_active, names_idle;

    CHECK(mbs_sess && active && idle);
    if (!mbs_sess || !active || !idle) return;
    ogs_free(mbs_sess->service_type);
    mbs_sess->service_type = ogs_strdup("MULTICAST");
    mbs_sess->activity_status = OpenAPI_mbs_session_activity_status_INACTIVE;
    smf_mbs_sess_add_joined_ue(mbs_sess, active->id);
    smf_mbs_sess_add_joined_ue(mbs_sess, idle->id);
    active->up_cnx_state = OpenAPI_up_cnx_state_ACTIVATED;
    idle->up_cnx_state = OpenAPI_up_cnx_state_DEACTIVATED;
    n1n2_sent_reset();

    items = OpenAPI_list_create();
    OpenAPI_list_add(items, patch_item(OpenAPI_patch_operation_replace, "/activityStatus", NULL, "\"ACTIVE\""));
    CHECK(patch_answer_status(mbs_sess, items) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(n1n2_sent.count == 1 && n1n2_sent.psi == 5 && n1n2_sent.state == SMF_MBS_SESSION_ACTIVATION);
    CHECK(reachability_requests(mbs_sess, "imsi-001011234567807", &names_idle) == 1 && names_idle);
    CHECK(reachability_requests(mbs_sess, "imsi-001011234567806", &names_active) == 1 && !names_active);
    ogs_sbi_xact_remove_all(&mbs_sess->sbi);

    /* every user plane active: no EnableGroupReachability */
    idle->up_cnx_state = OpenAPI_up_cnx_state_ACTIVATED;
    items = OpenAPI_list_create();
    OpenAPI_list_add(items, patch_item(OpenAPI_patch_operation_replace, "/activityStatus", NULL, "\"INACTIVE\""));
    CHECK(patch_answer_status(mbs_sess, items) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    items = OpenAPI_list_create();
    OpenAPI_list_add(items, patch_item(OpenAPI_patch_operation_replace, "/activityStatus", NULL, "\"ACTIVE\""));
    CHECK(patch_answer_status(mbs_sess, items) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(n1n2_sent.count == 3);
    CHECK(reachability_requests(mbs_sess, "imsi-001011234567807", &names_idle) == 0);

    n1n2_sent_reset();
    ogs_sbi_xact_remove_all(&mbs_sess->sbi);
    mbs_sess->pfcp_node = NULL;
    smf_mbs_sess_release(mbs_sess);
    smf_ue_remove(ue1);
    smf_ue_remove(ue2);
    ogs_sbi_nf_instance_remove(amf);
}

/* The EnableGroupReachability request of \p mbs_sess addressed to the AMF \p amf_nf_id: whether there is one and it names
 * \p supi and not \p other_supi */
static bool reachability_request_to(smf_mbs_sess_t *mbs_sess, const char *amf_nf_id, const char *supi,
        const char *other_supi)
{
    ogs_sbi_xact_t *xact = NULL;

    ogs_list_for_each(&mbs_sess->sbi.xact_list, xact) {
        if (xact->service_name != OpenAPI_service_name_namf_mt || !xact->request || !xact->request->http.content ||
                !xact->discovery_option || !xact->discovery_option->target_nf_instance_id ||
                strcmp(xact->discovery_option->target_nf_instance_id, amf_nf_id) != 0)
            continue;
        return strstr(xact->request->http.content, supi) && !strstr(xact->request->http.content, other_supi);
    }
    return false;
}

/* TS 23.247 V19.3.0 clause 7.2.5.2: "The SMF invokes Namf_MT_EnableGroupReachability Request (List of UEs, [PDU Session ID
 * of the associated PDU Sessions], TMGI, [UE reachability Notification Address], [most demanding ARP, 5QI of all MBS QoS
 * Flow within MBS session], [MBS service area]) to AMF(s)." and "If there are UEs involved in the multicast MBS Session and
 * in CM-CONNECTED state, the AMF indicates those UEs to the SMF, using Namf_MT_EnableGroupReachability Response (UE list)."
 * Two UEs served by two AMFs: each AMF gets one request, addressed to it, with its UE. */
static void test_reachability_goes_to_the_amf_of_each_ue(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(NULL, area_1_text);
    smf_ue_t *ue1 = smf_ue_add_by_supi((char *)"imsi-001011234567808");
    smf_ue_t *ue2 = smf_ue_add_by_supi((char *)"imsi-001011234567809");
    smf_sess_t *sess1 = ue1 ? smf_sess_add_by_psi(ue1, 5) : NULL;
    smf_sess_t *sess2 = ue2 ? smf_sess_add_by_psi(ue2, 5) : NULL;
    ogs_sbi_nf_instance_t *amf1 = add_amf_mt_instance("amf-mt-1-of-the-reachability-test", "127.0.0.5");
    ogs_sbi_nf_instance_t *amf2 = add_amf_mt_instance("amf-mt-2-of-the-reachability-test", "127.0.0.15");
    OpenAPI_list_t *items;

    CHECK(mbs_sess && sess1 && sess2);
    if (!mbs_sess || !sess1 || !sess2) return;
    ogs_free(mbs_sess->service_type);
    mbs_sess->service_type = ogs_strdup("MULTICAST");
    mbs_sess->activity_status = OpenAPI_mbs_session_activity_status_INACTIVE;
    sess1->amf_nf_id = ogs_strdup("amf-mt-1-of-the-reachability-test");
    sess2->amf_nf_id = ogs_strdup("amf-mt-2-of-the-reachability-test");
    sess1->up_cnx_state = OpenAPI_up_cnx_state_DEACTIVATED;
    sess2->up_cnx_state = OpenAPI_up_cnx_state_DEACTIVATED;
    smf_mbs_sess_add_joined_ue(mbs_sess, sess1->id);
    smf_mbs_sess_add_joined_ue(mbs_sess, sess2->id);
    n1n2_sent_reset();

    items = OpenAPI_list_create();
    OpenAPI_list_add(items, patch_item(OpenAPI_patch_operation_replace, "/activityStatus", NULL, "\"ACTIVE\""));
    CHECK(patch_answer_status(mbs_sess, items) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(ogs_list_count(&mbs_sess->sbi.xact_list) == 2);
    CHECK(reachability_request_to(mbs_sess, "amf-mt-1-of-the-reachability-test",
                "imsi-001011234567808", "imsi-001011234567809"));
    CHECK(reachability_request_to(mbs_sess, "amf-mt-2-of-the-reachability-test",
                "imsi-001011234567809", "imsi-001011234567808"));
    CHECK(n1n2_sent.count == 0);

    ogs_sbi_xact_remove_all(&mbs_sess->sbi);
    mbs_sess->pfcp_node = NULL;
    smf_mbs_sess_release(mbs_sess);
    smf_ue_remove(ue1);
    smf_ue_remove(ue2);
    ogs_sbi_nf_instance_remove(amf1);
    ogs_sbi_nf_instance_remove(amf2);
}

/* The EnableGroupReachability request of \p mbs_sess for the PDU session \p sess (user plane deactivated, joined) as JSON; NULL when there
 * is none. To be released with cJSON_Delete(). */
static cJSON *reachability_request_json(smf_mbs_sess_t *mbs_sess, smf_sess_t *sess)
{
    ogs_sbi_request_t *request;
    cJSON *json = NULL;

    sess->up_cnx_state = OpenAPI_up_cnx_state_DEACTIVATED;
    smf_mbs_sess_add_joined_ue(mbs_sess, sess->id);
    request = smf_namf_mt_build_enable_group_reachability_request(mbs_sess, NULL);
    if (request) {
        if (request->http.content)
            json = cJSON_Parse(request->http.content);
        ogs_sbi_request_free(request);
    }
    smf_mbs_sess_remove_joined_ue(mbs_sess, sess->id);
    return json;
}

/* A SMF UE of the reachability test of the MBS service area */
static smf_ue_t *reachability_area_test_ue(void)
{
    return smf_ue_add_by_supi((char *)"imsi-001011234567810");
}

/* Case 39471c6a373a (the paging area is inside the MBS service area, which the SMF gives the AMF), from these clauses:
 * TS 23.247 V19.3.0 clause 7.2.5.2: "The SMF invokes Namf_MT_EnableGroupReachability Request (List of UEs, [PDU Session ID of the
 * associated PDU Sessions], TMGI, [UE reachability Notification Address], [most demanding ARP, 5QI of all MBS QoS Flow within MBS
 * session], [MBS service area]) to AMF(s)."
 * TS 29.518 V19.8.0 clause 6.3.6.2.7: "List of MBS Service Area and related Area Session ID for location dependent content"
 * TS 29.518 V19.8.0 clause 6.3.6.2.7: "MBS Service Area for a local MBS session"
 * Two parts of a location dependent session give the list with both areas and their Area Session IDs and no mbsServiceArea; a local
 * session gives its mbsServiceArea and no list; a session with no area gives neither. */
static void test_9291d67a1b94_ab6cd3bfadf4_the_reachability_request_gives_the_mbs_service_area(void)
{
    ogs_tmgi_t *tmgi = smf_tmgi_allocate(smf_tmgi_gen_expiration_time(60));
    smf_mbs_sess_create_result_e result;
    smf_mbs_sess_t *part[2], *local;
    smf_ue_t *ue = reachability_area_test_ue();
    smf_sess_t *sess = ue ? smf_sess_add_by_psi(ue, 5) : NULL;
    cJSON *json, *list;

    CHECK(sess != NULL);
    CHECK(tmgi != NULL);
    if (!sess || !tmgi)
        return;
    part[0] = create_session(tmgi, true, true, "1", NULL, &result);
    part[1] = create_session(tmgi, false, true, "2", NULL, &result);
    CHECK(part[0] && part[1]);
    if (part[0] && part[1]) {
        json = reachability_request_json(part[0], sess);
        CHECK(json != NULL);
        list = json ? cJSON_GetObjectItem(json, "mbsServiceAreaInfoList") : NULL;
        CHECK(list != NULL && cJSON_GetArraySize(list) == 2);
        CHECK(json && cJSON_GetObjectItem(json, "mbsServiceArea") == NULL);
        if (cJSON_GetArraySize(list) == 2) {
            CHECK(cJSON_GetObjectItem(cJSON_GetArrayItem(list, 0), "areaSessionId")->valueint == 1);
            CHECK(cJSON_GetObjectItem(cJSON_GetArrayItem(list, 1), "areaSessionId")->valueint == 2);
            CHECK(cJSON_GetObjectItem(cJSON_GetArrayItem(list, 0), "mbsServiceArea") != NULL);
            CHECK(cJSON_GetObjectItem(cJSON_GetArrayItem(list, 1), "mbsServiceArea") != NULL);
        }
        cJSON_Delete(json);
    }
    if (part[0])
        smf_mbs_sess_release(part[0]);
    if (part[1])
        smf_mbs_sess_release(part[1]);

    local = make_session(NULL, area_1_text);
    CHECK(local != NULL);
    if (local) {
        json = reachability_request_json(local, sess);
        CHECK(json != NULL);
        CHECK(json && cJSON_GetObjectItem(json, "mbsServiceArea") != NULL);
        CHECK(json && cJSON_GetObjectItem(json, "mbsServiceAreaInfoList") == NULL);
        cJSON_Delete(json);
        smf_mbs_sess_release(local);
    }

    local = make_session(NULL, NULL);
    CHECK(local != NULL);
    if (local) {
        json = reachability_request_json(local, sess);
        CHECK(json != NULL);
        CHECK(json && cJSON_GetObjectItem(json, "mbsServiceArea") == NULL);
        CHECK(json && cJSON_GetObjectItem(json, "mbsServiceAreaInfoList") == NULL);
        cJSON_Delete(json);
        smf_mbs_sess_release(local);
    }
    smf_ue_remove(ue);
}

/* The MBS Area Session ID of the item of the MBS Session Setup or Modify Request List of a PDU Session Resource Modify Request
 * Transfer: -1 without an item, -2 when the item has none */
static long modify_transfer_area_session_id(ogs_pkbuf_t *pkbuf)
{
    NGAP_PDUSessionResourceModifyRequestTransfer_t message;
    long id = -1;
    int i;

    memset(&message, 0, sizeof(message));
    if (!pkbuf || ogs_asn_decode(&asn_DEF_NGAP_PDUSessionResourceModifyRequestTransfer,
                &message, sizeof(message), pkbuf) != OGS_OK)
        return -1;
    for (i = 0; i < OGS_ASN_LIST_COUNT(message.protocolIEs); i++) {
        NGAP_PDUSessionResourceModifyRequestTransferIEs_t *ie = OGS_ASN_LIST_GET(message.protocolIEs, i);
        NGAP_MBSSessionSetuporModifyRequestList_t *list;

        if (ie->id != NGAP_ProtocolIE_ID_id_MBSSessionSetuporModifyRequestList)
            continue;
        list = ie->value.choice.MBSSessionSetuporModifyRequestList;
        if (list && list->list.count == 1)
            id = list->list.array[0]->mBS_AreaSessionID ? *list->list.array[0]->mBS_AreaSessionID : -2;
    }
    ogs_asn_free(&asn_DEF_NGAP_PDUSessionResourceModifyRequestTransfer, &message);
    return id;
}

/* The same, of the item of the MBS Session Setup Request List of the PDU Session Resource Setup Request Transfer of \p sess */
static long setup_transfer_area_session_id(smf_sess_t *sess)
{
    NGAP_PDUSessionResourceSetupRequestTransfer_t message;
    ogs_pkbuf_t *pkbuf = ngap_build_pdu_session_resource_setup_request_transfer(sess);
    long id = -1;
    int i;

    memset(&message, 0, sizeof(message));
    if (!pkbuf || ogs_asn_decode(&asn_DEF_NGAP_PDUSessionResourceSetupRequestTransfer,
                &message, sizeof(message), pkbuf) != OGS_OK) {
        if (pkbuf)
            ogs_pkbuf_free(pkbuf);
        return -1;
    }
    for (i = 0; i < OGS_ASN_LIST_COUNT(message.protocolIEs); i++) {
        NGAP_PDUSessionResourceSetupRequestTransferIEs_t *ie = OGS_ASN_LIST_GET(message.protocolIEs, i);
        NGAP_MBSSessionSetupRequestList_t *list;

        if (ie->id != NGAP_ProtocolIE_ID_id_MBSSessionSetupRequestList)
            continue;
        list = ie->value.choice.MBSSessionSetupRequestList;
        if (list && list->list.count == 1)
            id = list->list.array[0]->mBS_AreaSessionID ? *list->list.array[0]->mBS_AreaSessionID : -2;
    }
    ogs_asn_free(&asn_DEF_NGAP_PDUSessionResourceSetupRequestTransfer, &message);
    ogs_pkbuf_free(pkbuf);
    return id;
}

/* TS 23.247 V19.3.0 clause 7.2.4.2.1: "The SMF check whether the UE is inside MBS service areas of the location dependent MBS
 * session by comparing the User Location Information of the UE provided by the AMF with the MBS service areas received from
 * the NRF." and "The SMF requests the AMF to transfer an N2 message to the RAN node using the Nsmf_PDUSession_UpdateSMContext
 * response, to provide the NG-RAN with Multicast MBS session information which additionally includes the Area Session ID."
 * and "If the UE is out of all MBS service area of the location dependent MBS session, the SMF reject the multicast session
 * join request." A TMGI with parts in TAC 1 and TAC 2: a UE in TAC 2 joins the part of TAC 2, and its N2 SM information
 * carries the Area Session ID of that part; the UE leaves that part; in TAC 3 its join is rejected with "User is outside of
 * local MBS service area" (TS 24.501 V19.8.0 clause 9.11.4.31). */
static void test_location_dependent_join_takes_the_part_of_the_ue(void)
{
    join_fixture_t f;
    smf_mbs_sess_create_result_e result;
    smf_mbs_sess_t *part[2];
    uint8_t octet4 = 0;
    int rv;

    join_fixture_init(&f, JOIN_DATA_A_ONLY, false);
    join_mbs_session_release(f.mbs_a);
    f.mbs_a = NULL;
    part[0] = smf_mbs_sess_create(&f.tmgi_a, false, NULL, "MULTICAST", area_of_tacs("1", NULL), NULL, true, &result);
    part[1] = smf_mbs_sess_create(&f.tmgi_a, false, NULL, "MULTICAST", area_of_tacs("2", NULL), NULL, true, &result);
    CHECK(part[0] && part[1]);
    if (!part[0] || !part[1]) {
        join_mbs_session_release(part[0]);
        join_fixture_final(&f);
        return;
    }
    ogs_plmn_id_build(&f.sess->nr_tai.plmn_id, 1, 1, 2);
    f.sess->nr_tai.tac.v = 2;

    /* in TAC 2: the part of TAC 2, with its Area Session ID */
    rv = join_request(f.sess, MBS_JOIN_OPERATION_JOIN, MBS_JOIN_TMGI_A, NULL);
    CHECK(rv == OGS_OK);
    CHECK(join_command_decision(0, &octet4) && (octet4 & 0x07) == JOIN_DECISION_ACCEPTED);
    CHECK(smf_mbs_sess_has_joined_ue(part[1], f.sess->id));
    CHECK(!smf_mbs_sess_has_joined_ue(part[0], f.sess->id));
    CHECK(modify_transfer_area_session_id(join_answer.n2) == part[1]->area_session_id);
    /* the Service Request and the activation name the same part */
    setup_transfer_ready(f.sess);
    CHECK(setup_transfer_area_session_id(f.sess) == part[1]->area_session_id);
    n1n2_sent_reset();
    smf_mbs_activate_joined_ues(part[1]);
    CHECK(n1n2_sent.count == 1 && modify_transfer_area_session_id(n1n2_sent.n2) == part[1]->area_session_id);
    n1n2_sent_reset();

    /* it leaves the part it joined, wherever it is now */
    f.sess->nr_tai.tac.v = 3;
    rv = join_request(f.sess, MBS_JOIN_OPERATION_LEAVE, MBS_JOIN_TMGI_A, NULL);
    CHECK(rv == OGS_OK);
    CHECK(ogs_list_empty(&part[1]->joined_sess_list));

    /* in TAC 3, outside of both parts: rejected, cause "User is outside of local MBS service area" */
    rv = join_request(f.sess, MBS_JOIN_OPERATION_JOIN, MBS_JOIN_TMGI_A, NULL);
    CHECK(rv == OGS_OK);
    CHECK(join_command_decision(0, &octet4) && octet4 == ((SMF_MBS_NAS_CAUSE_OUTSIDE_LOCAL_AREA << 5) | 0x3));
    CHECK(ogs_list_empty(&part[0]->joined_sess_list));
    CHECK(ogs_list_empty(&part[1]->joined_sess_list));

    join_mbs_session_release(part[1]);
    join_mbs_session_release(part[0]);
    join_fixture_final(&f);
}

/* The length of the Received MBS container of the PDU SESSION MODIFICATION COMMAND of the answer; 0 without one */
static int join_command_container_length(void)
{
    ogs_nas_5gs_message_t nas;
    ogs_pkbuf_t *copy;
    int length = 0;

    if (!join_answer.n1)
        return 0;
    copy = ogs_pkbuf_copy(join_answer.n1);
    memset(&nas, 0, sizeof(nas));
    if (ogs_nas_5gsm_decode(&nas, copy) == OGS_OK &&
            nas.gsm.h.message_type == OGS_NAS_5GS_PDU_SESSION_MODIFICATION_COMMAND &&
            (nas.gsm.pdu_session_modification_command.presencemask &
                OGS_NAS_5GS_PDU_SESSION_MODIFICATION_COMMAND_RECEIVED_MBS_CONTAINER_PRESENT))
        length = nas.gsm.pdu_session_modification_command.received_mbs_container.length;
    ogs_pkbuf_free(copy);
    return length;
}

/* TS 23.247 V19.3.0 clause 7.2.4.3.2: "If the SMF detects that the UE is outside the MBS service area, the SMF rejects the
 * multicast session join, so sends a Join Reject to the UE indicating that the MBS join is rejected."
 *
 * TS 23.247 V19.3.0 clause 7.2.4.3.2: "The Joint Reject includes the reject reason (outside of local service area) and the
 * MBS service area (i.e. Cell ID list or TAI list)."
 *
 * TS 23.247 V19.3.0 clause 6.2.2: "For multicast MBS service, UEs outside the MBS service area are not allowed to join the
 * MBS service".
 *
 * A local multicast MBS session with an MBS service area of TAC 1 (case bcef8dcd9ec0): a UE in TAC 1 joins and the Join
 * Accept carries the MBS service area; a UE in TAC 3 is refused with the rejection cause of a UE outside of the local MBS
 * service area (TS 24.501 V19.9.0 clause 9.11.4.31), the Join Reject carries the MBS service area, and the UE is not recorded
 * as joined. */
static void test_bcef8dcd9ec0_a_ue_outside_the_area_of_a_local_session_is_refused_the_join(void)
{
    join_fixture_t f;
    smf_mbs_sess_create_result_e result;
    uint8_t octet4 = 0;
    int accepted_length, rejected_length;

    join_fixture_init(&f, JOIN_DATA_A_ONLY, false);
    join_mbs_session_release(f.mbs_a);
    f.mbs_a = smf_mbs_sess_create(&f.tmgi_a, false, NULL, "MULTICAST", area_of_tacs("1", NULL), NULL, false, &result);
    CHECK(f.mbs_a != NULL && result == SMF_MBS_SESS_CREATE_OK);
    if (!f.mbs_a) {
        join_fixture_final(&f);
        return;
    }
    CHECK(smf_mbs_sess_is_local(f.mbs_a));
    ogs_plmn_id_build(&f.sess->nr_tai.plmn_id, 1, 1, 2);

    /* in TAC 1: accepted, with the area */
    f.sess->nr_tai.tac.v = 1;
    CHECK(join_request(f.sess, MBS_JOIN_OPERATION_JOIN, MBS_JOIN_TMGI_A, NULL) == OGS_OK);
    CHECK(join_command_decision(0, &octet4) && (octet4 & 0x07) == JOIN_DECISION_ACCEPTED);
    CHECK(smf_mbs_sess_has_joined_ue(f.mbs_a, f.sess->id));
    accepted_length = join_command_container_length();
    CHECK(accepted_length > 9);
    CHECK(join_request(f.sess, MBS_JOIN_OPERATION_LEAVE, MBS_JOIN_TMGI_A, NULL) == OGS_OK);
    CHECK(!smf_mbs_sess_has_joined_ue(f.mbs_a, f.sess->id));

    /* in TAC 3: refused, with the area, and not joined */
    f.sess->nr_tai.tac.v = 3;
    CHECK(join_request(f.sess, MBS_JOIN_OPERATION_JOIN, MBS_JOIN_TMGI_A, NULL) == OGS_OK);
    CHECK(join_command_decision(0, &octet4) &&
            octet4 == ((SMF_MBS_NAS_CAUSE_OUTSIDE_LOCAL_AREA << 5) | (0x1 << 3) | 0x3));
    rejected_length = join_command_container_length();
    CHECK(rejected_length == accepted_length);
    CHECK(!smf_mbs_sess_has_joined_ue(f.mbs_a, f.sess->id));
    CHECK(ogs_list_empty(&f.mbs_a->joined_sess_list));

    /* a session without an MBS service area is not local: the join is not refused for the place of the UE */
    join_fixture_final(&f);
    join_fixture_init(&f, JOIN_DATA_A_ONLY, false);
    CHECK(!smf_mbs_sess_is_local(f.mbs_a));
    f.sess->nr_tai.tac.v = 3;
    CHECK(join_request(f.sess, MBS_JOIN_OPERATION_JOIN, MBS_JOIN_TMGI_A, NULL) == OGS_OK);
    CHECK(join_command_decision(0, &octet4) && (octet4 & 0x07) == JOIN_DECISION_ACCEPTED);
    join_fixture_final(&f);
}

/* An AMF whose Namf_EventExposure is at 127.0.0.20: the subscription requests of the SMF go to its client, where they stay */
static ogs_sbi_nf_instance_t *add_events_amf_instance(void)
{
    ogs_sbi_nf_instance_t *nf = ogs_sbi_nf_instance_add();
    ogs_sbi_nf_service_t *service;
    ogs_sbi_client_t *client;
    ogs_sockaddr_t *addr = NULL;

    ogs_sbi_nf_instance_set_id(nf, (char *)"amf-of-the-area-of-interest-test");
    ogs_sbi_nf_instance_set_type(nf, OpenAPI_nf_type_AMF);
    nf->nf_status = OpenAPI_nf_status_REGISTERED;
    service = ogs_sbi_nf_service_add(nf, (char *)"namf-evts", OpenAPI_service_name_namf_evts, OpenAPI_uri_scheme_http);
    ogs_sbi_nf_service_add_version(service, OGS_SBI_API_V1, "1.0.0", NULL);
    ogs_assert(OGS_OK == ogs_getaddrinfo(&addr, AF_UNSPEC, "127.0.0.20", 7777, 0));
    client = ogs_sbi_client_find(OpenAPI_uri_scheme_http, NULL, 7777, addr, NULL);
    if (!client)
        client = ogs_sbi_client_add(OpenAPI_uri_scheme_http, NULL, 7777, addr, NULL);
    ogs_assert(client);
    OGS_SBI_SETUP_CLIENT(service, client);
    ogs_freeaddrinfo(addr);
    return nf;
}

/* What the SMF asked the AMF to end: the subscriptions it removed */
static struct {
    int count;
    char uri[8][256];
} aoi_unsubscribed;

bool __wrap_smf_sbi_send_amf_event_unsubscribe(ogs_sbi_client_t *client, const char *resource_uri);
bool __wrap_smf_sbi_send_amf_event_unsubscribe(ogs_sbi_client_t *client, const char *resource_uri)
{
    (void)client;
    if (aoi_unsubscribed.count < 8)
        snprintf(aoi_unsubscribed.uri[aoi_unsubscribed.count], sizeof(aoi_unsubscribed.uri[0]), "%s", resource_uri);
    aoi_unsubscribed.count++;
    return true;
}

/* The Create of an Area Of Interest subscription that the SMF has out for the PDU session */
static ogs_sbi_xact_t *aoi_subscribe_xact(smf_sess_t *sess)
{
    ogs_sbi_xact_t *xact = NULL;

    ogs_list_for_each(&sess->sbi.xact_list, xact)
        if (xact->service_name == OpenAPI_service_name_namf_evts && xact->request)
            return xact;
    return NULL;
}

static int aoi_subscribe_xacts(smf_sess_t *sess)
{
    ogs_sbi_xact_t *xact = NULL;
    int n = 0;

    ogs_list_for_each(&sess->sbi.xact_list, xact)
        if (xact->service_name == OpenAPI_service_name_namf_evts)
            n++;
    return n;
}

/* The reports of an AMF for the areas \p pra_id[i] of the Area Of Interest, with the presence \p state[i] */
static OpenAPI_list_t *aoi_reports(int count, const char *const *pra_id, const OpenAPI_presence_state_e *state)
{
    OpenAPI_list_t *list = OpenAPI_list_create();
    OpenAPI_amf_event_report_t *report = ogs_calloc(1, sizeof(*report));
    int i;

    report->type = OpenAPI_amf_event_type_PRESENCE_IN_AOI_REPORT;
    report->state = ogs_calloc(1, sizeof(*report->state));
    report->state->active = true;
    report->time_stamp = ogs_strdup("2026-12-24T12:00:00Z");
    report->area_list = OpenAPI_list_create();
    for (i = 0; i < count; i++) {
        OpenAPI_presence_info_t *info = ogs_calloc(1, sizeof(*info));
        OpenAPI_amf_event_area_t *area = ogs_calloc(1, sizeof(*area));

        info->pra_id = ogs_strdup(pra_id[i]);
        info->presence_state = state[i];
        area->presence_info = info;
        OpenAPI_list_add(report->area_list, area);
    }
    OpenAPI_list_add(list, report);
    return list;
}

static void aoi_reports_free(OpenAPI_list_t *list)
{
    OpenAPI_lnode_t *node = NULL;

    OpenAPI_list_for_each(list, node)
        OpenAPI_amf_event_report_free(node->data);
    OpenAPI_list_free(list);
}

/* The AMF created the subscription at \p location, with the presence \p state[i] of the areas \p pra_id[i] in its answer */
static void aoi_amf_created(smf_sess_t *sess, ogs_sbi_xact_t *xact, const char *location, int count,
        const char *const *pra_id, const OpenAPI_presence_state_e *state)
{
    ogs_sbi_message_t message;
    OpenAPI_amf_created_event_subscription_t created;
    int xact_state = xact->state;

    memset(&message, 0, sizeof(message));
    memset(&created, 0, sizeof(created));
    created.report_list = aoi_reports(count, pra_id, state);
    message.res_status = OGS_SBI_HTTP_STATUS_CREATED;
    message.http.location = (char *)location;
    message.AmfCreatedEventSubscription = &created;
    ogs_sbi_xact_remove(xact);
    smf_mbs_aoi_handle_response(sess, xact_state, &message);
    aoi_reports_free(created.report_list);
}

/* The notification of the AMF to the SMF: the correlation \p correlation of the PDU session \p sess_id, with the presence */
static void aoi_amf_notifies(ogs_pool_id_t sess_id, const char *correlation, int count, const char *const *pra_id,
        const OpenAPI_presence_state_e *state)
{
    ogs_sbi_message_t message, parsed;
    ogs_sbi_request_t *request;
    OpenAPI_amf_event_notification_t notification;
    char id_str[16], path[96];

    snprintf(id_str, sizeof(id_str), "%d", (int)sess_id);
    memset(&message, 0, sizeof(message));
    memset(&notification, 0, sizeof(notification));
    notification.notify_correlation_id = (char *)correlation;
    notification.report_list = aoi_reports(count, pra_id, state);
    snprintf(path, sizeof(path), "/namf-evts/v1/mbs-aoi-notify/%s", id_str);
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.h.uri = (char *)"http://127.0.0.4:7777/namf-evts/v1/mbs-aoi-notify";
    message.AmfEventNotification = &notification;

    /* the request of the AMF as the SMF receives it: on its path, and parsed by the SBI library */
    request = ogs_sbi_build_request(&message);
    CHECK(request != NULL);
    aoi_reports_free(notification.report_list);
    if (!request)
        return;
    ogs_free(request->h.uri);
    request->h.uri = ogs_strdup(path);
    memset(&parsed, 0, sizeof(parsed));
    CHECK(ogs_sbi_parse_request(&parsed, request) == OGS_OK);
    CHECK(parsed.AmfEventNotification != NULL);
    join_answer_reset();
    smf_mbs_aoi_handle_notify(&join_stream, &parsed);
    ogs_sbi_message_free(&parsed);
    ogs_sbi_request_free(request);
}

/* TS 23.247 V19.3.0 clause 7.2.4.2.1: "The SMF supplies all MBS service areas of the location dependent MBS session as Area Of
 * Interest."
 *
 * TS 29.518 V19.8.0 clause 5.3.1.2: "Continuous Report should be requested when subscribing to the Presence-In-AOI-Report event,
 * unless the NF service consumer only needs to receive the current presence state."
 *
 * Cases 6179cbcf8a36, df7fdd4acc3f and 9667a8e870c4 (the subscription). A TMGI with parts in TAC 1 and TAC 2 (Area Session IDs
 * as allocated): the UE in TAC 2 joins, and the SMF asks the AMF for a continuous Presence-In-AOI-Report of the UE with both areas,
 * each named by its Area Session ID, reported at once; the answer of the AMF names the subscription, the notifications of the AMF
 * keep the presence of each area, a notification of a subscription the SMF does not know is answered 404, and the leave removes
 * the subscription at the AMF. */
static void test_6179cbcf8a36_the_join_of_a_location_dependent_session_subscribes_all_its_areas(void)
{
    join_fixture_t f;
    smf_mbs_sess_create_result_e result;
    smf_mbs_sess_t *part[2];
    smf_mbs_aoi_t *aoi;
    ogs_sbi_xact_t *xact;
    ogs_sbi_nf_instance_t *amf;
    cJSON *json, *event, *areas, *item, *info, *options;
    char id1[16], id2[16];
    const char *pra[2];
    OpenAPI_presence_state_e presence[2];

    join_fixture_init(&f, JOIN_DATA_A_ONLY, false);
    join_mbs_session_release(f.mbs_a);
    f.mbs_a = NULL;
    part[0] = smf_mbs_sess_create(&f.tmgi_a, false, NULL, "MULTICAST", area_of_tacs("1", NULL), NULL, true, &result);
    part[1] = smf_mbs_sess_create(&f.tmgi_a, false, NULL, "MULTICAST", area_of_tacs("2", NULL), NULL, true, &result);
    CHECK(part[0] && part[1]);
    if (!part[0] || !part[1]) {
        join_mbs_session_release(part[0]);
        join_fixture_final(&f);
        return;
    }
    ogs_sbi_nf_instance_set_id(ogs_sbi_self()->nf_instance, (char *)"2e1cf1f2-4d5e-41ee-b6a3-5e3c8e1b6d11");
    amf = add_events_amf_instance();
    memset(&aoi_unsubscribed, 0, sizeof(aoi_unsubscribed));
    ogs_plmn_id_build(&f.sess->nr_tai.plmn_id, 1, 1, 2);
    f.sess->nr_tai.tac.v = 2;
    snprintf(id1, sizeof(id1), "%u", (unsigned)part[0]->area_session_id);
    snprintf(id2, sizeof(id2), "%u", (unsigned)part[1]->area_session_id);
    pra[0] = id1;
    pra[1] = id2;

    CHECK(join_request(f.sess, MBS_JOIN_OPERATION_JOIN, MBS_JOIN_TMGI_A, NULL) == OGS_OK);
    CHECK(smf_mbs_sess_has_joined_ue(part[1], f.sess->id));
    CHECK(aoi_subscribe_xacts(f.sess) == 1);
    xact = aoi_subscribe_xact(f.sess);
    CHECK(xact != NULL);
    aoi = smf_mbs_aoi_find(f.sess, &f.tmgi_a);
    CHECK(aoi != NULL && aoi->num_area == 2 && aoi->pending);
    if (!xact || !aoi) {
        ogs_sbi_nf_instance_remove(amf);
        join_mbs_session_release(part[1]);
        join_mbs_session_release(part[0]);
        join_fixture_final(&f);
        return;
    }

    CHECK_STR("POST", xact->request->h.method);
    CHECK_STR("namf-evts", xact->request->h.service.name);
    CHECK_STR("subscriptions", xact->request->h.resource.component[0]);
    json = xact->request->http.content ? cJSON_Parse(xact->request->http.content) : NULL;
    CHECK(json != NULL);
    if (json) {
        info = cJSON_GetObjectItemCaseSensitive(json, "subscription");
        CHECK(cJSON_IsObject(info));
        item = cJSON_GetObjectItemCaseSensitive(info, "eventNotifyUri");
        CHECK(cJSON_IsString(item) && strstr(item->valuestring, "/namf-evts/v1/mbs-aoi-notify/") != NULL);
        item = cJSON_GetObjectItemCaseSensitive(info, "notifyCorrelationId");
        CHECK(cJSON_IsString(item) && atoi(item->valuestring) == (int)aoi->serial);
        item = cJSON_GetObjectItemCaseSensitive(info, "supi");
        CHECK(cJSON_IsString(item) && strcmp(item->valuestring, f.smf_ue->supi) == 0);
        item = cJSON_GetObjectItemCaseSensitive(info, "nfId");
        CHECK(cJSON_IsString(item) && strcmp(item->valuestring, "2e1cf1f2-4d5e-41ee-b6a3-5e3c8e1b6d11") == 0);
        options = cJSON_GetObjectItemCaseSensitive(info, "options");
        item = cJSON_GetObjectItemCaseSensitive(options, "trigger");
        CHECK(cJSON_IsString(item) && strcmp(item->valuestring, "CONTINUOUS") == 0);
        item = cJSON_GetObjectItemCaseSensitive(info, "eventList");
        CHECK(cJSON_IsArray(item) && cJSON_GetArraySize(item) == 1);
        event = cJSON_GetArrayItem(item, 0);
        item = cJSON_GetObjectItemCaseSensitive(event, "type");
        CHECK(cJSON_IsString(item) && strcmp(item->valuestring, "PRESENCE_IN_AOI_REPORT") == 0);
        item = cJSON_GetObjectItemCaseSensitive(event, "immediateFlag");
        CHECK(cJSON_IsTrue(item));
        areas = cJSON_GetObjectItemCaseSensitive(event, "areaList");
        CHECK(cJSON_IsArray(areas) && cJSON_GetArraySize(areas) == 2);
        item = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(areas, 0), "presenceInfo"), "praId");
        CHECK(cJSON_IsString(item) && (strcmp(item->valuestring, id1) == 0 || strcmp(item->valuestring, id2) == 0));
        item = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(areas, 0), "presenceInfo"),
                "trackingAreaList");
        CHECK(cJSON_IsArray(item) && cJSON_GetArraySize(item) == 1);
        cJSON_Delete(json);
    }

    /* the AMF created the subscription and reports the UE in the area of TAC 2 */
    presence[0] = OpenAPI_presence_state_OUT_OF_AREA;
    presence[1] = OpenAPI_presence_state_IN_AREA;
    aoi_amf_created(f.sess, xact, "http://127.0.0.20:7777/namf-evts/v1/subscriptions/aoi-1", 2, pra, presence);
    CHECK(aoi->resource_uri && strcmp(aoi->resource_uri, "http://127.0.0.20:7777/namf-evts/v1/subscriptions/aoi-1") == 0);
    CHECK(!aoi->pending);
    CHECK(aoi->area[0].presence + aoi->area[1].presence == SMF_MBS_AOI_PRESENCE_OUT_OF_AREA + SMF_MBS_AOI_PRESENCE_IN_AREA);

    /* a notification: the UE is now in the area of TAC 1 and out of that of TAC 2 */
    {
        char serial[16];
        int i;

        snprintf(serial, sizeof(serial), "%u", (unsigned)aoi->serial);
        presence[0] = OpenAPI_presence_state_IN_AREA;
        presence[1] = OpenAPI_presence_state_OUT_OF_AREA;
        aoi_amf_notifies(f.sess->id, serial, 2, pra, presence);
        CHECK(join_answer.count == 1 && join_answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
        for (i = 0; i < aoi->num_area; i++)
            CHECK(aoi->area[i].presence == (aoi->area[i].area_session_id == part[0]->area_session_id ?
                        SMF_MBS_AOI_PRESENCE_IN_AREA : SMF_MBS_AOI_PRESENCE_OUT_OF_AREA));

        /* a subscription that the SMF does not know ends at the AMF with this answer */
        aoi_amf_notifies(f.sess->id, "999", 2, pra, presence);
        CHECK(join_answer.count == 1 && join_answer.status == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    }

    /* the leave ends the subscription at the AMF */
    CHECK(aoi_unsubscribed.count == 0);
    CHECK(join_request(f.sess, MBS_JOIN_OPERATION_LEAVE, MBS_JOIN_TMGI_A, NULL) == OGS_OK);
    CHECK(aoi_unsubscribed.count == 1 && strcmp(aoi_unsubscribed.uri[0], "http://127.0.0.20:7777/namf-evts/v1/subscriptions/aoi-1") == 0);
    CHECK(smf_mbs_aoi_find(f.sess, &f.tmgi_a) == NULL);

    ogs_sbi_nf_instance_remove(amf);
    join_mbs_session_release(part[1]);
    join_mbs_session_release(part[0]);
    join_fixture_final(&f);
}

/* The PATCH of the subscription of the Area Of Interest that the SMF sent to the AMF, as the test sees it instead of the AMF */
static struct {
    int count;
    ogs_pool_id_t sess_id;
    char method[16];
    char uri[256];
    char content_type[64];
    cJSON *body;
} aoi_updated;

static void aoi_updated_reset(void)
{
    if (aoi_updated.body)
        cJSON_Delete(aoi_updated.body);
    memset(&aoi_updated, 0, sizeof(aoi_updated));
}

bool __wrap_smf_sbi_send_amf_event_update(smf_sess_t *sess, smf_mbs_aoi_t *aoi);
bool __wrap_smf_sbi_send_amf_event_update(smf_sess_t *sess, smf_mbs_aoi_t *aoi)
{
    ogs_sbi_request_t *request = smf_namf_evts_build_update(aoi->resource_uri, aoi);
    const char *content_type = NULL;

    if (!request)
        return false;
    content_type = request->http.headers ? ogs_hash_get(request->http.headers, OGS_SBI_CONTENT_TYPE, OGS_HASH_KEY_STRING) : NULL;
    aoi_updated.count++;
    aoi_updated.sess_id = sess->id;
    snprintf(aoi_updated.method, sizeof(aoi_updated.method), "%s", request->h.method ? request->h.method : "");
    snprintf(aoi_updated.uri, sizeof(aoi_updated.uri), "%s", request->h.uri ? request->h.uri : "");
    snprintf(aoi_updated.content_type, sizeof(aoi_updated.content_type), "%s", content_type ? content_type : "");
    if (aoi_updated.body)
        cJSON_Delete(aoi_updated.body);
    aoi_updated.body = request->http.content ? cJSON_Parse(request->http.content) : NULL;
    ogs_sbi_request_free(request);
    return true;
}

/* The answer of the AMF to the PATCH of the subscription: \p status, with the presence \p state of the area \p pra_id (NULL: no report) */
static void aoi_amf_updated(smf_sess_t *sess, smf_mbs_aoi_t *aoi, int status, const char *pra_id, OpenAPI_presence_state_e state)
{
    ogs_sbi_message_t message;
    OpenAPI_amf_updated_event_subscription_t updated;

    memset(&message, 0, sizeof(message));
    memset(&updated, 0, sizeof(updated));
    message.res_status = status;
    if (pra_id) {
        updated.report_list = aoi_reports(1, &pra_id, &state);
        message.AmfUpdatedEventSubscription = &updated;
    }
    smf_mbs_aoi_update_answered(sess->id, aoi->serial, &message);
    if (pra_id)
        aoi_reports_free(updated.report_list);
}

/* TS 23.247 V19.3.0 clause 7.2.6: “[Conditional] For an MBS Service Area update, if the SMF previously subscribed at the AMF to notifications about the UE moving in or out of a subscribed "Area Of Interest", the SMF updates the subscription with the new MBS Service Area as area of interest.”
 * TS 29.518 V19.8.0 clause 5.3.2.2.3: "The NF Service Consumer shall modify the subscription by using HTTP method PATCH with the URI of the individual subscription resource (see clauses 6.2.3.3 and 6.2.3.5) to be modified."
 * TS 29.518 V19.8.0 clause 5.3.2.2.3: "On success, the request is accepted, the AMF shall return the representation of the modified subscription resource or its sub-resource together with the status code 200 OK."
 *
 * Cases 6179cbcf8a36, df7fdd4acc3f and 9667a8e870c4, the part of the update of the MBS service area (the ledger has no row of its own for
 * step 10 of clause 7.2.6). A UE that joined a local multicast MBS session has its Area Of Interest subscribed at the AMF; when the MB-SMF
 * updates the MBS service area of the session, the SMF replaces the event of the subscription (PATCH of the individual subscription, op
 * "replace" of "/eventList/0", the Presence-In-AOI-Report event with the new area and the immediate report), takes the presence of the UE in the
 * new area from its location, and applies the report of the AMF. A session that has no area any more has no Area Of Interest and the
 * subscription is ended; a session that gets an area subscribes the UEs that joined it; an update made while the Create of the subscription is
 * still out is sent when the AMF has created it; a subscription that the AMF no longer has is created again. */
static void test_6179cbcf8a36_the_service_area_update_updates_the_subscription_of_the_area_of_interest(void)
{
    static const char *const uri = "http://127.0.0.20:7777/namf-evts/v1/subscriptions/aoi-u1";
    smf_mbs_sess_t *mbs_sess = make_session(NULL, area_1_text);
    smf_sess_t *sess = new_session_with_slice((ogs_fsm_handler_t)smf_gsm_state_operational);
    smf_ue_t *smf_ue = sess ? smf_ue_find_by_id(sess->smf_ue_id) : NULL;
    ogs_sbi_nf_instance_t *amf = add_events_amf_instance();
    const char *pra[1] = { "0" };
    OpenAPI_presence_state_e presence[1] = { OpenAPI_presence_state_IN_AREA };
    smf_mbs_aoi_t *aoi;
    ogs_sbi_xact_t *xact;
    cJSON *item, *event, *areas;

    CHECK(mbs_sess && sess && smf_ue);
    if (!mbs_sess || !sess || !smf_ue) {
        ogs_sbi_nf_instance_remove(amf);
        return;
    }
    ogs_free(mbs_sess->service_type);
    mbs_sess->service_type = ogs_strdup("MULTICAST");
    smf_mbs_sess_shared_node_set(mbs_sess, "amf-1", ran_a_text);
    join_stream_init();
    aoi_updated_reset();
    memset(&aoi_unsubscribed, 0, sizeof(aoi_unsubscribed));
    ogs_plmn_id_build(&sess->nr_tai.plmn_id, 1, 1, 2);
    sess->nr_tai.tac.v = 1;

    /* the UE joined in the area of TAC 1, the AMF created the subscription */
    CHECK(smf_mbs_sess_add_joined_ue(mbs_sess, sess->id));
    smf_mbs_aoi_joined(sess, mbs_sess);
    xact = aoi_subscribe_xact(sess);
    aoi = smf_mbs_aoi_find(sess, mbs_sess->tmgi);
    CHECK(xact != NULL && aoi != NULL && aoi->num_area == 1);
    if (!xact || !aoi)
        goto out;
    aoi_amf_created(sess, xact, uri, 1, pra, presence);
    CHECK(aoi->resource_uri && strcmp(aoi->resource_uri, uri) == 0 && !aoi->outside);

    /* the MBS service area is updated to TAC 2: the subscription is updated with it, and the UE (in TAC 1) is outside */
    CHECK(patch_area(mbs_sess, "2"));
    CHECK(aoi_updated.count == 1 && aoi_updated.sess_id == sess->id);
    CHECK_STR("PATCH", aoi_updated.method);
    CHECK_STR(uri, aoi_updated.uri);
    CHECK_STR("application/json-patch+json", aoi_updated.content_type);
    CHECK(cJSON_IsArray(aoi_updated.body) && cJSON_GetArraySize(aoi_updated.body) == 1);
    item = aoi_updated.body ? cJSON_GetArrayItem(aoi_updated.body, 0) : NULL;
    CHECK(item && cJSON_IsString(cJSON_GetObjectItemCaseSensitive(item, "op")) &&
            strcmp(cJSON_GetObjectItemCaseSensitive(item, "op")->valuestring, "replace") == 0);
    CHECK(item && cJSON_IsString(cJSON_GetObjectItemCaseSensitive(item, "path")) &&
            strcmp(cJSON_GetObjectItemCaseSensitive(item, "path")->valuestring, "/eventList/0") == 0);
    event = item ? cJSON_GetObjectItemCaseSensitive(item, "value") : NULL;
    CHECK(event && cJSON_IsString(cJSON_GetObjectItemCaseSensitive(event, "type")) &&
            strcmp(cJSON_GetObjectItemCaseSensitive(event, "type")->valuestring, "PRESENCE_IN_AOI_REPORT") == 0);
    CHECK(event && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(event, "immediateFlag")));
    areas = event ? cJSON_GetObjectItemCaseSensitive(event, "areaList") : NULL;
    CHECK(cJSON_IsArray(areas) && cJSON_GetArraySize(areas) == 1);
    item = areas ? cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(areas, 0), "presenceInfo"),
            "trackingAreaList") : NULL;
    CHECK(cJSON_IsArray(item) && cJSON_GetArraySize(item) == 1 &&
            strcmp(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(item, 0), "tac")->valuestring, "2") == 0);
    CHECK(aoi->outside && aoi->area[0].presence == SMF_MBS_AOI_PRESENCE_OUT_OF_AREA);

    /* the AMF answers 200 with the current presence: the UE is in the new area (its location was not up to date) */
    aoi_amf_updated(sess, aoi, OGS_SBI_HTTP_STATUS_OK, "0", OpenAPI_presence_state_IN_AREA);
    CHECK(!aoi->outside && aoi->area[0].presence == SMF_MBS_AOI_PRESENCE_IN_AREA);

    /* the same area: nothing is sent */
    CHECK(patch_area(mbs_sess, "2"));
    CHECK(aoi_updated.count == 1);

    /* the AMF does not have the subscription (404): the SMF creates it again with the areas it has */
    CHECK(patch_area(mbs_sess, "3"));
    CHECK(aoi_updated.count == 2);
    aoi_amf_updated(sess, aoi, OGS_SBI_HTTP_STATUS_NOT_FOUND, NULL, OpenAPI_presence_state_NULL);
    xact = aoi_subscribe_xact(sess);
    CHECK(xact != NULL && aoi->pending && aoi->resource_uri == NULL);
    if (xact)
        aoi_amf_created(sess, xact, uri, 1, pra, presence);
    CHECK(aoi->resource_uri && strcmp(aoi->resource_uri, uri) == 0 && !aoi->pending);

    /* an update while the Create is out: it is sent when the AMF has created the subscription */
    smf_mbs_aoi_left(sess, mbs_sess->tmgi);
    aoi_unsubscribed.count = 0;
    aoi_updated_reset();
    smf_mbs_aoi_joined(sess, mbs_sess);
    xact = aoi_subscribe_xact(sess);
    aoi = smf_mbs_aoi_find(sess, mbs_sess->tmgi);
    CHECK(xact != NULL && aoi != NULL && aoi->pending);
    if (!xact || !aoi)
        goto out;
    CHECK(patch_area(mbs_sess, "4"));
    CHECK(aoi_updated.count == 0);
    aoi_amf_created(sess, xact, uri, 1, pra, presence);
    CHECK(aoi_updated.count == 1 && strcmp(aoi_updated.uri, uri) == 0);

    /* the session has no area any more: available everywhere, the subscription is ended */
    ogs_mbs_service_area_free(mbs_sess->mbs_service_area);
    mbs_sess->mbs_service_area = NULL;
    smf_mbs_aoi_service_area_updated(mbs_sess);
    CHECK(smf_mbs_aoi_find(sess, mbs_sess->tmgi) == NULL);
    CHECK(aoi_unsubscribed.count == 1 && strcmp(aoi_unsubscribed.uri[0], uri) == 0);

    /* and one that gets an area subscribes the UE that joined it */
    mbs_sess->mbs_service_area = area_of_tacs("1", NULL);
    smf_mbs_aoi_service_area_updated(mbs_sess);
    aoi = smf_mbs_aoi_find(sess, mbs_sess->tmgi);
    CHECK(aoi != NULL && aoi->num_area == 1 && aoi_subscribe_xact(sess) != NULL);

out:
    smf_mbs_aoi_sess_removed(sess);
    n1n2_sent_reset();
    join_answer_reset();
    aoi_updated_reset();
    mbs_sess->pfcp_node = NULL;
    smf_mbs_sess_release(mbs_sess);
    smf_ue_remove(smf_ue);
    ogs_sbi_nf_instance_remove(amf);
}

/* TS 23.247 V19.3.0 clause 7.2.4.3.2: "If the Join Request from the UE is accepted, the SMF subscribes to the UE mobility event
 * notification from the AMF (e.g. UE moving into or out of Area Of Interest, which is set by MBS service area), by invoking
 * Namf_EventExposure_Subscribe service operation as specified in clause 5.2.2.3.2 of TS 23.502 [6]."
 *
 * TS 23.247 V19.3.0 clause 7.2.4.3.2: "The SMF supplies the service area associated with the Multicast MBS session as Area Of
 * Interest."
 *
 * A local multicast MBS session (TAC 1): the join subscribes its one area, a session without an MBS service area has no Area Of
 * Interest and no subscription, the answer of the AMF that the SMF does not wait for any more (the PDU session left) is ended at
 * the AMF, and a PDU session that is released ends its subscription at the AMF. */
static void test_6179cbcf8a36_the_join_of_a_local_session_subscribes_its_area(void)
{
    join_fixture_t f;
    smf_mbs_sess_create_result_e result;
    smf_mbs_aoi_t *aoi;
    ogs_sbi_xact_t *xact;
    ogs_sbi_nf_instance_t *amf = add_events_amf_instance();
    const char *pra[1] = { "0" };
    OpenAPI_presence_state_e presence[1] = { OpenAPI_presence_state_IN_AREA };

    /* without an MBS service area: no Area Of Interest */
    join_fixture_init(&f, JOIN_DATA_A_ONLY, false);
    ogs_plmn_id_build(&f.sess->nr_tai.plmn_id, 1, 1, 2);
    f.sess->nr_tai.tac.v = 1;
    CHECK(join_request(f.sess, MBS_JOIN_OPERATION_JOIN, MBS_JOIN_TMGI_A, NULL) == OGS_OK);
    CHECK(smf_mbs_sess_has_joined_ue(f.mbs_a, f.sess->id));
    CHECK(aoi_subscribe_xacts(f.sess) == 0 && smf_mbs_aoi_find(f.sess, &f.tmgi_a) == NULL);
    join_fixture_final(&f);

    /* with one: the area of the session */
    join_fixture_init(&f, JOIN_DATA_A_ONLY, false);
    join_mbs_session_release(f.mbs_a);
    f.mbs_a = smf_mbs_sess_create(&f.tmgi_a, false, NULL, "MULTICAST", area_of_tacs("1", NULL), NULL, false, &result);
    CHECK(f.mbs_a != NULL);
    if (!f.mbs_a) {
        join_fixture_final(&f);
        return;
    }
    memset(&aoi_unsubscribed, 0, sizeof(aoi_unsubscribed));
    ogs_plmn_id_build(&f.sess->nr_tai.plmn_id, 1, 1, 2);
    f.sess->nr_tai.tac.v = 1;
    CHECK(join_request(f.sess, MBS_JOIN_OPERATION_JOIN, MBS_JOIN_TMGI_A, NULL) == OGS_OK);
    xact = aoi_subscribe_xact(f.sess);
    aoi = smf_mbs_aoi_find(f.sess, &f.tmgi_a);
    CHECK(xact != NULL && aoi != NULL && aoi->num_area == 1 && aoi->area[0].area_session_id == 0);
    if (!xact || !aoi) {
        ogs_sbi_nf_instance_remove(amf);
        join_fixture_final(&f);
        return;
    }

    /* the UE leaves while the Create is out: the AMF creates the subscription, and the SMF ends it */
    CHECK(join_request(f.sess, MBS_JOIN_OPERATION_LEAVE, MBS_JOIN_TMGI_A, NULL) == OGS_OK);
    CHECK(smf_mbs_aoi_find(f.sess, &f.tmgi_a) == NULL && aoi_unsubscribed.count == 0);
    aoi_amf_created(f.sess, xact, "http://127.0.0.20:7777/namf-evts/v1/subscriptions/aoi-2", 1, pra, presence);
    CHECK(aoi_unsubscribed.count == 1 && strcmp(aoi_unsubscribed.uri[0], "http://127.0.0.20:7777/namf-evts/v1/subscriptions/aoi-2") == 0);

    /* joined again, created, and the PDU session is released: the subscription ends with it */
    CHECK(join_request(f.sess, MBS_JOIN_OPERATION_JOIN, MBS_JOIN_TMGI_A, NULL) == OGS_OK);
    xact = aoi_subscribe_xact(f.sess);
    aoi = smf_mbs_aoi_find(f.sess, &f.tmgi_a);
    CHECK(xact != NULL && aoi != NULL);
    if (xact && aoi) {
        aoi_amf_created(f.sess, xact, "http://127.0.0.20:7777/namf-evts/v1/subscriptions/aoi-3", 1, pra, presence);
        CHECK(aoi->resource_uri != NULL);
    }
    aoi_unsubscribed.count = 0;
    smf_sess_remove(f.sess);
    CHECK(aoi_unsubscribed.count == 1 && strcmp(aoi_unsubscribed.uri[0], "http://127.0.0.20:7777/namf-evts/v1/subscriptions/aoi-3") == 0);

    ogs_sbi_nf_instance_remove(amf);
    join_fixture_final(&f);
}

/* What the delivery of the UEs is told of the location of the UE */
static struct {
    int outside_calls;
    bool outside;
    int area_calls;
    smf_mbs_sess_t *from, *to;
    int remove_calls;
    bool remove_result;
} aoi_delivery;

static void aoi_delivery_outside_changed(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess, bool outside)
{
    (void)sess;
    (void)mbs_sess;
    aoi_delivery.outside_calls++;
    aoi_delivery.outside = outside;
}

static void aoi_delivery_area_changed(smf_sess_t *sess, smf_mbs_sess_t *from, smf_mbs_sess_t *to)
{
    (void)sess;
    aoi_delivery.area_calls++;
    aoi_delivery.from = from;
    aoi_delivery.to = to;
}

static bool aoi_delivery_remove_ue(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess)
{
    (void)sess;
    (void)mbs_sess;
    aoi_delivery.remove_calls++;
    return aoi_delivery.remove_result;
}

static const smf_mbs_aoi_ops_t aoi_delivery_ops = {
    .outside_changed = aoi_delivery_outside_changed,
    .area_changed = aoi_delivery_area_changed,
    .remove_ue = aoi_delivery_remove_ue,
};

static void aoi_delivery_reset(bool remove_result)
{
    memset(&aoi_delivery, 0, sizeof(aoi_delivery));
    aoi_delivery.remove_result = remove_result;
    smf_mbs_aoi_set_ops(&aoi_delivery_ops);
}

static bool aoi_grace_running(smf_mbs_aoi_t *aoi)
{
    return aoi->grace_timer && aoi->grace_timer->running;
}

/* TS 23.247 V19.3.0 clause 7.2.4.2.6: "When the SMF receives a notification about a UE location change or is becoming aware of a UE
 * location change (e.g. during handover, Mobility Registration Update and Service Request procedures), the SMF checks whether the
 * new UE location is inside or outside all MBS service areas of the location dependent MBS session:"
 *
 * TS 23.247 V19.3.0 clause 7.2.4.2.6: "Per operator's policy (e.g. when a local configured timer expires since the UE left the whole
 * MBS service area of the MBS session) the SMF may remove the UE from the multicast MBS session as defined in clause 7.2.2.3."
 *
 * TS 23.247 V19.3.0 clause 7.2.4.2.3: "The SMF updates the Area Session ID in the locally stored the UE MBS Session Context with the
 * corresponding Area Session ID if the Area Session ID is changed."
 *
 * Cases 935f09030f9e, 553684edf290, 9667a8e870c4, 53d6ccf59810, 796bb3472840, 07db5b309610 and 839e599f4fa3 (the location part).
 * A TMGI with parts in TAC 1 and TAC 2, the UE joined in TAC 2: a new User Location Information in TAC 1 moves its join to the part of
 * TAC 1 (and tells the delivery), one outside both is outside all areas (the delivery is told and the grace period of
 * smf.mbsOutsideAreaGraceTimer runs), a notification of the AMF that puts it in an area again stops the grace period, and the UE
 * is removed when the grace period is over while it is outside; a state UNKNOWN is not outside. Without the grace timer configured
 * the SMF does not remove the UE. */
static void test_935f09030f9e_a_ue_that_left_all_areas_is_removed_after_the_grace_period(void)
{
    join_fixture_t f;
    smf_mbs_sess_create_result_e result;
    smf_mbs_sess_t *part[2];
    smf_mbs_aoi_t *aoi;
    ogs_sbi_xact_t *xact;
    ogs_sbi_nf_instance_t *amf;
    char id1[16], id2[16], serial[16];
    const char *pra[2];
    OpenAPI_presence_state_e presence[2];

    CHECK(smf_self()->has_mbs_outside_area_grace && smf_self()->mbs_outside_area_grace == 60);

    join_fixture_init(&f, JOIN_DATA_A_ONLY, false);
    join_mbs_session_release(f.mbs_a);
    f.mbs_a = NULL;
    part[0] = smf_mbs_sess_create(&f.tmgi_a, false, NULL, "MULTICAST", area_of_tacs("1", NULL), NULL, true, &result);
    part[1] = smf_mbs_sess_create(&f.tmgi_a, false, NULL, "MULTICAST", area_of_tacs("2", NULL), NULL, true, &result);
    CHECK(part[0] && part[1]);
    if (!part[0] || !part[1]) {
        join_mbs_session_release(part[0]);
        join_fixture_final(&f);
        return;
    }
    amf = add_events_amf_instance();
    memset(&aoi_unsubscribed, 0, sizeof(aoi_unsubscribed));
    aoi_delivery_reset(true);
    ogs_plmn_id_build(&f.sess->nr_tai.plmn_id, 1, 1, 2);
    f.sess->nr_tai.tac.v = 2;
    snprintf(id1, sizeof(id1), "%u", (unsigned)part[0]->area_session_id);
    snprintf(id2, sizeof(id2), "%u", (unsigned)part[1]->area_session_id);
    pra[0] = id1;
    pra[1] = id2;

    CHECK(join_request(f.sess, MBS_JOIN_OPERATION_JOIN, MBS_JOIN_TMGI_A, NULL) == OGS_OK);
    aoi = smf_mbs_aoi_find(f.sess, &f.tmgi_a);
    xact = aoi_subscribe_xact(f.sess);
    CHECK(aoi != NULL && xact != NULL && smf_mbs_sess_has_joined_ue(part[1], f.sess->id));
    if (!aoi || !xact) {
        ogs_sbi_nf_instance_remove(amf);
        join_mbs_session_release(part[1]);
        join_mbs_session_release(part[0]);
        join_fixture_final(&f);
        return;
    }
    snprintf(serial, sizeof(serial), "%u", (unsigned)aoi->serial);
    presence[0] = OpenAPI_presence_state_OUT_OF_AREA;
    presence[1] = OpenAPI_presence_state_IN_AREA;
    aoi_amf_created(f.sess, xact, "http://127.0.0.20:7777/namf-evts/v1/subscriptions/aoi-9", 2, pra, presence);
    CHECK(!aoi->outside && aoi_delivery.outside_calls == 0 && aoi_delivery.area_calls == 0);

    /* a new location in TAC 1: the UE is in the other area, and its join follows it */
    f.sess->nr_tai.tac.v = 1;
    smf_mbs_aoi_location_changed(f.sess);
    CHECK(smf_mbs_sess_has_joined_ue(part[0], f.sess->id) && !smf_mbs_sess_has_joined_ue(part[1], f.sess->id));
    CHECK(aoi_delivery.area_calls == 1 && aoi_delivery.from == part[1] && aoi_delivery.to == part[0]);
    CHECK(!aoi->outside && aoi_delivery.outside_calls == 0 && !aoi_grace_running(aoi));

    /* a new location in TAC 3: outside both areas, the grace period runs, and the UE stays joined */
    f.sess->nr_tai.tac.v = 3;
    smf_mbs_aoi_location_changed(f.sess);
    CHECK(aoi->outside && aoi_delivery.outside_calls == 1 && aoi_delivery.outside);
    CHECK(aoi_grace_running(aoi));
    CHECK(smf_mbs_sess_has_joined_ue(part[0], f.sess->id));

    /* the AMF reports the UE in the area of TAC 2: back in, the grace period stops, and the join follows to that area */
    presence[0] = OpenAPI_presence_state_OUT_OF_AREA;
    presence[1] = OpenAPI_presence_state_IN_AREA;
    aoi_amf_notifies(f.sess->id, serial, 2, pra, presence);
    CHECK(join_answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(!aoi->outside && aoi_delivery.outside_calls == 2 && !aoi_delivery.outside);
    CHECK(!aoi_grace_running(aoi));
    CHECK(smf_mbs_sess_has_joined_ue(part[1], f.sess->id) && aoi_delivery.area_calls == 2 && aoi_delivery.to == part[1]);

    /* a state that the AMF cannot tell is not outside */
    presence[0] = OpenAPI_presence_state_UNKNOWN;
    presence[1] = OpenAPI_presence_state_UNKNOWN;
    aoi_amf_notifies(f.sess->id, serial, 2, pra, presence);
    CHECK(!aoi->outside && aoi_delivery.outside_calls == 2);

    /* without the policy the SMF runs no grace period: the UE is outside, and stays joined */
    smf_self()->has_mbs_outside_area_grace = false;
    presence[0] = OpenAPI_presence_state_OUT_OF_AREA;
    presence[1] = OpenAPI_presence_state_OUT_OF_AREA;
    aoi_amf_notifies(f.sess->id, serial, 2, pra, presence);
    CHECK(aoi->outside && aoi_delivery.outside_calls == 3 && !aoi_grace_running(aoi));
    presence[1] = OpenAPI_presence_state_IN_AREA;
    aoi_amf_notifies(f.sess->id, serial, 2, pra, presence);
    CHECK(!aoi->outside && aoi_delivery.outside_calls == 4 && smf_mbs_sess_has_joined_ue(part[1], f.sess->id));
    smf_self()->has_mbs_outside_area_grace = true;

    /* outside again, with the policy */
    presence[1] = OpenAPI_presence_state_OUT_OF_AREA;
    aoi_amf_notifies(f.sess->id, serial, 2, pra, presence);
    CHECK(aoi->outside && aoi_delivery.outside_calls == 5 && aoi_delivery.outside && aoi_grace_running(aoi));

    /* the delivery cannot remove it: it stays */
    aoi_delivery.remove_result = false;
    smf_mbs_aoi_grace_expired(f.sess->id, aoi->serial);
    CHECK(aoi_delivery.remove_calls == 1 && smf_mbs_sess_has_joined_ue(part[1], f.sess->id) && smf_mbs_aoi_find(f.sess, &f.tmgi_a));

    /* the grace period is over: the UE is removed, and the subscription at the AMF ends */
    aoi_delivery.remove_result = true;
    CHECK(aoi_unsubscribed.count == 0);
    smf_mbs_aoi_grace_expired(f.sess->id, aoi->serial);
    CHECK(aoi_delivery.remove_calls == 2);
    CHECK(!smf_mbs_sess_has_joined_ue(part[1], f.sess->id) && !smf_mbs_sess_has_joined_ue(part[0], f.sess->id));
    CHECK(smf_mbs_aoi_find(f.sess, &f.tmgi_a) == NULL);
    CHECK(aoi_unsubscribed.count == 1 && strcmp(aoi_unsubscribed.uri[0], "http://127.0.0.20:7777/namf-evts/v1/subscriptions/aoi-9") == 0);

    smf_mbs_aoi_set_ops(NULL);
    ogs_sbi_nf_instance_remove(amf);
    join_mbs_session_release(part[1]);
    join_mbs_session_release(part[0]);
    join_fixture_final(&f);
}

/* TS 23.247 V19.3.0 clause 7.2.4.3.5: "Per operator's policy (e.g. when a local configured timer expires since the UE left the MBS
 * service area of the MBS session) the SMF may remove the UE from the multicast MBS session as defined in clause 7.2.2.3."
 *
 * A local multicast MBS session (TAC 1), the UE joined in TAC 1: a location in TAC 3 is outside the area (the grace period runs),
 * the location in TAC 1 again is back (it stops), and the UE removed after the grace period is not joined any more. A grace period of 0
 * is over at once: the SMF queues the event. */
static void test_935f09030f9e_a_ue_that_left_the_area_of_a_local_session_is_removed_after_the_grace_period(void)
{
    join_fixture_t f;
    smf_mbs_sess_create_result_e result;
    smf_mbs_aoi_t *aoi;
    ogs_sbi_nf_instance_t *amf = add_events_amf_instance();

    join_fixture_init(&f, JOIN_DATA_A_ONLY, false);
    join_mbs_session_release(f.mbs_a);
    f.mbs_a = smf_mbs_sess_create(&f.tmgi_a, false, NULL, "MULTICAST", area_of_tacs("1", NULL), NULL, false, &result);
    CHECK(f.mbs_a != NULL);
    if (!f.mbs_a) {
        ogs_sbi_nf_instance_remove(amf);
        join_fixture_final(&f);
        return;
    }
    memset(&aoi_unsubscribed, 0, sizeof(aoi_unsubscribed));
    aoi_delivery_reset(true);
    ogs_plmn_id_build(&f.sess->nr_tai.plmn_id, 1, 1, 2);
    f.sess->nr_tai.tac.v = 1;
    CHECK(join_request(f.sess, MBS_JOIN_OPERATION_JOIN, MBS_JOIN_TMGI_A, NULL) == OGS_OK);
    aoi = smf_mbs_aoi_find(f.sess, &f.tmgi_a);
    CHECK(aoi != NULL && aoi->num_area == 1 && aoi->area[0].presence == SMF_MBS_AOI_PRESENCE_IN_AREA);
    if (!aoi) {
        ogs_sbi_nf_instance_remove(amf);
        join_fixture_final(&f);
        return;
    }

    f.sess->nr_tai.tac.v = 3;
    smf_mbs_aoi_location_changed(f.sess);
    CHECK(aoi->outside && aoi_delivery.outside_calls == 1 && aoi_delivery.outside && aoi_grace_running(aoi));
    f.sess->nr_tai.tac.v = 1;
    smf_mbs_aoi_location_changed(f.sess);
    CHECK(!aoi->outside && aoi_delivery.outside_calls == 2 && !aoi_delivery.outside && !aoi_grace_running(aoi));
    /* no location is no change */
    f.sess->nr_tai.tac.v = 0;
    smf_mbs_aoi_location_changed(f.sess);
    CHECK(!aoi->outside && aoi_delivery.outside_calls == 2);

    /* a grace period of 0 is over at once: no timer runs, the SMF queues the event of the expiry */
    smf_self()->mbs_outside_area_grace = 0;
    f.sess->nr_tai.tac.v = 3;
    smf_mbs_aoi_location_changed(f.sess);
    CHECK(aoi->outside && !aoi_grace_running(aoi));
    {
        smf_event_t *e = NULL;

        CHECK(ogs_queue_trypop(ogs_app()->queue, (void **)&e) == OGS_OK && e != NULL);
        if (e) {
            CHECK(e->h.id == SMF_EVT_MBS_AOI_GRACE && e->sess_id == f.sess->id && (uint32_t)e->h.sbi.state == aoi->serial);
            ogs_event_free(e);
        }
    }
    smf_self()->mbs_outside_area_grace = 60;
    f.sess->nr_tai.tac.v = 1;
    smf_mbs_aoi_location_changed(f.sess);
    CHECK(!aoi->outside && aoi_delivery.outside_calls == 4);

    f.sess->nr_tai.tac.v = 3;
    smf_mbs_aoi_location_changed(f.sess);
    CHECK(aoi->outside && aoi_grace_running(aoi));
    smf_mbs_aoi_grace_expired(f.sess->id, aoi->serial);
    CHECK(aoi_delivery.remove_calls == 1 && !smf_mbs_sess_has_joined_ue(f.mbs_a, f.sess->id));
    CHECK(smf_mbs_aoi_find(f.sess, &f.tmgi_a) == NULL);

    smf_mbs_aoi_set_ops(NULL);
    ogs_sbi_nf_instance_remove(amf);
    join_fixture_final(&f);
}

/* The PFCP modification of the QoS operations of a UE request */
static struct {
    int count;
    uint64_t flags;
} qos_pfcp_sent;

int __wrap_smf_5gc_pfcp_send_qos_flow_list_modification_request(
        smf_sess_t *sess, ogs_sbi_stream_t *stream, uint64_t flags, ogs_time_t duration);
int __wrap_smf_5gc_pfcp_send_qos_flow_list_modification_request(
        smf_sess_t *sess, ogs_sbi_stream_t *stream, uint64_t flags, ogs_time_t duration)
{
    qos_pfcp_sent.count++;
    qos_pfcp_sent.flags = flags;
    return OGS_OK;
}

/* TS 24.501 V19.8.0 clause 6.3.2.2: "If the network-requested PDU session modification procedure is triggered by a
 * UE-requested PDU session modification procedure and the UE has included the Requested MBS container IE in the PDU SESSION
 * MODIFICATION REQUEST message with the MBS operation set to "Join multicast MBS session", the SMF:" includes the TMGIs that
 * the UE may join and those that it may not, with the reason, in the Received MBS container IE. A request with QoS
 * operations and a Requested MBS container is answered once the UPF takes the QoS operations: the PDU SESSION MODIFICATION
 * COMMAND carries the Received MBS container (A accepted, B rejected as not authorized) and the N2 SM information names A.
 * Until then the PDU session has not joined. */
static void test_join_with_qos_operations_is_answered_with_them(void)
{
    join_fixture_t f;
    smf_bearer_t *flow;
    uint8_t descriptions[8];
    ogs_pkbuf_t *n1, *n2;
    ogs_nas_5gs_message_t nas;
    int rv;

    join_fixture_init(&f, JOIN_DATA_A_ONLY, true);
    flow = smf_qos_flow_add(f.sess);
    ogs_assert(flow);
    flow->qos.index = 9;
    flow->qos.arp.priority_level = 8;
    /* modify the QoS flow: MFBR uplink 10 Mbps */
    descriptions[0] = flow->qfi;
    descriptions[1] = OGS_NAS_MODIFY_NEW_QOS_FLOW_DESCRIPTION << 5;
    descriptions[2] = 0x41;
    descriptions[3] = 0x04;
    descriptions[4] = 3;
    descriptions[5] = 0x06;
    descriptions[6] = 0x00;
    descriptions[7] = 0x0A;
    memset(&qos_pfcp_sent, 0, sizeof(qos_pfcp_sent));

    rv = mixed_request(f.sess, MBS_JOIN_TMGI_A, NULL, NULL, 0, descriptions, sizeof(descriptions));
    CHECK(rv == OGS_OK);
    CHECK(qos_pfcp_sent.count == 1 && (qos_pfcp_sent.flags & OGS_PFCP_MODIFY_UE_REQUESTED));
    CHECK(join_answer.count == 0);
    CHECK(ogs_list_empty(&f.mbs_a->joined_sess_list));

    /* the request again, with the join of B that the UE may not make: it replaces the first one */
    {
        uint8_t container[2 * MBS_JOIN_ENTRY_LEN];
        ogs_nas_5gs_pdu_session_modification_request_t request;

        join_entry(container, MBS_JOIN_TMGI_A, MBS_JOIN_OPERATION_JOIN);
        join_entry(container + MBS_JOIN_ENTRY_LEN, MBS_JOIN_TMGI_B, MBS_JOIN_OPERATION_JOIN);
        memset(&request, 0, sizeof(request));
        request.presencemask = OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_REQUESTED_MBS_CONTAINER_PRESENT |
            OGS_NAS_5GS_PDU_SESSION_MODIFICATION_REQUEST_REQUESTED_QOS_FLOW_DESCRIPTIONS_PRESENT;
        request.requested_mbs_container.length = sizeof(container);
        request.requested_mbs_container.buffer = container;
        request.requested_qos_flow_descriptions.length = sizeof(descriptions);
        request.requested_qos_flow_descriptions.buffer = descriptions;
        f.sess->pti = MBS_JOIN_PTI;
        join_answer_reset();
        rv = gsm_handle_pdu_session_modification_request(f.sess, (ogs_sbi_stream_t *)&join_stream, &request);
    }
    CHECK(rv == OGS_OK && qos_pfcp_sent.count == 2 && join_answer.count == 0);
    CHECK(ogs_list_empty(&f.mbs_a->joined_sess_list) && ogs_list_empty(&f.mbs_b->joined_sess_list));

    /* what the answer of the UPF sends */
    n1 = gsm_build_pdu_session_modification_command_with_mbs(f.sess, 0, OGS_NAS_MODIFY_NEW_QOS_FLOW_DESCRIPTION,
            &f.sess->mbs_request_list);
    CHECK(n1 != NULL);
    if (n1) {
        memset(&nas, 0, sizeof(nas));
        CHECK(ogs_nas_5gsm_decode(&nas, n1) == OGS_OK);
        CHECK(nas.gsm.pdu_session_modification_command.presencemask &
                OGS_NAS_5GS_PDU_SESSION_MODIFICATION_COMMAND_AUTHORIZED_QOS_FLOW_DESCRIPTIONS_PRESENT);
        CHECK(nas.gsm.pdu_session_modification_command.presencemask &
                OGS_NAS_5GS_PDU_SESSION_MODIFICATION_COMMAND_RECEIVED_MBS_CONTAINER_PRESENT);
        if (nas.gsm.pdu_session_modification_command.received_mbs_container.length >= 18) {
            const uint8_t *c = nas.gsm.pdu_session_modification_command.received_mbs_container.buffer;

            CHECK(c[0] == JOIN_DECISION_ACCEPTED);
            CHECK(c[9] == ((SMF_MBS_NAS_CAUSE_NOT_AUTHORIZED << 5) | 0x3));
        } else {
            CHECK(!"no two Received MBS information");
        }
        ogs_pkbuf_free(n1);
    }
    n2 = ngap_build_pdu_session_resource_modify_request_transfer(f.sess, false, &f.sess->mbs_request_list);
    CHECK(modify_transfer_names_mbs_session(n2));
    if (n2)
        ogs_pkbuf_free(n2);
    n2 = ngap_build_pdu_session_resource_release_request_transfer(f.sess, NGAP_Cause_PR_nas, NGAP_CauseNas_normal_release,
            &f.sess->mbs_request_list);
    CHECK(modify_transfer_names_mbs_session(n2));
    if (n2)
        ogs_pkbuf_free(n2);
    gsm_mbs_joins_and_leaves_apply(f.sess, &f.sess->mbs_request_list, true);
    CHECK(ogs_list_count(&f.mbs_a->joined_sess_list) == 1 && ogs_list_empty(&f.mbs_b->joined_sess_list));
    CHECK(ogs_list_empty(&f.sess->mbs_request_list));

    ogs_list_init(&f.sess->qos_flow_to_modify_list);
    join_fixture_final(&f);
}

/* What a Multicast Session Update Request Transfer carries: the TMGI, whether it has an MBS Service Area, the MBS QoS
 * flows to set up or modify (QFI and 5QI) and the MBS QoS flows to release (QFI and cause) */
typedef struct {
    bool decoded, has_session_id, has_area;
    int num_setup;
    long setup_qfi[4], setup_5qi[4];
    int num_release;
    long release_qfi[4];
    bool release_cause_is_normal_release;
} update_transfer_t;

static void read_update_transfer(ogs_pkbuf_t *pkbuf, update_transfer_t *out)
{
    NGAP_MulticastSessionUpdateRequestTransfer_t t;
    int i, j;

    memset(out, 0, sizeof(*out));
    memset(&t, 0, sizeof(t));
    CHECK(pkbuf != NULL);
    if (!pkbuf)
        return;
    out->decoded = ogs_asn_decode(&asn_DEF_NGAP_MulticastSessionUpdateRequestTransfer, &t, sizeof(t), pkbuf) == OGS_OK;
    ogs_pkbuf_free(pkbuf);
    if (!out->decoded)
        return;
    out->release_cause_is_normal_release = true;
    for (i = 0; i < OGS_ASN_LIST_COUNT(t.protocolIEs); i++) {
        NGAP_MulticastSessionUpdateRequestTransferIEs_t *ie = OGS_ASN_LIST_GET(t.protocolIEs, i);

        switch (ie->value.present) {
        case NGAP_MulticastSessionUpdateRequestTransferIEs__value_PR_MBS_SessionID:
            out->has_session_id = true;
            break;
        case NGAP_MulticastSessionUpdateRequestTransferIEs__value_PR_MBS_ServiceArea:
            out->has_area = true;
            break;
        case NGAP_MulticastSessionUpdateRequestTransferIEs__value_PR_MBS_QoSFlowsToBeSetupList:
            CHECK(ie->id == NGAP_ProtocolIE_ID_id_MBS_QoSFlowsToBeSetupModList);
            for (j = 0; j < ie->value.choice.MBS_QoSFlowsToBeSetupList->list.count && j < 4; j++) {
                NGAP_MBS_QoSFlowsToBeSetupItem_t *item = ie->value.choice.MBS_QoSFlowsToBeSetupList->list.array[j];

                out->setup_qfi[j] = item->mBSqosFlowIdentifier;
                out->setup_5qi[j] = item->mBSqosFlowLevelQosParameters->qosCharacteristics->choice.nonDynamic5QI->fiveQI;
                out->num_setup++;
            }
            break;
        case NGAP_MulticastSessionUpdateRequestTransferIEs__value_PR_QosFlowListWithCause:
            CHECK(ie->id == NGAP_ProtocolIE_ID_id_MBS_QoSFlowToReleaseList);
            for (j = 0; j < ie->value.choice.QosFlowListWithCause->list.count && j < 4; j++) {
                NGAP_QosFlowWithCauseItem_t *item = ie->value.choice.QosFlowListWithCause->list.array[j];

                out->release_qfi[j] = item->qosFlowIdentifier;
                if (!item->cause || item->cause->present != NGAP_Cause_PR_nas ||
                        item->cause->choice.nas != NGAP_CauseNas_normal_release)
                    out->release_cause_is_normal_release = false;
                out->num_release++;
            }
            break;
        default:
            break;
        }
    }
    ogs_asn_free(&asn_DEF_NGAP_MulticastSessionUpdateRequestTransfer, &t);
}

/* TS 23.247 V19.3.0 clause 7.2.6: "For QoS updates steps 3 to 7 are performed." with, in step 3, "[QoS profile(s) for multicast
 * MBS session]"; TS 38.413 V19.4.0 clause 9.3.5.13: the MBS QoS Flows To Be Setup or Modified List and the MBS QoS Flow To
 * Release List of the Multicast Session Update Request Transfer. */
static void test_multicast_qos_update_transfer(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(serv_info_2_text, area_1_text);
    smf_mbs_update_t update;
    const char *detail = NULL;
    update_transfer_t got;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    ogs_free(mbs_sess->service_type);
    mbs_sess->service_type = ogs_strdup("MULTICAST");

    /* the 5QI of flow 2 changes: that flow is modified, with its new 5QI; no area */
    CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_replace,
            "/mbsServInfo/mbsMediaComps/2/mbsQoSReq/5qi", "7") == SMF_MBS_UPDATE_OK);
    CHECK(update.flow_change.num_modified == 1 && update.flow_change.modified_qfi[0] == 2);
    read_update_transfer(ngap_build_multicast_session_update_request_transfer(mbs_sess, false, &update.flow_change),
            &got);
    CHECK(got.decoded && got.has_session_id && !got.has_area);
    CHECK(got.num_setup == 1 && got.setup_qfi[0] == 2 && got.setup_5qi[0] == 7 && got.num_release == 0);

    /* a media component comes: its flow is set up; the area goes along when asked for */
    CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_add, "/mbsServInfo/mbsMediaComps/3",
            "{\"mbsMedCompNum\":3,\"mbsQoSReq\":{\"5qi\":8}}") == SMF_MBS_UPDATE_OK);
    CHECK(update.flow_change.num_added == 1 && update.flow_change.num_modified == 0);
    read_update_transfer(ngap_build_multicast_session_update_request_transfer(mbs_sess, true, &update.flow_change),
            &got);
    CHECK(got.decoded && got.has_area);
    CHECK(got.num_setup == 1 && got.setup_qfi[0] == 3 && got.setup_5qi[0] == 8 && got.num_release == 0);

    /* a media component goes: its flow is released */
    CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation__remove,
            "/mbsServInfo/mbsMediaComps/1", NULL) == SMF_MBS_UPDATE_OK);
    CHECK(update.flow_change.num_removed == 1 && update.flow_change.removed[0].qfi == 1);
    read_update_transfer(ngap_build_multicast_session_update_request_transfer(mbs_sess, false, &update.flow_change),
            &got);
    CHECK(got.decoded && got.num_setup == 0 && got.num_release == 1 && got.release_qfi[0] == 1 &&
            got.release_cause_is_normal_release);

    smf_mbs_sess_release(mbs_sess);
}

/* The PATCH of one attribute of a session, answered on the test stream */
static bool patch_session(smf_mbs_sess_t *mbs_sess, OpenAPI_patch_operation_e op, const char *path, const char *value)
{
    OpenAPI_list_t *items = OpenAPI_list_create();
    ogs_sbi_message_t message;
    bool applied;

    memset(&message, 0, sizeof(message));
    OpenAPI_list_add(items, patch_item(op, path, NULL, value));
    applied = smf_nmbsmf_mbs_session_patch_apply(mbs_sess, (ogs_sbi_stream_t *)&join_stream, &message, items, true);
    free_patch_items(items);
    return applied;
}

/* The QoS update of a multicast session goes to the AMFs of the shared delivery (TS 23.247 V19.3.0 clause 7.2.6 step 3);
 * a change the NG-RAN does not see (the Session-AMBR, enforced at the MB-UPF) does not. */
static void test_multicast_qos_update_goes_to_the_amfs(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(serv_info_2_text, area_1_text);

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    ogs_free(mbs_sess->service_type);
    mbs_sess->service_type = ogs_strdup("MULTICAST");
    smf_mbs_sess_shared_node_set(mbs_sess, "amf-1", ran_a_text);
    join_stream_init();
    memset(&n2_transfer_sent, 0, sizeof(n2_transfer_sent));

    CHECK(patch_session(mbs_sess, OpenAPI_patch_operation_replace, "/mbsServInfo/mbsMediaComps/2/mbsQoSReq/5qi", "7"));
    CHECK(join_answer.count == 1 && join_answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(n2_transfer_sent.count == 1 && n2_transfer_sent.ngap_ie_type == OpenAPI_mbs_ngap_ie_type_MBS_SES_UPD_REQ);
    CHECK(!n2_transfer_sent.area && n2_transfer_sent.flows && n2_transfer_sent.num_modified == 1);

    CHECK(patch_session(mbs_sess, OpenAPI_patch_operation__remove, "/mbsServInfo/mbsMediaComps/1", NULL));
    CHECK(n2_transfer_sent.count == 2 && n2_transfer_sent.num_removed == 1 && n2_transfer_sent.num_modified == 0);

    CHECK(patch_session(mbs_sess, OpenAPI_patch_operation_add, "/mbsServInfo/mbsSessionAmbr", "\"3 Mbps\""));
    CHECK(join_answer.count == 3 && n2_transfer_sent.count == 2);

    join_answer_reset();
    smf_mbs_sess_release(mbs_sess);
}

/* The StatusNotify requests sent: how many name each event */
static struct {
    int tmgi_expiry, terminated;
} status_notify_sent;

bool __wrap_smf_sbi_send_mbs_status_notify(smf_mbs_subsc_t *subsc, ogs_sbi_request_t *request);
bool __wrap_smf_sbi_send_mbs_status_notify(smf_mbs_subsc_t *subsc, ogs_sbi_request_t *request)
{
    if (request->http.content && strstr(request->http.content, "\"MBS_REL_TMGI_EXPIRY\""))
        status_notify_sent.tmgi_expiry++;
    if (request->http.content && strstr(request->http.content, "\"TERMINATED\""))
        status_notify_sent.terminated++;
    return true;
}

/* A TMGI of this MB-SMF that expired at the given time */
static ogs_tmgi_t *expired_tmgi(const char *expiration_time)
{
    ogs_tmgi_t *tmgi = smf_tmgi_allocate(smf_tmgi_gen_expiration_time(60));

    CHECK(tmgi != NULL);
    if (!tmgi) return NULL;
    ogs_free(tmgi->expiration_time);
    tmgi->expiration_time = ogs_strdup(expiration_time);
    return tmgi;
}

/* TS 23.247 V19.3.0 clause 9.1.3.1: "(between MBSF/NEF/AF and MB-SMF) MBS session release due to TMGI expiry;". When a
 * TMGI expires, its sessions are released, the subscribers of MBS_REL_TMGI_EXPIRY are told, and the TMGI is given up; a
 * session whose PCF exchange is going on is released later, and the timer stays at the nearest expiration time. */
static void test_tmgi_expiry_releases_its_sessions(void)
{
    smf_mbs_sess_t *own = make_session(NULL, NULL);     /* broadcast, TMGI allocated with the session */
    smf_mbs_sess_t *live = make_session(NULL, NULL);    /* TMGI not expired */
    smf_mbs_sess_t *shared = NULL, *waiting = NULL;
    ogs_tmgi_t *alone = expired_tmgi("2020-01-01T00:00:00Z");
    ogs_tmgi_t *apart = expired_tmgi("2020-01-01T00:00:00Z");     /* allocated before the session */
    ogs_tmgi_t own_id, alone_id, apart_id, live_id;
    ogs_pool_id_t own_sess_id, shared_sess_id, live_sess_id;
    smf_mbs_sess_create_result_e result;

    CHECK(own && live && alone && apart);
    if (!own || !live || !alone || !apart) return;
    shared = smf_mbs_sess_create(apart, false, NULL, "MULTICAST", NULL, NULL, false, &result);
    CHECK(shared != NULL);
    if (!shared) return;

    own_id = *own->tmgi;
    alone_id = *alone;
    apart_id = *apart;
    live_id = *live->tmgi;
    own_id.mbs_service_id = ogs_strdup(own->tmgi->mbs_service_id);
    alone_id.mbs_service_id = ogs_strdup(alone->mbs_service_id);
    apart_id.mbs_service_id = ogs_strdup(apart->mbs_service_id);
    live_id.mbs_service_id = ogs_strdup(live->tmgi->mbs_service_id);
    ogs_free(own->tmgi->expiration_time);
    own->tmgi->expiration_time = ogs_strdup("2020-01-01T00:00:00Z");
    own_sess_id = own->id;
    shared_sess_id = shared->id;
    live_sess_id = live->id;
    own->pfcp_node = shared->pfcp_node = live->pfcp_node = NULL;

    CHECK(smf_mbs_subsc_add(own, SMF_MBS_EVENT(OpenAPI_mbs_session_event_type_MBS_REL_TMGI_EXPIRY) |
                SMF_MBS_EVENT(OpenAPI_mbs_session_event_type_BROADCAST_DELIVERY_STATUS),
                "http://127.0.91.50:9000/notify", NULL, NULL, NULL) != NULL);
    CHECK(smf_mbs_subsc_add(shared, SMF_MBS_EVENT(OpenAPI_mbs_session_event_type_MBS_REL_TMGI_EXPIRY),
                "http://127.0.91.50:9000/notify", NULL, NULL, NULL) != NULL);
    CHECK(smf_mbs_subsc_add(live, SMF_MBS_EVENT(OpenAPI_mbs_session_event_type_MBS_REL_TMGI_EXPIRY),
                "http://127.0.91.50:9000/notify", NULL, NULL, NULL) != NULL);
    memset(&status_notify_sent, 0, sizeof(status_notify_sent));

    smf_tmgi_expiry_schedule();
    CHECK(smf_tmgi_expiry_scheduled());

    smf_tmgi_expiry_expired();

    /* the sessions of the expired TMGIs are released, each told to its subscribers, the broadcast one also TERMINATED */
    CHECK(smf_mbs_sess_find_by_id(own_sess_id) == NULL);
    CHECK(smf_mbs_sess_find_by_id(shared_sess_id) == NULL);
    CHECK(status_notify_sent.tmgi_expiry == 2 && status_notify_sent.terminated == 1);
    /* the expired TMGIs are given up, with or without a session */
    CHECK(smf_tmgi_find_by_tmgi(&own_id) == NULL);
    CHECK(smf_tmgi_find_by_tmgi(&alone_id) == NULL);
    CHECK(smf_tmgi_find_by_tmgi(&apart_id) == NULL);
    /* the TMGI that has not expired stays, with its session, and the timer waits for it */
    CHECK(smf_mbs_sess_find_by_id(live_sess_id) == live && smf_tmgi_find_by_tmgi(&live_id) == live->tmgi);
    CHECK(smf_tmgi_expiry_scheduled());

    /* a session whose PCF exchange is going on is released once it is over */
    waiting = make_session(NULL, NULL);
    CHECK(waiting != NULL);
    if (waiting) {
        ogs_pool_id_t waiting_id = waiting->id;

        waiting->pfcp_node = NULL;
        ogs_free(waiting->tmgi->expiration_time);
        waiting->tmgi->expiration_time = ogs_strdup("2020-01-01T00:00:00Z");
        waiting->pcf_pending = 1;
        smf_tmgi_expiry_expired();
        CHECK(smf_mbs_sess_find_by_id(waiting_id) == waiting && !waiting->release_triggered);
        CHECK(smf_tmgi_expiry_scheduled());
        waiting->pcf_pending = 0;
        smf_tmgi_expiry_expired();
        CHECK(smf_mbs_sess_find_by_id(waiting_id) == NULL);
    }

    smf_mbs_sess_release(live);
    smf_tmgi_expiry_schedule();
    ogs_free(own_id.mbs_service_id);
    ogs_free(alone_id.mbs_service_id);
    ogs_free(apart_id.mbs_service_id);
    ogs_free(live_id.mbs_service_id);
}

/* The rows of the contact indication and of the Create of the MBS Policy Association, as the MB-SMF acts on them */

/*
 * TS 29.532 V19.3.0 Table 6.2.6.2.4-1: “contactPcfInd | boolean | O | 0..1 | Indicates whether the PCF shall be contacted or not, i.e.: - "true" means that the PCF shall be contacted; and - "false" means that the PCF shall not be contacted. When this attribute is not present, the default value is "false". This attribute may only be present in an MBS Session update request. |” (case 34b92d001c84)
 * An Update with contactPcfInd false does not go to the PCF, also when it has new MBS service information; true does.
 */
static void test_34b92d001c84_a_false_indication_means_that_the_pcf_is_not_contacted(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(serv_info_2_text, area_1_text);
    const char *new_info = "{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9}}}}";

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(smf_mbs_policy_control_configure("true", "reject"));
    mbs_sess->pcf_policy_id = ogs_strdup("42");
    CHECK(!wanted_with(mbs_sess, "/contactPcfInd", "false", NULL, NULL));
    CHECK(!wanted_with(mbs_sess, "/mbsServInfo", new_info, "/contactPcfInd", "false"));
    CHECK(wanted_with(mbs_sess, "/contactPcfInd", "true", NULL, NULL));
    CHECK(smf_mbs_policy_control_configure(NULL, NULL));
    smf_mbs_sess_release(mbs_sess);
}

/*
 * TS 29.532 V19.3.0 Table 6.2.6.2.4-1: “contactPcfInd | boolean | O | 0..1 | Indicates whether the PCF shall be contacted or not, i.e.: - "true" means that the PCF shall be contacted; and - "false" means that the PCF shall not be contacted. When this attribute is not present, the default value is "false". This attribute may only be present in an MBS Session update request. |” (case 6259e482cfad)
 * The indication says whether the PCF is contacted: true gives the Update to the PCF, false does not, and an Update that has no
 * indication and nothing for the PCF (the MBS service area only) does not either.
 */
static void test_6259e482cfad_the_indication_says_whether_the_pcf_is_contacted(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(serv_info_2_text, area_1_text);

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(smf_mbs_policy_control_configure("true", "reject"));
    mbs_sess->pcf_policy_id = ogs_strdup("42");
    CHECK(wanted_with(mbs_sess, "/contactPcfInd", "true", NULL, NULL));
    CHECK(!wanted_with(mbs_sess, "/contactPcfInd", "false", NULL, NULL));
    CHECK(!wanted_with(mbs_sess, "/mbsServiceArea", area_1_text, NULL, NULL));
    CHECK(smf_mbs_policy_control_configure(NULL, NULL));
    smf_mbs_sess_release(mbs_sess);
}

/*
 * TS 29.532 V19.3.0 Table 6.2.6.2.4-1: “contactPcfInd | boolean | O | 0..1 | Indicates whether the PCF shall be contacted or not, i.e.: - "true" means that the PCF shall be contacted; and - "false" means that the PCF shall not be contacted. When this attribute is not present, the default value is "false". This attribute may only be present in an MBS Session update request. |” (case c0e19bf8ed08)
 * An Update with contactPcfInd true is given to the PCF when the session has an MBS Policy Association, and not when the MB-SMF has
 * none or is not set to use a PCF.
 */
static void test_c0e19bf8ed08_a_true_indication_means_that_the_pcf_is_contacted(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(serv_info_2_text, area_1_text);

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(smf_mbs_policy_control_configure("true", "reject"));
    CHECK(!wanted_with(mbs_sess, "/contactPcfInd", "true", NULL, NULL));
    mbs_sess->pcf_policy_id = ogs_strdup("42");
    CHECK(wanted_with(mbs_sess, "/contactPcfInd", "true", NULL, NULL));
    CHECK(smf_mbs_policy_control_configure("false", NULL));
    CHECK(!wanted_with(mbs_sess, "/contactPcfInd", "true", NULL, NULL));
    CHECK(smf_mbs_policy_control_configure(NULL, NULL));
    smf_mbs_sess_release(mbs_sess);
}

/*
 * TS 29.532 V19.3.0 Table 6.2.6.2.4-1: “contactPcfInd | boolean | O | 0..1 | Indicates whether the PCF shall be contacted or not, i.e.: - "true" means that the PCF shall be contacted; and - "false" means that the PCF shall not be contacted. When this attribute is not present, the default value is "false". This attribute may only be present in an MBS Session update request. |” (case 795ff514b9ad)
 * TS 29.532 V19.3.0 Table 6.2.6.2.4-1: “contactPcfInd | boolean | O | 0..1 | Indicates whether the PCF shall be contacted or not, i.e.: - "true" means that the PCF shall be contacted; and - "false" means that the PCF shall not be contacted. When this attribute is not present, the default value is "false". This attribute may only be present in an MBS Session update request. |” (case 795ff514b9ad)
 * The attribute is taken from the Update request of an MBS session: a boolean is applied, a value that is no boolean is an
 * input error, and without the attribute the indication is false (the PCF is not contacted for it).
 */
static void test_795ff514b9ad_the_contact_indication_is_taken_from_the_update_request(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(serv_info_2_text, area_1_text);
    smf_mbs_update_t update;
    const char *detail = NULL;
    OpenAPI_list_t *items;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(smf_mbs_policy_control_configure("true", "reject"));
    mbs_sess->pcf_policy_id = ogs_strdup("42");

    items = OpenAPI_list_create();
    OpenAPI_list_add(items, patch_item(OpenAPI_patch_operation_add, "/contactPcfInd", NULL, "\"yes\""));
    memset(&update, 0, sizeof(update));
    CHECK(smf_mbs_sess_update_check(mbs_sess, items, &update, &detail, true) == SMF_MBS_UPDATE_ERROR_INPUT_PARAMETERS);
    CHECK(detail != NULL && strstr(detail, "contactPcfInd") != NULL);
    free_patch_items(items);

    items = OpenAPI_list_create();
    OpenAPI_list_add(items, patch_item(OpenAPI_patch_operation_add, "/contactPcfInd", NULL, "true"));
    memset(&update, 0, sizeof(update));
    detail = NULL;
    CHECK(smf_mbs_sess_update_check(mbs_sess, items, &update, &detail, false) == SMF_MBS_UPDATE_OK);
    CHECK(mbs_sess->has_contact_pcf_ind && mbs_sess->contact_pcf_ind);
    free_patch_items(items);

    /* an Update without the attribute has no indication: the PCF is not contacted for the area */
    CHECK(!wanted_with(mbs_sess, "/mbsServiceArea", area_1_text, NULL, NULL));
    CHECK(smf_mbs_policy_control_configure(NULL, NULL));
    smf_mbs_sess_release(mbs_sess);
}

/*
 * TS 23.247 V19.3.0 clause 7.1.1.7: “8. If the MB-SMF does not receive the indication that the PCF has to be contacted, the MB-SMF decides whether to interact with the PCF.” (case 90dd42edfd7e)
 * The MB-SMF that received the indication contacts the PCF, and one that did not receive it decides to contact the PCF when the
 * Update has new MBS service information; with neither, the PCF is not contacted.
 */
static void test_90dd42edfd7e_the_mb_smf_contacts_the_pcf_on_the_indication_or_on_its_own_decision(void)
{
    smf_mbs_sess_t *mbs_sess = make_session(serv_info_2_text, area_1_text);
    const char *new_info = "{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9}}}}";

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(smf_mbs_policy_control_configure("true", "reject"));
    mbs_sess->pcf_policy_id = ogs_strdup("42");
    CHECK(wanted_with(mbs_sess, "/contactPcfInd", "true", NULL, NULL));
    CHECK(wanted_with(mbs_sess, "/mbsServInfo", new_info, NULL, NULL));
    CHECK(!wanted_with(mbs_sess, "/mbsServiceArea", area_1_text, NULL, NULL));
    CHECK(smf_mbs_policy_control_configure(NULL, NULL));
    smf_mbs_sess_release(mbs_sess);
}

/*
 * TS 23.247 V19.3.0 clause 9.2.2.1: “At MBS Session establishment the NF Service Consumer, e.g. MB-SMF, requests the creation of a corresponding MBS Policy Association with the PCF by using Npcf_MBSPolicyControl_Create and provides relevant parameters about the MBS Session to the PCF.” (case 002302b75472)
 * The MB-SMF asks for the MBS Policy Association of the session with a POST on the MBS Policies collection of the PCF; the request
 * has the parameters of the session: the MBS session ID, and the MBS service information when the session has it.
 */
static void test_002302b75472_the_mb_smf_requests_the_creation_of_the_association_with_the_session_parameters(void)
{
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();
    ogs_sbi_request_t *request;
    cJSON *json;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    mbs_sess->mbs_serv_info_json = ogs_strdup("{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9}}}}");
    request = smf_npcf_mbspolicycontrol_build_create(mbs_sess, NULL);
    CHECK(request != NULL);
    if (request) {
        CHECK_STR("POST", request->h.method);
        CHECK_STR("npcf-mbspolicycontrol", request->h.service.name);
        CHECK_STR("mbs-policies", request->h.resource.component[0]);
        CHECK(request->h.resource.component[1] == NULL);
        json = cJSON_Parse(request->http.content);
        CHECK(json && cJSON_GetObjectItemCaseSensitive(json, "mbsSessionId") != NULL);
        CHECK(json && cJSON_GetObjectItemCaseSensitive(json, "mbsServInfo") != NULL);
        if (json) cJSON_Delete(json);
        ogs_sbi_request_free(request);
    }
    smf_mbs_sess_release(mbs_sess);
}

/*
 * TS 29.532 V19.3.0 Table 6.2.6.2.4-1: “areaSessionPolicyId | AreaSessionPolicyId | C | 0..1 | This IE shall be present for a location-dependent MBS session if the AF/NEF/MBSF has obtained the Area Session Policy ID from the PCF (see clause 7.1.1.3 of 3GPP TS 23.247 [14]). When present, it shall contain the Area Session Policy ID assigned by the PCF to the location-dependent MBS session. |” (case 401ccc48f6c7)
 * The Create of the association of a location-dependent MBS session has the Area Session Policy ID that the PCF assigned (and the
 * feature that carries it); the one of a session that is not location-dependent has none.
 */
static void test_401ccc48f6c7_the_create_has_the_area_session_policy_id_of_a_location_dependent_session(void)
{
    smf_mbs_sess_t *mbs_sess = new_broadcast_session();
    ogs_sbi_request_t *request;
    cJSON *json, *member;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    mbs_sess->location_dependent = true;
    mbs_sess->area_session_id = 5;
    mbs_sess->has_area_session_policy_id = true;
    mbs_sess->area_session_policy_id = 7;
    request = smf_npcf_mbspolicycontrol_build_create(mbs_sess, NULL);
    CHECK(request != NULL);
    if (request) {
        json = cJSON_Parse(request->http.content);
        member = json ? cJSON_GetObjectItemCaseSensitive(json, "areaSessPolId") : NULL;
        CHECK(cJSON_IsNumber(member) && member->valueint == 7);
        CHECK(json && cJSON_GetObjectItemCaseSensitive(json, "suppFeat") != NULL);
        if (json) cJSON_Delete(json);
        ogs_sbi_request_free(request);
    }
    mbs_sess->location_dependent = false;
    mbs_sess->has_area_session_policy_id = false;
    request = smf_npcf_mbspolicycontrol_build_create(mbs_sess, NULL);
    CHECK(request != NULL);
    if (request) {
        json = cJSON_Parse(request->http.content);
        CHECK(json && cJSON_GetObjectItemCaseSensitive(json, "areaSessPolId") == NULL);
        if (json) cJSON_Delete(json);
        ogs_sbi_request_free(request);
    }
    smf_mbs_sess_release(mbs_sess);
}

int main(void)
{
    /* ogs_app_initialize() initialises the core library itself */
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }
    /* the metrics of the SMF: the UE and the PDU session of the tests below count in them */
    smf_metrics_init();

    test_pick_mbs_service_id();
    test_tmgi_pool_default_holds_a_maximal_request();
    test_tmgi_plmn();
    test_77677b1106fb_4e88de98cac7_nid();
    test_a1a2a6ce3af6_dnn_snssai();
    test_default_s_nssai();
    test_tmgi_index_after_refresh();
    test_tmgi_kept_after_release();
    test_tmgi_validity();
    test_create_outcomes();
    test_ee006c1217ed_location_dependent_parts_use_different_ssm();
    test_own_service_area();
    test_reduced_area_is_used();
    test_tac_spelling_is_not_significant();
    test_reduced_area_cells();
    test_97fd51f847b3_nr_red_cap_ue_info_model();
    test_nr_red_cap_ue_info_n2();
    test_context_status_notification_response_model();
    test_cde3d39040c2_fsa_id_list();
    test_87a4403da91e_fsa_ids_from_configuration();
    test_7aa3b372431f_7ef87193ede2_foreign_tmgi();
    test_24e53bf210ef_a_configured_tmgi_is_accepted_without_allocation();
    test_33237fddcb41_fsa_id_pattern();
    test_99fee8bbaf22_context_create_optional_ids();
    test_08fd4dae9294_the_broadcast_context_is_created_by_a_post_to_the_contexts_collection();
    test_date_time();
    test_ssm_addresses_are_ip_addresses();
    test_create_with_an_ssm_prefix_is_refused();
    test_create_with_an_mbs_session_id_without_tmgi_nor_ssm_is_refused();
    test_7ba40fb27217_note_1_one_of_the_session_id_and_the_tmgi_request_is_there_and_both_only_for_a_ssm();
    test_9c52423ca8db_the_mb_smf_holds_800_groups();
    test_bd2f9f35ad1f_the_bit_rates_of_uhd_video_reach_the_ng_ran_and_the_mb_upf();
    test_status_subscription_to_a_location_dependent_session_names_its_area();
    test_mbs_session_found_by_its_ssm();
    test_service_info_validity();
    test_flow_description_restrictions();
    test_3aa7b98e1c79_6628b9c675f6_per_flow_user_plane();
    test_requested_arp();
    test_966d79a8a4ae_the_reservation_priority_of_the_media_component_gives_the_arp();
    test_requested_flow_bit_rates();
    test_media_component_takes_its_qos_from_mbs_qos_req();
    test_enforced_bit_rates();
    test_json_patch();
    test_1f974b9d142b_c9f111c36592_7c5120777959_967fda57a084_update();
    test_flow_sdf_filters();
    test_representation_leaves_out_write_only_attributes();
    test_update_reduced_area();
    test_amf_entries();
    test_e298181fc24a_the_status_notify_is_marked_as_a_callback();
    test_6d3e886c0400_8ca2c08a8c1d_bd1319d5420b_d5b5ef68dbd4_f3761da97e03_status_subscription();
    test_tmgi_expiry_releases_its_sessions();
    test_amf_answer();
    test_ca1bc2205360_shared_ngu_tunnel_of_a_broadcast_session();
    test_f5f0129401a1_d753311a0033_transport_requests();
    test_transport_request_bound();
    test_release_response_transfer();
    test_f0afd6b1ecc8_1c9a3c08412c_4ac9dbca4e7d_58040ef1e93c_cbd578ed65d7_26e09d4650f8_b79804439d94_037a05d728a4_unicast_tunnel_modification();
    test_8632d3b0fc34_drop_until_dl_tunnels();
    test_4fc67beaf008_5c79932cf5a6_56bb631d557b_e0c55ae6718d_13df8cc1b82d_c0567f25b731_54c8f40b3bea_7fa58eb3d015_deactivation_stops_forwarding();
    test_98d31e9d77ec_64d18c7eeda2_context_update_request();
    test_f41844233143_shared_delivery_of_a_multicast_session();
    test_context_update_takes_the_part_of_its_area_session_id();
    test_a0bc91b02cfd_the_distribution_setup_response_gives_the_areas_of_the_session();
    test_context_update_answer_keeps_a_c_teid_of_32_bits();
    test_cb80855b9e2a_multicast_n2_message_transfer();
    test_multicast_qos_update_transfer();
    test_b7c8d49440d6_multicast_area_update_goes_to_the_amfs();
    test_activity_status_is_taken_with_the_update();
    test_multicast_session_created_without_activity_status_is_active();
    test_refused_apply_action_is_sent_once_more();
    test_df607e5111ab_a_removal_that_the_mb_upf_refused_is_retained_and_sent_again();
    test_57c804c9f21f_multicast_area_update_goes_to_the_joined_ues();
    test_activation_goes_once_to_each_joined_pdu_session();
    test_activation_sets_up_a_deactivated_user_plane();
    test_activation_reaches_only_the_deactivated_user_planes();
    test_join_with_qos_operations_is_answered_with_them();
    test_reachability_goes_to_the_amf_of_each_ue();
    test_9291d67a1b94_ab6cd3bfadf4_the_reachability_request_gives_the_mbs_service_area();
    test_location_dependent_join_takes_the_part_of_the_ue();
    test_bcef8dcd9ec0_a_ue_outside_the_area_of_a_local_session_is_refused_the_join();
    test_6179cbcf8a36_the_join_of_a_location_dependent_session_subscribes_all_its_areas();
    test_6179cbcf8a36_the_join_of_a_local_session_subscribes_its_area();
    test_6179cbcf8a36_the_service_area_update_updates_the_subscription_of_the_area_of_interest();
    test_935f09030f9e_a_ue_that_left_all_areas_is_removed_after_the_grace_period();
    test_935f09030f9e_a_ue_that_left_the_area_of_a_local_session_is_removed_after_the_grace_period();
    test_multicast_qos_update_goes_to_the_amfs();
    test_mbs_comm_notification();
    test_local_ingress_tunnel_choose();
    test_5805ff611607_ip_multicast_addressing_info_layout();
    test_77677b1106fb_fcff5261b324_tmgi_octets();
    test_find_by_tmgi_ignores_the_case_of_the_service_id();
    test_notification_routing();
    test_ngu_failure_indication();
    test_session_tnl_info_arms();
    test_64d18c7eeda2_ngran_failure_events();
    test_amf_change_event();
    test_node_report();
    test_establishment_without_answer();
    test_sbi_transactions_go_with_the_session();
    test_0a0ada690b43_d871f37873ef_a2174bed8417_72bf4fc6ae6e_906914f55cfc_4d9957743738_restoration_request();
    test_a48a76df9c63_area_session_id_in_establishment();
    test_changes_during_restoration();
    test_apply_action_drop();
    test_relocation();
    test_multicast_transport_information_answer();
    test_node_report_several_peers();
    test_session_report_request();
    test_bc611374a04e_20ec79dbc58c_4438111d1461_ad4ec137c460_mbs_charging_urr();
    test_usage_reports();
    test_query_all_urrs();
    test_local_ingress_tunnel_answer();
    test_first_context_create_is_asked_again();
    test_amf_context_lost();
    test_no_ngap_signalling_ind_in_request();
    test_88cc8b830cfd_amf_takeover();
    test_amf_alternative_from_nrf();
    test_amf_set_id_has_ten_bits();
    test_1dfc6f56ec12_the_amf_is_discovered_for_a_tai_of_the_service_area();
    test_1dfc6f56ec12_a_tai_that_no_amf_of_the_session_serves_gets_a_create();
    test_1dfc6f56ec12_a_tai_that_no_amf_serves_is_not_asked_for_again();
    test_1dfc6f56ec12_the_new_service_area_gets_the_amfs_that_serve_it();
    test_b6bf2313085c_the_amfs_outside_the_new_service_area_are_released();
    test_1dfc6f56ec12_a_create_for_another_tai_that_fails_keeps_the_session();
    test_9f3c124ab999_the_creates_of_the_amfs_that_serve_the_area_go_out_in_parallel();
    test_9f3c124ab999_the_other_tais_of_the_area_are_asked_together_and_an_unlisted_tai_by_discovery();
    test_9f3c124ab999_the_creates_to_the_chosen_amfs_are_requests_of_their_own_to_each_instance();
    test_mb_upf_selection();
    test_50541ee9eb58_mb_upf_is_selected_by_the_service_area();
    test_7ba40fb27217_a89ff14a84fb_mb_upf_selection_by_service_area();
    test_7ba40fb27217_the_mb_upfs_that_serve_the_whole_area();
    test_0ba1128ca3ca_mbs_policy_control_config();
    test_npcf_mbspolicycontrol_messages();
    test_17086d750472_208316a7279c_45627c03d488_mbs_pcf_classify();
    test_68a9af2222f6_a6b377930429_e8a02b7d782a_d7f3c9cfe0a0_24d45c685c3e_bf838b7df7d5_b40ceb2f58eb_0ca6996498ec_f530d3e1e1b3_af58fda20ab4_b4a198bb10d3_0396391c690c_mbs_pcf_create_request();
    test_area_session_policy_id();
    test_3e51f0c4c4d3_a00ffb3c7884_e08cd0b9dbaf_associated_session_id();
    test_intended_service_area();
    test_2349af78bb4a_291ed2f61516_7fadbae3253b_8aff7e79d1f8_ab344dec3a29_mbs_pcf_update();
    test_34b92d001c84_a_false_indication_means_that_the_pcf_is_not_contacted();
    test_6259e482cfad_the_indication_says_whether_the_pcf_is_contacted();
    test_c0e19bf8ed08_a_true_indication_means_that_the_pcf_is_contacted();
    test_795ff514b9ad_the_contact_indication_is_taken_from_the_update_request();
    test_90dd42edfd7e_the_mb_smf_contacts_the_pcf_on_the_indication_or_on_its_own_decision();
    test_002302b75472_the_mb_smf_requests_the_creation_of_the_association_with_the_session_parameters();
    test_401ccc48f6c7_the_create_has_the_area_session_policy_id_of_a_location_dependent_session();
    test_be059d2097c4_mbs_pcf_release_continue();
    test_mbs_data_answer_in_every_session_state();
    test_mbs_data_answer_failed_or_late();
    test_mbs_data_subscription_request();
    test_sm_data_subscription_monitored_uri();
    test_96295fd0155a_mbs_data_get_has_no_undefined_query_parameter();
    test_mbs_data_subscribes_after_the_fetch();
    test_mbs_data_subscription_not_made();
    test_mbs_data_subscription_answer_after_the_session();
    test_mbs_data_change_notification();
    test_mbs_data_subscription_goes_with_the_last_session();
    test_refused_join_keeps_the_pdu_session();
    test_refused_join_in_a_request_of_several_tmgis();
    test_pdu_session_is_used_after_a_refused_join();
    test_be39466b7c7d_97a3139cff41_join_gives_the_service_area();
    test_join_more_mbs_sessions_than_a_pdu_session_takes();
    test_join_of_a_broadcast_session_is_rejected();
    test_setup_transfer_names_the_joined_mbs_sessions();
    test_syntactically_incorrect_qos_rules_are_treated_as_not_present();
    test_syntactically_incorrect_qos_flow_descriptions_are_treated_as_not_present();
    test_rejected_request_applies_the_leaves_and_no_join();
    test_mbs_chf_config();
    test_mbs_chf_classify();
    test_2fe696366072_32a08739cb0f_6e8c0ea8475a_7c57cc2607c0_c304b8820fd4_d349ce2aeb3a_d77816e2d1a1_mbs_chf_create_release();
    test_mbs_chf_update();
    test_7972570cf296_f0951780b0d2_mbs_chf_service_area();
    test_mbs_chf_feature_negotiation();
    test_mbs_chf_create_failures();
    test_mbs_chf_charging_id();
    test_mbs_chf_abort_and_release();
    test_mbs_chf_wiring();
    test_mbs_chf_off();

    smf_metrics_final();

    printf("smf-mbs: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
