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
#include "nmbspolicycontrol-handler.h"
#include "nmbspolicyauth-handler.h"

bool pcf_nmbspolicyauth_handle(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    pcf_mbs_answer_t answer;
    const char *id;

    ogs_assert(stream);
    ogs_assert(recvmsg);
    memset(&answer, 0, sizeof(answer));

    if (!recvmsg->h.resource.component[0] ||
            strcmp(recvmsg->h.resource.component[0], OGS_SBI_RESOURCE_NAME_CONTEXTS)) {
        ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg,
                    "Unknown resource name", recvmsg->h.resource.component[0], NULL));
        return false;
    }
    id = recvmsg->h.resource.component[1];

    SWITCH(recvmsg->h.method)
    CASE(OGS_SBI_HTTP_METHOD_POST)
        if (!id && !recvmsg->h.resource.component[2]) {
            /* A Create without its MbsAppSessionCtxt lacks the mandatory input, so the answer names the missing IE.
             * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.7.2. */
            if (!recvmsg->MbsAppSessionCtxt) {
                ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg,
                        "No MbsAppSessionCtxt", NULL, "MANDATORY_IE_MISSING"));
                return false;
            }
            pcf_mbs_appctx_create(recvmsg->MbsAppSessionCtxt, &answer);
            pcf_mbs_send_answer(stream, recvmsg, &answer, OpenAPI_service_name_npcf_mbspolicyauth,
                    OGS_SBI_RESOURCE_NAME_CONTEXTS, answer.appctx ? answer.appctx->id : NULL);
            return true;
        }
        break;
    CASE(OGS_SBI_HTTP_METHOD_GET)
        if (id && !recvmsg->h.resource.component[2]) {
            pcf_mbs_appctx_get(id, &answer);
            pcf_mbs_send_answer(stream, recvmsg, &answer, OpenAPI_service_name_npcf_mbspolicyauth,
                    OGS_SBI_RESOURCE_NAME_CONTEXTS, id);
            return true;
        }
        break;
    CASE(OGS_SBI_HTTP_METHOD_PATCH)
        if (id && !recvmsg->h.resource.component[2]) {
            if (!recvmsg->MbsAppSessionCtxtPatch) {
                ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg,
                        "No MbsAppSessionCtxtPatch", NULL, "MANDATORY_IE_MISSING"));
                return false;
            }
            pcf_mbs_appctx_update(id, recvmsg->MbsAppSessionCtxtPatch, &answer);
            pcf_mbs_send_answer(stream, recvmsg, &answer, OpenAPI_service_name_npcf_mbspolicyauth,
                    OGS_SBI_RESOURCE_NAME_CONTEXTS, id);
            return true;
        }
        break;
    CASE(OGS_SBI_HTTP_METHOD_DELETE)
        if (id && !recvmsg->h.resource.component[2]) {
            pcf_mbs_appctx_delete(id, &answer);
            pcf_mbs_send_answer(stream, recvmsg, &answer, OpenAPI_service_name_npcf_mbspolicyauth,
                    OGS_SBI_RESOURCE_NAME_CONTEXTS, id);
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
