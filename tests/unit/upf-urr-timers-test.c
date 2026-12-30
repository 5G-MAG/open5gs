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
    "      gateway: 10.45.0.1\n";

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
    return OGS_OK;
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
    ogs_pfcp_f_seid_t f_seid;
    upf_sess_t *sess = NULL;
    ogs_pfcp_urr_t *removed = NULL, *kept = NULL;

    memset(&f_seid, 0, sizeof(f_seid));
    f_seid.seid = 1;
    f_seid.ipv4 = 1;
    f_seid.addr = htobe32(0x7f000001);
    sess = upf_sess_add(&f_seid);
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

int main(void)
{
    /* ogs_app_initialize() initialises the core library itself */
    if (upf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the UPF context\n");
        return 2;
    }

    test_the_timers_of_a_removed_urr_end();

    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
