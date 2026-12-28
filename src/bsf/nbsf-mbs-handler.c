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
#include "nbsf-mbs-handler.h"

ogs_sbi_response_t *bsf_mbs_redirect_response(bsf_mbs_answer_t *answer)
{
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response;

    ogs_assert(answer);
    memset(&sendmsg, 0, sizeof(sendmsg));
    sendmsg.http.location = answer->location;
    sendmsg.http.custom.target_nf_id = answer->target_nf_id;
    response = ogs_sbi_build_response(&sendmsg, answer->status);
    ogs_assert(response);
    return response;
}

/* The ProblemDetails answer of an error, with the Retry-After header of a 429 or 503. A 403 for an existing binding carries the PCF of that
 * binding as well, as the MbsExtProblemDetails.
 * Basis: 3GPP TS 29.521 V19.7.0, clause 5.3.9.3.1; 3GPP TS 29.500 V19.7.1, clause 5.2.7.2. */
ogs_sbi_response_t *bsf_mbs_error_response(bsf_mbs_answer_t *answer)
{
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response;
    OpenAPI_problem_details_t problem;

    ogs_assert(answer);
    memset(&sendmsg, 0, sizeof(sendmsg));
    memset(&problem, 0, sizeof(problem));
    problem.is_status = true;
    problem.status = answer->status;
    problem.title = (char *)answer->title;
    problem.cause = (char *)answer->cause;
    sendmsg.http.content_type = (char *)"application/problem+json";
    sendmsg.ProblemDetails = &problem;
    sendmsg.AcceptableMbsServInfo = answer->existing;
    response = ogs_sbi_build_response(&sendmsg, answer->status);
    ogs_assert(response);
    if (answer->retry_after[0])
        ogs_sbi_header_set(response->http.headers, "Retry-After", answer->retry_after);
    return response;
}

static void send_answer(ogs_sbi_stream_t *stream, bsf_mbs_answer_t *answer, const char *id)
{
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response;

    ogs_assert(stream);
    ogs_assert(answer);
    memset(&sendmsg, 0, sizeof(sendmsg));

    if (answer->location) {
        response = bsf_mbs_redirect_response(answer);
        ogs_assert(true == ogs_sbi_server_send_response(stream, response));
    } else if (answer->status >= 300) {
        response = bsf_mbs_error_response(answer);
        ogs_assert(true == ogs_sbi_server_send_response(stream, response));
    } else {
        sendmsg.PcfMbsBinding = answer->data;
        sendmsg.PcfMbsBindingList = answer->list;
        if (answer->status == OGS_SBI_HTTP_STATUS_CREATED) {
            ogs_sbi_server_t *server = ogs_sbi_server_from_stream(stream);
            ogs_sbi_header_t header;

            ogs_assert(server);
            memset(&header, 0, sizeof(header));
            header.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_nbsf_management);
            header.api.version = (char *)OGS_SBI_API_V1;
            header.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_PCF_MBS_BINDINGS;
            header.resource.component[1] = (char *)id;
            sendmsg.http.location = ogs_sbi_server_uri(server, &header);
            ogs_assert(sendmsg.http.location);
        }
        response = ogs_sbi_build_response(&sendmsg, answer->status);
        ogs_assert(response);
        ogs_assert(true == ogs_sbi_server_send_response(stream, response));
        if (sendmsg.http.location) ogs_free(sendmsg.http.location);
    }
    bsf_mbs_answer_clear(answer);
}

bool bsf_nbsf_mbs_binding_handle(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    bsf_mbs_answer_t answer;
    const char *id;

    ogs_assert(stream);
    ogs_assert(recvmsg);
    memset(&answer, 0, sizeof(answer));
    id = recvmsg->h.resource.component[1];

    /* the unavailable, overloaded and busy BSF refuses before it looks at the request */
    if (bsf_mbs_binding_check_load((int64_t)time(NULL), &answer)) {
        send_answer(stream, &answer, NULL);
        return false;
    }

    if (recvmsg->h.resource.component[2]) {
        ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, recvmsg,
                "Not found", recvmsg->h.uri, NULL));
        return false;
    }

    SWITCH(recvmsg->h.method)
    CASE(OGS_SBI_HTTP_METHOD_POST)
        if (!id) {
            /* The registration is its PcfMbsBinding; without it the mandatory input is missing.
             * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.7.2. */
            if (!recvmsg->PcfMbsBinding) {
                ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg,
                        "No PcfMbsBinding", NULL, "MANDATORY_IE_MISSING"));
                return false;
            }
            bsf_mbs_binding_register(recvmsg->PcfMbsBinding, &answer);
            send_answer(stream, &answer, answer.binding ? answer.binding->id : NULL);
            return true;
        }
        break;
    CASE(OGS_SBI_HTTP_METHOD_GET)
        if (!id) {
            bsf_mbs_binding_discover(recvmsg->param.mbs_session_id, recvmsg->param.supp_feat, &answer);
            send_answer(stream, &answer, NULL);
            return true;
        }
        break;
    CASE(OGS_SBI_HTTP_METHOD_PATCH)
        if (id) {
            if (!recvmsg->PcfMbsBindingPatch) {
                ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg,
                        "No PcfMbsBindingPatch", NULL, "MANDATORY_IE_MISSING"));
                return false;
            }
            bsf_mbs_binding_update(id, recvmsg->PcfMbsBindingPatch, &answer);
            send_answer(stream, &answer, id);
            return true;
        }
        break;
    CASE(OGS_SBI_HTTP_METHOD_DELETE)
        if (id) {
            bsf_mbs_binding_deregister(id, &answer);
            send_answer(stream, &answer, id);
            return true;
        }
        break;
    DEFAULT
    END

    ogs_error("Invalid HTTP method [%s]", recvmsg->h.method);
    ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, recvmsg,
            "Invalid HTTP method", recvmsg->h.method, NULL));
    return false;
}
