/*
 * The UPF and the MB-UPF in front of an (MB-)SMF set: see smf-set.h.
 */

#include "context.h"
#include "smf-set.h"
#include "upf-sm.h"
#include "pfcp-path.h"

int upf_smf_set_parse_config(ogs_yaml_iter_t *iter)
{
    ogs_yaml_iter_t set_iter;

    ogs_yaml_iter_recurse(iter, &set_iter);
    while (ogs_yaml_iter_next(&set_iter)) {
        const char *key = ogs_yaml_iter_key(&set_iter);

        ogs_assert(key);
        if (!strcmp(key, "advertise")) {
            ogs_yaml_iter_t item;

            ogs_yaml_iter_recurse(&set_iter, &item);
            do {
                const char *v;

                if (ogs_yaml_iter_type(&item) == YAML_SEQUENCE_NODE) {
                    if (!ogs_yaml_iter_next(&item))
                        break;
                }
                v = ogs_yaml_iter_value(&item);
                if (v && !strcmp(v, "sset"))
                    ogs_pfcp_self()->up_function_features.sset = 1;
                else if (v && !strcmp(v, "mpas"))
                    ogs_pfcp_self()->up_function_features.mpas = 1;
                else {
                    ogs_error("Invalid upf.smf_set.advertise in '%s': sset or mpas", ogs_app()->file);
                    return OGS_ERROR;
                }
            } while (ogs_yaml_iter_type(&item) == YAML_SEQUENCE_NODE);
        } else {
            ogs_warn("unknown key `upf.smf_set.%s`", key);
        }
    }
    return OGS_OK;
}

ogs_pfcp_node_t *upf_smf_set_root(ogs_pfcp_node_t *node)
{
    ogs_assert(node);
    return node->sset_parent ? node->sset_parent : node;
}

bool upf_smf_set_is_sset(ogs_pfcp_node_t *node)
{
    ogs_pfcp_node_t *root = upf_smf_set_root(node);

    return root->cp_function_features.sset && root->smf_set_id[0];
}

/* The (MB-)SMFs of a set: the PFCP associations that gave the same SMF Set ID with the MPAS feature, and the SMFs of the set of an association
 * with the SSET feature, whose Node ID is the FQDN of the set. */
static bool in_a_set(const ogs_pfcp_node_t *node)
{
    return node->smf_set_id[0] && (node->cp_function_features.mpas || node->cp_function_features.sset);
}

bool upf_smf_set_same(const ogs_pfcp_node_t *a, const ogs_pfcp_node_t *b)
{
    a = upf_smf_set_root((ogs_pfcp_node_t *)a);
    b = upf_smf_set_root((ogs_pfcp_node_t *)b);

    return in_a_set(a) && in_a_set(b) && strcasecmp(a->smf_set_id, b->smf_set_id) == 0;
}

static bool ip_same(const ogs_ip_t *a, const ogs_ip_t *b)
{
    if (a->ipv4 && b->ipv4)
        return a->addr == b->addr;
    if (a->ipv6 && b->ipv6)
        return memcmp(a->addr6, b->addr6, OGS_IPV6_LEN) == 0;
    return false;
}

static bool sockaddr_to_ip(const ogs_sockaddr_t *addr, ogs_ip_t *ip)
{
    memset(ip, 0, sizeof(*ip));
    if (addr->ogs_sa_family == AF_INET) {
        ip->ipv4 = 1;
        ip->len = OGS_IPV4_LEN;
        ip->addr = addr->sin.sin_addr.s_addr;
        return true;
    }
    if (addr->ogs_sa_family == AF_INET6) {
        ip->ipv6 = 1;
        ip->len = OGS_IPV6_LEN;
        memcpy(ip->addr6, &addr->sin6.sin6_addr, OGS_IPV6_LEN);
        return true;
    }
    return false;
}

static void ip_to_sockaddr(const ogs_ip_t *ip, ogs_sockaddr_t *addr)
{
    memset(addr, 0, sizeof(*addr));
    if (ip->ipv4) {
        addr->ogs_sa_family = AF_INET;
        addr->sin.sin_addr.s_addr = ip->addr;
    } else {
        addr->ogs_sa_family = AF_INET6;
        memcpy(&addr->sin6.sin6_addr, ip->addr6, OGS_IPV6_LEN);
    }
    addr->ogs_sin_port = htobe16(ogs_pfcp_self()->pfcp_port);
}

static bool node_has_ip(const ogs_pfcp_node_t *node, const ogs_ip_t *ip)
{
    const ogs_sockaddr_t *addr;
    ogs_ip_t other;

    for (addr = node->addr_list; addr; addr = addr->next)
        if (sockaddr_to_ip(addr, &other) && ip_same(ip, &other))
            return true;
    return false;
}

static bool node_is_up(ogs_pfcp_node_t *node)
{
    return OGS_FSM_CHECK(&node->sm, upf_pfcp_state_associated);
}

/*
 * The association with the SSET feature that has the SMF at \p from in its SMF set: the address of the SMF that sent the association request,
 * an address that the FQDN of the set resolves to, or one of the Alternative SMF IP Addresses that the association gave.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 5.22.2.
 */
ogs_pfcp_node_t *upf_smf_set_sset_parent_of(const ogs_sockaddr_t *from)
{
    ogs_pfcp_node_t *node = NULL;
    ogs_ip_t ip;
    int i;

    if (!sockaddr_to_ip(from, &ip))
        return NULL;
    ogs_list_for_each(&ogs_pfcp_self()->pfcp_peer_list, node) {
        if (node->sset_parent || !node->cp_function_features.sset || !node->smf_set_id[0])
            continue;
        if (node_has_ip(node, &ip))
            return node;
        for (i = 0; i < node->num_of_alt_smf; i++)
            if (ip_same(&ip, &node->alt_smf[i].ip))
                return node;
    }
    return NULL;
}

ogs_pfcp_node_t *upf_smf_set_entity_find(ogs_pfcp_node_t *parent, const ogs_sockaddr_t *addr)
{
    ogs_pfcp_node_t *node = NULL;
    ogs_ip_t ip;

    if (!sockaddr_to_ip(addr, &ip))
        return NULL;
    ogs_list_for_each(&ogs_pfcp_self()->pfcp_peer_list, node)
        if (node->sset_parent == parent && node_has_ip(node, &ip))
            return node;
    return NULL;
}

/*
 * The PFCP entities that the UPF can contact for the sessions of \p node, in the order of the use: the alternative PFCP entities that the
 * association gave with the PPE flag, then those without it, then the other SMFs of the set that the UPF knows, then the addresses that the FQDN
 * of the set resolves to. The address of \p node itself is not one of them.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 5.22.2.
 */
#define MAX_CANDIDATES 32

static void add_candidate(const ogs_pfcp_node_t *node, ogs_ip_t *out, int *n, const ogs_ip_t *ip)
{
    int i;

    if (*n >= MAX_CANDIDATES || node_has_ip(node, ip))
        return;
    for (i = 0; i < *n; i++)
        if (ip_same(&out[i], ip))
            return;
    out[(*n)++] = *ip;
}

static int candidates(ogs_pfcp_node_t *node, ogs_ip_t *out)
{
    ogs_pfcp_node_t *root = upf_smf_set_root(node), *other = NULL;
    const ogs_sockaddr_t *addr = NULL;
    ogs_ip_t ip;
    int n = 0, i, ppe;

    for (ppe = 1; ppe >= 0; ppe--)
        for (i = 0; i < root->num_of_alt_smf; i++)
            if (root->alt_smf[i].ppe == (bool)ppe)
                add_candidate(node, out, &n, &root->alt_smf[i].ip);
    ogs_list_for_each(&ogs_pfcp_self()->pfcp_peer_list, other) {
        if (other->sset_parent != root || other == node || !node_is_up(other))
            continue;
        for (addr = other->addr_list; addr; addr = addr->next)
            if (sockaddr_to_ip(addr, &ip))
                add_candidate(node, out, &n, &ip);
    }
    for (addr = root->addr_list; addr; addr = addr->next)
        if (sockaddr_to_ip(addr, &ip))
            add_candidate(node, out, &n, &ip);
    return n;
}

static ogs_pfcp_node_t *pick_entity(ogs_pfcp_node_t *node, int nth)
{
    ogs_ip_t list[MAX_CANDIDATES];
    ogs_sockaddr_t addr;
    int n = candidates(node, list);

    if (nth >= n)
        return NULL;
    ip_to_sockaddr(&list[nth], &addr);
    return upf_pfcp_sset_entity(upf_smf_set_root(node), &addr);
}

/* Another PFCP association of the set (the MPAS feature) that is up: the one at the preferred alternative address (PPE) that \p node gave, else the one at another
 * alternative address, else any. */
static ogs_pfcp_node_t *pick_association(ogs_pfcp_node_t *node)
{
    ogs_pfcp_node_t *other = NULL, *any = NULL, *alternative = NULL, *preferred = NULL;
    int i;

    ogs_list_for_each(&ogs_pfcp_self()->pfcp_peer_list, other) {
        if (other == node || other->sset_parent || !node_is_up(other) || !upf_smf_set_same(node, other))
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

ogs_pfcp_node_t *upf_smf_set_pick_nth(ogs_pfcp_node_t *node, int nth)
{
    ogs_assert(node);

    if (upf_smf_set_is_sset(node))
        return pick_entity(node, nth);
    return nth == 0 ? pick_association(node) : NULL;
}

ogs_pfcp_node_t *upf_smf_set_pick(ogs_pfcp_node_t *node)
{
    return upf_smf_set_pick_nth(node, 0);
}

/* What the UPF keeps of a request that moves a session, to send it to the next alternative when the entity does not answer, or to the entity that
 * the SMF redirects it to */
typedef struct move_ctx_s {
    uint64_t        seid;       /* the SEID of the CP F-SEID that the previous SMF assigned */
    ogs_ip_t        ip;         /* and its address */
    uint8_t         reason;     /* the SMF Change Reason */
    ogs_pfcp_node_t *from;      /* the PFCP entity that the session is moved from */
    int             next;       /* the alternative to try when this one does not answer */
    int             redirects;
} move_ctx_t;

#define MAX_REDIRECTS 4

static int send_move(ogs_pfcp_node_t *to, move_ctx_t *ctx);

static void move_timeout(ogs_pfcp_xact_t *xact, void *data)
{
    move_ctx_t *ctx = data;
    ogs_pfcp_node_t *to = NULL;

    ogs_error("No PFCP Session Report Response to the Session Report Request that moves a PFCP session");

    /* the next alternative PFCP entity, as the one that was tried did not respond.
     * Basis: 3GPP TS 29.244 V19.6.0, clause 5.22.2. */
    if (ctx->from && (to = upf_smf_set_pick_nth(ctx->from, ctx->next)) != NULL) {
        ctx->next++;
        if (send_move(to, ctx) == OGS_OK)
            return;
    }
    ogs_free(ctx);
}

/*
 * The UPF sends the request with the SEID field set to zero and the CP F-SEID that the previous SMF assigned.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 5.22.3.
 */
static int send_move(ogs_pfcp_node_t *to, move_ctx_t *ctx)
{
    ogs_pfcp_f_seid_t old_cp_f_seid;
    ogs_pfcp_header_t h;
    ogs_pfcp_xact_t *xact = NULL;
    ogs_pkbuf_t *n4buf = NULL;
    int rv;

    memset(&old_cp_f_seid, 0, sizeof(old_cp_f_seid));
    old_cp_f_seid.seid = ctx->seid;
    if (ctx->ip.ipv4 && ctx->ip.ipv6) {
        old_cp_f_seid.ipv4 = 1;
        old_cp_f_seid.ipv6 = 1;
        old_cp_f_seid.both.addr = ctx->ip.addr;
        memcpy(old_cp_f_seid.both.addr6, ctx->ip.addr6, OGS_IPV6_LEN);
    } else if (ctx->ip.ipv4) {
        old_cp_f_seid.ipv4 = 1;
        old_cp_f_seid.addr = ctx->ip.addr;
    } else if (ctx->ip.ipv6) {
        old_cp_f_seid.ipv6 = 1;
        memcpy(old_cp_f_seid.addr6, ctx->ip.addr6, OGS_IPV6_LEN);
    }

    memset(&h, 0, sizeof(h));
    h.type = OGS_PFCP_SESSION_REPORT_REQUEST_TYPE;
    h.seid = 0;

    xact = ogs_pfcp_xact_local_create(to, move_timeout, ctx);
    if (!xact) {
        ogs_error("ogs_pfcp_xact_local_create() failed");
        return OGS_ERROR;
    }
    n4buf = ogs_pfcp_up_build_session_report_request_move(h.type, &old_cp_f_seid, ctx->reason);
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

static int move_session(ogs_pfcp_node_t *node, ogs_pfcp_node_t *to, uint64_t seid, const ogs_ip_t *ip, uint8_t reason)
{
    move_ctx_t *ctx = ogs_calloc(1, sizeof(*ctx));

    if (!ctx) {
        ogs_error("ogs_calloc() failed");
        return OGS_ERROR;
    }
    ctx->seid = seid;
    ctx->ip = *ip;
    ctx->reason = reason;
    ctx->from = node;
    ctx->next = 1;
    if (send_move(to, ctx) != OGS_OK) {
        ogs_free(ctx);
        return OGS_ERROR;
    }
    return OGS_OK;
}

void *upf_smf_set_move_of(const ogs_pfcp_xact_t *xact)
{
    return xact->cb == move_timeout ? xact->data : NULL;
}

/* The first address of an Alternative SMF IP Address IE (clause 8.2.129): the IPv4 address, else the IPv6 address */
static bool alternative_address(const ogs_pfcp_tlv_alternative_smf_ip_address_t *ie, ogs_ip_t *ip)
{
    const uint8_t *d = ie->data;

    if (!ie->presence || !d || ie->len < 1)
        return false;
    memset(ip, 0, sizeof(*ip));
    if ((d[0] & 0x02) && ie->len >= 1 + OGS_IPV4_LEN) {
        ip->ipv4 = 1;
        ip->len = OGS_IPV4_LEN;
        memcpy(&ip->addr, d + 1, OGS_IPV4_LEN);
        return true;
    }
    if ((d[0] & 0x01) && ie->len >= 1 + ((d[0] & 0x02) ? OGS_IPV4_LEN : 0) + OGS_IPV6_LEN) {
        ip->ipv6 = 1;
        ip->len = OGS_IPV6_LEN;
        memcpy(ip->addr6, d + 1 + ((d[0] & 0x02) ? OGS_IPV4_LEN : 0), OGS_IPV6_LEN);
        return true;
    }
    return false;
}

bool upf_smf_set_move_answered(void *move, uint8_t cause, const ogs_pfcp_session_report_response_t *rsp, ogs_pfcp_node_t *answering)
{
    move_ctx_t *ctx = move;
    ogs_pfcp_node_t *to = NULL, *other = NULL;
    ogs_ip_t ip;

    if (!ctx)
        return false;

    /* The SMF rejects the request with the cause "Redirection Requested" and the IP address of the new entity to contact: the UPF sends the request there,
     * with the SEID field set to zero and the CP F-SEID that the previous SMF assigned.
     * Basis: 3GPP TS 29.244 V19.6.0, clause 5.22.2. */
    if (cause == OGS_PFCP_CAUSE_REDIRECTION_REQUESTED && ctx->redirects < MAX_REDIRECTS &&
            alternative_address(&rsp->alternative_smf_ip_address, &ip)) {
        if (upf_smf_set_is_sset(answering)) {
            ogs_sockaddr_t addr;

            ip_to_sockaddr(&ip, &addr);
            to = upf_pfcp_sset_entity(upf_smf_set_root(answering), &addr);
        } else {
            ogs_list_for_each(&ogs_pfcp_self()->pfcp_peer_list, other)
                if (!other->sset_parent && node_is_up(other) && upf_smf_set_same(answering, other) && node_has_ip(other, &ip)) {
                    to = other;
                    break;
                }
        }
        if (to) {
            ctx->redirects++;
            if (send_move(to, ctx) == OGS_OK)
                return true;
        } else {
            ogs_error("Redirection Requested to an address that is of no PFCP entity of the SMF set");
        }
    }
    ogs_free(ctx);
    return false;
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
        if (move_session(node, to, sess->smf_n4_f_seid.seid, &sess->smf_n4_f_seid.ip, reason) == OGS_OK)
            moved++;
    }
    ogs_list_for_each(&upf_self()->upf_mbs_sess_list, mbs_sess) {
        if (mbs_sess->pfcp_node != node)
            continue;
        if (move_session(node, to, mbs_sess->smf_n4mb_f_seid.seid, &mbs_sess->smf_n4mb_f_seid.ip, reason) == OGS_OK)
            moved++;
    }
    return moved;
}

static bool controls_sessions(ogs_pfcp_node_t *node)
{
    upf_sess_t *sess = NULL;
    upf_mbs_sess_t *mbs_sess = NULL;

    ogs_list_for_each(&upf_self()->sess_list, sess)
        if (sess->pfcp_node == node)
            return true;
    ogs_list_for_each(&upf_self()->upf_mbs_sess_list, mbs_sess)
        if (mbs_sess->pfcp_node == node)
            return true;
    return false;
}

void upf_smf_set_association_released(ogs_pfcp_node_t *node)
{
    ogs_pfcp_node_t *to = NULL;
    upf_sess_t *sess = NULL, *next = NULL;
    upf_mbs_sess_t *mbs_sess = NULL, *mbs_next = NULL;

    ogs_assert(node);

    /* Unless MPAS is used and another PFCP association of the set remains, the UP function deletes the PFCP sessions of the association: the one
     * association of an SMF set with the SSET feature has no other association to move them to.
     * Basis: 3GPP TS 29.244 V19.6.0, clause 6.2.8.3. */
    to = upf_smf_set_is_sset(node) ? NULL : pick_association(node);
    if (to) {
        upf_smf_set_move_sessions(node, to, UPF_SMF_CHANGE_REASON_NONE);
    } else {
        ogs_list_for_each_safe(&upf_self()->sess_list, next, sess)
            if (sess->pfcp_node && upf_smf_set_root(sess->pfcp_node) == node)
                upf_sess_remove(sess);
        ogs_list_for_each_safe(&upf_self()->upf_mbs_sess_list, mbs_next, mbs_sess)
            if (mbs_sess->pfcp_node && upf_smf_set_root(mbs_sess->pfcp_node) == node)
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
    if (!controls_sessions(node))
        return;
    to = upf_smf_set_pick(node);
    if (to)
        upf_smf_set_move_sessions(node, to, UPF_SMF_CHANGE_REASON_MPSNR);
}

/*
 * The SMF of an SMF set that gives its CP F-SEID in a PFCP Session Modification Request controls the session from then on: the session is
 * reported to it, with the SEID that it assigned. The request must come from an SMF of the set of the session.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 5.22.2.
 */
bool upf_smf_set_session_modified(upf_sess_t *sess, ogs_pfcp_node_t *node, const ogs_pfcp_tlv_f_seid_t *cp_f_seid,
        uint8_t *cause_value, uint16_t *offending_ie_value)
{
    ogs_pfcp_f_seid_t f_seid;
    const ogs_pfcp_f_seid_t *in = cp_f_seid->data;
    uint32_t want;

    ogs_assert(sess);
    ogs_assert(node);

    if (!cp_f_seid->presence)
        return true;

    if (!in || cp_f_seid->len < 1 + sizeof(uint64_t)) {
        *cause_value = OGS_PFCP_CAUSE_INVALID_LENGTH;
        *offending_ie_value = OGS_PFCP_F_SEID_TYPE;
        return false;
    }
    want = 1 + sizeof(uint64_t) + (in->ipv4 ? OGS_IPV4_LEN : 0) + (in->ipv6 ? OGS_IPV6_LEN : 0);
    if ((!in->ipv4 && !in->ipv6) || cp_f_seid->len < want) {
        *cause_value = (!in->ipv4 && !in->ipv6) ? OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT : OGS_PFCP_CAUSE_INVALID_LENGTH;
        *offending_ie_value = OGS_PFCP_F_SEID_TYPE;
        return false;
    }
    if (sess->pfcp_node && node != sess->pfcp_node && !upf_smf_set_same(node, sess->pfcp_node)) {
        ogs_error("CP F-SEID from a PFCP entity that is not of the SMF set of the session");
        *cause_value = OGS_PFCP_CAUSE_REQUEST_REJECTED;
        *offending_ie_value = OGS_PFCP_F_SEID_TYPE;
        return false;
    }

    memset(&f_seid, 0, sizeof(f_seid));
    memcpy(&f_seid, in, ogs_min(cp_f_seid->len, sizeof(f_seid)));
    f_seid.seid = be64toh(f_seid.seid);
    if (!upf_sess_set_smf_n4_f_seid(sess, &f_seid)) {
        ogs_error("The CP F-SEID is the one of another PFCP session");
        *cause_value = OGS_PFCP_CAUSE_REQUEST_REJECTED;
        *offending_ie_value = OGS_PFCP_F_SEID_TYPE;
        return false;
    }
    sess->pfcp_node = node;
    return true;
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
