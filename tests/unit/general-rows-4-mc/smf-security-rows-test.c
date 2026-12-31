/*
 * Row tests of the MB-SMF (src/smf) for the security context of a multicast MBS session: the key information of the
 * MbsSecurityContext as the MB-SMF checks it, keeps it and reports it.
 *
 * Every test name carries the 12-hex id of the requirement row of board 84 that it proves.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test smf-security-rows`.
 */

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-pfcp.h"
#include "ogs-gtp.h"
#include "ogs-sbi.h"
#include "context.h"
#include "smf-sm.h"
#include "metrics.h"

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
    "  nid: 0123456789A\n"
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
    "          tac: 1\n";

static int smf_context_setup(void)
{
    char dir[] = "/tmp/smf-security-rows-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "smf-security-rows", "-c", path, NULL };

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
    {
        ogs_socknode_t *node = ogs_list_first(&ogs_pfcp_self()->pfcp_list);
        if (!node) return OGS_ERROR;
        ogs_pfcp_self()->pfcp_addr = node->addr;
    }
    return OGS_OK;
}


#include "mbs-security.h"
#include "mbs-ctxsubsc.h"

static cJSON *jget(cJSON *object, const char *name)
{
    return object ? cJSON_GetObjectItemCaseSensitive(object, name) : NULL;
}

static const char *jstr(cJSON *object, const char *name)
{
    cJSON *item = jget(object, name);

    return item && cJSON_IsString(item) ? item->valuestring : NULL;
}

/* The key information of an MbsSecurityContext: the Base64 texts of 3 bytes, 4 bytes and 16 bytes */
#define KEY_DOMAIN_ID "AQID"
#define MSK_ID "BAUGBw=="
#define MSK "EBESExQVFhcYGRobHB0eHw=="

/* The text of an MbsSecurityContext with one key; \p lifetime is the member mskLifetime, or NULL to leave it out */
static void security_text(char *out, size_t size, const char *lifetime)
{
    snprintf(out, size, "{\"keyList\":{\"k1\":{\"keyDomainId\":\"" KEY_DOMAIN_ID "\",\"mskId\":\"" MSK_ID "\",\"msk\":\"" MSK "\"%s%s%s}}}",
            lifetime ? ",\"mskLifetime\":\"" : "", lifetime ? lifetime : "", lifetime ? "\"" : "");
}

static OpenAPI_mbs_security_context_t *security_of(const char *text)
{
    cJSON *json = cJSON_Parse(text);
    OpenAPI_mbs_security_context_t *context = json ? OpenAPI_mbs_security_context_parseFromJSON(json) : NULL;

    if (json) cJSON_Delete(json);
    return context;
}

/* the key information k1 of the report of the SECURITY_INFO event of \p mbs_sess, as JSON (to delete in \p *json) */
static cJSON *reported_key(smf_mbs_sess_t *mbs_sess, cJSON **json)
{
    OpenAPI_context_status_event_report_t *report = smf_mbs_ctx_event_report_build(mbs_sess,
            OpenAPI_context_status_event_type_SECURITY_INFO, NULL);

    *json = report ? OpenAPI_context_status_event_report_convertToJSON(report) : NULL;
    if (report) OpenAPI_context_status_event_report_free(report);
    return jget(jget(jget(*json, "mbsSecurityContext"), "keyList"), "k1");
}

/* A multicast MBS session as the Create handler leaves it */
static smf_mbs_sess_t *new_session(void)
{
    char *expiration = smf_tmgi_gen_expiration_time(60);
    ogs_tmgi_t *tmgi = smf_tmgi_allocate(expiration);
    smf_mbs_sess_t *mbs_sess;

    ogs_free(expiration);
    if (!tmgi) return NULL;
    mbs_sess = smf_mbs_sess_create(tmgi, true, NULL, "MULTICAST", NULL, NULL, false, NULL);
    if (!mbs_sess) return NULL;
    ogs_list_init(&mbs_sess->mbs_qos_flow_list);
    ogs_list_init(&mbs_sess->mbs_fsa_id_list);
    return mbs_sess;
}

/*
 * - TS 29.571 V19.8.0 Table 5.9.4.13-1: “mskLifetime | DateTime | O | 0..1 | MSK Lifetime as defined in TS 33.501 [46].”
 * The MSK lifetime of a key is optional and is a date-time: a context whose key has one in the form of a date-time is taken in,
 * kept by the session and reported with the key in the SECURITY_INFO event; a key without one has none in the report; one
 * whose mskLifetime is not a date-time is not taken in.
 */
static void test_d74e61a2a67b_the_msk_lifetime_is_an_optional_date_time_that_the_key_keeps(void)
{
    static const char *const bad[] = { "tomorrow", "2030-05-06", "" };
    char text[512];
    const char *detail = NULL;
    OpenAPI_mbs_security_context_t *context;
    smf_mbs_sess_t *mbs_sess;
    cJSON *json = NULL, *key;
    size_t i;

    security_text(text, sizeof(text), "2030-05-06T07:08:09Z");
    context = security_of(text);
    CHECK(context != NULL && smf_mbs_security_context_check(context, &detail));
    if (context) smf_mbs_security_context_free(context);

    security_text(text, sizeof(text), NULL);
    context = security_of(text);
    CHECK(context != NULL && smf_mbs_security_context_check(context, &detail));
    if (context) smf_mbs_security_context_free(context);

    for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        detail = NULL;
        security_text(text, sizeof(text), bad[i]);
        context = security_of(text);
        CHECK(context != NULL && !smf_mbs_security_context_check(context, &detail));
        CHECK(detail != NULL);
        if (context) smf_mbs_security_context_free(context);
    }

    mbs_sess = new_session();
    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    security_text(text, sizeof(text), "2030-05-06T07:08:09Z");
    smf_mbs_sess_set_security_context(mbs_sess, security_of(text));
    key = reported_key(mbs_sess, &json);
    CHECK(key != NULL);
    CHECK_STR("2030-05-06T07:08:09Z", jstr(key, "mskLifetime"));
    if (json) cJSON_Delete(json);

    security_text(text, sizeof(text), NULL);
    smf_mbs_sess_set_security_context(mbs_sess, security_of(text));
    key = reported_key(mbs_sess, &json);
    CHECK(key != NULL);
    CHECK(jget(key, "mskLifetime") == NULL);
    if (json) cJSON_Delete(json);
    smf_mbs_sess_release(mbs_sess);
}

int main(void)
{
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }
    smf_metrics_init();

    test_d74e61a2a67b_the_msk_lifetime_is_an_optional_date_time_that_the_key_keeps();

    printf("smf-security-rows: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
