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
#include "event.h"
#include "upf-sm.h"
#include "pfcp-path.h"
#include "smf-set.h"

/* === Associations ===================================================== */

static int send_association_response(ogs_pfcp_xact_t *xact, uint8_t type, uint8_t cause);

void upf_smf_set_handle_association_update_request(ogs_pfcp_node_t *node, ogs_pfcp_xact_t *xact,
        const ogs_pfcp_association_update_request_t *req, bool associated)
{
    ogs_assert(node);
    ogs_assert(xact);
    ogs_assert(req);

    /* TS 29.244 V19.6.0 clause 6.2.7.2.2: “shall send a PFCP Association Update Response with an appropriate error cause if the
     * Node ID is not known by the UP Function” */
    if (!associated) {
        ogs_error("PFCP Association Update Request of %s, that has no association", ogs_sockaddr_to_string_static(node->addr_list));
        ogs_expect(OGS_OK == send_association_response(
                xact, OGS_PFCP_ASSOCIATION_UPDATE_RESPONSE_TYPE, OGS_PFCP_CAUSE_NO_ESTABLISHED_PFCP_ASSOCIATION));
        return;
    }
    if (req->cp_function_features.presence)
        ogs_pfcp_self()->cp_function_features.octet5 = req->cp_function_features.u8;
    ogs_expect(OGS_OK == send_association_response(
            xact, OGS_PFCP_ASSOCIATION_UPDATE_RESPONSE_TYPE, OGS_PFCP_CAUSE_REQUEST_ACCEPTED));
}

int upf_smf_set_send_association_release_response(ogs_pfcp_xact_t *xact)
{
    return send_association_response(xact, OGS_PFCP_ASSOCIATION_RELEASE_RESPONSE_TYPE, OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
}

static int send_association_response(ogs_pfcp_xact_t *xact, uint8_t type, uint8_t cause)
{
    ogs_pfcp_message_t *message = NULL;
    ogs_pfcp_tlv_node_id_t node_id_ie;
    ogs_pfcp_tlv_cause_t cause_ie;
    ogs_pfcp_node_id_t node_id;
    ogs_pkbuf_t *n4buf = NULL;
    ogs_pfcp_header_t h;
    int node_id_len = 0;

    if (ogs_pfcp_sockaddr_to_node_id(&node_id, &node_id_len) != OGS_OK)
        return OGS_ERROR;
    memset(&node_id_ie, 0, sizeof(node_id_ie));
    node_id_ie.presence = 1;
    node_id_ie.data = &node_id;
    node_id_ie.len = node_id_len;
    memset(&cause_ie, 0, sizeof(cause_ie));
    cause_ie.presence = 1;
    cause_ie.u8 = cause;

    message = ogs_calloc(1, sizeof(*message));
    ogs_assert(message);
    message->h.type = type;
    if (type == OGS_PFCP_ASSOCIATION_UPDATE_RESPONSE_TYPE) {
        message->pfcp_association_update_response.node_id = node_id_ie;
        message->pfcp_association_update_response.cause = cause_ie;
    }
    if (type == OGS_PFCP_ASSOCIATION_RELEASE_RESPONSE_TYPE) {
        message->pfcp_association_release_response.node_id = node_id_ie;
        message->pfcp_association_release_response.cause = cause_ie;
    }
    n4buf = ogs_pfcp_build_msg(message);
    ogs_free(message);
    if (!n4buf)
        return OGS_ERROR;

    memset(&h, 0, sizeof(h));
    h.type = type;
    if (ogs_pfcp_xact_update_tx(xact, &h, n4buf) != OGS_OK)
        return OGS_ERROR;
    return ogs_pfcp_xact_commit(xact);
}
