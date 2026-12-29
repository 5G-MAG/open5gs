/*
 * Unit test of the MBS subscription data that the UDR gives for a UE: the indication that the UE is authorized to use the multicast
 * MBS service and, if the subscriber has them, the multicast MBS sessions that the UE is allowed to join (src/udr/nudr-handler.c,
 * the "5mbs-data" dataset of the provisioned subscription data). The subscriber database is replaced by a table and the SBI
 * server by a recorder of the response, so that it needs neither a database nor a peer. It is self-contained (its own main): it
 * runs on its own with `meson test udr-mbs-allowed-sessions`.
 *
 * Case d6f34196a97b of board 84 (card 454).
 */

#include <unistd.h>
#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "ogs-dbi.h"
#include "context.h"
#include "nudr-handler.h"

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
        fprintf(stderr, "FAIL %s:%d: expected [%s] got [%s]\n", __FILE__, __LINE__, (expected), a_ ? a_ : "(null)"); \
    } \
} while (0)

/* The three subscribers of the table: authorized with two allowed sessions, authorized with none, and not authorized */
#define SUPI_TWO_SESSIONS "imsi-001010000000001"
#define SUPI_NO_SESSION "imsi-001010000000002"
#define SUPI_NOT_AUTHORIZED "imsi-001010000000003"

int __wrap_ogs_dbi_subscription_data(char *supi, ogs_subscription_data_t *subscription_data);
bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);
bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message, const char *title,
        const char *detail, const char *cause);

/* what the UDR answered last: the status and the JSON text of its body, and the status of an error if it sent one */
static int answered_status, error_status;
static char *answered_body;

int __wrap_ogs_dbi_subscription_data(char *supi, ogs_subscription_data_t *subscription_data)
{
    ogs_mbs_allowed_session_id_t *allowed;

    memset(subscription_data, 0, sizeof(*subscription_data));
    /* a subscriber that the table has: its UE-AMBR is set, as the UDR refuses a subscriber without one */
    subscription_data->ambr.uplink = 1000;
    subscription_data->ambr.downlink = 2000;
    if (!strcmp(supi, SUPI_TWO_SESSIONS) || !strcmp(supi, SUPI_NO_SESSION))
        subscription_data->mbs_allowed = true;
    else if (strcmp(supi, SUPI_NOT_AUTHORIZED))
        return OGS_ERROR;
    if (!strcmp(supi, SUPI_TWO_SESSIONS)) {
        allowed = &subscription_data->mbs_allowed_session_id[0];
        strcpy(allowed->mbs_service_id, "000001");
        strcpy(allowed->mcc, "001");
        strcpy(allowed->mnc, "01");
        allowed = &subscription_data->mbs_allowed_session_id[1];
        strcpy(allowed->mbs_service_id, "00a005");
        strcpy(allowed->mcc, "999");
        strcpy(allowed->mnc, "70");
        subscription_data->num_of_mbs_allowed_session_id = 2;
    }
    return OGS_OK;
}

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    (void)stream;
    answered_status = response->status;
    if (answered_body)
        ogs_free(answered_body);
    answered_body = response->http.content ? ogs_strdup(response->http.content) : NULL;
    ogs_sbi_response_free(response);
    return true;
}

bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message, const char *title,
        const char *detail, const char *cause)
{
    (void)stream;
    (void)message;
    (void)title;
    (void)detail;
    (void)cause;
    error_status = status;
    return true;
}

/* The request of an NF for the "5mbs-data" of \p supi, handled by the UDR; the body that it answered, parsed (to be deleted), or NULL */
static cJSON *udr_answers_for(const char *supi)
{
    ogs_sbi_message_t message;

    memset(&message, 0, sizeof(message));
    message.h.resource.component[0] = (char *)"subscription-data";
    message.h.resource.component[1] = (char *)supi;
    message.h.resource.component[2] = (char *)"provisioned-data";
    message.h.resource.component[4] = (char *)OGS_SBI_RESOURCE_NAME_5MBS_DATA;
    answered_status = 0;
    error_status = 0;
    if (answered_body) {
        ogs_free(answered_body);
        answered_body = NULL;
    }
    udr_nudr_dr_handle_subscription_provisioned((ogs_sbi_stream_t *)&message, &message);
    return answered_body ? cJSON_Parse(answered_body) : NULL;
}

/* The mbsSessionId of the list at \p index: its TMGI as the text of its MBS Service ID, MCC and MNC, joined with a slash */
static const char *session_of(cJSON *list, int index, char *text, size_t size)
{
    cJSON *item = list ? cJSON_GetArrayItem(list, index) : NULL;
    cJSON *tmgi = item ? cJSON_GetObjectItemCaseSensitive(item, "tmgi") : NULL;
    cJSON *service = tmgi ? cJSON_GetObjectItemCaseSensitive(tmgi, "mbsServiceId") : NULL;
    cJSON *plmn = tmgi ? cJSON_GetObjectItemCaseSensitive(tmgi, "plmnId") : NULL;
    cJSON *mcc = plmn ? cJSON_GetObjectItemCaseSensitive(plmn, "mcc") : NULL;
    cJSON *mnc = plmn ? cJSON_GetObjectItemCaseSensitive(plmn, "mnc") : NULL;

    if (!cJSON_IsString(service) || !cJSON_IsString(mcc) || !cJSON_IsString(mnc))
        return NULL;
    snprintf(text, size, "%s/%s/%s", service->valuestring, mcc->valuestring, mnc->valuestring);
    return text;
}

/*
 * TS 23.502 V19.9.0 Table 5.2.3.3.1-1: "MBS Subscription data (see TS 23.247 [78]) | MBS Service Authorization | Indicates whether the UE is authorized to use Multicast MBS service. May also indicate the multicast MBS Session which the UE is allowed to join if the UE is authorized to use multicast MBS Service."
 * TS 23.247 V19.3.0 Table 6.4.2-1: "MBS subscription data | Allowed MBS Session ID(s) | Identifies the MBS Session(s) that the UE are allowed to join."
 * The "5mbs-data" of a subscriber who is authorized and has two allowed sessions is answered 200 OK with the indication mbsAllowed
 * true and an mbsSessionIdList that names the two sessions, each by its TMGI (MBS Service ID and PLMN), in the order of the
 * subscriber. A subscriber who is authorized and has none is answered mbsAllowed true with no list (the list has at least one
 * item), and one who is not authorized mbsAllowed false with no list. An unknown subscriber is answered with an error.
 */
static void test_d6f34196a97b_the_allowed_multicast_sessions_of_the_ue_are_given_with_the_authorization(void)
{
    cJSON *body;
    char text[64];

    body = udr_answers_for(SUPI_TWO_SESSIONS);
    CHECK(answered_status == 200 && error_status == 0);
    CHECK(body != NULL);
    if (body) {
        cJSON *list = cJSON_GetObjectItemCaseSensitive(body, "mbsSessionIdList");

        CHECK(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(body, "mbsAllowed")));
        CHECK(cJSON_IsArray(list) && cJSON_GetArraySize(list) == 2);
        CHECK(session_of(list, 0, text, sizeof(text)) != NULL && !strcmp(text, "000001/001/01"));
        CHECK(session_of(list, 1, text, sizeof(text)) != NULL && !strcmp(text, "00a005/999/70"));
        cJSON_Delete(body);
    }

    body = udr_answers_for(SUPI_NO_SESSION);
    CHECK(answered_status == 200 && error_status == 0);
    CHECK(body != NULL);
    if (body) {
        CHECK(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(body, "mbsAllowed")));
        CHECK(cJSON_GetObjectItemCaseSensitive(body, "mbsSessionIdList") == NULL);
        cJSON_Delete(body);
    }

    body = udr_answers_for(SUPI_NOT_AUTHORIZED);
    CHECK(answered_status == 200 && error_status == 0);
    CHECK(body != NULL);
    if (body) {
        cJSON *allowed = cJSON_GetObjectItemCaseSensitive(body, "mbsAllowed");

        CHECK(cJSON_IsFalse(allowed));
        CHECK(cJSON_GetObjectItemCaseSensitive(body, "mbsSessionIdList") == NULL);
        cJSON_Delete(body);
    }

    body = udr_answers_for("imsi-001010000000009");
    CHECK(body == NULL && error_status == 404);
}

int main(void)
{
    char dir[] = "/tmp/udr-mbs-allowed-sessions-test-XXXXXX";
    char path[96];
    FILE *fp;
    const char *argv[] = { "udr-mbs-allowed-sessions", "-c", path, NULL };

    if (!mkdtemp(dir)) return 2;
    snprintf(path, sizeof(path), "%s/udr.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return 2;
    fputs("logger:\n  level: error\nudr:\n", fp);
    fclose(fp);
    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) {
        fprintf(stderr, "FAIL: cannot initialise the application\n");
        return 2;
    }
    unlink(path);
    rmdir(dir);

    /* the pools of the SBI messages: the handler builds its answer as the SBI library does */
    ogs_sbi_context_init(OpenAPI_nf_type_UDR);
    ogs_log_install_domain(&__udr_log_domain, "udr", OGS_LOG_FATAL);

    test_d6f34196a97b_the_allowed_multicast_sessions_of_the_ue_are_given_with_the_authorization();

    if (answered_body)
        ogs_free(answered_body);
    ogs_sbi_context_final();
    ogs_app_terminate();

    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
