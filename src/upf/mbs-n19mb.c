/*
 * MBS sessions whose data the UPF receives from the MB-UPF over N19mb for the PDU sessions that are associated with them
 * (5GC Individual MBS traffic delivery, TS 29.244 V19.6.0 clause 5.34.3.2).
 *
 * A PFCP session is associated with an MBS session as long as it has a DL PDR whose PDI carries the MBS Session Identifier (and the
 * Area Session ID), with the MBS Session N4 Control Information IE of the request that associated it. The UPF holds only one N19mb DL
 * tunnel for an MBS session, whatever the number of PFCP sessions associated with it.
 */

#include <netinet/in.h>

#include "context.h"
#include "mbs-n19mb.h"
#include "gtp-path.h"

/* The MBS sessions that are received, upf_n19mb_t */
static OGS_LIST(n19mb_list);

/* An MBS session as a PDR or an MBS Session N4 Control Information IE names it */
typedef struct n19mb_key_s {
    uint8_t     id[OGS_PFCP_MAX_MBS_SESSION_ID_LEN];
    int         id_len;
    bool        area_session_id_presence;
    uint16_t    area_session_id;
} n19mb_key_t;

static void key_of_pdr(n19mb_key_t *key, const ogs_pfcp_pdr_t *pdr)
{
    memset(key, 0, sizeof(*key));
    key->id_len = pdr->mbs.id_len;
    memcpy(key->id, pdr->mbs.id, pdr->mbs.id_len);
    key->area_session_id_presence = pdr->mbs.area_session_id_presence;
    key->area_session_id = pdr->mbs.area_session_id;
}

static void key_of_n19mb(n19mb_key_t *key, const upf_n19mb_t *n19mb)
{
    memset(key, 0, sizeof(*key));
    key->id_len = n19mb->id_len;
    memcpy(key->id, n19mb->id, n19mb->id_len);
    key->area_session_id_presence = n19mb->area_session_id_presence;
    key->area_session_id = n19mb->area_session_id;
}

static bool key_equal(const n19mb_key_t *a, const n19mb_key_t *b)
{
    return a->id_len == b->id_len && memcmp(a->id, b->id, a->id_len) == 0 &&
        a->area_session_id_presence == b->area_session_id_presence &&
        (!a->area_session_id_presence || a->area_session_id == b->area_session_id);
}

/* The MBS session that an MBS Session N4 Control Information IE names; a malformed one has its Offending IE */
static uint8_t key_of_ctrl(n19mb_key_t *key,
        const ogs_pfcp_tlv_mbs_session_n4_control_information_t *ctrl, uint16_t *offending_ie_value)
{
    ogs_pfcp_mbs_session_identifier_t parsed;

    memset(key, 0, sizeof(*key));

    if (!ctrl->mbs_session_identifier.presence) {
        *offending_ie_value = OGS_PFCP_MBS_SESSION_IDENTIFIER_TYPE;
        return OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
    }
    if (ctrl->mbs_session_identifier.len > sizeof(key->id) ||
        ogs_pfcp_parse_mbs_session_identifier(&parsed,
            (ogs_tlv_octet_t *)&ctrl->mbs_session_identifier) < 0) {
        *offending_ie_value = OGS_PFCP_MBS_SESSION_IDENTIFIER_TYPE;
        return OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
    }
    key->id_len = ctrl->mbs_session_identifier.len;
    memcpy(key->id, ctrl->mbs_session_identifier.data, key->id_len);

    if (ctrl->area_session_id.presence) {
        uint16_t area;

        if (ctrl->area_session_id.len != sizeof(area)) {
            *offending_ie_value = OGS_PFCP_AREA_SESSION_ID_TYPE;
            return OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
        }
        memcpy(&area, ctrl->area_session_id.data, sizeof(area));
        key->area_session_id_presence = true;
        key->area_session_id = be16toh(area);
    }

    return OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
}

static upf_n19mb_t *n19mb_find(const n19mb_key_t *key)
{
    upf_n19mb_t *n19mb = NULL;
    n19mb_key_t other;

    ogs_list_for_each(&n19mb_list, n19mb) {
        key_of_n19mb(&other, n19mb);
        if (key_equal(key, &other))
            return n19mb;
    }

    return NULL;
}

static upf_n19mb_t *n19mb_add(const n19mb_key_t *key)
{
    upf_n19mb_t *n19mb = ogs_calloc(1, sizeof(*n19mb));

    if (!n19mb) {
        ogs_error("ogs_calloc() failed");
        return NULL;
    }
    n19mb->obj.type = OGS_PFCP_OBJ_MBS_N19MB_TYPE;
    n19mb->id_len = key->id_len;
    memcpy(n19mb->id, key->id, key->id_len);
    n19mb->area_session_id_presence = key->area_session_id_presence;
    n19mb->area_session_id = key->area_session_id;
    ogs_list_add(&n19mb_list, n19mb);

    return n19mb;
}

/* Leaves the multicast group of the MBS session: the socket that joined it is closed */
static void mc_leave(upf_n19mb_t *n19mb)
{
    if (!n19mb->mc.joined)
        return;

    ogs_pollset_remove(n19mb->mc.poll);
    ogs_sock_destroy(n19mb->mc.sock);
    memset(&n19mb->mc, 0, sizeof(n19mb->mc));
}

static void n19mb_remove(upf_n19mb_t *n19mb)
{
    ogs_assert(ogs_list_empty(&n19mb->assoc_list));

    mc_leave(n19mb);

    if (n19mb->teid) {
        ogs_pfcp_object_teid_hash_del(&n19mb->teid);
        ogs_pfcp_teid_free(n19mb->teid_node);
    }
    ogs_list_remove(&n19mb_list, n19mb);
    ogs_free(n19mb);
}

/* The list of the PFCP session has the association by its second node: the list walks the nodes */
#define SESS_ASSOC(__node) (ogs_container_of(__node, upf_n19mb_assoc_t, sess_node))

static upf_n19mb_assoc_t *assoc_find(upf_sess_t *sess, const upf_n19mb_t *n19mb)
{
    ogs_lnode_t *node = NULL;

    ogs_list_for_each(&sess->n19mb_assoc_list, node)
        if (SESS_ASSOC(node)->n19mb == n19mb)
            return SESS_ASSOC(node);

    return NULL;
}

static upf_n19mb_assoc_t *assoc_add(upf_sess_t *sess, upf_n19mb_t *n19mb)
{
    upf_n19mb_assoc_t *assoc = ogs_calloc(1, sizeof(*assoc));

    if (!assoc) {
        ogs_error("ogs_calloc() failed");
        return NULL;
    }
    assoc->n19mb = n19mb;
    assoc->sess = sess;
    ogs_list_add(&n19mb->assoc_list, &assoc->n19mb_node);
    ogs_list_add(&sess->n19mb_assoc_list, &assoc->sess_node);

    return assoc;
}

/* The MBS Session N4 Information of the response for the MBS session: the one that is there, or a new one */
static ogs_pfcp_mbs_session_n4_info_t *info_of(upf_sess_t *sess, const n19mb_key_t *key)
{
    ogs_pfcp_mbs_session_n4_info_t *info = NULL;
    int i;

    for (i = 0; i < sess->n19mb_num_info; i++) {
        info = &sess->n19mb_info[i];
        if (info->id_len == key->id_len && memcmp(info->id, key->id, key->id_len) == 0 &&
            info->area_session_id_presence == key->area_session_id_presence &&
            (!key->area_session_id_presence ||
             (info->area_session_id[0] == (key->area_session_id >> 8) &&
              info->area_session_id[1] == (key->area_session_id & 0xff))))
            return info;
    }

    if (sess->n19mb_num_info >= OGS_ARRAY_SIZE(sess->n19mb_info)) {
        ogs_error("More MBS sessions than the response can tell of");
        return NULL;
    }
    info = &sess->n19mb_info[sess->n19mb_num_info++];
    memset(info, 0, sizeof(*info));
    info->id_len = key->id_len;
    memcpy(info->id, key->id, key->id_len);
    if (key->area_session_id_presence) {
        info->area_session_id_presence = true;
        info->area_session_id[0] = key->area_session_id >> 8;
        info->area_session_id[1] = key->area_session_id & 0xff;
    }

    return info;
}

/* The N19mb DL Tunnel ID for an MBS session as a PDR asks for it: the F-TEID with the address families it asked for */
static uint8_t tunnel_f_teid(const upf_n19mb_t *n19mb, const ogs_pfcp_pdr_t *pdr, ogs_pfcp_f_teid_t *f_teid, int *len)
{
    uint8_t cause_value;

    memset(f_teid, 0, sizeof(*f_teid));
    f_teid->ipv4 = pdr->f_teid.ipv4;
    f_teid->ipv6 = pdr->f_teid.ipv6;

    cause_value = ogs_pfcp_local_f_teid_choose(f_teid, len, pdr->dnn, pdr->src_if, n19mb->teid_raw);
    if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
        return cause_value;

    /* the TEID of the tunnel is what the first request got, whatever the resource says now */
    f_teid->teid = n19mb->teid;

    return OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
}

/* The multicast transport an MBS Session N4 Control Information IE gives: the low layer SSM and the C-TEID, as the MB-UPF allocated them */
typedef struct mc_info_s {
    bool        presence;
    int         family;
    uint8_t     group[OGS_IPV6_LEN];
    uint8_t     source[OGS_IPV6_LEN];
    uint32_t    c_teid;
} mc_info_t;

static uint8_t mc_info_of_ctrl(mc_info_t *mc,
        ogs_pfcp_tlv_mbs_session_n4_control_information_t *ctrl, uint16_t *offending_ie_value)
{
    ogs_pfcp_multicast_transport_information_t info;
    size_t len;

    memset(mc, 0, sizeof(*mc));
    if (!ctrl->multicast_transport_information.presence)
        return OGS_PFCP_CAUSE_REQUEST_ACCEPTED;

    *offending_ie_value = OGS_PFCP_MULTICAST_TRANSPORT_INFORMATION_TYPE;
    if (ogs_pfcp_parse_multicast_transport_information(&info, &ctrl->multicast_transport_information) < 0)
        return OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
    if (info.ip_multicast_distribution_address.address_type != info.ip_source_address.address_type) {
        ogs_error("The multicast address and the source address are of different families");
        return OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
    }

    if (info.ip_multicast_distribution_address.address_type == 0) {
        mc->family = AF_INET;
        len = OGS_IPV4_LEN;
        memcpy(mc->group, &info.ip_multicast_distribution_address.ipv4_addr, len);
        memcpy(mc->source, &info.ip_source_address.ipv4_addr, len);
        if (!IN_MULTICAST(be32toh(info.ip_multicast_distribution_address.ipv4_addr))) {
            ogs_error("The low layer SSM address is not an IP multicast address");
            return OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
        }
    } else {
        mc->family = AF_INET6;
        len = OGS_IPV6_LEN;
        memcpy(mc->group, info.ip_multicast_distribution_address.ipv6_addr, len);
        memcpy(mc->source, info.ip_source_address.ipv6_addr, len);
        if (mc->group[0] != 0xff) {
            ogs_error("The low layer SSM address is not an IP multicast address");
            return OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
        }
    }
    mc->c_teid = be32toh(info.c_teid);
    mc->presence = true;

    return OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
}

static bool mc_same(const upf_n19mb_t *n19mb, const mc_info_t *mc)
{
    size_t len = mc->family == AF_INET ? OGS_IPV4_LEN : OGS_IPV6_LEN;

    return n19mb->mc.joined && n19mb->mc.family == mc->family && n19mb->mc.c_teid == mc->c_teid &&
        memcmp(n19mb->mc.group, mc->group, len) == 0 && memcmp(n19mb->mc.source, mc->source, len) == 0;
}

/* Joins the low layer SSM of the MBS session and receives the MBS data from it; the group it left is the one it had */
static uint8_t mc_join(upf_n19mb_t *n19mb, const mc_info_t *mc)
{
    ogs_sock_t *sock = NULL;
    ogs_poll_t *poll = NULL;
    ogs_sockaddr_t addr;
    struct group_source_req req;
    struct sockaddr_in *g4, *s4;
    struct sockaddr_in6 *g6, *s6;
    int on = 1, level;

    sock = ogs_sock_socket(mc->family, SOCK_DGRAM, IPPROTO_UDP);
    if (!sock) {
        ogs_error("ogs_sock_socket() failed for the multicast group of the MBS session");
        return OGS_PFCP_CAUSE_SYSTEM_FAILURE;
    }
    setsockopt(sock->fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));

    /* the packets sent to the group, and no other */
    memset(&addr, 0, sizeof(addr));
    memset(&req, 0, sizeof(req));
    addr.ogs_sa_family = mc->family;
    g4 = (struct sockaddr_in *)&req.gsr_group;
    s4 = (struct sockaddr_in *)&req.gsr_source;
    g6 = (struct sockaddr_in6 *)&req.gsr_group;
    s6 = (struct sockaddr_in6 *)&req.gsr_source;
    if (mc->family == AF_INET) {
        addr.sin.sin_port = htobe16(OGS_GTPV1_U_UDP_PORT);
        memcpy(&addr.sin.sin_addr, mc->group, OGS_IPV4_LEN);
        g4->sin_family = s4->sin_family = AF_INET;
        memcpy(&g4->sin_addr, mc->group, OGS_IPV4_LEN);
        memcpy(&s4->sin_addr, mc->source, OGS_IPV4_LEN);
        level = IPPROTO_IP;
    } else {
        addr.sin6.sin6_port = htobe16(OGS_GTPV1_U_UDP_PORT);
        memcpy(&addr.sin6.sin6_addr, mc->group, OGS_IPV6_LEN);
        g6->sin6_family = s6->sin6_family = AF_INET6;
        memcpy(&g6->sin6_addr, mc->group, OGS_IPV6_LEN);
        memcpy(&s6->sin6_addr, mc->source, OGS_IPV6_LEN);
        level = IPPROTO_IPV6;
    }
    if (ogs_sock_bind(sock, &addr) != OGS_OK) {
        ogs_error("ogs_sock_bind() failed for the multicast group of the MBS session");
        ogs_sock_destroy(sock);
        return OGS_PFCP_CAUSE_SYSTEM_FAILURE;
    }

    /* the interface is the one the route to the group gives */
    if (setsockopt(sock->fd, level, MCAST_JOIN_SOURCE_GROUP, &req, sizeof(req)) < 0) {
        ogs_log_message(OGS_LOG_ERROR, ogs_socket_errno, "joining the multicast group of the MBS session failed");
        ogs_sock_destroy(sock);
        return OGS_PFCP_CAUSE_SYSTEM_FAILURE;
    }

    poll = ogs_pollset_add(ogs_app()->pollset, OGS_POLLIN, sock->fd, upf_n19mb_mc_recv_cb, n19mb);
    if (!poll) {
        ogs_error("ogs_pollset_add() failed for the multicast group of the MBS session");
        ogs_sock_destroy(sock);
        return OGS_PFCP_CAUSE_NO_RESOURCES_AVAILABLE;
    }

    /* the group of the multicast tree that is left is the one of the MB-UPF that is replaced */
    mc_leave(n19mb);
    n19mb->mc.joined = true;
    n19mb->mc.family = mc->family;
    memcpy(n19mb->mc.group, mc->group, sizeof(mc->group));
    memcpy(n19mb->mc.source, mc->source, sizeof(mc->source));
    n19mb->mc.c_teid = mc->c_teid;
    n19mb->mc.sock = sock;
    n19mb->mc.poll = poll;

    return OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
}

uint8_t upf_n19mb_sess_sync(upf_sess_t *sess,
        ogs_pfcp_tlv_mbs_session_n4_control_information_t *ctrl, int num_of_ctrl, uint16_t *offending_ie_value)
{
    ogs_pfcp_pdr_t *pdr = NULL;
    ogs_lnode_t *node = NULL, *next_node = NULL;
    n19mb_key_t ctrl_key[OGS_PFCP_MAX_NUM_OF_MBS_N4_INFO], key, other;
    mc_info_t ctrl_mc[OGS_PFCP_MAX_NUM_OF_MBS_N4_INFO];
    int num_of_key = 0;
    uint8_t cause_value;
    int i;

    ogs_assert(sess);
    ogs_assert(offending_ie_value);

    sess->n19mb_num_info = 0;

    /* What the request says about the MBS sessions */
    for (i = 0; i < num_of_ctrl && i < OGS_ARRAY_SIZE(ctrl_key); i++) {
        if (!ctrl[i].presence)
            continue;
        cause_value = key_of_ctrl(&ctrl_key[num_of_key], &ctrl[i], offending_ie_value);
        if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
            return cause_value;
        cause_value = mc_info_of_ctrl(&ctrl_mc[num_of_key], &ctrl[i], offending_ie_value);
        if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
            return cause_value;
        num_of_key++;
    }

    /* What can be done is checked before anything is */
    ogs_list_for_each(&sess->pfcp.pdr_list, pdr) {
        upf_n19mb_t *n19mb = NULL;
        bool named = false;

        if (!pdr->mbs.presence)
            continue;
        key_of_pdr(&key, pdr);
        n19mb = n19mb_find(&key);

        /* The IE shall be included if the PDU session is associated with the MBS session */
        for (i = 0; i < num_of_key; i++)
            if (key_equal(&key, &ctrl_key[i]))
                named = true;
        if (!named && (!n19mb || !assoc_find(sess, n19mb))) {
            ogs_error("PDR[%d] receives an MBS session that no MBS Session N4 Control Information IE names", pdr->id);
            *offending_ie_value = OGS_PFCP_MBS_SESSION_N4_CONTROL_INFORMATION_TYPE;
            return OGS_PFCP_CAUSE_CONDITIONAL_IE_MISSING;
        }

        /* a Local F-TEID that is not for the UPF to allocate is the one of the tunnel it has allocated */
        if (pdr->f_teid_len && !pdr->f_teid.ch && (!n19mb || !n19mb->teid || n19mb->teid != pdr->f_teid.teid)) {
            ogs_error("PDR[%d] has the F-TEID of no N19mb DL tunnel of the UPF", pdr->id);
            *offending_ie_value = OGS_PFCP_F_TEID_TYPE;
            return OGS_PFCP_CAUSE_INVALID_F_TEID_ALLOCATION_OPTION;
        }
    }
    for (i = 0; i < num_of_key; i++) {
        bool found = false;

        ogs_list_for_each(&sess->pfcp.pdr_list, pdr) {
            if (!pdr->mbs.presence)
                continue;
            key_of_pdr(&key, pdr);
            if (key_equal(&key, &ctrl_key[i]))
                found = true;
        }
        if (!found) {
            ogs_error("An MBS Session N4 Control Information IE names an MBS session that no DL PDR receives");
            *offending_ie_value = OGS_PFCP_CREATE_PDR_TYPE;
            return OGS_PFCP_CAUSE_CONDITIONAL_IE_MISSING;
        }
    }

    /* The DL PDRs associate the PFCP session with the MBS sessions, and ask for the tunnels */
    ogs_list_for_each(&sess->pfcp.pdr_list, pdr) {
        upf_n19mb_t *n19mb = NULL;
        ogs_pfcp_mbs_session_n4_info_t *info = NULL;

        if (!pdr->mbs.presence)
            continue;
        key_of_pdr(&key, pdr);
        n19mb = n19mb_find(&key);
        if (!n19mb) {
            n19mb = n19mb_add(&key);
            if (!n19mb)
                goto no_resources;
        }
        if (!assoc_find(sess, n19mb) && !assoc_add(sess, n19mb)) {
            if (ogs_list_empty(&n19mb->assoc_list))
                n19mb_remove(n19mb);
            goto no_resources;
        }

        if (pdr->f_teid_len && pdr->f_teid.ch) {
            ogs_pfcp_f_teid_t f_teid;
            int f_teid_len = 0;
            bool new_tunnel = false;

            info = info_of(sess, &key);
            if (!info)
                goto no_resources;

            /* The UPF allocates one N19mb DL tunnel for the MBS session, which the PFCP sessions share */
            if (!n19mb->teid) {
                ogs_pfcp_f_teid_t chosen;
                int chosen_len = 0;

                if (!ogs_pfcp_teid_alloc(&n19mb->teid_node, &n19mb->teid_raw)) {
                    ogs_error("No TEID for the N19mb DL tunnel");
                    goto no_resources;
                }
                memset(&chosen, 0, sizeof(chosen));
                chosen.ipv4 = pdr->f_teid.ipv4;
                chosen.ipv6 = pdr->f_teid.ipv6;
                cause_value = ogs_pfcp_local_f_teid_choose(&chosen, &chosen_len, pdr->dnn, pdr->src_if, n19mb->teid_raw);
                if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED) {
                    ogs_pfcp_teid_free(n19mb->teid_node);
                    n19mb->teid_node = NULL;
                    *offending_ie_value = OGS_PFCP_F_TEID_TYPE;
                    goto failed;
                }
                n19mb->teid = chosen.teid;
                ogs_pfcp_object_teid_hash_add(&n19mb->teid, &n19mb->obj);
                new_tunnel = true;
            }

            cause_value = tunnel_f_teid(n19mb, pdr, &f_teid, &f_teid_len);
            if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED) {
                *offending_ie_value = OGS_PFCP_F_TEID_TYPE;
                goto failed;
            }

            /* the PDR has the tunnel for its Local F-TEID, the SMF is told which it is */
            memcpy(&pdr->f_teid, &f_teid, sizeof(f_teid));
            pdr->f_teid_len = f_teid_len;

            info->n19mb_dl_tunnel_presence = true;
            memcpy(&info->n19mb_dl_tunnel, &f_teid, sizeof(f_teid));
            info->n19mb_dl_tunnel.teid = htobe32(f_teid.teid);
            info->n19mb_dl_tunnel_len = f_teid_len;
            if (new_tunnel)
                info->flags.nn19dt = 1;
        }
    }

    /*
     * The UPF joins the multicast tree of the MB-UPF that the request gives, and leaves the one it received the MBS session by, and tells
     * the SMF it has joined, so that no N19mb DL tunnel needs to be allocated.
     */
    for (i = 0; i < num_of_key; i++) {
        upf_n19mb_t *n19mb = NULL;
        ogs_pfcp_mbs_session_n4_info_t *info = NULL;

        if (!ctrl_mc[i].presence)
            continue;
        n19mb = n19mb_find(&ctrl_key[i]);
        ogs_assert(n19mb);
        if (!mc_same(n19mb, &ctrl_mc[i])) {
            cause_value = mc_join(n19mb, &ctrl_mc[i]);
            if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED) {
                *offending_ie_value = OGS_PFCP_MULTICAST_TRANSPORT_INFORMATION_TYPE;
                goto failed;
            }
        }
        info = info_of(sess, &ctrl_key[i]);
        if (!info)
            goto no_resources;
        info->flags.jmti = 1;
    }

    /* A PFCP session whose DL PDRs for an MBS session are all removed is no longer associated with it */
    ogs_list_for_each_safe(&sess->n19mb_assoc_list, next_node, node) {
        upf_n19mb_assoc_t *assoc = SESS_ASSOC(node);
        bool received = false;

        key_of_n19mb(&key, assoc->n19mb);
        ogs_list_for_each(&sess->pfcp.pdr_list, pdr) {
            if (!pdr->mbs.presence)
                continue;
            key_of_pdr(&other, pdr);
            if (key_equal(&key, &other))
                received = true;
        }
        if (!received) {
            upf_n19mb_t *n19mb = assoc->n19mb;
            ogs_pfcp_mbs_session_n4_info_t *info = NULL;

            ogs_list_remove(&n19mb->assoc_list, &assoc->n19mb_node);
            ogs_list_remove(&sess->n19mb_assoc_list, &assoc->sess_node);
            ogs_free(assoc);

            /* the last PFCP session that was associated with the tunnel */
            if (ogs_list_empty(&n19mb->assoc_list)) {
                if (n19mb->teid) {
                    info = info_of(sess, &key);
                    if (info)
                        info->flags.n19dtr = 1;
                }
                n19mb_remove(n19mb);
            }
        }
    }

    return OGS_PFCP_CAUSE_REQUEST_ACCEPTED;

no_resources:
    cause_value = OGS_PFCP_CAUSE_NO_RESOURCES_AVAILABLE;
failed:
    sess->n19mb_num_info = 0;
    return cause_value;
}

void upf_n19mb_sess_remove(upf_sess_t *sess)
{
    ogs_lnode_t *node = NULL, *next_node = NULL;
    n19mb_key_t key;

    ogs_assert(sess);

    ogs_list_for_each_safe(&sess->n19mb_assoc_list, next_node, node) {
        upf_n19mb_assoc_t *assoc = SESS_ASSOC(node);
        upf_n19mb_t *n19mb = assoc->n19mb;

        key_of_n19mb(&key, n19mb);
        ogs_list_remove(&n19mb->assoc_list, &assoc->n19mb_node);
        ogs_list_remove(&sess->n19mb_assoc_list, &assoc->sess_node);
        ogs_free(assoc);

        if (ogs_list_empty(&n19mb->assoc_list)) {
            if (n19mb->teid) {
                ogs_pfcp_mbs_session_n4_info_t *info = info_of(sess, &key);

                if (info)
                    info->flags.n19dtr = 1;
            }
            n19mb_remove(n19mb);
        }
    }
}

bool upf_n19mb_pdr_receives(const upf_n19mb_t *n19mb, const ogs_pfcp_pdr_t *pdr)
{
    n19mb_key_t a, b;

    if (!pdr->mbs.presence)
        return false;
    key_of_n19mb(&a, n19mb);
    key_of_pdr(&b, pdr);

    return key_equal(&a, &b);
}

void upf_n19mb_sess_fill_info(upf_sess_t *sess, ogs_pfcp_tlv_mbs_session_n4_information_t *message, int max)
{
    int i, j;

    ogs_assert(sess);
    ogs_assert(message);

    /* an IE that tells nothing is not sent: the tunnel was not asked for and no flag is set */
    for (i = 0, j = 0; i < sess->n19mb_num_info && j < max; i++) {
        ogs_pfcp_mbs_session_n4_info_t *info = &sess->n19mb_info[i];

        if (!info->n19mb_dl_tunnel_presence && !info->flags.value)
            continue;
        ogs_pfcp_build_mbs_session_n4_information(&message[j++], info);
    }
}

void upf_n19mb_sess_clear_info(upf_sess_t *sess)
{
    ogs_assert(sess);

    sess->n19mb_num_info = 0;
}

void upf_n19mb_final(void)
{
    upf_n19mb_t *n19mb = NULL, *next = NULL;

    ogs_list_for_each_safe(&n19mb_list, next, n19mb) {
        upf_n19mb_assoc_t *assoc = NULL, *next_assoc = NULL;

        ogs_list_for_each_safe(&n19mb->assoc_list, next_assoc, assoc) {
            ogs_list_remove(&assoc->sess->n19mb_assoc_list, &assoc->sess_node);
            ogs_list_remove(&n19mb->assoc_list, &assoc->n19mb_node);
            ogs_free(assoc);
        }
        n19mb_remove(n19mb);
    }
}
