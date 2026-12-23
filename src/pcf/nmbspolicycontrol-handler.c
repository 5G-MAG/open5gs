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

#include "context.h"
#include "mbs-sbi.h"
#include "nmbspolicycontrol-handler.h"

ogs_sbi_response_t *pcf_mbs_redirect_response(pcf_mbs_answer_t *answer)
{
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response;

    ogs_assert(answer);
    memset(&sendmsg, 0, sizeof(sendmsg));
    /* Another PCF already serves the MBS session: the answer is a redirect to it, with its apiRoot as Location and its instance ID.
     * Basis: 3GPP TS 29.537 V19.4.0, clause 6.1.3.2.3.1. */
    sendmsg.http.location = answer->location;
    sendmsg.http.custom.target_nf_id = answer->target_nf_id;
    response = ogs_sbi_build_response(&sendmsg, answer->status);
    ogs_assert(response);
    return response;
}

void pcf_mbs_send_answer(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, pcf_mbs_answer_t *answer,
        OpenAPI_service_name_e service, const char *resource, const char *id)
{
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response;

    ogs_assert(stream);
    ogs_assert(answer);
    memset(&sendmsg, 0, sizeof(sendmsg));

    if (answer->location) {
        response = pcf_mbs_redirect_response(answer);
        ogs_assert(true == ogs_sbi_server_send_response(stream, response));
    } else if (answer->cause) {
        /* An error is a ProblemDetails with the cause, and a 403 for service information not authorized carries the
         * acceptable service information too.
         * Basis: 3GPP TS 29.537 V19.4.0, clause 6.2.6.4.1. */
        OpenAPI_problem_details_t problem;

        memset(&problem, 0, sizeof(problem));
        problem.is_status = true;
        problem.status = answer->status;
        problem.title = (char *)answer->title;
        problem.cause = (char *)answer->cause;
        sendmsg.http.content_type = (char *)"application/problem+json";
        sendmsg.ProblemDetails = &problem;
        sendmsg.AcceptableMbsServInfo = answer->acceptable;
        response = ogs_sbi_build_response(&sendmsg, answer->status);
        ogs_assert(response);
        ogs_assert(true == ogs_sbi_server_send_response(stream, response));
    } else {
        sendmsg.MbsPolicyData = answer->data;
        sendmsg.MbsAppSessionCtxt = answer->app_data;
        if (answer->status == OGS_SBI_HTTP_STATUS_CREATED) {
            ogs_sbi_server_t *server = ogs_sbi_server_from_stream(stream);
            ogs_sbi_header_t header;

            ogs_assert(server);
            memset(&header, 0, sizeof(header));
            header.service.name = (char *)OpenAPI_service_name_ToString(service);
            header.api.version = (char *)OGS_SBI_API_V1;
            header.resource.component[0] = (char *)resource;
            header.resource.component[1] = (char *)id;
            sendmsg.http.location = ogs_sbi_server_uri(server, &header);
            ogs_assert(sendmsg.http.location);
        }
        response = ogs_sbi_build_response(&sendmsg, answer->status);
        ogs_assert(response);
        ogs_assert(true == ogs_sbi_server_send_response(stream, response));
        if (sendmsg.http.location) ogs_free(sendmsg.http.location);
    }
    pcf_mbs_answer_clear(answer);
}

bool pcf_nmbspolicycontrol_handle(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    pcf_mbs_answer_t answer;
    const char *id;

    ogs_assert(stream);
    ogs_assert(recvmsg);
    memset(&answer, 0, sizeof(answer));

    if (!recvmsg->h.resource.component[0] ||
            strcmp(recvmsg->h.resource.component[0], OGS_SBI_RESOURCE_NAME_MBS_POLICIES)) {
        ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg,
                    "Unknown resource name", recvmsg->h.resource.component[0], NULL));
        return false;
    }
    id = recvmsg->h.resource.component[1];

    SWITCH(recvmsg->h.method)
    CASE(OGS_SBI_HTTP_METHOD_POST)
        if (!id) {
            /* A Create without its MbsPolicyCtxtData lacks the input that the PCF needs, so it is an input error.
             * Basis: 3GPP TS 29.537 V19.4.0, clause 5.2.2.2.2. */
            if (!recvmsg->MbsPolicyCtxtData) {
                ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg,
                        "No MbsPolicyCtxtData", NULL, "ERROR_INPUT_PARAMETERS"));
                return false;
            }
            pcf_mbs_ex_policy_create(stream, recvmsg->MbsPolicyCtxtData);
            return true;
        }
        if (recvmsg->h.resource.component[2] &&
                !strcmp(recvmsg->h.resource.component[2], OGS_SBI_RESOURCE_NAME_UPDATE)) {
            /* clause 6.1.3.3.4.2.2: the "update" custom operation takes the MbsPolicyCtxtDataUpdate */
            if (!recvmsg->MbsPolicyCtxtDataUpdate) {
                ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg,
                        "No MbsPolicyCtxtDataUpdate", NULL, "ERROR_INPUT_PARAMETERS"));
                return false;
            }
            pcf_mbs_ex_policy_update(stream, id, recvmsg->MbsPolicyCtxtDataUpdate);
            return true;
        }
        break;
    CASE(OGS_SBI_HTTP_METHOD_GET)
        if (id && !recvmsg->h.resource.component[2]) {
            pcf_mbs_policy_get(id, &answer);
            pcf_mbs_send_answer(stream, recvmsg, &answer, OpenAPI_service_name_npcf_mbspolicycontrol,
                    OGS_SBI_RESOURCE_NAME_MBS_POLICIES, id);
            return true;
        }
        break;
    CASE(OGS_SBI_HTTP_METHOD_DELETE)
        if (id && !recvmsg->h.resource.component[2]) {
            pcf_mbs_ex_policy_delete(stream, id);
            return true;
        }
        break;
    DEFAULT
    END

    ogs_error("Invalid HTTP method [%s]", recvmsg->h.method);
    ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_FORBIDDEN, recvmsg,
            "Invalid HTTP method", recvmsg->h.method, NULL));
    return false;
}
