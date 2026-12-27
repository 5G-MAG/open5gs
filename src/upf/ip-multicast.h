/*
 * IPTV, the UPF side (TS 29.244 clause 5.25): the UPF terminates the IGMP and the MLD messages of the UE, keeps the IP multicast
 * groups the PFCP session has joined and replicates the downlink IP multicast traffic to the PFCP sessions that have joined the
 * group, each by its downlink PDR for the flow.
 */

#ifndef UPF_IP_MULTICAST_H
#define UPF_IP_MULTICAST_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Sources a PFCP session lists for a group (the INCLUDE or the EXCLUDE list) and the flows one change carries */
#define UPF_IPMC_MAX_SOURCES        16
/* Group records of one IGMP or MLD message that are handled */
#define UPF_IPMC_MAX_RECORDS        16

/* The flows of a group a PFCP session receives: any source, or the sources listed */
typedef struct upf_ipmc_flows_s {
    bool        any;
    int         num_of_source;
    ogs_ip_t    source[UPF_IPMC_MAX_SOURCES];
} upf_ipmc_flows_t;

/* What one record of an IGMP or MLD message changed in the replication tree of a group: the flows the PFCP session joined and left */
typedef struct upf_ipmc_change_s {
    ogs_ip_t            group;
    upf_ipmc_flows_t    join;
    upf_ipmc_flows_t    leave;
} upf_ipmc_change_t;

void upf_ipmc_init(void);
void upf_ipmc_final(void);

/* The PFCP session leaves every group, at its deletion */
void upf_ipmc_sess_remove(upf_sess_t *sess);

/* The uplink packet of the PFCP session \p sess that the uplink PDR \p pdr, whose FAR has the Apply Action IPMA or IPMD, matched */
void upf_ipmc_process_uplink(upf_sess_t *sess, ogs_pfcp_pdr_t *pdr, const ogs_pkbuf_t *pkbuf);

/*
 * The IGMP or MLD message of the PFCP session \p sess: each group record is accepted or denied by the uplink PDRs of the session, and
 * the groups it accepts are added to, or removed from, the groups of the session. Returns the number of changes of the replication
 * tree (written to \p changes, at most \p max), or -1 if the packet is not an IGMP or MLD message that is valid.
 */
int upf_ipmc_handle_message(upf_sess_t *sess, const ogs_pkbuf_t *pkbuf, upf_ipmc_change_t *changes, int max);

/* Whether the IP packet is destined to an IP multicast address of a scope that is routed */
bool upf_ipmc_is_routed_multicast(const ogs_pkbuf_t *pkbuf);

/* The call-back of upf_ipmc_foreach_target() for a PFCP session that has joined the group of the packet and its downlink PDR for the flow */
typedef void (*upf_ipmc_target_cb)(upf_sess_t *sess, ogs_pfcp_pdr_t *pdr, void *data);

/* Calls \p cb for each PFCP session that receives the IP multicast packet, with its DL PDR. Returns the number of calls. */
int upf_ipmc_foreach_target(const ogs_pkbuf_t *pkbuf, upf_ipmc_target_cb cb, void *data);

#ifdef __cplusplus
}
#endif

#endif /* UPF_IP_MULTICAST_H */
