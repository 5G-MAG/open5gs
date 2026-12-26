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

#include "smf-mbs-harness.h"
#include "mbs-upf.h"

#define CONFIG_TAI(tac) "        - plmn_id:\n            mcc: 001\n            mnc: 01\n          tac: \"" tac "\"\n"
#define TAI_1 CONFIG_TAI("000001")
#define TAI_2 CONFIG_TAI("000002")
#define TAI_3 CONFIG_TAI("000003")

static const char *test_config =
    "logger:\n  level: fatal\n"
    "global:\n  max:\n    ue: 16\n    mbs:\n      mbs_sessions: 8\n"
    "smf:\n"
    "  sbi:\n    server:\n      - address: 127.0.0.4\n        port: 7777\n"
    "    client:\n      nrf:\n        - uri: http://127.0.0.10:7777\n"
    "  pfcp:\n    server:\n      - address: 127.0.0.4\n    client:\n      upf:\n        - address: 127.0.0.7\n"
    "        - address: 127.0.0.8\n        - address: 127.0.0.9\n        - address: 127.0.0.10\n"
    "  gtpc:\n    server:\n      - address: 127.0.0.4\n"
    "  gtpu:\n    server:\n      - address: 127.0.0.4\n"
    "  session:\n    - subnet: 10.45.0.0/16\n      gateway: 10.45.0.1\n"
    "  dns:\n    - 8.8.8.8\n"
    "  serving:\n    - plmn_id:\n        mcc: 999\n        mnc: 70\n"
    "  info:\n    - s_nssai:\n        - sst: 1\n          dnn:\n            - internet\n"
    "  mbUpf:\n"
    "    - address: 127.0.0.7\n      taiList:\n" TAI_1
    "    - address: 127.0.0.8\n      taiList:\n" TAI_1 TAI_2 "      s_nssai:\n        - sst: 2\n          sd: 000002\n"
    "    - address: 127.0.0.9\n      dnn:\n        - mbs\n      s_nssai:\n        - sst: 1\n";

#define MBS_SESSIONS "/nmbsmf-mbssession/v1/mbs-sessions"

#define PLMN "\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}"
#define TAI(tac) "{" PLMN ",\"tac\":\"" tac "\"}"
#define AREA(tais) "{\"taiList\":[" tais "]}"

static char session_uri[128];

/* Asks for an MBS session; returns the last octet of the address of the MB-UPF that it goes to, 0 for none */
static int create_session(const char *service_type, const char *rest)
{
    char body[1024];
    int upf = 0;

    ogs_snprintf(body, sizeof(body), "{\"mbsSession\":{\"serviceType\":\"%s\",\"tmgiAllocReq\":true,\"mbsServInfo\":{"
            "\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9}}}}%s}}", service_type, rest);
    receive_request("POST", MBS_SESSIONS, body, NULL);
    if (num_of_pfcp_sent == 1)
        upf = be32toh(pfcp_sent[0].node->config_addr->sin.sin_addr.s_addr) & 0xff;
    mb_upf_accept_all();
    session_uri[0] = 0;
    if (answer.status == OGS_SBI_HTTP_STATUS_CREATED && answer.location) {
        ogs_cpystrn(session_uri, strstr(answer.location, MBS_SESSIONS), sizeof(session_uri));
    }
    return upf;
}

static void release_session(void)
{
    receive_request("DELETE", session_uri, NULL, NULL);
    mb_upf_accept_all();
    forget_sent();
}

static int upf_of(const char *service_type, const char *rest)
{
    int upf = create_session(service_type, rest);

    if (session_uri[0])
        release_session();
    return upf;
}

/* TS 23.247 V19.3.0 clause 7.1.3: "the service area is taken into consideration for MB-UPF selection" */
static void test_mb_upf_selection(void)
{
    ogs_pfcp_node_t *node = NULL;
    int first, i;

#define SLICE(sst, sd) ",\"snssai\":{\"sst\":" sst sd "}"
    /* .7: TAC 1; .8: TAC 1 and 2, S-NSSAI 2/000002; .9: DNN mbs, S-NSSAI 1; .10 is not in smf.mbUpf */
    CHECK(upf_of("MULTICAST", ",\"mbsServiceArea\":" AREA(TAI("000001")) SLICE("3", "")) == 7);
    CHECK(upf_of("MULTICAST", ",\"mbsServiceArea\":" AREA(TAI("000001") "," TAI("000002")) SLICE("2", ",\"sd\":\"000002\"")) == 8);
    CHECK(upf_of("MULTICAST", ",\"mbsServiceArea\":" AREA(TAI("000002")) SLICE("1", "")) == 9);
    CHECK(upf_of("MULTICAST", ",\"mbsServiceArea\":" AREA(TAI("000003")) SLICE("1", "") ",\"dnn\":\"mbs\"") == 9);
    CHECK(upf_of("MULTICAST", ",\"mbsServiceArea\":" AREA(TAI("000003")) SLICE("1", "") ",\"dnn\":\"internet\"") == 0);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);
    CHECK(upf_of("MULTICAST", ",\"mbsServiceArea\":" AREA(TAI("000001") "," TAI("000002")) SLICE("2", "")) == 0);

    /* by turns between those that suit */
    first = upf_of("MULTICAST", ",\"mbsServiceArea\":" AREA(TAI("000001")) SLICE("1", ""));
    CHECK(first == 7 || first == 9);
    CHECK(upf_of("MULTICAST", ",\"mbsServiceArea\":" AREA(TAI("000001")) SLICE("1", "")) == (first == 7 ? 9 : 7));

    /* the one that is not associated is left out */
    node = ogs_list_first(&ogs_pfcp_self()->pfcp_peer_list);
    node->sm.state = (ogs_fsm_handler_t)smf_pfcp_state_will_associate;
    for (i = 0; i < 3; i++)
        CHECK(upf_of("MULTICAST", ",\"mbsServiceArea\":" AREA(TAI("000001")) SLICE("1", "")) == 9);
    node->sm.state = (ogs_fsm_handler_t)smf_pfcp_state_associated;
}

int main(void)
{
    if (smf_test_setup(test_config) != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_mb_upf_selection();

    printf("smf-mbs-select: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
