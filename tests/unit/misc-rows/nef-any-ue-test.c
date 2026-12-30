/*
 * Unit test of what the NEF makes of the anyUeInd attribute of the MbsSession that an AF gives (src/nef/nnef-session.c): the
 * indication of whether any UE may join the MBS session goes on, as the AF gave it, in the MbsSession of the request to the MB-SMF.
 *
 * Cases 9a549ef06de9 and e067d586e5ec (card 458, may).
 *
 * Self-contained (its own main): `meson test nef-any-ue`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "nnef-session.h"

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
    "nef:\n"
    "  sbi:\n"
    "    server:\n"
    "      - address: 127.0.0.16\n"
    "        port: 7777\n"
    "    client:\n"
    "      nrf:\n"
    "        - uri: http://127.0.0.10:7777\n";

/* the MbsSession of the request that the NEF makes for the AF document, or NULL */
static cJSON *mbs_session_of_request(const char *af_text)
{
    cJSON *af = cJSON_Parse(af_text);
    char *text = af ? nef_session_build_create(af, NULL, NULL, NULL) : NULL;
    cJSON *doc = text ? cJSON_Parse(text) : NULL;
    cJSON *session = doc ? cJSON_DetachItemFromObjectCaseSensitive(doc, "mbsSession") : NULL;

    if (text) cJSON_free(text);
    if (doc) cJSON_Delete(doc);
    if (af) cJSON_Delete(af);
    return session;
}

/*
 * - TS 29.522 V19.7.0 clause 4.4.29.3.2: “- within the "anyUeInd" attribute, the indication of whether any UE may join the MBS session;”
 * The indication that the AF gave for a multicast MBS session, true or false, is in the MbsSession that goes to the MB-SMF, and an
 * MbsSession of the AF without it goes without it.
 */
static void test_9a549ef06de9_e067d586e5ec_the_any_ue_indication_of_the_af_goes_to_the_mb_smf(void)
{
    cJSON *with_true = mbs_session_of_request("{\"afId\":\"af\",\"mbsSession\":{\"serviceType\":\"MULTICAST\",\"anyUeInd\":true}}");
    cJSON *with_false = mbs_session_of_request("{\"afId\":\"af\",\"mbsSession\":{\"serviceType\":\"MULTICAST\",\"anyUeInd\":false}}");
    cJSON *without = mbs_session_of_request("{\"afId\":\"af\",\"mbsSession\":{\"serviceType\":\"MULTICAST\"}}");

    CHECK(with_true != NULL && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(with_true, "anyUeInd")));
    CHECK(with_false != NULL && cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(with_false, "anyUeInd")));
    CHECK(without != NULL && cJSON_GetObjectItemCaseSensitive(without, "anyUeInd") == NULL);
    if (with_true) cJSON_Delete(with_true);
    if (with_false) cJSON_Delete(with_false);
    if (without) cJSON_Delete(without);
}

int main(void)
{
    char dir[] = "/tmp/nef-any-ue-test-XXXXXX";
    char path[96];
    FILE *fp;
    const char *argv[] = { "nef-any-ue", "-c", path, NULL };

    if (!mkdtemp(dir)) return 2;
    snprintf(path, sizeof(path), "%s/nef.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return 2;
    fputs(test_config, fp);
    fclose(fp);
    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) {
        fprintf(stderr, "FAIL: cannot initialise the application\n");
        return 2;
    }
    unlink(path);
    rmdir(dir);
    if (ogs_app_parse_local_conf("nef") != OGS_OK) return 2;
    ogs_sbi_context_init(OpenAPI_nf_type_NEF);
    nef_context_init();
    if (ogs_sbi_context_parse_config("nef", "nrf", "scp") != OGS_OK) return 2;
    if (nef_context_parse_config() != OGS_OK) return 2;

    test_9a549ef06de9_e067d586e5ec_the_any_ue_indication_of_the_af_goes_to_the_mb_smf();

    fprintf(stderr, "nef-any-ue: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
