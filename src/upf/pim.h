/*
 * The IP multicast signalling of the UPF on N6 (TS 23.316 clause 7.7.1.1.3): when the first IGMP or MLD request for an IP multicast
 * flow comes from a PDU session, the UPF exchanges PIM on N6 to connect to the distribution tree of the flow, and it leaves the tree
 * when no PDU session receives the flow any more. The protocol is a local policy of the UPF: upf.ip_multicast.n6 of the configuration
 * gives the N6 interface, and without it the UPF sends no N6 signalling.
 *
 * The messages are the ones of PIM-SM (RFC 7761): the Hello, and the Join/Prune with the (S,G) entries of the source specific flows
 * and the (*,G) entry of the flows for any source (the rendezvous point of the configuration), refreshed every join_prune_interval.
 */

#ifndef UPF_PIM_H
#define UPF_PIM_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The flows of one group that PFCP sessions receive, as the replication tree has them: any source, or the sources listed */
#define UPF_PIM_MAX_SOURCES     64

typedef struct upf_pim_flows_s {
    bool        any;
    int         num_of_source;
    ogs_ip_t    source[UPF_PIM_MAX_SOURCES];
} upf_pim_flows_t;

int upf_pim_parse_config(ogs_yaml_iter_t *iter);
void upf_pim_final(void);

/* The sockets and the timers: after the configuration, with the poll set of the UPF */
int upf_pim_open(void);
void upf_pim_close(void);

bool upf_pim_enabled(void);

/*
 * The IP packet of a UE that goes to N6 (\p packet, \p len octets): the UPF is the designated router of the PDU sessions, and sends what
 * a UE multicasts to a group that has a rendezvous point to the rendezvous point in a PIM Register message (RFC 7761 clause 4.4).
 * Returns true when the packet is taken and is not to be sent on N6.
 */
bool upf_pim_register_uplink(const uint8_t *packet, size_t len);

/* The flows that the PFCP sessions receive of \p group are now \p wanted: the Join and the Prune of PIM for what changed. */
void upf_pim_group_changed(const ogs_ip_t *group, const upf_pim_flows_t *wanted);

#ifdef __cplusplus
}
#endif

#endif /* UPF_PIM_H */
