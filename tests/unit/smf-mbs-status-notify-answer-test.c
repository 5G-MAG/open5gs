/*
 * Unit test of the answer that the MB-SMF gives to a ContextStatusNotify of the AMF (the callback of the Namf_MBSBroadcast service,
 * src/smf/namf-handler.c): a notification that carries no Broadcast Session Transport Request container is answered "204 No
 * Content", with no body. The SBI server is replaced by a recorder of the answer, so that it needs no peer. It is self-contained
 * (its own main): it runs on its own with `meson test smf-mbs-status-notify-answer`.
 *
 * Case 965d38b04050 of board 84 (card 468).
 */

#include <unistd.h>
#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-pfcp.h"
#include "ogs-gtp.h"
#include "ogs-sbi.h"
#include "context.h"
#include "mbs-tmgi.h"
#include "namf-handler.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);
bool __wrap_ogs_sbi_server_send_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message, const char *title,
        const char *detail, const char *cause);

/* what the MB-SMF answered last: the status, whether the answer has a body, and the status of an error if it sent one */
static int answered_status, error_status;
static char error_cause[64];
static bool answered_with_body;

bool __wrap_ogs_sbi_server_send_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    (void)stream;
    answered_status = response->status;
    answered_with_body = response->http.content != NULL || response->http.content_length > 0;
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
    snprintf(error_cause, sizeof(error_cause), "%s", cause ? cause : "");
    error_status = status;
    return true;
}

/* A configuration that gives the SMF context what the MBS functions read: one tracking area of the PLMN 001/01, one slice. No socket is
 * opened. */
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
    char dir[] = "/tmp/smf-mbs-status-notify-answer-XXXXXX";
    char path[96];
    FILE *fp;
    const char *argv[] = { "smf-mbs-status-notify-answer", "-c", path, NULL };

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

/* The notification \p json of the AMF, handled by the MB-SMF as the server hands it over (the callback resource; \p entry is the end of
 * the notification URI, the entry of the AMF, NULL for none) */
static void smf_receives_at(const char *json, char *entry)
{
    ogs_sbi_message_t message;
    cJSON *item = cJSON_Parse(json);

    memset(&message, 0, sizeof(message));
    message.h.resource.component[1] = entry;
    message.ContextStatusNotification = item ? OpenAPI_context_status_notification_parseFromJSON(item) : NULL;
    CHECK(message.ContextStatusNotification != NULL);
    answered_status = 0;
    error_status = 0;
    error_cause[0] = '\0';
    answered_with_body = false;
    if (message.ContextStatusNotification)
        smf_namf_handle_mbs_broadcast_context_status_notify((ogs_sbi_stream_t *)&message, &message);
    if (message.ContextStatusNotification)
        OpenAPI_context_status_notification_free(message.ContextStatusNotification);
    if (item)
        cJSON_Delete(item);
}

static void smf_receives(const char *json)
{
    smf_receives_at(json, NULL);
}

/*
 * TS 29.518 V19.8.0 clause 5.6.2.5: "2a. On success, if the ContextStatusNotification does not contain a N2 MBS Session Management container with a Broadcast Session Transport Request Transfer IE, the NF Service Consumer shall return a"
 * TS 29.518 V19.8.0 Table 6.5.5.2.3.1-3: "n/a | | | 204 No Content | Successful response without content"
 * A notification of a session that the MB-SMF holds, with an operationStatus and no container at all, is answered 204 with no
 * body; one of a session that it does not hold is not answered 204 but with an error.
 */
static void test_965d38b04050_d0b2666c06f2_a_notification_without_a_transport_request_is_answered_204_without_content(void)
{
    ogs_tmgi_t *tmgi = smf_tmgi_allocate(smf_tmgi_gen_expiration_time(60));
    smf_mbs_sess_t *mbs_sess;
    char json[256];

    CHECK(tmgi != NULL);
    if (!tmgi)
        return;
    mbs_sess = smf_mbs_sess_create(tmgi, true, NULL, "BROADCAST", NULL, NULL, false, NULL);
    CHECK(mbs_sess != NULL);
    if (!mbs_sess)
        return;

    snprintf(json, sizeof(json), "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}},"
            "\"operationStatus\":\"MBS_SESSION_START_COMPLETE\"}", tmgi->mbs_service_id);
    smf_receives(json);
    CHECK(answered_status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(!answered_with_body);
    CHECK(error_status == 0);

    smf_receives("{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"fffffe\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}},"
            "\"operationStatus\":\"MBS_SESSION_START_COMPLETE\"}");
    CHECK(answered_status == 0);
    CHECK(error_status == OGS_SBI_HTTP_STATUS_NOT_FOUND);

    smf_mbs_sess_release(mbs_sess);
}

/*
 * TS 29.500 V19.7.1 table 5.2.7.2-1: “The notification request is rejected because the callback URI still exists in the receiver of the notification, but the specific resource context identified within the notification content is not found in the NF service consumer.”
 *
 * An AMF that tells that it took a context over (AMF_CHANGE) is answered 400 RESOURCE_CONTEXT_NOT_FOUND when the MBS session has no
 * entry for the context any more, as the MB-SMF replaced it; with the entry, 204.
 */
static void test_an_amf_change_about_a_replaced_context_is_refused(void)
{
    ogs_tmgi_t *tmgi = smf_tmgi_allocate(smf_tmgi_gen_expiration_time(60));
    smf_mbs_sess_t *mbs_sess;
    smf_mbs_amf_t *amf;
    char json[400], entry[16];

    CHECK(tmgi != NULL);
    if (!tmgi)
        return;
    mbs_sess = smf_mbs_sess_create(tmgi, true, NULL, "BROADCAST", NULL, NULL, false, NULL);
    CHECK(mbs_sess != NULL);
    if (!mbs_sess)
        return;
    amf = smf_mbs_sess_amf_add(mbs_sess);
    CHECK(amf != NULL);
    snprintf(json, sizeof(json), "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}},"
            "\"operationEvents\":[{\"opEventType\":\"AMF_CHANGE\",\"amfId\":\"22222222-2222-2222-2222-222222222222\"}]}",
            tmgi->mbs_service_id);

    /* the entry that the notification URI names is not there any more */
    snprintf(entry, sizeof(entry), "%u", amf ? amf->id + 1000 : 1000);
    smf_receives_at(json, entry);
    CHECK(answered_status == 0);
    CHECK(error_status == OGS_SBI_HTTP_STATUS_BAD_REQUEST);
    CHECK(!strcmp(error_cause, "RESOURCE_CONTEXT_NOT_FOUND"));

    /* the entry is there */
    if (amf) {
        snprintf(entry, sizeof(entry), "%u", amf->id);
        smf_receives_at(json, entry);
        CHECK(answered_status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
        CHECK(error_status == 0);
    }

    /* a notification that is not about an AMF change is no concern of the entry */
    snprintf(json, sizeof(json), "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}},"
            "\"operationStatus\":\"MBS_SESSION_START_COMPLETE\"}", tmgi->mbs_service_id);
    smf_receives_at(json, NULL);
    CHECK(answered_status == OGS_SBI_HTTP_STATUS_NO_CONTENT);

    smf_mbs_sess_release(mbs_sess);
}

int main(void)
{
    /* ogs_app_initialize() initialises the core library itself */
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_965d38b04050_d0b2666c06f2_a_notification_without_a_transport_request_is_answered_204_without_content();
    test_an_amf_change_about_a_replaced_context_is_refused();

    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
