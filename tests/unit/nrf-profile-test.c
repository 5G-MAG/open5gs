/*
 * 5G-MAG Reference Tools
 *
 * This file is part of Open5GS.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/* What the NRF does with the changes of the NFs: the backup of an AMF that is gone, and the notifications of a new profile */

#include "context.h"
#include "nrf-sm.h"
#include "sbi-peer.h"

/* === The other NFs === */

static struct {
    int num;
    char event[32];
    char recovery_time[64];
} notified;

bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb, ogs_sbi_request_t *request, void *data);
bool __wrap_ogs_sbi_send_request_to_client(ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb, ogs_sbi_request_t *request, void *data)
{
    cJSON *body = cJSON_Parse(request->http.content);
    const char *recovery_time = ogs_sbi_json_get_string(ogs_sbi_json_get(body, "nfProfile"), "recoveryTime");

    notified.num++;
    snprintf(notified.event, sizeof(notified.event), "%s", ogs_sbi_json_get_string(body, "event"));
    snprintf(notified.recovery_time, sizeof(notified.recovery_time), "%s", recovery_time ? recovery_time : "");
    cJSON_Delete(body);
    return true;
}

#define AMF_ID "00000000-aaaa-41ed-8000-00000000000"
#define GUAMI(number) "{\"plmnId\":{\"mcc\":\"234\",\"mnc\":\"15\"},\"amfId\":\"00000" number "\"}"

static int put(char digit, const char *attributes)
{
    char *path = ogs_msprintf("nnrf-nfm/v1/nf-instances/" AMF_ID "%c", digit);
    char *body = ogs_msprintf("{\"nfInstanceId\":\"" AMF_ID "%c\",\"nfType\":\"AMF\",\"nfStatus\":\"REGISTERED\","
            "\"ipv4Addresses\":[\"127.0.0.5\"],%s}", digit, attributes);

    request("PUT", path, body);
    ogs_free(path);
    ogs_free(body);
    return answer.status;
}

static void register_amf(char digit, const char *guami, const char *backup)
{
    char *attributes = ogs_msprintf("\"amfInfo\":{\"amfRegionId\":\"00\",\"amfSetId\":\"000\",\"guamiList\":[%s]%s%s}", guami, *backup ? "," : "", backup);

    CHECK(put(digit, attributes) == 201);
    ogs_free(attributes);
}

static void de_register(char digit)
{
    char *path = ogs_msprintf("nnrf-nfm/v1/nf-instances/" AMF_ID "%c", digit);

    request("DELETE", path, NULL);
    CHECK(answer.status == 204);
    ogs_free(path);
}

static void lose(char digit)
{
    nrf_event_t *e = nrf_event_new(OGS_EVENT_SBI_TIMER);
    ogs_fsm_t sm;
    char id[] = AMF_ID "?";

    id[strlen(id) - 1] = digit;
    memset(&sm, 0, sizeof(sm));
    e->h.timer_id = NRF_TIMER_NF_INSTANCE_NO_HEARTBEAT;
    e->nf_instance = ogs_sbi_nf_instance_find(id);
    CHECK(e->nf_instance);
    if (e->nf_instance)
        nrf_state_operational(&sm, e);
    ogs_event_free(e);
}

/* The AMFs for a GUAMI, by the last digit of their identifiers */
static const char *found(const char *guami)
{
    static char ids[8];
    char *query = ogs_msprintf("target-nf-type=AMF&requester-nf-type=SMF&guami=%s", guami);
    const cJSON *profile = NULL;
    size_t num = 0;

    request_with_query("GET", "nnrf-disc/v1/nf-instances", query, NULL, NULL);
    ogs_free(query);
    CHECK(answer.status == 200);
    memset(ids, 0, sizeof(ids));
    cJSON_ArrayForEach(profile, ogs_sbi_json_get(answer.body, "nfInstances")) {
        const char *id = ogs_sbi_json_get_string(profile, "nfInstanceId");

        if (id && num < sizeof(ids) - 1)
            ids[num++] = id[strlen(id) - 1];
    }
    return ids;
}

/* === Tests === */

/* The example of TS 29.510 V19.8.0 clause 6.1.6.2.11: AMF-A is 1, AMF-B 2 and AMF-C 3 */
static void test_backup_amf(void)
{
    register_amf('1', GUAMI("1"), "\"backupInfoAmfFailure\":[" GUAMI("3") "]");
    register_amf('2', GUAMI("2"), "\"backupInfoAmfRemoval\":[" GUAMI("3") "]");
    register_amf('3', GUAMI("3"), "");

    CHECK(!strcmp(found(GUAMI("3")), "3"));
    lose('3');
    CHECK(!strcmp(found(GUAMI("3")), "1"));
    {
        const cJSON *info = ogs_sbi_json_get(cJSON_GetArrayItem(ogs_sbi_json_get(answer.body, "nfInstances"), 0), "amfInfo");

        CHECK(cJSON_GetArraySize(ogs_sbi_json_get(info, "backupInfoAmfFailure")) == 1 && !ogs_sbi_json_get(info, "backupInfoAmfRemoval"));
    }

    register_amf('3', GUAMI("3"), "");
    CHECK(!strcmp(found(GUAMI("3")), "3"));
    de_register('3');
    CHECK(!strcmp(found(GUAMI("3")), "2"));

    /* It is there again, and fails now */
    register_amf('3', GUAMI("3"), "");
    lose('3');
    CHECK(!strcmp(found(GUAMI("3")), "1"));

    /* Nobody is its backup */
    CHECK(!strcmp(found(GUAMI("4")), ""));
    de_register('2');
    CHECK(!strcmp(found(GUAMI("2")), ""));
    de_register('1');
}

int main(void)
{
    static const char config[] =
        "logger:\n  level: fatal\nglobal:\n  max:\n    ue: 64\n"
        "nrf:\n  serving:\n    - plmn_id:\n        mcc: 234\n        mnc: 15\n"
        "  sbi:\n    server:\n      - address: 127.0.0.10\n        port: 7777\n";

    if (configure("nrf", config) != OGS_OK) {
        fprintf(stderr, "cannot read the configuration\n");
        return 1;
    }
    ogs_log_install_domain(&__nrf_log_domain, "nrf", OGS_LOG_FATAL);
    ogs_sbi_context_init(OpenAPI_nf_type_NRF);
    nrf_context_init();
    ogs_assert(ogs_sbi_context_parse_config("nrf", NULL, "scp") == OGS_OK);
    peer_init("127.0.0.10", (ogs_fsm_handler_t)nrf_state_operational);

    test_backup_amf();

    printf("%s: %d checks, %d failures\n", failures ? "FAILED" : "OK", checks, failures);
    return failures ? 1 : 0;
}
