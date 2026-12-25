/*
 * The UPF and the MB-UPF in front of an (MB-)SMF set: see smf-set.h.
 */

#include "context.h"
#include "smf-set.h"
#include "upf-sm.h"

bool upf_smf_set_same(const ogs_pfcp_node_t *a, const ogs_pfcp_node_t *b)
{
    return a->smf_set_id[0] && a->cp_function_features.mpas &&
        b->smf_set_id[0] && b->cp_function_features.mpas &&
        strcasecmp(a->smf_set_id, b->smf_set_id) == 0;
}

static bool node_has_ip(const ogs_pfcp_node_t *node, const ogs_ip_t *ip)
{
    const ogs_sockaddr_t *addr;

    for (addr = node->addr_list; addr; addr = addr->next) {
        if (ip->ipv4 && addr->ogs_sa_family == AF_INET && addr->sin.sin_addr.s_addr == ip->addr)
            return true;
        if (ip->ipv6 && addr->ogs_sa_family == AF_INET6 &&
                memcmp(&addr->sin6.sin6_addr, ip->addr6, OGS_IPV6_LEN) == 0)
            return true;
    }
    return false;
}

static bool node_is_up(ogs_pfcp_node_t *node)
{
    return OGS_FSM_CHECK(&node->sm, upf_pfcp_state_associated);
}

ogs_pfcp_node_t *upf_smf_set_pick(ogs_pfcp_node_t *node)
{
    ogs_pfcp_node_t *other = NULL, *any = NULL, *alternative = NULL, *preferred = NULL;
    int i;

    ogs_assert(node);

    ogs_list_for_each(&ogs_pfcp_self()->pfcp_peer_list, other) {
        if (other == node || !node_is_up(other) || !upf_smf_set_same(node, other))
            continue;
        if (!any)
            any = other;
        for (i = 0; i < node->num_of_alt_smf; i++) {
            if (!node_has_ip(other, &node->alt_smf[i].ip))
                continue;
            if (node->alt_smf[i].ppe && !preferred)
                preferred = other;
            else if (!alternative)
                alternative = other;
        }
    }

    /* the preferred alternative entities first, then the other alternatives, then the SMF Set ID is enough.
     * Basis: 3GPP TS 29.244 V19.6.0, clause 5.22.3. */
    return preferred ? preferred : alternative ? alternative : any;
}

static void move_timeout(ogs_pfcp_xact_t *xact, void *data)
{
    ogs_error("No PFCP Session Report Response to the Session Report Request that moves a PFCP session");
}

/*
 * The UPF sends the request with the SEID field set to zero and the CP F-SEID that the previous SMF assigned.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 5.22.3.
 */
static int send_move(ogs_pfcp_node_t *to, uint64_t seid, const ogs_ip_t *ip, uint8_t reason)
{
    ogs_pfcp_f_seid_t old_cp_f_seid;
    ogs_pfcp_header_t h;
    ogs_pfcp_xact_t *xact = NULL;
    ogs_pkbuf_t *n4buf = NULL;
    int rv;

    memset(&old_cp_f_seid, 0, sizeof(old_cp_f_seid));
    old_cp_f_seid.seid = seid;
    if (ip->ipv4 && ip->ipv6) {
        old_cp_f_seid.ipv4 = 1;
        old_cp_f_seid.ipv6 = 1;
        old_cp_f_seid.both.addr = ip->addr;
        memcpy(old_cp_f_seid.both.addr6, ip->addr6, OGS_IPV6_LEN);
    } else if (ip->ipv4) {
        old_cp_f_seid.ipv4 = 1;
        old_cp_f_seid.addr = ip->addr;
    } else if (ip->ipv6) {
        old_cp_f_seid.ipv6 = 1;
        memcpy(old_cp_f_seid.addr6, ip->addr6, OGS_IPV6_LEN);
    }

    memset(&h, 0, sizeof(h));
    h.type = OGS_PFCP_SESSION_REPORT_REQUEST_TYPE;
    h.seid = 0;

    xact = ogs_pfcp_xact_local_create(to, move_timeout, NULL);
    if (!xact) {
        ogs_error("ogs_pfcp_xact_local_create() failed");
        return OGS_ERROR;
    }
    n4buf = ogs_pfcp_up_build_session_report_request_move(h.type, &old_cp_f_seid, reason);
    if (!n4buf) {
        ogs_pfcp_xact_delete(xact);
        return OGS_ERROR;
    }
    rv = ogs_pfcp_xact_update_tx(xact, &h, n4buf);
    if (rv != OGS_OK) {
        ogs_error("ogs_pfcp_xact_update_tx() failed");
        return OGS_ERROR;
    }
    return ogs_pfcp_xact_commit(xact);
}

int upf_smf_set_move_sessions(ogs_pfcp_node_t *node, ogs_pfcp_node_t *to, uint8_t reason)
{
    upf_sess_t *sess = NULL;
    upf_mbs_sess_t *mbs_sess = NULL;
    int moved = 0;

    ogs_assert(node);
    ogs_assert(to);

    ogs_list_for_each(&upf_self()->sess_list, sess) {
        if (sess->pfcp_node != node)
            continue;
        if (send_move(to, sess->smf_n4_f_seid.seid, &sess->smf_n4_f_seid.ip, reason) == OGS_OK)
            moved++;
    }
    ogs_list_for_each(&upf_self()->upf_mbs_sess_list, mbs_sess) {
        if (mbs_sess->pfcp_node != node)
            continue;
        if (send_move(to, mbs_sess->smf_n4mb_f_seid.seid, &mbs_sess->smf_n4mb_f_seid.ip, reason) == OGS_OK)
            moved++;
    }
    return moved;
}

void upf_smf_set_association_released(ogs_pfcp_node_t *node)
{
    ogs_pfcp_node_t *to = NULL;
    upf_sess_t *sess = NULL, *next = NULL;
    upf_mbs_sess_t *mbs_sess = NULL, *mbs_next = NULL;

    ogs_assert(node);

    /* Unless MPAS is used and another PFCP association of the set remains, the UP function deletes the PFCP sessions of the association.
     * Basis: 3GPP TS 29.244 V19.6.0, clause 6.2.8.3. */
    to = upf_smf_set_pick(node);
    if (to) {
        upf_smf_set_move_sessions(node, to, UPF_SMF_CHANGE_REASON_NONE);
    } else {
        ogs_list_for_each_safe(&upf_self()->sess_list, next, sess)
            if (sess->pfcp_node == node)
                upf_sess_remove(sess);
        ogs_list_for_each_safe(&upf_self()->upf_mbs_sess_list, mbs_next, mbs_sess)
            if (mbs_sess->pfcp_node == node)
                upf_mbs_sess_remove(mbs_sess);
    }

    /* the UP function deletes the association and what it knows of the CP function */
    memset(&node->cp_function_features, 0, sizeof(node->cp_function_features));
    memset(node->smf_set_id, 0, sizeof(node->smf_set_id));
    node->num_of_alt_smf = 0;
}

void upf_smf_set_node_lost(ogs_pfcp_node_t *node)
{
    ogs_pfcp_node_t *to = NULL;

    ogs_assert(node);

    /* the SMF that does not answer its heartbeats: its PFCP sessions go to another SMF of the set, and are deleted only when every SMF of the set
     * fails. Basis: 3GPP TS 29.244 V19.6.0, clause 5.22.3. */
    to = upf_smf_set_pick(node);
    if (to)
        upf_smf_set_move_sessions(node, to, UPF_SMF_CHANGE_REASON_MPSNR);
}

void upf_smf_set_session_taken_over(upf_sess_t *sess, ogs_pfcp_node_t *node, const ogs_pfcp_session_report_response_t *rsp)
{
    ogs_pfcp_f_seid_t f_seid;

    ogs_assert(sess);
    ogs_assert(node);
    ogs_assert(rsp);

    if (!rsp->cp_f_seid.presence || !rsp->cp_f_seid.data || rsp->cp_f_seid.len < 1 + sizeof(uint64_t))
        return;

    memset(&f_seid, 0, sizeof(f_seid));
    memcpy(&f_seid, rsp->cp_f_seid.data, ogs_min(rsp->cp_f_seid.len, sizeof(f_seid)));
    f_seid.seid = be64toh(f_seid.seid);
    if (!upf_sess_set_smf_n4_f_seid(sess, &f_seid))
        return;
    sess->pfcp_node = node;
}

void upf_smf_set_mbs_session_taken_over(upf_mbs_sess_t *mbs_sess, ogs_pfcp_node_t *node, const ogs_pfcp_session_report_response_t *rsp)
{
    ogs_pfcp_f_seid_t f_seid;

    ogs_assert(mbs_sess);
    ogs_assert(node);
    ogs_assert(rsp);

    if (!rsp->cp_f_seid.presence || !rsp->cp_f_seid.data || rsp->cp_f_seid.len < 1 + sizeof(uint64_t))
        return;

    memset(&f_seid, 0, sizeof(f_seid));
    memcpy(&f_seid, rsp->cp_f_seid.data, ogs_min(rsp->cp_f_seid.len, sizeof(f_seid)));
    f_seid.seid = be64toh(f_seid.seid);
    if (!upf_mbs_sess_set_smf_n4mb_f_seid(mbs_sess, &f_seid))
        return;
    mbs_sess->pfcp_node = node;
}
