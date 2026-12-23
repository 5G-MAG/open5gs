/*
 * Unit tests of the answers of the subscriber of an MBS status subscription to the StatusNotify of the MB-SMF
 * (src/smf/mbs-subsc.c). Functions that take their input as arguments: neither a peer nor a running SMF is needed.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test smf-mbs-notify`.
 */

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-pfcp.h"
#include "ogs-gtp.h"
#include "ogs-sbi.h"
#include "context.h"
#include "n4mb-build.h"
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
#include "mbs-charging.h"
#include "mbs-pcf.h"
#include "mbs-pcc.h"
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


/* A configuration that gives the SMF context what the MBS functions read: two tracking areas of two
 * PLMNs (the first listed is 001/01), one slice. No socket is opened. */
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
    "  mbsAcceptForeignTmgi: true\n"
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



static smf_mbs_sess_t *make_session(void)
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
    return mbs_sess;
}

static smf_mbs_subsc_t *subscription(smf_mbs_sess_t *mbs_sess)
{
    return smf_mbs_subsc_add(mbs_sess, SMF_MBS_EVENT(OpenAPI_mbs_session_event_type_BROADCAST_DELIVERY_STATUS),
            "http://subscriber.example:8080/notify", NULL, NULL, NULL);
}

/* Case 7186a9665003: the notification error handling of TS 29.500 applies to the StatusNotify of TS 29.532.
 * TS 29.532 V19.3.0 clause 6.2.5.1: "Notifications shall comply to clause 6.2 of 3GPP TS 29.500 [4] and clause 4.6.2.3 of 3GPP TS 29.501 [5]."
 * TS 29.500 V19.7.1 clause 6.2.3: "An NF Service Producer that sends a notification request should consider that the subscription is no longer valid and terminate the subscription, if it receives any of the following response codes and application errors:"
 * TS 29.500 V19.7.1 clause 6.2.3: “An NF Service Producer should not keep on sending notification requests to an NF service consumer and may consider that the subscription is no longer valid and terminate the subscription, if it receives one or more "404 Not Found" responses without application errors or with other application errors.” */
static void test_7186a9665003_the_subscription_ends_when_the_subscriber_does_not_know_it(void)
{
    smf_mbs_sess_t *mbs_sess = make_session();
    smf_mbs_subsc_t *subsc;
    char *id;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;

    /* 204 and the other answers do not end it */
    subsc = subscription(mbs_sess);
    CHECK(subsc != NULL);
    if (!subsc) return;
    id = ogs_strdup(subsc->id);
    CHECK(!smf_mbs_subsc_notify_answered(id, 204, NULL));
    CHECK(!smf_mbs_subsc_notify_answered(id, 500, "SYSTEM_FAILURE"));
    CHECK(!smf_mbs_subsc_notify_answered(id, 400, "MANDATORY_IE_MISSING"));
    CHECK(smf_mbs_subsc_find_by_id(id) != NULL);

    /* "400 Bad Request" with RESOURCE_CONTEXT_NOT_FOUND ends it */
    CHECK(smf_mbs_subsc_notify_answered(id, 400, "RESOURCE_CONTEXT_NOT_FOUND"));
    CHECK(smf_mbs_subsc_find_by_id(id) == NULL);
    /* an answer for a subscription that is gone is nothing */
    CHECK(!smf_mbs_subsc_notify_answered(id, 404, "SUBSCRIPTION_NOT_FOUND"));
    ogs_free(id);

    /* "404 Not Found" with SUBSCRIPTION_NOT_FOUND ends it */
    subsc = subscription(mbs_sess);
    CHECK(subsc != NULL);
    if (!subsc) return;
    id = ogs_strdup(subsc->id);
    CHECK(smf_mbs_subsc_notify_answered(id, 404, "SUBSCRIPTION_NOT_FOUND"));
    CHECK(smf_mbs_subsc_find_by_id(id) == NULL);
    ogs_free(id);

    /* RESOURCE_CONTEXT_NOT_FOUND with another status, SUBSCRIPTION_NOT_FOUND with another status: not those errors */
    subsc = subscription(mbs_sess);
    CHECK(subsc != NULL);
    if (!subsc) return;
    id = ogs_strdup(subsc->id);
    CHECK(!smf_mbs_subsc_notify_answered(id, 404, "RESOURCE_CONTEXT_NOT_FOUND"));
    CHECK(!smf_mbs_subsc_notify_answered(id, 400, "SUBSCRIPTION_NOT_FOUND"));
    CHECK(smf_mbs_subsc_find_by_id(id) != NULL);
    smf_mbs_subsc_remove(smf_mbs_subsc_find_by_id(id));
    ogs_free(id);

    /* "404 Not Found" without an application error or with another one, in a row: the notifications stop */
    subsc = subscription(mbs_sess);
    CHECK(subsc != NULL);
    if (!subsc) return;
    id = ogs_strdup(subsc->id);
    CHECK(!smf_mbs_subsc_notify_answered(id, 404, NULL));
    CHECK(!smf_mbs_subsc_notify_answered(id, 404, "DATA_NOT_FOUND"));
    CHECK(smf_mbs_subsc_find_by_id(id) != NULL);
    CHECK(smf_mbs_subsc_notify_answered(id, 404, NULL));
    CHECK(smf_mbs_subsc_find_by_id(id) == NULL);
    ogs_free(id);

    /* an answer that is not a 404 starts the count again */
    subsc = subscription(mbs_sess);
    CHECK(subsc != NULL);
    if (!subsc) return;
    id = ogs_strdup(subsc->id);
    CHECK(!smf_mbs_subsc_notify_answered(id, 404, NULL));
    CHECK(!smf_mbs_subsc_notify_answered(id, 404, NULL));
    CHECK(!smf_mbs_subsc_notify_answered(id, 204, NULL));
    CHECK(!smf_mbs_subsc_notify_answered(id, 404, NULL));
    CHECK(!smf_mbs_subsc_notify_answered(id, 404, NULL));
    CHECK(smf_mbs_subsc_find_by_id(id) != NULL);
    smf_mbs_subsc_remove(smf_mbs_subsc_find_by_id(id));
    ogs_free(id);
    smf_mbs_sess_release(mbs_sess);
}

int main(void)
{
    /* ogs_app_initialize() initialises the core library itself */
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_7186a9665003_the_subscription_ends_when_the_subscriber_does_not_know_it();

    printf("smf-mbs-notify: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
