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

/* The PCF for an MBS Session Bindings of the Nbsf_Management service (TS 29.521 clauses 4.2.2.4, 4.2.3.4, 4.2.4.4 and 4.2.5.4) */
#include "sbi-path.h"
#include "bsf-sm.h"

#include "sbi-peer.h"

#define CONFIG \
    "logger:\n" \
    "  level: fatal\n" \
    "global:\n" \
    "  max:\n" \
    "    ue: 64\n" \
    "bsf:\n" \
    "  sbi:\n" \
    "    server:\n" \
    "      - address: 127.0.0.15\n" \
    "        port: 7777\n" \
    "    client:\n" \
    "      nrf:\n" \
    "        - uri: http://127.0.0.10:7777\n"

#define BINDINGS "nbsf-management/v1/pcf-mbs-bindings"
#define TMGI(__id) "{\"tmgi\":{\"mbsServiceId\":\"" __id "\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}}"
#define SSM "\"ssm\":{\"sourceIpAddr\":{\"ipv4Addr\":\"10.0.0.1\"},\"destIpAddr\":{\"ipv4Addr\":\"232.1.1.1\"}}"
#define PCF_A "\"pcfFqdn\":\"pcf-a.example.com\",\"pcfIpEndPoints\":[{\"ipv4Address\":\"127.0.0.13\",\"port\":7777}],\"pcfId\":\"a\""
#define PCF_B "\"pcfIpEndPoints\":[{\"ipv6Address\":\"2001:db8::1\"}],\"pcfId\":\"b\",\"pcfSetId\":\"set1\",\"bindLevel\":\"NF_SET\""

static void register_pcf(const char *body, char *path)
{
    const char *resource;

    request("POST", BINDINGS, body);
    resource = strstr(answer.location, BINDINGS);
    if (path)
        snprintf(path, 200, "%s", resource ? resource : "none");
}

static void discover(const char *id)
{
    char query[600];

    snprintf(query, sizeof(query), "mbs-session-id=%s", id);
    request_with_query("GET", BINDINGS, id ? query : NULL, NULL, NULL);
}

static void check_error(int status, const char *cause)
{
    CHECK(answer.status == status);
    CHECK(is_text(answer.body, "cause", cause));
}

static void test_register_and_discover(void)
{
    char a[200], b[200];

    register_pcf("{\"mbsSessionId\":" TMGI("00000a") "}," PCF_A ",\"recoveryTime\":\"2026-01-01T10:00:00Z\",\"suppFeat\":\"3\"}", a);
    CHECK(answer.status == 201 && strstr(answer.location, "http://127.0.0.15:7777/" BINDINGS "/") == answer.location);
    CHECK(is_text(answer.body, "mbsSessionId.tmgi.mbsServiceId", "00000a") && is_text(answer.body, "pcfId", "a"));
    CHECK(is_text(answer.body, "suppFeat", "0") && !at(answer.body, "recoveryTime"));

    /* the same MBS session, with the digits in capitals, for another PCF */
    register_pcf("{\"mbsSessionId\":" TMGI("00000A") "}," PCF_B "}", NULL);
    check_error(403, "EXISTING_BINDING_INFO_FOUND");
    CHECK(is_text(answer.body, "pcfFqdn", "pcf-a.example.com") && !strcmp(answer.content_type, "application/problem+json"));

    register_pcf("{\"mbsSessionId\":{" SSM "}," PCF_B "}", b);
    CHECK(answer.status == 201 && !at(answer.body, "suppFeat") && strcmp(a, b));
    register_pcf("{\"mbsSessionId\":{" SSM "}," PCF_A "}", NULL);
    check_error(403, "EXISTING_BINDING_INFO_FOUND");
    CHECK(is_json(answer.body, "pcfIpEndPoints", "[{\"ipv6Address\":\"2001:db8::1\"}]"));

    discover("{" SSM "}");
    CHECK(answer.status == 200 && cJSON_GetArraySize(answer.body) == 1);
    CHECK(is_json(answer.body, "0", "{\"mbsSessionId\":{" SSM "}," PCF_B "}"));
    discover(TMGI("0000ff") "}");
    CHECK(answer.status == 200 && cJSON_IsArray(answer.body) && cJSON_GetArraySize(answer.body) == 0);
    /* the two identities have different bindings */
    discover(TMGI("00000a") "," SSM "}");
    check_error(400, "MULTIPLE_BINDING_INFO_FOUND");
    request("GET", BINDINGS, NULL);
    check_error(400, "MANDATORY_QUERY_PARAM_MISSING");
    discover("{\"tmgi\":5}");
    check_error(400, "MANDATORY_QUERY_PARAM_INCORRECT");

    request("DELETE", a, NULL);
    CHECK(answer.status == 204);
    request("DELETE", a, NULL);
    CHECK(answer.status == 404);
    discover(TMGI("00000a") "}");
    CHECK(answer.status == 200 && cJSON_GetArraySize(answer.body) == 0);
    request("DELETE", b, NULL);
    CHECK(answer.status == 204);
}

static void test_invalid_registration(void)
{
    register_pcf("[]", NULL);
    check_error(400, "INVALID_MSG_FORMAT");
    register_pcf("{" PCF_A "}", NULL);
    check_error(400, "MANDATORY_IE_MISSING");
    register_pcf("{\"mbsSessionId\":" TMGI("00000a") "},\"pcfId\":\"a\"}", NULL);
    check_error(400, "MANDATORY_IE_MISSING");
    register_pcf("{\"mbsSessionId\":" TMGI("0000a") "}," PCF_A "}", NULL);
    check_error(400, "MANDATORY_IE_INCORRECT");
    register_pcf("{\"mbsSessionId\":" TMGI("00000a") "},\"pcfIpEndPoints\":[]}", NULL);
    check_error(400, "OPTIONAL_IE_INCORRECT");
    discover(TMGI("00000a") "}");
    CHECK(cJSON_GetArraySize(answer.body) == 0);
}

static void test_update(void)
{
    char a[200];

    register_pcf("{\"mbsSessionId\":" TMGI("00000b") "}," PCF_A "}", a);
    request("PATCH", a, "{\"pcfFqdn\":\"pcf-c.example.com\",\"pcfId\":\"c\"}");
    CHECK(answer.status == 200 && is_text(answer.body, "pcfFqdn", "pcf-c.example.com") && is_text(answer.body, "pcfId", "c"));
    CHECK(is_text(answer.body, "pcfIpEndPoints.0.ipv4Address", "127.0.0.13"));
    request("PATCH", a, "{\"pcfIpEndPoints\":[{\"port\":80}]}");
    check_error(400, "OPTIONAL_IE_INCORRECT");
    discover(TMGI("00000b") "}");
    CHECK(is_text(answer.body, "0.pcfId", "c") && is_value(answer.body, "0.pcfIpEndPoints.0.port", 7777));
    request("PUT", a, "{}");
    CHECK(answer.status == 405);
    request("DELETE", a, NULL);
    CHECK(answer.status == 204);
    request("PATCH", a, "{}");
    CHECK(answer.status == 404);
}

/* TS 23.527 clause 6.4.2: what a PCF registered before it restarted is lost */
static void test_pcf_restart(void)
{
    char again[200], other[200], last[200];

    register_pcf("{\"mbsSessionId\":" TMGI("00000c") "}," PCF_A ",\"recoveryTime\":\"2026-01-01T10:00:00Z\"}", NULL);
    register_pcf("{\"mbsSessionId\":" TMGI("00000d") "}," PCF_A ",\"recoveryTime\":\"2026-01-01T10:00:00Z\"}", NULL);
    register_pcf("{\"mbsSessionId\":" TMGI("00000e") "}," PCF_B ",\"recoveryTime\":\"2026-01-01T10:00:00Z\"}", other);
    register_pcf("{\"mbsSessionId\":" TMGI("00000c") "}," PCF_A ",\"recoveryTime\":\"2026-01-01T10:00:00Z\"}", NULL);
    check_error(403, "EXISTING_BINDING_INFO_FOUND");
    register_pcf("{\"mbsSessionId\":" TMGI("00000c") "}," PCF_A ",\"recoveryTime\":\"2026-01-01T11:00:00Z\"}", again);
    CHECK(answer.status == 201);
    discover(TMGI("00000d") "}");
    CHECK(answer.status == 200 && cJSON_GetArraySize(answer.body) == 0);
    discover(TMGI("00000e") "}");
    CHECK(answer.status == 200 && cJSON_GetArraySize(answer.body) == 1);

    /* a binding that goes to another PCF is not one that this PCF had before it restarted */
    request("PATCH", other, "{\"pcfId\":\"d\"}");
    register_pcf("{\"mbsSessionId\":" TMGI("00000f") "},\"pcfFqdn\":\"d.example.com\",\"pcfId\":\"d\",\"recoveryTime\":\"2026-01-01T12:00:00Z\"}", last);
    discover(TMGI("00000e") "}");
    CHECK(answer.status == 200 && cJSON_GetArraySize(answer.body) == 1);
    request("DELETE", last, NULL);
    request("DELETE", again, NULL);
    request("DELETE", other, NULL);
    CHECK(answer.status == 204);
}

int main(void)
{
    if (configure("bsf", CONFIG) != OGS_OK) {
        fprintf(stderr, "cannot read the configuration\n");
        return 1;
    }
    ogs_sbi_context_init(OpenAPI_nf_type_BSF);
    bsf_context_init();
    ogs_assert(ogs_sbi_context_parse_config("bsf", "nrf", "scp") == OGS_OK);
    ogs_assert(bsf_context_parse_config() == OGS_OK);
    peer_init("127.0.0.15", (ogs_fsm_handler_t)bsf_state_operational);

    test_register_and_discover();
    test_invalid_registration();
    test_update();
    test_pcf_restart();

    printf("bsf-mbs: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
