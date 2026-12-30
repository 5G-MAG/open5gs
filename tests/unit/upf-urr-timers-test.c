/*
 * Unit test of the timers of the URRs of a UPF session: the timers of a URR end when the URR is removed, and those of all the
 * URRs when the rules of the session go with a request that is refused. A timer that goes on sends the Usage Report of a URR
 * that does not exist, or restarts the period of the URR of another PFCP session that has got its memory.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test upf-urr-timers`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-pfcp.h"
#include "ogs-gtp.h"
#include "ogs-sbi.h"
#include "context.h"
#include "metrics.h"
#include "n4-handler.h"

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
    "    ue: 1024\n"
    "upf:\n"
    "  pfcp:\n"
    "    server:\n"
    "      - address: 127.0.0.7\n"
    "  gtpu:\n"
    "    server:\n"
    "      - address: 127.0.0.7\n"
    "  session:\n"
    "    - subnet: 10.45.0.0/16\n"
    "      gateway: 10.45.0.1\n"
    "    - subnet: 2001:db8:cafe::/48\n"
    "      gateway: 2001:db8:cafe::1\n";

static int upf_context_setup(void)
{
    char dir[] = "/tmp/upf-urr-timers-test-XXXXXX";
    char path[96];
    FILE *fp;
    const char *argv[] = { "upf-urr-timers", "-c", path, NULL };

    if (!mkdtemp(dir)) return OGS_ERROR;
    snprintf(path, sizeof(path), "%s/upf.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return OGS_ERROR;
    fputs(test_config, fp);
    fclose(fp);

    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) return OGS_ERROR;
    unlink(path);
    rmdir(dir);

    if (ogs_app_parse_local_conf("upf") != OGS_OK) return OGS_ERROR;
    upf_metrics_init();
    ogs_gtp_context_init(OGS_MAX_NUM_OF_GTPU_RESOURCE);
    ogs_pfcp_context_init();
    ogs_sbi_context_init(OpenAPI_nf_type_UPF);
    upf_context_init();
    if (ogs_gtp_context_parse_config("upf", "smf") != OGS_OK) return OGS_ERROR;
    if (ogs_pfcp_context_parse_config("upf", "smf") != OGS_OK) return OGS_ERROR;
    if (ogs_sbi_context_parse_config("upf", "nrf", "scp") != OGS_OK) return OGS_ERROR;
    if (upf_context_parse_config() != OGS_OK) return OGS_ERROR;
    if (ogs_pfcp_ue_pool_generate() != OGS_OK) return OGS_ERROR;
    return OGS_OK;
}

static upf_sess_t *session(uint64_t seid)
{
    ogs_pfcp_f_seid_t f_seid;

    memset(&f_seid, 0, sizeof(f_seid));
    f_seid.seid = seid;
    f_seid.ipv4 = 1;
    f_seid.addr = htobe32(0x7f000001);
    return upf_sess_add(&f_seid);
}

/* a URR that reports by the three timers that the UPF runs, which a Create URR with them starts */
static ogs_pfcp_urr_t *timed_urr(upf_sess_t *sess)
{
    ogs_pfcp_urr_t *urr = ogs_pfcp_urr_add(&sess->pfcp);

    CHECK(urr != NULL);
    if (!urr)
        return NULL;
    urr->rep_triggers.time_threshold = 1;
    urr->time_threshold = 60;
    urr->rep_triggers.time_quota = 1;
    urr->time_quota = 60;
    urr->rep_triggers.quota_validity_time = 1;
    urr->quota_validity_time = 60;
    upf_sess_urr_acc_timers_setup(sess, urr);
    return urr;
}

static bool has_timers(upf_sess_t *sess, const ogs_pfcp_urr_t *urr)
{
    return sess->urr_acc[urr->id - 1].t_time_threshold || sess->urr_acc[urr->id - 1].t_time_quota ||
            sess->urr_acc[urr->id - 1].t_validity_time;
}

/*
 * TS 29.244 V19.6.0 clause 5.2.2.3.1: "When being instructed to remove a URR or the last PDR associated to a URR, the UP function
 * shall stop its ongoing measurements for the URR". The timers of the others go on, and so it is for an id that no URR has.
 */
static void test_the_timers_of_a_removed_urr_end(void)
{
    upf_sess_t *sess = session(1);
    ogs_pfcp_urr_t *removed = NULL, *kept = NULL;

    CHECK(sess != NULL);
    if (!sess)
        return;

    removed = timed_urr(sess);
    kept = timed_urr(sess);
    CHECK(removed && kept && removed != kept);
    if (!removed || !kept)
        return;
    CHECK(has_timers(sess, removed));
    CHECK(sess->urr_acc[removed->id - 1].t_time_threshold && sess->urr_acc[removed->id - 1].t_time_quota &&
            sess->urr_acc[removed->id - 1].t_validity_time);

    upf_sess_urr_acc_timers_stop(sess, 0);
    upf_sess_urr_acc_timers_stop(sess, OGS_MAX_NUM_OF_URR + 1);
    CHECK(has_timers(sess, removed) && has_timers(sess, kept));

    upf_sess_urr_acc_timers_stop(sess, removed->id);
    CHECK(!has_timers(sess, removed));
    CHECK(has_timers(sess, kept));

    /* the rules of the session go with a request that is refused */
    upf_sess_urr_acc_remove_all(sess);
    CHECK(!has_timers(sess, kept));

    upf_sess_remove(sess);
}

/*
 * TS 29.244 V19.6.0 clause 5.2.2.3.1: "When being instructed to remove a URR or the last PDR associated to a URR, the UP function
 * shall stop its ongoing measurements for the URR and include a Usage Report in the PFCP Session Modification Response or in an
 * additional PFCP Session Report Request if there are non-null measurements to report for the URR." The volume of a URR that has
 * measured nothing is not reported, nor is a URR that the session does not have, and what was reported is not reported again.
 */
static void test_the_usage_of_a_removed_urr_is_reported(void)
{
    upf_sess_t *sess = session(2);
    ogs_pfcp_urr_t *measured = NULL, *idle = NULL;
    ogs_pfcp_tlv_remove_urr_t remove;
    ogs_pfcp_user_plane_report_t usage;

    CHECK(sess != NULL);
    if (!sess)
        return;
    measured = ogs_pfcp_urr_add(&sess->pfcp);
    idle = ogs_pfcp_urr_add(&sess->pfcp);
    CHECK(measured && idle);
    if (!measured || !idle)
        return;
    measured->meas_method = OGS_PFCP_MEASUREMENT_METHOD_VOLUME;
    idle->meas_method = OGS_PFCP_MEASUREMENT_METHOD_VOLUME;
    sess->urr_acc[measured->id - 1].total_octets = 3000;
    sess->urr_acc[measured->id - 1].dl_octets = 2000;
    sess->urr_acc[measured->id - 1].ul_octets = 1000;

    memset(&usage, 0, sizeof(usage));
    memset(&remove, 0, sizeof(remove));
    remove.presence = remove.urr_id.presence = 1;

    /* no URR of that id, and no URR ID at all */
    remove.urr_id.u32 = 77;
    upf_n4_report_removed_urr(sess, &remove, &usage);
    CHECK(usage.num_of_usage_report == 0);
    remove.urr_id.presence = 0;
    upf_n4_report_removed_urr(sess, &remove, &usage);
    CHECK(usage.num_of_usage_report == 0);
    remove.urr_id.presence = 1;

    /* nothing measured */
    remove.urr_id.u32 = idle->id;
    upf_n4_report_removed_urr(sess, &remove, &usage);
    CHECK(usage.num_of_usage_report == 0);

    /* what the URR has measured, with the trigger TERMR */
    remove.urr_id.u32 = measured->id;
    upf_n4_report_removed_urr(sess, &remove, &usage);
    CHECK(usage.num_of_usage_report == 1);
    CHECK(usage.type.usage_report);
    CHECK(usage.usage_report[0].id == measured->id);
    CHECK(usage.usage_report[0].rep_trigger.termination_report == 1);
    CHECK(usage.usage_report[0].vol_measurement.total_volume == 3000);
    CHECK(usage.usage_report[0].vol_measurement.downlink_volume == 2000);
    CHECK(usage.usage_report[0].vol_measurement.uplink_volume == 1000);

    /* what was reported is not reported again */
    upf_n4_report_removed_urr(sess, &remove, &usage);
    CHECK(usage.num_of_usage_report == 1);

    upf_sess_remove(sess);
}

/* What a function leaves on the stack is not zero */
static void __attribute__((noinline)) fill_stack(void)
{
    volatile uint8_t octets[4096];
    size_t i;

    for (i = 0; i < sizeof(octets); i++)
        octets[i] = 0xff;
}

/* A CP F-SEID that the UPF has is found again, whatever the stack holds: the key of the table has the padding of its structure,
 * which the hash compares, set to zero; no other PFCP session is made for it. */
static void test_session_of_a_cp_f_seid(void)
{
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));
    ogs_pfcp_tlv_f_seid_t *cp_f_seid = &message->pfcp_session_establishment_request.cp_f_seid;
    upf_mbs_sess_t *mbs_sess[2];
    ogs_pfcp_f_seid_t f_seid;
    upf_sess_t *sess[2];
    int i, before = ogs_list_count(&upf_self()->sess_list), before_mbs = ogs_list_count(&upf_self()->upf_mbs_sess_list);

    cp_f_seid->presence = 1;
    cp_f_seid->data = &f_seid;
    cp_f_seid->len = 13;
    memset(&f_seid, 0, sizeof(f_seid));
    f_seid.ipv4 = 1;
    f_seid.addr = inet_addr("127.0.0.4");
    for (i = 0; i < 2; i++) {
        f_seid.seid = htobe64(100);
        fill_stack();
        sess[i] = upf_sess_add_by_message(message);
        f_seid.seid = htobe64(101);
        fill_stack();
        mbs_sess[i] = upf_mbs_sess_add_by_message(message);
    }
    CHECK(sess[0] && sess[0] == sess[1] && ogs_list_count(&upf_self()->sess_list) == before + 1);
    CHECK(mbs_sess[0] && mbs_sess[0] == mbs_sess[1] && ogs_list_count(&upf_self()->upf_mbs_sess_list) == before_mbs + 1);
    if (sess[0])
        upf_sess_remove(sess[0]);
    if (mbs_sess[0])
        upf_mbs_sess_remove(mbs_sess[0]);
    ogs_free(message);
}

/* Two SMFs may give the same SEID: each PFCP session is found by its whole CP F-SEID, and the end of one leaves the other.
 * TS 29.244 V19.6.0 clause 5.6.2: “The SEID uniquely identifies a PFCP session at an IP address of a PFCP entity.” */
static void test_same_seid_of_two_smfs(void)
{
    ogs_pfcp_f_seid_t one, two, key;
    upf_sess_t *first, *second;

    memset(&one, 0, sizeof(one));
    one.seid = 77;
    one.ipv4 = 1;
    one.addr = htobe32(0x7f000005);
    two = one;
    two.addr = htobe32(0x7f000006);
    first = upf_sess_add(&one);
    second = upf_sess_add(&two);
    CHECK(first && second && first != second);
    key = one;
    CHECK(upf_sess_find_by_smf_n4_f_seid(&key) == first);
    key = two;
    CHECK(upf_sess_find_by_smf_n4_f_seid(&key) == second);
    if (first)
        upf_sess_remove(first);
    key = two;
    CHECK(upf_sess_find_by_smf_n4_f_seid(&key) == second);
    key = one;
    CHECK(upf_sess_find_by_smf_n4_f_seid(&key) == NULL);
    if (second)
        upf_sess_remove(second);
}

/* A PFCP Session Establishment Request whose CP F-SEID is that of a PFCP session of the other kind, a PDU session for an MBS session or the
 * other way round, gets no session: the request is refused, and the session that has the CP F-SEID is not written.
 * TS 29.244 V19.6.0 clause 5.6.2: “The SEID uniquely identifies a PFCP session at an IP address of a PFCP entity.” */
static void test_cp_f_seid_of_the_other_kind(void)
{
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));
    ogs_pfcp_tlv_f_seid_t *cp_f_seid = &message->pfcp_session_establishment_request.cp_f_seid;
    ogs_pfcp_f_seid_t f_seid;
    upf_sess_t *sess;
    upf_mbs_sess_t *mbs_sess;

    cp_f_seid->presence = 1;
    cp_f_seid->data = &f_seid;
    cp_f_seid->len = 13;
    memset(&f_seid, 0, sizeof(f_seid));
    f_seid.ipv4 = 1;
    f_seid.addr = inet_addr("127.0.0.8");

    f_seid.seid = htobe64(120);
    mbs_sess = upf_mbs_sess_add_by_message(message);
    CHECK(mbs_sess != NULL);
    f_seid.seid = htobe64(120);
    CHECK(upf_sess_add_by_message(message) == NULL);
    if (mbs_sess)
        upf_mbs_sess_remove(mbs_sess);

    f_seid.seid = htobe64(121);
    sess = upf_sess_add_by_message(message);
    CHECK(sess != NULL);
    f_seid.seid = htobe64(121);
    CHECK(upf_mbs_sess_add_by_message(message) == NULL);
    f_seid.seid = htobe64(121);
    CHECK(upf_sess_add_by_message(message) == sess);
    if (sess)
        upf_sess_remove(sess);
    ogs_free(message);
}

/* A PFCP session that is established again with another PDU session type keeps no UE IP address of the type that it had: the one that was
 * freed is forgotten, and is not freed a second time with the session. */
static void test_another_session_type(void)
{
    upf_sess_t *sess = session(88);
    ogs_pfcp_pdr_t pdr;

    memset(&pdr, 0, sizeof(pdr));
    pdr.ue_ip_addr_len = sizeof(pdr.ue_ip_addr);
    pdr.ue_ip_addr.ipv4 = 1;
    pdr.ue_ip_addr.ipv6 = 1;
    CHECK(sess != NULL);
    if (!sess)
        return;
    CHECK(upf_sess_set_ue_ip(sess, OGS_PDU_SESSION_TYPE_IPV4V6, &pdr) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    CHECK(sess->ipv4 && sess->ipv6);
    CHECK(upf_sess_set_ue_ip(sess, OGS_PDU_SESSION_TYPE_IPV4, &pdr) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    CHECK(sess->ipv4 && !sess->ipv6);
    CHECK(upf_sess_set_ue_ip(sess, OGS_PDU_SESSION_TYPE_IPV6, &pdr) == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    CHECK(!sess->ipv4 && sess->ipv6);
    upf_sess_remove(sess);
}

int main(void)
{
    /* ogs_app_initialize() initialises the core library itself */
    if (upf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the UPF context\n");
        return 2;
    }

    test_the_timers_of_a_removed_urr_end();
    test_the_usage_of_a_removed_urr_is_reported();
    test_session_of_a_cp_f_seid();
    test_same_seid_of_two_smfs();
    test_cp_f_seid_of_the_other_kind();
    test_another_session_type();

    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
