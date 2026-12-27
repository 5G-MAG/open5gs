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


/* What the NFs answer to the requests that are not for any of their resources. NF is the name of the one that this executable is for. */

#define STR(x) #x
#define XSTR(x) STR(x)

#include "context.h"
#include XSTR(NF-sm.h)

#include "sbi-peer.h"

#define JOIN(a, b) a ## b
#define XJOIN(a, b) JOIN(a, b)
#define NF_STATE XJOIN(NF, _state_operational)

static bool is_rejected(int status, const char *cause)
{
    return answer.num == 1 && answer.status == status && is_text(answer.body, "cause", cause);
}

static void ask(const char *method, const char *path, const char *body)
{
    answer.num = 0;
    request(method, path, body);
}

int main(void)
{
    static const char config[] =
        "logger:\n  level: fatal\nglobal:\n  max:\n    ue: 64\n"
        XSTR(NF) ":\n  sbi:\n    server:\n      - address: 127.0.0.15\n        port: 7777\n";
    bool is_nrf = !strcmp(XSTR(NF), "nrf");

    if (configure(XSTR(NF), config) != OGS_OK) {
        fprintf(stderr, "cannot read the configuration\n");
        return 1;
    }
    ogs_log_install_domain(&OGS_LOG_DOMAIN, XSTR(NF), OGS_LOG_FATAL);
    ogs_sbi_context_init(NF_TYPE);
    peer_init("127.0.0.15", (ogs_fsm_handler_t)NF_STATE);

    /* TS 29.500 V19.7.1 table 5.2.7.2-1 */
    ask("POST", "nnrf-nfm/v1/nf-status-notify", "{");
    CHECK(is_rejected(400, "INVALID_MSG_FORMAT"));
    ask("POST", "nnrf-nfm/v9/nf-status-notify", NULL);
    CHECK(is_rejected(400, "INVALID_API"));
    ask("POST", "nother-service/v1/a", NULL);
    CHECK(is_rejected(400, "INVALID_API"));
    ask("POST", "nnrf-nfm/v1/other", NULL);
    CHECK(is_rejected(404, "RESOURCE_URI_STRUCTURE_NOT_FOUND"));

    ask("GET", is_nrf ? "nnrf-nfm/v1/subscriptions" : "nnrf-nfm/v1/nf-status-notify", NULL);
    CHECK(answer.num == 1 && answer.status == 405 && !strcmp(answer.allow, "POST"));
    if (is_nrf) {
        ask("POST", "nnrf-nfm/v1/subscriptions/1", NULL);
        CHECK(answer.num == 1 && answer.status == 405 && !strcmp(answer.allow, "PATCH, DELETE"));
        ask("DELETE", "nnrf-disc/v1/nf-instances", NULL);
        CHECK(answer.num == 1 && answer.status == 405 && !strcmp(answer.allow, "GET"));
    }

    printf(XSTR(NF) "-routes: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
