/*
 * Unit test of what an MB-SMF of an MB-SMF set sends when it takes over the PFCP session of an MBS session: the Node ID and the
 * CP F-SEID of the Session Modification Request, and the answer to the report of the MB-UPF that moves the session to it.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test smf-mbs-takeover`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-pfcp.h"
#include "ogs-gtp.h"
#include "ogs-sbi.h"
#include "context.h"
#include "n4mb-build.h"
#include "n4mb-handler.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

/* The SBI server is only configured here (no socket is opened); the services and addresses come from it. */
static const char *test_config =
    "logger:\n"
    "  level: error\n"
    "global:\n"
    "  max:\n"
    "    ue: 1024\n"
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
    "  info:\n"
    "    - s_nssai:\n"
    "        - sst: 1\n"
    "          dnn:\n"
    "            - internet\n"
    "      tai:\n"
    "        - plmn_id:\n"
    "            mcc: 001\n"
    "            mnc: 01\n"
    "          tac: 1\n";

static int smf_context_setup(void)
{
    char dir[] = "/tmp/smf-mbs-takeover-test-XXXXXX";
    char path[96];
    FILE *fp;
    const char *argv[] = { "smf-mbs-takeover", "-c", path, NULL };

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
    /* the address of the PFCP socket of the SMF, which its Node ID and CP F-SEID have (the SMF takes it when it opens the socket) */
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

static smf_mbs_sess_t *make_session(void)
{
    ogs_tmgi_t *tmgi = smf_tmgi_allocate(smf_tmgi_gen_expiration_time(60));

    if (!tmgi) return NULL;
    return smf_mbs_sess_create(tmgi, true, NULL, "BROADCAST", NULL, NULL, false, NULL);
}

/* this MB-SMF is 127.0.0.4 (pfcp.server of the configuration) */
static bool is_this_mb_smf(const ogs_pfcp_tlv_node_id_t *ie)
{
    const ogs_pfcp_node_id_t *node_id = ie->data;

    return ie->presence && node_id && ie->len == 1 + OGS_IPV4_LEN &&
        node_id->type == OGS_PFCP_NODE_ID_IPV4 && node_id->addr == inet_addr("127.0.0.4");
}

static bool is_the_cp_f_seid_of(const ogs_pfcp_tlv_f_seid_t *ie, uint64_t seid)
{
    const ogs_pfcp_f_seid_t *f_seid = ie->data;

    return ie->presence && f_seid && f_seid->ipv4 && !f_seid->ipv6 && f_seid->addr == inet_addr("127.0.0.4") &&
        be64toh(f_seid->seid) == seid;
}

/*
 * The Session Modification Request of an MB-SMF of the set that takes the control of the PFCP session carries its own Node ID, the
 * unique identifier of the new MB-SMF, and the CP F-SEID that it assigns; a request of an MB-SMF that does not take over carries
 * neither.
 *
 * TS 29.244 V19.6.0 clause 7.5.4.1: “This IE shall be present if a new SMF in an SMF Set, with one PFCP association per SMF and UPF, or a new MB-SMF in an MB-SMF Set, with one PFCP association per MB-SMF and MB-UPF (see clause 5.22.3), takes over the control of the PFCP session.”
 * TS 29.244 V19.6.0 clause 7.5.4.1: “When present, it shall contain the unique identifier of the new SMF or MB-SMF.”
 */
static void test_da258c8b12a3_the_modification_of_a_takeover_carries_the_node_id_of_the_new_mb_smf(void)
{
    smf_mbs_sess_t *mbs_sess = make_session();
    smf_n4mb_modification_t mod;
    ogs_pfcp_message_t *message;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    memset(&mod, 0, sizeof(mod));
    mod.takeover = true;
    message = parsed(smf_n4mb_build_session_modification_request(mbs_sess, &mod),
            OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE);
    CHECK(message != NULL);
    if (message) {
        CHECK(is_this_mb_smf(&message->pfcp_session_modification_request.node_id));
        CHECK(is_the_cp_f_seid_of(&message->pfcp_session_modification_request.cp_f_seid, mbs_sess->smf_n4mb_seid));
        ogs_pfcp_message_free(message);
    }

    mod.takeover = false;
    mod.query_all_urrs = true;          /* a request that is not a takeover has something else to say */
    message = parsed(smf_n4mb_build_session_modification_request(mbs_sess, &mod),
            OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE);
    CHECK(message != NULL);
    if (message) {
        CHECK(!message->pfcp_session_modification_request.node_id.presence);
        CHECK(!message->pfcp_session_modification_request.cp_f_seid.presence);
        ogs_pfcp_message_free(message);
    }
}

/*
 * The Node ID of the Session Modification Request of a takeover is the one of the MB-SMF itself: its address as the Node ID the
 * UPF knows its association by.
 *
 * TS 29.244 V19.6.0 clause 7.5.4.1: “When present, it shall contain the unique identifier of the new SMF or MB-SMF.”
 */
static void test_aa8d0589d11f_the_node_id_of_the_takeover_is_the_one_of_the_mb_smf_itself(void)
{
    smf_mbs_sess_t *mbs_sess = make_session();
    smf_n4mb_modification_t mod;
    ogs_pfcp_message_t *message;
    ogs_pfcp_node_id_t own;
    int len = 0;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    CHECK(ogs_pfcp_sockaddr_to_node_id(&own, &len) == OGS_OK);
    memset(&mod, 0, sizeof(mod));
    mod.takeover = true;
    message = parsed(smf_n4mb_build_session_modification_request(mbs_sess, &mod),
            OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE);
    CHECK(message != NULL);
    if (message) {
        const ogs_pfcp_tlv_node_id_t *ie = &message->pfcp_session_modification_request.node_id;

        CHECK(ie->presence && ie->len == len && ie->data && memcmp(ie->data, &own, len) == 0);
        ogs_pfcp_message_free(message);
    }
}

/*
 * The MB-SMF that takes the PFCP session over from a report of the MB-UPF answers with the CP F-SEID that it assigned, and its Node ID.
 * The MB-UPF names the session by the CP F-SEID of the previous MB-SMF in the Old CP F-SEID of a report with the SEID 0.
 *
 * TS 29.244 V19.6.0 clause 7.5.9.1: “When present, it shall be set to the Node ID of the SMF or MB-SMF that has taken over the control of the PFCP session, i.e. that SMF or MB-SMF has assigned the CP F-SEID.”
 */
static void test_debe79298ded_the_answer_of_the_mb_smf_that_took_over_has_its_node_id_and_cp_f_seid(void)
{
    smf_mbs_sess_t *mbs_sess = make_session();
    ogs_pfcp_message_t *message;
    ogs_pfcp_session_report_request_t report;
    ogs_pfcp_f_seid_t old_cp_f_seid;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    message = parsed(ogs_pfcp_build_session_report_response_takeover(OGS_PFCP_SESSION_REPORT_RESPONSE_TYPE,
                OGS_PFCP_CAUSE_REQUEST_ACCEPTED, mbs_sess->smf_n4mb_seid), OGS_PFCP_SESSION_REPORT_RESPONSE_TYPE);
    CHECK(message != NULL);
    if (message) {
        const ogs_pfcp_session_report_response_t *rsp = &message->pfcp_session_report_response;

        CHECK(rsp->cause.presence && rsp->cause.u8 == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
        CHECK(is_this_mb_smf(&rsp->node_id));
        CHECK(is_the_cp_f_seid_of(&rsp->cp_f_seid, mbs_sess->smf_n4mb_seid));
        ogs_pfcp_message_free(message);
    }

    /* the session the Old CP F-SEID names is the one of this MB-SMF; a SEID that is no session of it, and no Old CP F-SEID, name none */
    memset(&report, 0, sizeof(report));
    CHECK(smf_n4mb_find_session_to_take_over(&report) == NULL);

    memset(&old_cp_f_seid, 0, sizeof(old_cp_f_seid));
    old_cp_f_seid.ipv4 = 1;
    old_cp_f_seid.addr = inet_addr("127.0.0.9");
    old_cp_f_seid.seid = htobe64(mbs_sess->smf_n4mb_seid);
    report.old_cp_f_seid.presence = 1;
    report.old_cp_f_seid.data = &old_cp_f_seid;
    report.old_cp_f_seid.len = 1 + sizeof(uint64_t) + OGS_IPV4_LEN;
    CHECK(smf_n4mb_find_session_to_take_over(&report) == mbs_sess);

    old_cp_f_seid.seid = htobe64(mbs_sess->smf_n4mb_seid + 1000);
    CHECK(smf_n4mb_find_session_to_take_over(&report) == NULL);
}

int main(void)
{
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_da258c8b12a3_the_modification_of_a_takeover_carries_the_node_id_of_the_new_mb_smf();
    test_aa8d0589d11f_the_node_id_of_the_takeover_is_the_one_of_the_mb_smf_itself();
    test_debe79298ded_the_answer_of_the_mb_smf_that_took_over_has_its_node_id_and_cp_f_seid();

    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
