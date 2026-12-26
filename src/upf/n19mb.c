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

#include <net/if.h>
#include <ifaddrs.h>

#include "context.h"
#include "gtp-path.h"
#include "pfcp-path.h"
#include "n19mb.h"

/* A PDU session associated with an MBS session */
typedef struct n19mb_sess_s {
    ogs_lnode_t lnode;
    ogs_pool_id_t sess_id;
} n19mb_sess_t;

static ogs_list_t n19mb_list;
static ogs_hash_t *teid_hash = NULL;    /* hash table (TEID of the N19mb DL tunnel), upf_n19mb_t */

void upf_n19mb_init(void)
{
    ogs_list_init(&n19mb_list);
    teid_hash = ogs_hash_make();
    ogs_assert(teid_hash);
}

/* === Reception over N19mb ============================================= */

upf_n19mb_t *upf_n19mb_find(const ogs_pfcp_mbs_ref_t *ref)
{
    upf_n19mb_t *n19mb = NULL;

    ogs_assert(ref);

    ogs_list_for_each(&n19mb_list, n19mb)
        if (ogs_pfcp_mbs_ref_equal(&n19mb->ref, ref))
            return n19mb;
    return NULL;
}

static upf_n19mb_t *n19mb_add(const ogs_pfcp_mbs_ref_t *ref)
{
    upf_n19mb_t *n19mb = ogs_calloc(1, sizeof(*n19mb));

    ogs_assert(n19mb);
    n19mb->ref = *ref;
    ogs_list_init(&n19mb->sess_list);
    ogs_list_add(&n19mb_list, n19mb);
    return n19mb;
}

static void leave_multicast_tree(upf_n19mb_t *n19mb)
{
    if (n19mb->poll)
        ogs_pollset_remove(n19mb->poll);
    n19mb->poll = NULL;
    /* the membership of a socket ends with it */
    if (n19mb->sock)
        ogs_sock_destroy(n19mb->sock);
    n19mb->sock = NULL;
}

static void n19mb_remove(upf_n19mb_t *n19mb)
{
    n19mb_sess_t *node = NULL, *next = NULL;

    leave_multicast_tree(n19mb);
    if (n19mb->f_teid_len)
        ogs_hash_set(teid_hash, &n19mb->f_teid.teid, sizeof(n19mb->f_teid.teid), NULL);
    if (n19mb->teid_node)
        ogs_pfcp_teid_free(n19mb->teid_node);
    ogs_list_for_each_safe(&n19mb->sess_list, next, node) {
        ogs_list_remove(&n19mb->sess_list, node);
        ogs_free(node);
    }
    ogs_list_remove(&n19mb_list, n19mb);
    ogs_free(n19mb);
}

void upf_n19mb_final(void)
{
    upf_n19mb_t *n19mb = NULL, *next = NULL;

    ogs_list_for_each_safe(&n19mb_list, next, n19mb)
        n19mb_remove(n19mb);
    ogs_assert(teid_hash);
    ogs_hash_destroy(teid_hash);
    teid_hash = NULL;
}

/* The N19mb DL tunnel that the CHOOSE flag of \p choose asks for */
static uint8_t allocate_tunnel(upf_n19mb_t *n19mb, const ogs_pfcp_f_teid_t *choose, char *dnn)
{
    uint8_t cause_value;

    n19mb->teid_node = ogs_pfcp_teid_alloc();
    if (!n19mb->teid_node) {
        ogs_error("No TEID is left for an N19mb DL tunnel");
        return OGS_PFCP_CAUSE_NO_RESOURCES_AVAILABLE;
    }
    memset(&n19mb->f_teid, 0, sizeof(n19mb->f_teid));
    n19mb->f_teid.ipv4 = choose->ipv4;
    n19mb->f_teid.ipv6 = choose->ipv6;
    cause_value = ogs_pfcp_choose_f_teid(
            &n19mb->f_teid, &n19mb->f_teid_len, dnn, OGS_PFCP_INTERFACE_CORE, *n19mb->teid_node);
    if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED) {
        n19mb->f_teid_len = 0;
        ogs_pfcp_teid_free(n19mb->teid_node);
        n19mb->teid_node = NULL;
        return cause_value;
    }
    ogs_hash_set(teid_hash, &n19mb->f_teid.teid, sizeof(n19mb->f_teid.teid), n19mb);
    ogs_info("N19mb DL tunnel TEID[0x%x]", n19mb->f_teid.teid);
    return OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
}

static void multicast_recv_cb(short when, ogs_socket_t fd, void *data)
{
    upf_n19mb_t *n19mb = data;
    ogs_gtp2_header_desc_t header_desc;
    ogs_pkbuf_t *pkbuf = NULL;
    int len;

    ogs_assert(n19mb);

    pkbuf = upf_gtp_recv(fd);
    if (!pkbuf)
        return;
    len = ogs_gtpu_parse_header(&header_desc, pkbuf);
    if (len < 0 || header_desc.type != OGS_GTPU_MSGTYPE_GPDU || pkbuf->len <= len ||
            header_desc.teid != be32toh(n19mb->multicast.c_teid)) {
        ogs_debug("[DROP] Not a G-PDU of the MBS session of the low layer SSM");
        ogs_pkbuf_free(pkbuf);
        return;
    }
    ogs_assert(ogs_pkbuf_pull(pkbuf, len));
    upf_n19mb_deliver(n19mb, &header_desc, pkbuf);
}

/* The interface that has the IPv6 address of the GTP-U endpoint, 0 for the one that the routing table gives */
static unsigned int interface_of_gtpu_addr6(void)
{
    struct ifaddrs *list = NULL, *ifa = NULL;
    unsigned int index = 0;

    if (!ogs_gtp_self()->gtpu_addr6 || getifaddrs(&list) != 0)
        return 0;
    for (ifa = list; ifa && !index; ifa = ifa->ifa_next) {
        struct sockaddr_in6 *sin6 = (struct sockaddr_in6 *)ifa->ifa_addr;

        if (sin6 && sin6->sin6_family == AF_INET6 &&
                memcmp(&sin6->sin6_addr, &ogs_gtp_self()->gtpu_addr6->sin6.sin6_addr, OGS_IPV6_LEN) == 0)
            index = if_nametoindex(ifa->ifa_name);
    }
    freeifaddrs(list);
    return index;
}

static uint8_t join_multicast_tree(upf_n19mb_t *n19mb, const ogs_pfcp_multicast_transport_information_t *multicast)
{
    bool v6 = multicast->ip_multicast_distribution_address.address_type == 1;
    ogs_sockaddr_t group;
    ogs_sock_t *sock = NULL;
    int rv, on = 1;

    memset(&group, 0, sizeof(group));
    sock = ogs_sock_create();
    ogs_assert(sock);
    group.ogs_sa_family = v6 ? AF_INET6 : AF_INET;
    group.ogs_sin_port = htobe16(ogs_gtp_self()->gtpu_port);
    if (v6)
        memcpy(&group.sin6.sin6_addr, multicast->ip_multicast_distribution_address.ipv6_addr, OGS_IPV6_LEN);
    else
        group.sin.sin_addr.s_addr = multicast->ip_multicast_distribution_address.ipv4_addr;

    sock->family = group.ogs_sa_family;
    sock->fd = socket(sock->family, SOCK_DGRAM, IPPROTO_UDP);
    if (sock->fd == INVALID_SOCKET)
        goto error;
    if (setsockopt(sock->fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) != 0)
        goto error;
    if (v6 && setsockopt(sock->fd, IPPROTO_IPV6, IPV6_V6ONLY, &on, sizeof(on)) != 0)
        goto error;
    /* bound to the group, the socket gets nothing else that comes to the GTP-U port */
    if (ogs_sock_bind(sock, &group) != OGS_OK)
        goto error;

    if (v6) {
        struct group_source_req req;
        struct sockaddr_in6 *source = (struct sockaddr_in6 *)&req.gsr_source;

        memset(&req, 0, sizeof(req));
        req.gsr_interface = interface_of_gtpu_addr6();
        memcpy(&req.gsr_group, &group.sin6, sizeof(group.sin6));
        source->sin6_family = AF_INET6;
        memcpy(&source->sin6_addr, multicast->ip_source_address.ipv6_addr, OGS_IPV6_LEN);
        rv = setsockopt(sock->fd, IPPROTO_IPV6, MCAST_JOIN_SOURCE_GROUP, &req, sizeof(req));
    } else {
        struct ip_mreq_source req;

        memset(&req, 0, sizeof(req));
        req.imr_multiaddr.s_addr = multicast->ip_multicast_distribution_address.ipv4_addr;
        req.imr_sourceaddr.s_addr = multicast->ip_source_address.ipv4_addr;
        if (ogs_gtp_self()->gtpu_addr)
            req.imr_interface.s_addr = ogs_gtp_self()->gtpu_addr->sin.sin_addr.s_addr;
        rv = setsockopt(sock->fd, IPPROTO_IP, IP_ADD_SOURCE_MEMBERSHIP, &req, sizeof(req));
    }
    if (rv != 0)
        goto error;

    leave_multicast_tree(n19mb);
    n19mb->multicast = *multicast;
    n19mb->sock = sock;
    n19mb->poll = ogs_pollset_add(ogs_app()->pollset, OGS_POLLIN, sock->fd, multicast_recv_cb, n19mb);
    ogs_assert(n19mb->poll);
    ogs_info("Joined the low layer SSM of an MBS session, C-TEID[0x%x]", be32toh(multicast->c_teid));
    return OGS_PFCP_CAUSE_REQUEST_ACCEPTED;

error:
    ogs_log_message(OGS_LOG_ERROR, ogs_socket_errno, "Cannot join the low layer SSM of an MBS session");
    ogs_sock_destroy(sock);
    return OGS_PFCP_CAUSE_SYSTEM_FAILURE;
}

/* === The associated PDU sessions ====================================== */

static bool is_associated(upf_n19mb_t *n19mb, ogs_pool_id_t sess_id)
{
    n19mb_sess_t *node = NULL;

    ogs_list_for_each(&n19mb->sess_list, node)
        if (node->sess_id == sess_id)
            return true;
    return false;
}

static bool multicast_is_valid(const ogs_pfcp_multicast_transport_information_t *multicast)
{
    if (multicast->ip_multicast_distribution_address.address_type != multicast->ip_source_address.address_type)
        return false;
    if (multicast->ip_multicast_distribution_address.address_type == 1)
        return multicast->ip_multicast_distribution_address.ipv6_addr[0] == 0xff;
    return IN_MULTICAST(be32toh(multicast->ip_multicast_distribution_address.ipv4_addr));
}

static bool same_multicast(const ogs_pfcp_multicast_transport_information_t *a,
        const ogs_pfcp_multicast_transport_information_t *b)
{
    return a->c_teid == b->c_teid &&
        memcmp(&a->ip_multicast_distribution_address, &b->ip_multicast_distribution_address,
                sizeof(a->ip_multicast_distribution_address)) == 0 &&
        memcmp(&a->ip_source_address, &b->ip_source_address, sizeof(a->ip_source_address)) == 0;
}

/* The local F-TEID in the PDI of a PDR that receives the data of the MBS session: false when it is not valid */
static bool local_f_teid_of(ogs_pfcp_tlv_create_pdr_t *message, bool *presence, ogs_pfcp_f_teid_t *f_teid)
{
    ogs_pfcp_tlv_f_teid_t *ie = &message->pdi.local_f_teid;

    *presence = false;
    memset(f_teid, 0, sizeof(*f_teid));
    if (!ie->presence)
        return true;
    if (!ie->data || !ie->len)
        return false;
    memcpy(f_teid, ie->data, ogs_min(ie->len, sizeof(*f_teid)));
    if ((!f_teid->ipv4 && !f_teid->ipv6) || (!f_teid->ch && ie->len < 5))
        return false;
    f_teid->teid = be32toh(f_teid->teid);
    *presence = true;
    return true;
}

/* What the PDRs of the request that name \p ref ask for: the first CHOOSE F-TEID, or the F-TEID of the SMF */
typedef struct pdr_request_s {
    bool any;
    bool choose;
    bool has_f_teid;
    ogs_pfcp_f_teid_t f_teid;
    char dnn[OGS_MAX_DNN_LEN+1];
} pdr_request_t;

static uint8_t read_pdrs(const ogs_pfcp_mbs_ref_t *ref, ogs_pfcp_tlv_create_pdr_t *create_pdr,
        pdr_request_t *request, uint16_t *offending_ie_value)
{
    int i;

    memset(request, 0, sizeof(*request));
    for (i = 0; i < OGS_MAX_NUM_OF_PDR && create_pdr[i].presence; i++) {
        ogs_pfcp_mbs_ref_t pdr_ref;
        ogs_pfcp_f_teid_t f_teid;
        bool has_f_teid = false;

        if (!ogs_pfcp_parse_mbs_ref(&pdr_ref, &create_pdr[i].pdi.mbs_session_identifier,
                    &create_pdr[i].pdi.area_session_id)) {
            *offending_ie_value = OGS_PFCP_MBS_SESSION_IDENTIFIER_TYPE;
            return OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
        }
        if (!ogs_pfcp_mbs_ref_equal(&pdr_ref, ref))
            continue;
        request->any = true;
        if (create_pdr[i].pdi.source_interface.u8 != OGS_PFCP_INTERFACE_CORE) {
            *offending_ie_value = OGS_PFCP_SOURCE_INTERFACE_TYPE;
            return OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
        }
        if (!local_f_teid_of(&create_pdr[i], &has_f_teid, &f_teid)) {
            *offending_ie_value = OGS_PFCP_F_TEID_TYPE;
            return OGS_PFCP_CAUSE_INVALID_F_TEID_ALLOCATION_OPTION;
        }
        if (!has_f_teid)
            continue;
        if (f_teid.ch && !request->choose) {
            request->choose = true;
            request->f_teid = f_teid;
            if (create_pdr[i].pdi.network_instance.presence &&
                    ogs_fqdn_parse(request->dnn, create_pdr[i].pdi.network_instance.data,
                        ogs_min(create_pdr[i].pdi.network_instance.len, OGS_MAX_DNN_LEN)) <= 0)
                request->dnn[0] = 0;
        } else if (!f_teid.ch && !request->choose) {
            request->f_teid = f_teid;
        }
        request->has_f_teid = true;
    }
    return OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
}

/* A PDR may only name an MBS session that the request, or an earlier one, associated the PDU session with */
static uint8_t check_pdrs_have_control_information(upf_sess_t *sess,
        ogs_pfcp_mbs_n4_control_information_t *control, int num_of_control,
        ogs_pfcp_tlv_create_pdr_t *create_pdr, uint16_t *offending_ie_value)
{
    int i, j;

    for (i = 0; i < OGS_MAX_NUM_OF_PDR && create_pdr[i].presence; i++) {
        ogs_pfcp_mbs_ref_t ref;
        upf_n19mb_t *n19mb = NULL;

        if (!ogs_pfcp_parse_mbs_ref(&ref, &create_pdr[i].pdi.mbs_session_identifier,
                    &create_pdr[i].pdi.area_session_id)) {
            *offending_ie_value = OGS_PFCP_MBS_SESSION_IDENTIFIER_TYPE;
            return OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
        }
        if (!ref.presence)
            continue;
        for (j = 0; j < num_of_control; j++)
            if (ogs_pfcp_mbs_ref_equal(&control[j].ref, &ref))
                break;
        n19mb = j < num_of_control ? NULL : upf_n19mb_find(&ref);
        if (j == num_of_control && (!n19mb || !is_associated(n19mb, sess->id))) {
            ogs_error("A PDR for the data of an MBS session without MBS Session N4 Control Information");
            *offending_ie_value = OGS_PFCP_MBS_SESSION_N4_CONTROL_INFORMATION_TYPE;
            return OGS_PFCP_CAUSE_CONDITIONAL_IE_MISSING;
        }
    }
    return OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
}

/* The checks of one MBS session that need no change */
static uint8_t check_transport(ogs_pfcp_mbs_n4_control_information_t *control, pdr_request_t *request,
        uint16_t *offending_ie_value)
{
    upf_n19mb_t *n19mb = upf_n19mb_find(&control->ref);

    if (control->has_multicast_transport && !multicast_is_valid(&control->multicast_transport)) {
        *offending_ie_value = OGS_PFCP_MULTICAST_TRANSPORT_INFORMATION_TYPE;
        return OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
    }
    if (request->has_f_teid && !request->choose) {
        /* the N19mb DL F-TEID that the SMF knows is the one of the UPF */
        if (!n19mb || !n19mb->f_teid_len || n19mb->f_teid.teid != request->f_teid.teid) {
            ogs_error("The N19mb DL F-TEID TEID[0x%x] is not the one of the MBS session", request->f_teid.teid);
            *offending_ie_value = OGS_PFCP_F_TEID_TYPE;
            return OGS_PFCP_CAUSE_INVALID_F_TEID_ALLOCATION_OPTION;
        }
    }
    if (request->any && !request->has_f_teid && !control->has_multicast_transport &&
            (!n19mb || (!n19mb->f_teid_len && !n19mb->sock))) {
        ogs_error("Neither a local F-TEID nor the multicast transport of N19mb for an MBS session");
        *offending_ie_value = OGS_PFCP_MULTICAST_TRANSPORT_INFORMATION_TYPE;
        return OGS_PFCP_CAUSE_CONDITIONAL_IE_MISSING;
    }
    return OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
}

static ogs_pfcp_mbs_n4_information_t *answer_of(upf_n19mb_answer_t *answer, const ogs_pfcp_mbs_ref_t *ref)
{
    int i;

    for (i = 0; i < answer->num; i++)
        if (ogs_pfcp_mbs_ref_equal(&answer->info[i].ref, ref))
            return &answer->info[i];
    if (answer->num == OGS_ARRAY_SIZE(answer->info))
        return NULL;
    memset(&answer->info[answer->num], 0, sizeof(answer->info[answer->num]));
    answer->info[answer->num].ref = *ref;
    return &answer->info[answer->num++];
}

/* The reception over N19mb that the request needs, and what the answer says of it */
static uint8_t receive_over_n19mb(ogs_pfcp_mbs_n4_control_information_t *control, pdr_request_t *request,
        upf_n19mb_answer_t *answer, uint16_t *offending_ie_value)
{
    uint8_t cause_value = OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
    upf_n19mb_t *n19mb = upf_n19mb_find(&control->ref);
    ogs_pfcp_mbs_n4_information_t *info = NULL;
    bool new_tunnel = false;

    if (!n19mb)
        n19mb = n19mb_add(&control->ref);

    if (request->choose) {
        if (!n19mb->f_teid_len) {
            cause_value = allocate_tunnel(n19mb, &request->f_teid, request->dnn[0] ? request->dnn : NULL);
            *offending_ie_value = OGS_PFCP_F_TEID_TYPE;
            if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
                return cause_value;
            new_tunnel = true;
            /* the data comes by one transport */
            leave_multicast_tree(n19mb);
        }
    } else if (control->has_multicast_transport && !n19mb->f_teid_len &&
            (!n19mb->sock || !same_multicast(&n19mb->multicast, &control->multicast_transport))) {
        cause_value = join_multicast_tree(n19mb, &control->multicast_transport);
        *offending_ie_value = OGS_PFCP_MULTICAST_TRANSPORT_INFORMATION_TYPE;
        if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
            return cause_value;
    }

    if (!request->choose && !control->has_multicast_transport)
        return OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
    info = answer_of(answer, &control->ref);
    ogs_assert(info);   /* as many as the MBS Session N4 Control Information IEs */
    if (n19mb->f_teid_len) {
        info->n19mb_dl_tunnel_len = n19mb->f_teid_len;
        info->n19mb_dl_tunnel = n19mb->f_teid;
        info->flags.new_n19mb_dl_tunnel = new_tunnel;
    } else {
        info->flags.joined_multicast_tree = 1;
    }
    return OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
}

/* Receptions that no PDU session is associated with */
static void remove_unused(void)
{
    upf_n19mb_t *n19mb = NULL, *next = NULL;

    ogs_list_for_each_safe(&n19mb_list, next, n19mb)
        if (ogs_list_empty(&n19mb->sess_list))
            n19mb_remove(n19mb);
}

uint8_t upf_n19mb_prepare(upf_sess_t *sess,
        ogs_pfcp_tlv_mbs_session_n4_control_information_t *control, ogs_pfcp_tlv_create_pdr_t *create_pdr,
        upf_n19mb_answer_t *answer, uint16_t *offending_ie_value)
{
    ogs_pfcp_mbs_n4_control_information_t info[OGS_PFCP_MAX_MBS_SESSION_N4];
    pdr_request_t request[OGS_PFCP_MAX_MBS_SESSION_N4];
    uint8_t cause_value;
    int i, num = 0;

    ogs_assert(sess);
    ogs_assert(control);
    ogs_assert(create_pdr);
    ogs_assert(answer);
    ogs_assert(offending_ie_value);

    answer->num = 0;
    for (num = 0; num < OGS_PFCP_MAX_MBS_SESSION_N4 && control[num].presence; num++) {
        cause_value = ogs_pfcp_parse_mbs_n4_control_information(&info[num], &control[num], offending_ie_value);
        if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
            return cause_value;
    }
    cause_value = check_pdrs_have_control_information(sess, info, num, create_pdr, offending_ie_value);
    if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
        return cause_value;
    for (i = 0; i < num; i++) {
        cause_value = read_pdrs(&info[i].ref, create_pdr, &request[i], offending_ie_value);
        if (cause_value == OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
            cause_value = check_transport(&info[i], &request[i], offending_ie_value);
        if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED)
            return cause_value;
    }

    for (i = 0; i < num; i++) {
        cause_value = receive_over_n19mb(&info[i], &request[i], answer, offending_ie_value);
        if (cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED) {
            remove_unused();
            return cause_value;
        }
    }
    *offending_ie_value = 0;
    return OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
}

static bool has_pdr_for(upf_sess_t *sess, const ogs_pfcp_mbs_ref_t *ref)
{
    ogs_pfcp_pdr_t *pdr = NULL;

    ogs_list_for_each(&sess->pfcp.pdr_list, pdr)
        if (ogs_pfcp_mbs_ref_equal(&pdr->mbs, ref))
            return true;
    return false;
}

static void dissociate(upf_n19mb_t *n19mb, upf_sess_t *sess, upf_n19mb_answer_t *answer)
{
    n19mb_sess_t *node = NULL, *next = NULL;
    ogs_pfcp_mbs_n4_information_t *info = NULL;

    ogs_list_for_each_safe(&n19mb->sess_list, next, node) {
        if (node->sess_id == sess->id) {
            ogs_list_remove(&n19mb->sess_list, node);
            ogs_free(node);
        }
    }
    if (!ogs_list_empty(&n19mb->sess_list))
        return;

    /* the last PFCP session of the N19mb DL tunnel */
    if (n19mb->f_teid_len && answer) {
        info = answer_of(answer, &n19mb->ref);
        if (info)
            info->flags.n19mb_dl_tunnel_removal = 1;
        else
            ogs_error("The removal of an N19mb DL tunnel does not fit in the response");
    }
    n19mb_remove(n19mb);
}

void upf_n19mb_update(upf_sess_t *sess, upf_n19mb_answer_t *answer)
{
    upf_n19mb_t *n19mb = NULL, *next = NULL;

    ogs_assert(sess);

    ogs_list_for_each_safe(&n19mb_list, next, n19mb) {
        bool associated = is_associated(n19mb, sess->id);
        bool has_pdr = has_pdr_for(sess, &n19mb->ref);

        if (has_pdr && !associated) {
            n19mb_sess_t *node = ogs_calloc(1, sizeof(*node));

            ogs_assert(node);
            node->sess_id = sess->id;
            ogs_list_add(&n19mb->sess_list, node);
        } else if (!has_pdr && (associated || ogs_list_empty(&n19mb->sess_list))) {
            dissociate(n19mb, sess, answer);
        }
    }
}

void upf_n19mb_release(upf_sess_t *sess, upf_n19mb_answer_t *answer)
{
    upf_n19mb_t *n19mb = NULL, *next = NULL;

    ogs_assert(sess);

    ogs_list_for_each_safe(&n19mb_list, next, n19mb)
        if (is_associated(n19mb, sess->id))
            dissociate(n19mb, sess, answer);
}

/* === The data ========================================================= */

bool upf_n19mb_receive(ogs_gtp2_header_desc_t *header_desc, ogs_pkbuf_t *pkbuf)
{
    upf_n19mb_t *n19mb = NULL;

    ogs_assert(header_desc);

    if (ogs_list_empty(&n19mb_list))
        return false;
    n19mb = ogs_hash_get(teid_hash, &header_desc->teid, sizeof(header_desc->teid));
    if (!n19mb)
        return false;
    upf_n19mb_deliver(n19mb, header_desc, pkbuf);
    return true;
}

/* The PDR with the highest precedence of \p sess for a packet of the multicast QoS flow \p qfi */
static ogs_pfcp_pdr_t *pdr_of_packet(upf_sess_t *sess, const ogs_pfcp_mbs_ref_t *ref, uint8_t qfi)
{
    ogs_pfcp_pdr_t *pdr = NULL;

    ogs_list_for_each(&sess->pfcp.pdr_list, pdr)
        if (ogs_pfcp_mbs_ref_equal(&pdr->mbs, ref) && (!pdr->qfi || pdr->qfi == qfi))
            return pdr;
    return NULL;
}

static void deliver_to(upf_sess_t *sess, ogs_pfcp_pdr_t *pdr, ogs_gtp2_header_desc_t *header_desc, ogs_pkbuf_t *pkbuf)
{
    ogs_pfcp_user_plane_report_t report;
    ogs_pkbuf_t *sendbuf = NULL;
    int i;

    ogs_assert(pdr->far);
    if (!(pdr->far->apply_action & (OGS_PFCP_APPLY_ACTION_FORW | OGS_PFCP_APPLY_ACTION_BUFF)))
        return;
    if (pdr->qer && (pdr->qer->gate_status.downlink == OGS_PFCP_GATE_CLOSE ||
                !ogs_pfcp_qer_rate_allow(pdr->qer, true, pkbuf->len, ogs_get_monotonic_time(),
                    upf_self()->qer_averaging_window)))
        return;

    /* each copy gets the GTP-U header of its PDU session, and may stay in the buffer of the FAR */
    sendbuf = upf_gtp_duplicate(pkbuf);
    if (!sendbuf) {
        ogs_error("No buffer for the MBS data of a PDU session");
        return;
    }
    for (i = 0; i < pdr->num_of_urr; i++)
        upf_sess_urr_acc_add(sess, pdr->urr[i], sendbuf->len, false);

    ogs_assert(true == ogs_pfcp_up_handle_pdr(pdr, OGS_GTPU_MSGTYPE_GPDU, 0, header_desc, sendbuf, &report));
    if (report.type.downlink_data_report) {
        report.downlink_data.pdr_id = pdr->id;
        if (pdr->qer && pdr->qer->qfi)
            report.downlink_data.qfi = pdr->qer->qfi;
        ogs_assert(OGS_OK == upf_pfcp_send_session_report_request(sess, &report));
    }
}

void upf_n19mb_deliver(upf_n19mb_t *n19mb, ogs_gtp2_header_desc_t *header_desc, ogs_pkbuf_t *pkbuf)
{
    n19mb_sess_t *node = NULL;

    ogs_assert(n19mb);
    ogs_assert(header_desc);
    ogs_assert(pkbuf);

    ogs_list_for_each(&n19mb->sess_list, node) {
        upf_sess_t *sess = upf_sess_find_by_id(node->sess_id);
        ogs_pfcp_pdr_t *pdr = sess ? pdr_of_packet(sess, &n19mb->ref, header_desc->qos_flow_identifier) : NULL;

        if (pdr)
            deliver_to(sess, pdr, header_desc, pkbuf);
    }
    ogs_pkbuf_free(pkbuf);
}
