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

/* The SMF Change Reason (TS 29.244 V19.6.0 clause 8.2.267) */
#define SMF_NOT_RESPONDING 0x01
/* A flag of the Alternative SMF IP Address (clause 8.2.129) */
#define ALTERNATIVE_PPE 0x04

/* A PFCP session, of a PDU session or of an MBS session */
typedef struct controlled_s {
    upf_sess_t *sess;
    upf_mbs_sess_t *mbs_sess;
    ogs_pfcp_node_t **node;
    upf_smf_control_t *control;
    uint64_t seid;
    const ogs_ip_t *ip;
} controlled_t;

static controlled_t controlled_of(upf_sess_t *sess, upf_mbs_sess_t *mbs_sess)
{
    controlled_t s;

    ogs_assert(!sess != !mbs_sess);
    s.sess = sess;
    s.mbs_sess = mbs_sess;
    s.node = sess ? &sess->pfcp_node : &mbs_sess->pfcp_node;
    s.control = sess ? &sess->smf_control : &mbs_sess->smf_control;
    s.seid = sess ? sess->smf_n4_f_seid.seid : mbs_sess->smf_n4mb_f_seid.seid;
    s.ip = sess ? &sess->smf_n4_f_seid.ip : &mbs_sess->smf_n4mb_f_seid.ip;
    return s;
}

/* === Associations ===================================================== */

static bool same_set(const ogs_pfcp_node_t *a, const ogs_pfcp_node_t *b)
{
    return a == b || (a->smf_set_id && b->smf_set_id && !strcasecmp(a->smf_set_id, b->smf_set_id));
}

static bool is_associated(ogs_pfcp_node_t *node)
{
    return OGS_FSM_CHECK(&node->sm, upf_pfcp_state_associated);
}

/* Returns whether the IE holds the addresses that its flags tell */
static bool read_alternative(const ogs_pfcp_tlv_alternative_smf_ip_address_t *message, ogs_ip_t *ip, bool *preferred)
{
    if (!ogs_pfcp_octet_to_ip(message, ip))
        return false;
    *preferred = *(const uint8_t *)message->data & ALTERNATIVE_PPE;
    return true;
}

static void leave_set(ogs_pfcp_node_t *node)
{
    if (node->smf_set_id)
        ogs_free(node->smf_set_id);
    node->smf_set_id = NULL;
    node->num_of_alternative_smf = 0;
}

/* TS 29.244 V19.6.0 table 7.4.4.1-1: “Several IEs with the same IE type may be present to represent multiple alternative (MB-)SMF IP
 * addresses.” Those of a PFCP Association Update Request replace the former ones. */
static void take_alternatives(ogs_pfcp_node_t *node, const ogs_pfcp_tlv_alternative_smf_ip_address_t *alternative)
{
    int i, num = 0;

    if (!alternative[0].presence)
        return;
    for (i = 0; i < OGS_PFCP_MAX_NUM_OF_ALTERNATIVE_SMF && alternative[i].presence; i++) {
        if (read_alternative(&alternative[i], &node->alternative_smf[num].ip, &node->alternative_smf[num].preferred))
            num++;
        else
            ogs_error("An Alternative SMF IP Address of %s has no address", ogs_sockaddr_to_string_static(node->addr_list));
    }
    node->num_of_alternative_smf = num;
}

void upf_smf_set_learn(ogs_pfcp_node_t *node, bool new, const ogs_pfcp_tlv_cp_function_features_t *features,
        const ogs_pfcp_tlv_smf_set_id_t *smf_set_id, const ogs_pfcp_tlv_alternative_smf_ip_address_t *alternative)
{
    char fqdn[OGS_MAX_FQDN_LEN + 1];

    ogs_assert(node);
    ogs_assert(alternative);

    if (features->presence)
        ogs_pfcp_self()->cp_function_features.octet5 = features->u8;
    if (!upf_self()->smf_set)
        return;
    if (new)
        leave_set(node);
    if (features->presence) {
        ogs_pfcp_cp_function_features_t cp;

        cp.octet5 = features->u8;
        if (!cp.mpas)
            leave_set(node);
        if (cp.mpas && !smf_set_id->presence && !node->smf_set_id)
            ogs_error("The SMF %s sets MPAS and does not give the SMF Set ID", ogs_sockaddr_to_string_static(node->addr_list));
        if (!cp.mpas)
            return;
    }
    if (smf_set_id->presence) {
        /* clause 8.2.131: a spare octet and the FQDN */
        if (!smf_set_id->data || smf_set_id->len < 3 || smf_set_id->len - 1 > OGS_MAX_FQDN_LEN ||
                ogs_fqdn_parse(fqdn, (const char *)smf_set_id->data + 1, smf_set_id->len - 1) <= 0) {
            ogs_error("The SMF Set ID of %s is not an FQDN", ogs_sockaddr_to_string_static(node->addr_list));
        } else {
            if (node->smf_set_id)
                ogs_free(node->smf_set_id);
            node->smf_set_id = ogs_strdup(fqdn);
            ogs_assert(node->smf_set_id);
            ogs_info("The SMF %s is of the SMF set [%s]", ogs_sockaddr_to_string_static(node->addr_list), fqdn);
        }
    }
    take_alternatives(node, alternative);
}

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
    upf_smf_set_learn(node, false, &req->cp_function_features, &req->smf_set_id, req->alternative_smf_ip_address);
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

/* === The PFCP sessions of an SMF that is no more ====================== */

static ogs_pfcp_node_t *node_with_address(const ogs_pfcp_node_t *of_set, const ogs_ip_t *ip);
static ogs_pfcp_node_t *next_smf(ogs_pfcp_node_t *node, const upf_smf_control_t *control);
static void set_tried(upf_smf_control_t *control, ogs_pfcp_node_t *node);
static bool move_sessions(ogs_pfcp_node_t *node, uint8_t change_reason);

bool upf_smf_set_association_released(ogs_pfcp_node_t *node)
{
    bool moved;

    ogs_assert(node);

    /* TS 29.244 V19.6.0 clause 6.2.8.3: “shall delete all the PFCP sessions related to that PFCP association locally, unless the
     * MPAS feature (clause 5.22.3) is used and there is at least another PFCP association remaining established between the UPF
     * and any SMF of the SMF set” */
    moved = move_sessions(node, 0);
    if (node->smf_set_id)
        ogs_free(node->smf_set_id);
    /* its alternatives are still of use to the PFCP sessions that no SMF has taken over yet */
    node->smf_set_id = NULL;
    return !moved;
}

bool upf_smf_set_association_failed(ogs_pfcp_node_t *node)
{
    ogs_assert(node);

    /* TS 23.527 V19.5.0 clause 4.4.3.2: “When a UPF detects that none of the SMF of the SMF set is responsive for a preconfigured
     * time, the UPF shall delete all the session contexts established by any SMF of the SMF set that it may have stored.” */
    return !move_sessions(node, SMF_NOT_RESPONDING) && node->smf_set_id;
}

/* There is another SMF of the set */
static void give_to_next(controlled_t s, uint8_t change_reason)
{
    if (!s.control->moved)
        s.control->from = *s.node;
    s.control->moved = true;
    s.control->change_reason = change_reason;
    s.control->num_of_tried = 0;
    set_tried(s.control, *s.node);
    *s.node = next_smf(*s.node, s.control);
    ogs_assert(*s.node);
}

/* [Implementation-defined] Jaime (UPV): one SMF of the set is asked to take over all the PFCP sessions, at once and not when
 * there is something to report of each: TS 23.527 V19.5.0 clause 4.4.3.2 lets the UPF do either. */
static bool move_sessions(ogs_pfcp_node_t *node, uint8_t change_reason)
{
    ogs_pfcp_user_plane_report_t report;
    upf_mbs_sess_t *mbs_sess = NULL;
    upf_sess_t *sess = NULL;
    upf_smf_control_t control = { .tried = { node }, .num_of_tried = 1 };

    if (!next_smf(node, &control))
        return false;

    memset(&report, 0, sizeof(report));
    report.type.up_initiated_session_request = 1;
    ogs_list_for_each(&upf_self()->sess_list, sess) {
        if (sess->pfcp_node != node)
            continue;
        give_to_next(controlled_of(sess, NULL), change_reason);
        ogs_expect(OGS_OK == upf_pfcp_send_session_report_request(sess, &report));
    }
    ogs_list_for_each(&upf_self()->upf_mbs_sess_list, mbs_sess) {
        if (mbs_sess->pfcp_node != node)
            continue;
        give_to_next(controlled_of(NULL, mbs_sess), change_reason);
        ogs_expect(OGS_OK == upf_pfcp_n4mb_send_session_report_request(mbs_sess, &report));
    }
    ogs_info("The PFCP sessions of %s go on with another SMF of the set [%s]",
            ogs_sockaddr_to_string_static(node->addr_list), node->smf_set_id);
    return true;
}

static bool is_tried(const upf_smf_control_t *control, const ogs_pfcp_node_t *node)
{
    int i;

    for (i = 0; i < control->num_of_tried; i++)
        if (control->tried[i] == node)
            return true;
    return false;
}

static void set_tried(upf_smf_control_t *control, ogs_pfcp_node_t *node)
{
    /* several reports of a PFCP session can fail at the same SMF */
    if (control->num_of_tried < UPF_MAX_NUM_OF_TRIED_SMF && !is_tried(control, node))
        control->tried[control->num_of_tried++] = node;
}

/* The SMF to ask next for a PFCP session that is with \p node, NULL when all those of the set have been tried */
static ogs_pfcp_node_t *next_smf(ogs_pfcp_node_t *node, const upf_smf_control_t *control)
{
    ogs_pfcp_node_t *from = control->moved ? control->from : node, *other = from;
    int preferred, i;

    if (!node->smf_set_id || control->num_of_tried == UPF_MAX_NUM_OF_TRIED_SMF)
        return NULL;
    /* TS 29.244 V19.6.0 clause 5.22.3: “The UPF shall firstly use the IP addresses included in those Alternative SMF IP Address
     * IE(s) with the PPE flag set to "1" (if available) whenever possible, then it may use the IP addresses included in the
     * Alternative SMF IP Address IE(s) without the PPE flag set to "1", to contact an alternative PFCP entity.” */
    for (preferred = 1; preferred >= 0; preferred--) {
        for (i = 0; i < from->num_of_alternative_smf; i++) {
            if (from->alternative_smf[i].preferred != preferred)
                continue;
            other = node_with_address(node, &from->alternative_smf[i].ip);
            if (other && !is_tried(control, other))
                return other;
        }
    }
    other = from;
    do {
        other = ogs_list_next(other);
        if (!other)
            other = ogs_list_first(&ogs_pfcp_self()->pfcp_peer_list);
        if (is_associated(other) && same_set(node, other) && !is_tried(control, other))
            return other;
    } while (other != from);
    return NULL;
}

static ogs_pfcp_node_t *node_with_address(const ogs_pfcp_node_t *of_set, const ogs_ip_t *ip)
{
    ogs_pfcp_node_t *node = NULL, *found = NULL;
    ogs_sockaddr_t *addr = NULL;
    ogs_ip_t copy = *ip;

    if ((!ip->ipv4 && !ip->ipv6) || ogs_ip_to_sockaddr(&copy, ogs_pfcp_self()->pfcp_port, &addr) != OGS_OK)
        return NULL;
    ogs_list_for_each(&ogs_pfcp_self()->pfcp_peer_list, node) {
        if (is_associated(node) && same_set(of_set, node) &&
                ogs_sockaddr_check_any_match(node->addr_list, addr, NULL, false)) {
            found = node;
            break;
        }
    }
    ogs_freeaddrinfo(addr);
    return found;
}

/* === Another SMF takes a PFCP session over ============================ */

static ogs_pfcp_node_t *node_with_id(const ogs_pfcp_node_t *of_set, const ogs_pfcp_tlv_node_id_t *message)
{
    ogs_pfcp_node_t *node = NULL;
    ogs_pfcp_node_id_t node_id;

    memset(&node_id, 0, sizeof(node_id));
    if (message->data)
        memcpy(&node_id, message->data, ogs_min(message->len, sizeof(node_id) - 1));
    if (node_id.type != OGS_PFCP_NODE_ID_IPV4 && node_id.type != OGS_PFCP_NODE_ID_IPV6 && node_id.type != OGS_PFCP_NODE_ID_FQDN)
        return NULL;
    ogs_list_for_each(&ogs_pfcp_self()->pfcp_peer_list, node)
        if (is_associated(node) && same_set(of_set, node) && node->node_id.type != OGS_PFCP_NODE_ID_UNKNOWN &&
                ogs_pfcp_node_id_compare(&node->node_id, &node_id))
            return node;
    return NULL;
}

uint8_t upf_smf_set_check_change(upf_sess_t *sess, upf_mbs_sess_t *mbs_sess,
        const ogs_pfcp_tlv_f_seid_t *cp_f_seid, const ogs_pfcp_tlv_node_id_t *node_id, upf_smf_change_t *change,
        uint16_t *offending_ie_value)
{
    controlled_t s = controlled_of(sess, mbs_sess);

    ogs_assert(cp_f_seid);
    ogs_assert(node_id);
    ogs_assert(change);

    memset(change, 0, sizeof(*change));

    if (cp_f_seid->presence) {
        ogs_pfcp_f_seid_t *f_seid = &change->f_seid;
        void *other = NULL;

        *offending_ie_value = OGS_PFCP_F_SEID_TYPE;
        if (cp_f_seid->data)
            memcpy(f_seid, cp_f_seid->data, ogs_min(cp_f_seid->len, sizeof(*f_seid)));
        if (!cp_f_seid->data || cp_f_seid->len < 1 + sizeof(f_seid->seid) + (f_seid->ipv4 ? OGS_IPV4_LEN : 0) +
                (f_seid->ipv6 ? OGS_IPV6_LEN : 0)) {
            ogs_error("CP F-SEID of length %d", cp_f_seid->len);
            return OGS_PFCP_CAUSE_INVALID_LENGTH;
        }
        if (!f_seid->ipv4 && !f_seid->ipv6) {
            ogs_error("CP F-SEID without address");
            return OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
        }
        f_seid->seid = be64toh(f_seid->seid);
        /* TS 29.244 V19.6.0 clause 5.22.3: “the assigned CP F-SEID shall be unique within the SMF set” */
        other = upf_sess_find_by_smf_n4_f_seid(f_seid);
        if (other && other != (sess ? (void *)sess : (void *)mbs_sess)) {
            ogs_error("The CP F-SEID is that of another PFCP session");
            return OGS_PFCP_CAUSE_REQUEST_REJECTED;
        }
        change->has_f_seid = true;
    }

    /* TS 29.244 V19.6.0 clause 5.22.3: “the SMF that takes over the control of the PFCP session shall provide its own Node ID and
     * may provide a new CP F-SEID” */
    if (node_id->presence) {
        change->node = node_with_id(*s.node, node_id);
        if (!change->node) {
            ogs_error("The SMF that takes the PFCP session over is not of the set of the one that controls it");
            *offending_ie_value = OGS_PFCP_NODE_ID_TYPE;
            return OGS_PFCP_CAUSE_REQUEST_REJECTED;
        }
    } else if (change->has_f_seid) {
        ogs_ip_t ip;

        ogs_assert(OGS_OK == ogs_pfcp_f_seid_to_ip(&change->f_seid, &ip));
        change->node = node_with_address(*s.node, &ip);
    }
    *offending_ie_value = 0;
    return OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
}

void upf_smf_set_apply_change(upf_sess_t *sess, upf_mbs_sess_t *mbs_sess, const upf_smf_change_t *change)
{
    controlled_t s = controlled_of(sess, mbs_sess);

    ogs_assert(change);

    if (change->has_f_seid) {
        if (sess)
            upf_sess_set_smf_n4_f_seid(sess, &change->f_seid);
        else
            upf_mbs_sess_set_smf_n4mb_f_seid(mbs_sess, &change->f_seid);
    }
    if (change->node)
        *s.node = change->node;
    if (change->node || change->has_f_seid)
        memset(s.control, 0, sizeof(*s.control));
}

/* === Reports to an SMF that takes a PFCP session over ================= */

ogs_pkbuf_t *upf_smf_set_add_old_f_seid(upf_sess_t *sess, upf_mbs_sess_t *mbs_sess, ogs_pkbuf_t *n4buf)
{
    controlled_t s = controlled_of(sess, mbs_sess);
    uint8_t ies[4 + 1 + 8 + OGS_IPV4_LEN + OGS_IPV6_LEN + 4 + 1], *p = ies;
    uint16_t type = htobe16(OGS_PFCP_F_SEID_TYPE), len = 0;
    uint64_t seid = htobe64(s.seid);
    ogs_pkbuf_t *new = NULL;

    ogs_assert(n4buf);

    /* TS 29.244 V19.6.0 table 7.5.8.1-1: “it shall indicate the CP F-SEID assigned by the previous SMF to the PFCP
     * session” */
    len = 1 + sizeof(seid) + (s.ip->ipv4 ? OGS_IPV4_LEN : 0) + (s.ip->ipv6 ? OGS_IPV6_LEN : 0);
    memcpy(p, &type, 2);
    p[2] = len >> 8;
    p[3] = len & 0xff;
    p[4] = (s.ip->ipv4 ? 0x02 : 0) | (s.ip->ipv6 ? 0x01 : 0);
    memcpy(p + 5, &seid, sizeof(seid));
    p += 5 + sizeof(seid);
    if (s.ip->ipv4) {
        memcpy(p, &s.ip->addr, OGS_IPV4_LEN);
        p += OGS_IPV4_LEN;
    }
    if (s.ip->ipv6) {
        memcpy(p, s.ip->addr6, OGS_IPV6_LEN);
        p += OGS_IPV6_LEN;
    }
    if (s.control->change_reason) {
        type = htobe16(OGS_PFCP_SMF_CHANGE_REASON_TYPE);
        memcpy(p, &type, 2);
        p[2] = 0;
        p[3] = 1;
        p[4] = s.control->change_reason;
        p += 5;
    }

    new = ogs_pkbuf_alloc(NULL, OGS_TLV_MAX_HEADROOM + n4buf->len + (p - ies));
    ogs_assert(new);
    ogs_pkbuf_reserve(new, OGS_TLV_MAX_HEADROOM);
    ogs_pkbuf_put_data(new, n4buf->data, n4buf->len);
    ogs_pkbuf_put_data(new, ies, p - ies);
    ogs_pkbuf_free(n4buf);
    return new;
}

ogs_pfcp_node_t *upf_smf_set_node_of_report(ogs_pfcp_node_t *from, const ogs_pfcp_header_t *h)
{
    ogs_pfcp_node_t *node = NULL;
    ogs_pfcp_xact_t *xact = NULL;

    ogs_assert(from);
    ogs_assert(h);

    if (h->type != OGS_PFCP_SESSION_REPORT_RESPONSE_TYPE || !from->smf_set_id)
        return from;
    ogs_list_for_each(&from->local_list, xact)
        if (xact->xid == OGS_PFCP_SQN_TO_XID(h->sqn))
            return from;
    ogs_list_for_each(&ogs_pfcp_self()->pfcp_peer_list, node) {
        if (!same_set(from, node))
            continue;
        ogs_list_for_each(&node->local_list, xact)
            if (xact->xid == OGS_PFCP_SQN_TO_XID(h->sqn) && xact->seq[0].type == OGS_PFCP_SESSION_REPORT_REQUEST_TYPE)
                return node;
    }
    return from;
}

/* The IEs of a PFCP Session Report Request without what upf_smf_set_add_old_f_seid() added */
static ogs_pkbuf_t *copy_without_old_f_seid(const ogs_pkbuf_t *sent)
{
    ogs_pkbuf_t *n4buf = ogs_pkbuf_alloc(NULL, OGS_TLV_MAX_HEADROOM + sent->len);
    const uint8_t *ie = sent->data + OGS_PFCP_HEADER_LEN, *end = sent->data + sent->len;

    ogs_assert(n4buf);
    ogs_pkbuf_reserve(n4buf, OGS_TLV_MAX_HEADROOM);
    while (end - ie >= 4) {
        int type = ie[0] << 8 | ie[1], len = 4 + (ie[2] << 8 | ie[3]);

        ogs_assert(len <= end - ie);
        if (type != OGS_PFCP_F_SEID_TYPE && type != OGS_PFCP_SMF_CHANGE_REASON_TYPE)
            ogs_pkbuf_put_data(n4buf, ie, len);
        ie += len;
    }
    return n4buf;
}

/* The report of \p xact to the SMF that the PFCP session has now */
static bool send_to_current(controlled_t *s, ogs_pfcp_xact_t *xact)
{
    ogs_pkbuf_t *n4buf = copy_without_old_f_seid(xact->seq[0].pkbuf);

    if (s->control->moved)
        n4buf = upf_smf_set_add_old_f_seid(s->sess, s->mbs_sess, n4buf);
    return (s->sess ? upf_pfcp_send_session_report(s->sess, n4buf) :
            upf_pfcp_n4mb_send_session_report(s->mbs_sess, n4buf)) == OGS_OK;
}

/* The report of \p xact again, to another SMF of the set */
static bool send_again(controlled_t *s, ogs_pfcp_xact_t *xact, ogs_pfcp_node_t *to, uint8_t change_reason)
{
    if (!to || is_tried(s->control, to)) {
        ogs_error("No SMF of the set takes the PFCP Session Report Request");
        s->control->num_of_tried = 0;
        return false;
    }

    if (!s->control->moved) {
        s->control->moved = true;
        s->control->from = *s->node;
        s->control->change_reason = change_reason;
    }
    *s->node = to;
    return send_to_current(s, xact);
}

bool upf_smf_set_handle_report_response(upf_sess_t *sess, upf_mbs_sess_t *mbs_sess, ogs_pfcp_node_t *from,
        ogs_pfcp_xact_t *xact, const ogs_pfcp_session_report_response_t *rsp)
{
    controlled_t s = controlled_of(sess, mbs_sess);
    upf_smf_change_t change;
    uint16_t offending_ie_value = 0;
    bool preferred = false;
    ogs_ip_t ip;

    ogs_assert(from);
    ogs_assert(xact);
    ogs_assert(rsp);

    if (!rsp->cause.presence)
        return false;

    if (rsp->cause.u8 == OGS_PFCP_CAUSE_REQUEST_ACCEPTED) {
        if (upf_smf_set_check_change(sess, mbs_sess, &rsp->cp_f_seid, &rsp->node_id, &change, &offending_ie_value) ==
                OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
            upf_smf_set_apply_change(sess, mbs_sess, &change);
        /* the F-SEID may be the same */
        if (*s.node == from)
            memset(s.control, 0, sizeof(*s.control));
        return false;
    }

    if (!(*s.node)->smf_set_id)
        return false;
    /* TS 29.244 V19.6.0 clause 5.22.3: “An SMF may redirect a UPF initiated PFCP session related request to another PFCP entity
     * pertaining to the same SMF or to a different SMF in the SMF set by rejecting the request with the cause "Redirection
     * Requested" and with the IP address of the new entity to contact.” */
    if (rsp->cause.u8 == OGS_PFCP_CAUSE_REDIRECTION_REQUESTED) {
        if (!rsp->alternative_smf_ip_address.presence || !read_alternative(&rsp->alternative_smf_ip_address, &ip, &preferred)) {
            ogs_error("The redirection of a PFCP Session Report Request has no address");
            return false;
        }
        set_tried(s.control, xact->node);
        return send_again(&s, xact, node_with_address(*s.node, &ip), 0);
    }
    if (!s.control->moved)
        return false;
    set_tried(s.control, xact->node);
    return send_again(&s, xact, next_smf(*s.node, s.control), 0);
}

bool upf_smf_set_report_not_answered(upf_sess_t *sess, upf_mbs_sess_t *mbs_sess, ogs_pfcp_xact_t *xact)
{
    controlled_t s = controlled_of(sess, mbs_sess);

    ogs_assert(xact);

    if (!(*s.node)->smf_set_id)
        return false;
    /* the PFCP session went to another SMF meanwhile: that one gets the report too, whether it has taken it over or is still asked to */
    if (*s.node != xact->node)
        return send_to_current(&s, xact);
    set_tried(s.control, xact->node);
    /* TS 29.244 V19.6.0 clause 5.22.3: “The UPF shall initiate PFCP session related requests (e.g. PFCP Session Report
     * Request) towards another PFCP entity pertaining to the same SMF or to another SMF in the SMF set” (6)) */
    return send_again(&s, xact, next_smf(*s.node, s.control), SMF_NOT_RESPONDING);
}
