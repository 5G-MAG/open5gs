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

#ifndef UPF_GROUP_ROUTER_H
#define UPF_GROUP_ROUTER_H

#include "igmp-mld.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The multicast router side of IGMP or MLD on one PDU session (RFC 9776 clause 6, RFC 3810 clause 7): which groups, and of which
 * sources, the UE asks for, the queries that are to be sent and the expiry of what the UE no longer tells.
 */

typedef struct upf_group_router_config_s {
    uint8_t     robustness;             /* Robustness Variable */
    uint32_t    query_interval;         /* s */
    uint32_t    query_response_interval;        /* ms */
    uint32_t    last_member_query_interval;     /* ms */
    int         max_group;              /* the groups of a PDU session, and the sources of each */
    int         max_source;
} upf_group_router_config_t;

typedef struct upf_group_source_s {
    uint8_t     addr[OGS_IPV6_LEN];
    ogs_time_t  expiry;                 /* 0: the timer does not run, the source is not to be forwarded */
    int         num_of_query;           /* the queries left to send */
    bool        forwarded;              /* the user of the router was told so */
    bool        deleted;
    bool        listed;                 /* in the record that is handled */
} upf_group_source_t;

typedef struct upf_group_router_s upf_group_router_t;

typedef struct upf_group_s {
    ogs_lnode_t lnode;
    upf_group_router_t *router;
    uint8_t     addr[OGS_IPV6_LEN];
    bool        exclude;                /* filter mode EXCLUDE: any source but those whose timer does not run */
    ogs_time_t  expiry;                 /* the Group Timer or Filter Timer of the EXCLUDE mode */
    ogs_time_t  old_host_expiry;        /* an IGMPv2 or MLDv1 host is present until then */
    int         num_of_query;           /* the Group Specific Queries left to send */
    ogs_time_t  next_query;             /* 0: none */
    bool        forwarded_any;          /* the user of the router was told of any source */
    int         num_of_source;
    upf_group_source_t *source;
    void        *data;                  /* of the user of the router */
} upf_group_t;

typedef struct upf_group_router_ops_s {
    /* The UE may have \p group from \p source, or from any source (NULL) */
    bool        (*is_allowed)(void *data, int family, const uint8_t *group, const uint8_t *source);
    /* The router asks the sources of \p group that \p source has, or any source, from now on, or no longer */
    void        (*changed)(void *data, upf_group_t *group, bool join, bool any, int num_of_source, const uint8_t *source);
    void        (*removed)(void *data, upf_group_t *group);
    /* \p query lacks the address of the router */
    void        (*send_query)(void *data, upf_group_query_t *query);
} upf_group_router_ops_t;

struct upf_group_router_s {
    int         family;
    const upf_group_router_config_t *config;
    const upf_group_router_ops_t *ops;
    void        *data;
    ogs_list_t  group_list;
    int         num_of_group;
    ogs_time_t  next_general_query;
    int         num_of_startup_query;   /* those left with the Startup Query Interval */
};

/* The first General Query is sent by upf_group_router_run() */
void upf_group_router_init(upf_group_router_t *router, int family,
        const upf_group_router_config_t *config, const upf_group_router_ops_t *ops, void *data, ogs_time_t now);
/* The groups go, after the \a changed and \a removed of each */
void upf_group_router_final(upf_group_router_t *router);

void upf_group_router_receive(upf_group_router_t *router, upf_group_message_t *message, ogs_time_t now);
/* What is_allowed() answers has changed: what the UE may no longer have goes, and it is asked again for what it wants */
void upf_group_router_policy_changed(upf_group_router_t *router, ogs_time_t now);
/* Handles what is due, and returns when it is to be called again */
ogs_time_t upf_group_router_run(upf_group_router_t *router, ogs_time_t now);

upf_group_t *upf_group_router_find(upf_group_router_t *router, const uint8_t *group);
/* A packet of \p source is to be forwarded */
bool upf_group_wants(const upf_group_t *group, const uint8_t *source);

#ifdef __cplusplus
}
#endif

#endif /* UPF_GROUP_ROUTER_H */
