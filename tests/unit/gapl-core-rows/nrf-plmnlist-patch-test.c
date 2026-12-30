/*
 * Test of the update of the plmnList of an NF profile by a partial update (HTTP PATCH) at the NRF: a replace, an add or a remove of
 * /plmnList acts on the whole list, and the list that the NRF keeps is the one the request carries, not the part of it up to the
 * first PLMN that is a PLMN of the NRF.
 *
 * The NRF handler of the update runs here as in the NRF: the request is the one an NF builds, and the response the handler sends is
 * caught where it goes to the server (the stream is a placeholder).
 *
 * This file is self-contained (its own main): it runs on its own with `meson test nrf-plmnlist-patch`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "nnrf-handler.h"
#include "nrf-sm.h"
#include "nnrf-build.h"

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

/* the NRF serves the PLMN 001/01 and no other: a PLMN of an NF is valid for the NRF when it is that one */
static const char *test_config =
    "logger:\n"
    "  level: error\n"
    "global:\n"
    "  max:\n"
    "    ue: 1024\n"
    "nrf:\n"
    "  serving:\n"
    "    - plmn_id:\n"
    "        mcc: 001\n"
    "        mnc: 01\n"
    "  sbi:\n"
    "    server:\n"
    "      - address: 127.0.0.10\n"
    "        port: 7777\n";

static int setup(void)
{
    const char *tmp = getenv("TMPDIR");
    char dir[256];
    char path[300];
    FILE *fp;
    const char *argv[] = { "nrf-plmnlist-patch", "-c", path, NULL };

    snprintf(dir, sizeof(dir), "%s/nrf-plmnlist-patch-XXXXXX", tmp && *tmp ? tmp : "/tmp");
    if (!mkdtemp(dir)) return OGS_ERROR;
    snprintf(path, sizeof(path), "%s/nrf.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return OGS_ERROR;
    fputs(test_config, fp);
    fclose(fp);

    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) return OGS_ERROR;
    unlink(path);
    rmdir(dir);
    if (ogs_app_parse_local_conf("nrf") != OGS_OK) return OGS_ERROR;
    ogs_sbi_context_init(OpenAPI_nf_type_NRF);
    nrf_context_init();
    if (ogs_sbi_context_parse_config("nrf", NULL, NULL) != OGS_OK) return OGS_ERROR;
    if (nrf_context_parse_config() != OGS_OK) return OGS_ERROR;
    return OGS_OK;
}

/* what the NRF sends: caught where the handler hands the response to the server */
static int answer_status;

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);
bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause);

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    (void)stream;
    answer_status = response->status;
    ogs_sbi_response_free(response);
    return true;
}

bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message,
        const char *title, const char *detail, const char *cause)
{
    (void)stream; (void)message; (void)title; (void)detail; (void)cause;
    answer_status = status;
    return true;
}

/* the NF instance registered with the profile that the JSON text carries (the members after nfStatus, a comma first, or empty) */
static ogs_sbi_nf_instance_t *register_json(const char *id, const char *extra)
{
    ogs_sbi_nf_instance_t *nf_instance = ogs_sbi_nf_instance_add();
    char text[1024];
    cJSON *json;
    OpenAPI_nf_profile_t *profile;

    ogs_assert(nf_instance);
    ogs_sbi_nf_instance_set_id(nf_instance, (char *)id);
    ogs_sbi_nf_instance_set_type(nf_instance, OpenAPI_nf_type_NEF);
    ogs_sbi_nf_instance_set_status(nf_instance, OpenAPI_nf_status_REGISTERED);
    snprintf(text, sizeof(text), "{\"nfInstanceId\":\"%s\",\"nfType\":\"NEF\",\"nfStatus\":\"REGISTERED\"%s}", id, extra);
    json = cJSON_Parse(text);
    profile = json ? OpenAPI_nf_profile_parseFromJSON(json) : NULL;
    CHECK(profile != NULL);
    if (profile) {
        CHECK(ogs_nnrf_nfm_handle_nf_profile(nf_instance, profile) == true);
        OpenAPI_nf_profile_free(profile);
    }
    if (json)
        cJSON_Delete(json);
    return nf_instance;
}

/* one operation of a PATCH request: the value is the JSON text of the value, or NULL */
struct patch_op {
    OpenAPI_patch_operation_e op;
    const char *path;
    const char *value;
};

#define REPLACE(path, value) { OpenAPI_patch_operation_replace, (path), (value) }
#define ADD(path, value) { OpenAPI_patch_operation_add, (path), (value) }
#define REMOVE(path) { OpenAPI_patch_operation__remove, (path), NULL }

/* the NF instance sends a PATCH with the operations to the NRF; the result is the status of the answer */
static int send_patch(ogs_sbi_nf_instance_t *nf_instance, const struct patch_op *ops, int n)
{
    ogs_sbi_message_t message;
    OpenAPI_list_t *items = OpenAPI_list_create();
    OpenAPI_lnode_t *node;
    int i;

    for (i = 0; i < n; i++) {
        cJSON *value = ops[i].value ? cJSON_Parse(ops[i].value) : NULL;
        OpenAPI_any_type_t *any = value ? OpenAPI_any_type_create(value) : NULL;

        if (value)
            cJSON_Delete(value);
        OpenAPI_list_add(items, OpenAPI_patch_item_create(ops[i].op, ogs_strdup(ops[i].path), NULL, false, any));
    }
    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_PATCH;
    message.PatchItemList = items;
    answer_status = 0;
    (void)nrf_nnrf_handle_nf_update(nf_instance, (ogs_sbi_stream_t *)&message, &message);
    OpenAPI_list_for_each(items, node)
        OpenAPI_patch_item_free(node->data);
    OpenAPI_list_free(items);
    return answer_status;
}

/* the PLMNs that the NRF keeps for the NF instance, in order, as the MCC and the MNC joined by a minus and separated by commas */
static const char *stored(const ogs_sbi_nf_instance_t *nf_instance)
{
    static char text[256];
    char one[OGS_PLMNIDSTRLEN];
    int i;

    text[0] = '\0';
    for (i = 0; i < nf_instance->num_of_plmn_id; i++) {
        ogs_plmn_id_to_string(&nf_instance->plmn_id[i], one);
        snprintf(text + strlen(text), sizeof(text) - strlen(text), "%s%.3s-%s", i ? "," : "", one, one + 3);
    }
    return text;
}

/* the plmnList of the profile that the NRF builds from what it keeps (what a discovery or a retrieval returns), in order */
static const char *returned(ogs_sbi_nf_instance_t *nf_instance)
{
    static char text[256];
    OpenAPI_nf_profile_t *profile = ogs_nnrf_nfm_build_nf_profile(nf_instance, OpenAPI_service_name_NULL, NULL, false);
    OpenAPI_lnode_t *node;

    text[0] = '\0';
    CHECK(profile != NULL);
    if (!profile)
        return text;
    OpenAPI_list_for_each(profile->plmn_list, node) {
        const OpenAPI_plmn_id_t *plmn_id = node->data;

        snprintf(text + strlen(text), sizeof(text) - strlen(text), "%s%s-%s", text[0] ? "," : "", plmn_id->mcc, plmn_id->mnc);
    }
    ogs_nnrf_nfm_free_nf_profile(profile);
    return text;
}

#define PLMN_A "{\"mcc\":\"001\",\"mnc\":\"01\"}"    /* the PLMN of the NRF */
#define PLMN_B "{\"mcc\":\"002\",\"mnc\":\"02\"}"    /* not a PLMN of the NRF */
#define PLMN_C "{\"mcc\":\"003\",\"mnc\":\"03\"}"    /* not a PLMN of the NRF */

#define NF_ID "0a1b2c3d-0000-4000-8000-0000000000c1"

/*
 * A replace of /plmnList with PLMNs of which some are PLMNs of the NRF and some are not keeps all of them, whatever their order: the
 * NRF accepts the update when the NF has a PLMN of the NRF (as it does for a registration), and the plmnList of the profile is the one
 * of the request. The NRF used to read the list up to the first PLMN of the NRF and keep that part only.
 *
 * TS 29.510 V19.8.0 clause 5.2.2.3.1B: “This partial update shall be used to add/delete/replace individual parameters of the NF Instance, and also to add/delete/replace any of the services (and their parameters) offered by the NF Instance.”
 * TS 29.510 V19.8.0 clause 6.1.3.3.3.3: “It contains the list of changes to be made to the profile of the NF Instance, according to the JSON PATCH format specified in IETF RFC 6902 [13].”
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “A NF may register multiple PLMN IDs in its profile within a PLMN comprising multiple PLMN IDs. If so, all the attributes of the NF Profile shall apply to each PLMN ID registered in the plmnList.”
 */
static void test_plmnlist_patch_replace_keeps_every_plmn_whatever_the_order(void)
{
    ogs_sbi_nf_instance_t *nf = register_json(NF_ID, ",\"plmnList\":[" PLMN_A "]");
    struct patch_op ops[1];

    CHECK_STR("001-01", stored(nf));

    /* the PLMN of the NRF first, then two that are not */
    ops[0] = (struct patch_op)REPLACE("/plmnList", "[" PLMN_A "," PLMN_B "," PLMN_C "]");
    CHECK(send_patch(nf, ops, 1) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK_STR("001-01,002-02,003-03", stored(nf));
    CHECK_STR("001-01,002-02,003-03", returned(nf));

    /* the PLMN of the NRF in the middle */
    ops[0] = (struct patch_op)REPLACE("/plmnList", "[" PLMN_B "," PLMN_A "," PLMN_C "]");
    CHECK(send_patch(nf, ops, 1) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK_STR("002-02,001-01,003-03", stored(nf));
    CHECK_STR("002-02,001-01,003-03", returned(nf));

    /* the PLMN of the NRF last */
    ops[0] = (struct patch_op)REPLACE("/plmnList", "[" PLMN_C "," PLMN_B "," PLMN_A "]");
    CHECK(send_patch(nf, ops, 1) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK_STR("003-03,002-02,001-01", stored(nf));

    /* two PLMNs, the PLMN of the NRF first, and then as the only one */
    ops[0] = (struct patch_op)REPLACE("/plmnList", "[" PLMN_A "," PLMN_C "]");
    CHECK(send_patch(nf, ops, 1) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK_STR("001-01,003-03", stored(nf));
    ops[0] = (struct patch_op)REPLACE("/plmnList", "[" PLMN_A "]");
    CHECK(send_patch(nf, ops, 1) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK_STR("001-01", stored(nf));

    ogs_sbi_nf_instance_remove_all();
}

/*
 * A replace is refused (400) when the list has no PLMN of the NRF or an item that is not a PLMN, wherever in the list it is, and the NRF
 * keeps the list it had: the whole list is read, not up to the first PLMN of the NRF.
 *
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “Other NFs are in a different PLMN if they belong to none of the PLMN ID(s) configured for the PLMN of the NRF.”
 */
static void test_plmnlist_patch_replace_refuses_a_list_that_is_not_valid_and_keeps_the_old_one(void)
{
    ogs_sbi_nf_instance_t *nf = register_json(NF_ID, ",\"plmnList\":[" PLMN_A "," PLMN_B "]");
    struct patch_op ops[1];

    CHECK_STR("001-01,002-02", stored(nf));

    /* no PLMN of the NRF */
    ops[0] = (struct patch_op)REPLACE("/plmnList", "[" PLMN_B "," PLMN_C "]");
    CHECK(send_patch(nf, ops, 1) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("001-01,002-02", stored(nf));

    /* an item without MNC, after the PLMN of the NRF, before it, and between */
    ops[0] = (struct patch_op)REPLACE("/plmnList", "[" PLMN_A ",{\"mcc\":\"002\"}]");
    CHECK(send_patch(nf, ops, 1) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("001-01,002-02", stored(nf));
    ops[0] = (struct patch_op)REPLACE("/plmnList", "[{\"mcc\":\"002\"}," PLMN_A "]");
    CHECK(send_patch(nf, ops, 1) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("001-01,002-02", stored(nf));
    ops[0] = (struct patch_op)REPLACE("/plmnList", "[" PLMN_B ",{\"mnc\":\"03\"}," PLMN_A "]");
    CHECK(send_patch(nf, ops, 1) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("001-01,002-02", stored(nf));

    /* not an array, and an empty array (the cardinality of the attribute is 1..N) */
    ops[0] = (struct patch_op)REPLACE("/plmnList", PLMN_A);
    CHECK(send_patch(nf, ops, 1) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("001-01,002-02", stored(nf));
    ops[0] = (struct patch_op)REPLACE("/plmnList", "[]");
    CHECK(send_patch(nf, ops, 1) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("001-01,002-02", stored(nf));

    /* more PLMNs than the NF profile holds (13 against 12) */
    ops[0] = (struct patch_op)REPLACE("/plmnList",
            "[" PLMN_A "," PLMN_B "," PLMN_C ",{\"mcc\":\"004\",\"mnc\":\"04\"},{\"mcc\":\"005\",\"mnc\":\"05\"},{\"mcc\":\"006\",\"mnc\":\"06\"},"
            "{\"mcc\":\"007\",\"mnc\":\"07\"},{\"mcc\":\"008\",\"mnc\":\"08\"},{\"mcc\":\"009\",\"mnc\":\"09\"},{\"mcc\":\"010\",\"mnc\":\"10\"},"
            "{\"mcc\":\"011\",\"mnc\":\"11\"},{\"mcc\":\"012\",\"mnc\":\"12\"},{\"mcc\":\"013\",\"mnc\":\"13\"}]");
    CHECK(send_patch(nf, ops, 1) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("001-01,002-02", stored(nf));

    ogs_sbi_nf_instance_remove_all();
}

/*
 * An add of /plmnList is a JSON Patch add on a member of the profile (RFC 6902, clause 4.1): when the profile has no plmnList it
 * creates it, and when it has one the add replaces its value (the member of an object is replaced, not extended). The list is
 * kept whole in both cases. A remove of /plmnList (RFC 6902, clause 4.2) removes it, and a remove or a replace of a plmnList that
 * the profile does not have is a conflict (409), because the target location has to exist (RFC 6902, clauses 4.2 and 4.3).
 *
 * TS 29.510 V19.8.0 clause 5.2.2.3.1B: “This partial update shall be used to add/delete/replace individual parameters of the NF Instance, and also to add/delete/replace any of the services (and their parameters) offered by the NF Instance.”
 * TS 29.510 V19.8.0 clause 5.2.2.3.1B: “If no precondition was defined in the request and another confliction has been detected (e.g. to change value of a non-existing IE), the NRF shall return "409 Conflicting" status code with the ProblemDetails IE providing details of the error.”
 */
static void test_plmnlist_patch_add_and_remove_follow_json_patch(void)
{
    ogs_sbi_nf_instance_t *nf = register_json(NF_ID, ",\"plmnList\":[" PLMN_A "]");
    ogs_sbi_nf_instance_t *none = register_json("0a1b2c3d-0000-4000-8000-0000000000c2", "");
    struct patch_op ops[1];

    /* the profile has a plmnList: an add replaces its value with the whole list of the request */
    ops[0] = (struct patch_op)ADD("/plmnList", "[" PLMN_B "," PLMN_A "," PLMN_C "]");
    CHECK(send_patch(nf, ops, 1) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK_STR("002-02,001-01,003-03", stored(nf));
    CHECK_STR("002-02,001-01,003-03", returned(nf));

    /* an add with a list that is not valid is refused and changes nothing */
    ops[0] = (struct patch_op)ADD("/plmnList", "[" PLMN_B "," PLMN_C "]");
    CHECK(send_patch(nf, ops, 1) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("002-02,001-01,003-03", stored(nf));
    ops[0] = (struct patch_op)ADD("/plmnList", NULL);
    CHECK(send_patch(nf, ops, 1) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("002-02,001-01,003-03", stored(nf));

    /* a remove takes the plmnList away; the NF has no PLMN of its own then */
    ops[0] = (struct patch_op)REMOVE("/plmnList");
    CHECK(send_patch(nf, ops, 1) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(nf->num_of_plmn_id == 0);
    CHECK_STR("", returned(nf));

    /* there is no plmnList to remove or to replace now: a conflict, and nothing changes */
    ops[0] = (struct patch_op)REMOVE("/plmnList");
    CHECK(send_patch(nf, ops, 1) == OGS_SBI_HTTP_STATUS_CONFLICT);
    CHECK(nf->num_of_plmn_id == 0);
    ops[0] = (struct patch_op)REPLACE("/plmnList", "[" PLMN_A "]");
    CHECK(send_patch(nf, ops, 1) == OGS_SBI_HTTP_STATUS_CONFLICT);
    CHECK(nf->num_of_plmn_id == 0);
    CHECK(send_patch(none, ops, 1) == OGS_SBI_HTTP_STATUS_CONFLICT);
    CHECK(none->num_of_plmn_id == 0);

    /* an add creates the plmnList of a profile that has none, with every PLMN of the request */
    ops[0] = (struct patch_op)ADD("/plmnList", "[" PLMN_C "," PLMN_A "," PLMN_B "]");
    CHECK(send_patch(nf, ops, 1) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK_STR("003-03,001-01,002-02", stored(nf));
    CHECK(send_patch(none, ops, 1) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK_STR("003-03,001-01,002-02", stored(none));
    CHECK_STR("003-03,001-01,002-02", returned(none));

    ogs_sbi_nf_instance_remove_all();
}

/*
 * The operations of one request are executed in order and all or none: a remove followed by an add leaves the list of the add, and
 * a request with an operation that fails leaves the list as it was, however many operations on the list came before the failure.
 *
 * TS 29.510 V19.8.0 clause 5.2.2.3.1B: “In order to leave the NF Profile in a consistent state, all the operations specified by the PATCH request body shall be executed atomically.”
 */
static void test_plmnlist_patch_operations_of_one_request_are_all_or_none(void)
{
    ogs_sbi_nf_instance_t *nf = register_json(NF_ID, ",\"plmnList\":[" PLMN_A "," PLMN_B "]");
    struct patch_op ops[3];

    /* a remove and then an add: the list of the add */
    ops[0] = (struct patch_op)REMOVE("/plmnList");
    ops[1] = (struct patch_op)ADD("/plmnList", "[" PLMN_B "," PLMN_C "," PLMN_A "]");
    CHECK(send_patch(nf, ops, 2) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK_STR("002-02,003-03,001-01", stored(nf));

    /* a replace that is valid and then one that is not: nothing is changed */
    ops[0] = (struct patch_op)REPLACE("/plmnList", "[" PLMN_A "]");
    ops[1] = (struct patch_op)REPLACE("/plmnList", "[" PLMN_B "]");
    CHECK(send_patch(nf, ops, 2) == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK_STR("002-02,003-03,001-01", stored(nf));

    /* a remove and then a replace: the replace has no target, so the remove is not kept */
    ops[0] = (struct patch_op)REMOVE("/plmnList");
    ops[1] = (struct patch_op)REPLACE("/plmnList", "[" PLMN_A "," PLMN_B "]");
    CHECK(send_patch(nf, ops, 2) == OGS_SBI_HTTP_STATUS_CONFLICT);
    CHECK_STR("002-02,003-03,001-01", stored(nf));

    /* a valid replace of the plmnList and then a remove of the shutdownTime that the profile does not have */
    ops[0] = (struct patch_op)REPLACE("/plmnList", "[" PLMN_A "," PLMN_C "]");
    ops[1] = (struct patch_op)REMOVE("/shutdownTime");
    CHECK(send_patch(nf, ops, 2) == OGS_SBI_HTTP_STATUS_CONFLICT);
    CHECK_STR("002-02,003-03,001-01", stored(nf));

    /* the same replace with an operation that is valid after it: both are kept */
    ops[0] = (struct patch_op)REPLACE("/plmnList", "[" PLMN_A "," PLMN_C "]");
    ops[1] = (struct patch_op)REPLACE("/nfStatus", "\"SUSPENDED\"");
    CHECK(send_patch(nf, ops, 2) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK_STR("001-01,003-03", stored(nf));
    CHECK(nf->nf_status == OpenAPI_nf_status_SUSPENDED);

    ogs_sbi_nf_instance_remove_all();
}

int main(void)
{
    if (setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the NRF context\n");
        return 2;
    }

    test_plmnlist_patch_replace_keeps_every_plmn_whatever_the_order();
    test_plmnlist_patch_replace_refuses_a_list_that_is_not_valid_and_keeps_the_old_one();
    test_plmnlist_patch_add_and_remove_follow_json_patch();
    test_plmnlist_patch_operations_of_one_request_are_all_or_none();

    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
