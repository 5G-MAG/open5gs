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

/* The NEF as an NF: its registration in the NRF, and what it does with the requests of the SBI. */

#include "nef-fixture.h"

#define NF_STATUS_NOTIFY "http://127.0.0.21:7777/nnrf-nfm/v1/nf-status-notify"
#define SMF_ID "7a1f0c4e-0001-41f0-8000-000000000001"

static void test_profile_of_the_nef(void)
{
    ogs_sbi_nf_instance_t *nf_instance = ogs_sbi_self()->nf_instance;

    CHECK(nf_instance->nf_type == OpenAPI_nf_type_NEF);
    CHECK(nf_instance->nf_status == OpenAPI_nf_status_REGISTERED);
    CHECK(nf_instance->num_of_ipv4 == 1);
    CHECK(OGS_FSM_STATE(&nf_instance->sm));
}

static void test_nf_status_notify(void)
{
    ogs_pool_id_t s;

    s = give_request("POST", NF_STATUS_NOTIFY, "application/json",
            "{\"event\":\"NF_REGISTERED\",\"nfInstanceUri\":\"http://127.0.0.201:7777/nnrf-nfm/v1/nf-instances/" SMF_ID "\","
            "\"nfProfile\":{\"nfInstanceId\":\"" SMF_ID "\",\"nfType\":\"SMF\",\"nfStatus\":\"REGISTERED\","
            "\"ipv4Addresses\":[\"127.0.0.4\"]}}");
    CHECK(response_of(s) && response_of(s)->status == 204);
    CHECK(ogs_sbi_nf_instance_find((char *)SMF_ID) != NULL);

    s = give_request("POST", NF_STATUS_NOTIFY, "application/json",
            "{\"event\":\"NF_DEREGISTERED\",\"nfInstanceUri\":"
            "\"http://127.0.0.201:7777/nnrf-nfm/v1/nf-instances/" SMF_ID "\"}");
    CHECK(response_of(s) && response_of(s)->status == 204);
    CHECK(ogs_sbi_nf_instance_find((char *)SMF_ID) == NULL);
}

static void test_requests_that_are_not_for_the_nef(void)
{
    ogs_pool_id_t s;

    s = give_request("GET", "http://127.0.0.21:7777/nnrf-nfm/v1/nf-status-notify", NULL, NULL);
    CHECK(response_of(s) && response_of(s)->status == 403);
    s = give_request("POST", "http://127.0.0.21:7777/nnrf-nfm/v1/other", NULL, NULL);
    CHECK(response_of(s) && response_of(s)->status == 400);
    s = give_request("GET", "http://127.0.0.21:7777/nbsf-management/v1/pcfBindings", NULL, NULL);
    CHECK(response_of(s) && response_of(s)->status == 400);
    s = give_request("GET", "http://127.0.0.21:7777/nnrf-nfm/v2/nf-status-notify", NULL, NULL);
    CHECK(response_of(s) && response_of(s)->status == 400);
}

int main(void)
{
    fixture_setup(NULL);

    test_profile_of_the_nef();
    test_nf_status_notify();
    test_requests_that_are_not_for_the_nef();

    fixture_teardown();

    printf("nef: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
