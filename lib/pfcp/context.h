/*
 * Copyright (C) 2019-2024 by Sukchan Lee <acetcom@gmail.com>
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

#if !defined(OGS_PFCP_INSIDE) && !defined(OGS_PFCP_COMPILATION)
#error "This header cannot be included directly."
#endif

#ifndef OGS_PFCP_CONTEXT_H
#define OGS_PFCP_CONTEXT_H

#ifdef __cplusplus
extern "C" {
#endif

#define OGS_PFCP_DEFAULT_PDR_PRECEDENCE 65535
#define OGS_PFCP_INDIRECT_PDR_PRECEDENCE 4096
#define OGS_PFCP_UP2CP_PDR_PRECEDENCE 255
#define OGS_PFCP_CP2UP_PDR_PRECEDENCE 255

#define OGS_PFCP_DEFAULT_CHOOSE_ID 5
#define OGS_PFCP_INDIRECT_DATA_FORWARDING_CHOOSE_ID 10

#define OGS_MAX_NUM_OF_DEV      16
#define OGS_MAX_NUM_OF_SUBNET   16

typedef struct ogs_pfcp_node_s ogs_pfcp_node_t;

/* 232.0.0.4, the default first low layer SSM group */
#define OGS_PFCP_LLSSM_DEFAULT_BASE 0xe8000004

typedef struct ogs_pfcp_context_s {
    uint32_t        pfcp_port;      /* PFCP local port */

    const char      *tun_ifname;    /* PFCP TUN Interface Name */

    ogs_list_t      pfcp_list;      /* PFCP IPv4 Server List */
    ogs_list_t      pfcp_list6;     /* PFCP IPv6 Server List */
    ogs_sockaddr_t  *pfcp_advertise; /* PFCP Advertise Addr */
    ogs_sockaddr_t  *pfcp_advertise6;
    ogs_sock_t      *pfcp_sock;     /* PFCP IPv4 Socket */
    ogs_sock_t      *pfcp_sock6;    /* PFCP IPv6 Socket */
    ogs_sockaddr_t  *pfcp_addr;     /* PFCP IPv4 Address */
    ogs_sockaddr_t  *pfcp_addr6;    /* PFCP IPv6 Address */

    uint32_t        local_recovery; /* UTC time */

    /* CP Function Features */
    ogs_pfcp_cp_function_features_t cp_function_features;
    /* FQDN of the (MB-)SMF set this CP function belongs to; empty when it is in no set */
    char            smf_set_id[OGS_MAX_FQDN_LEN];
    /* The alternative PFCP entities of this CP function (pfcp.alternative_smf of the configuration), given in its association messages */
    struct {
        ogs_ip_t    ip;
        bool        ppe;
    } alternative_smf[8];
    int             num_of_alternative_smf;
    /* UP Function Features */
    ogs_pfcp_up_function_features_t up_function_features;
    int up_function_features_len;

    ogs_list_t      pfcp_peer_list; /* PFCP Node List */
    ogs_pfcp_node_t *pfcp_node;     /* Iterator for Peer round-robin */

    ogs_list_t      dev_list;       /* Tun Device List */
    ogs_list_t      subnet_list;    /* UE Subnet List */

    ogs_list_t      predefined_pdr_list;    /* Pre-defined PDRs (ADPDP), configured in the UP function */

    ogs_list_t      llssm_list;    /* Lower Layer SSM List (N3mb) */
    /* First group of the low layer SSM addresses the MB-UPF allocates (IPv4, host order) */
    uint32_t        llssm_base;

    ogs_hash_t      *object_teid_hash; /* hash table for PFCP OBJ(TEID) */
    ogs_hash_t      *far_f_teid_hash;  /* hash table for FAR(TEID+ADDR) */
    ogs_hash_t      *far_teid_hash; /* hash table for FAR(TEID) */
} ogs_pfcp_context_t;

#define OGS_SETUP_PFCP_NODE(__cTX, __pNODE) \
    do { \
        ogs_assert((__cTX)); \
        ogs_assert((__pNODE)); \
        (__cTX)->pfcp_node = __pNODE; \
    } while(0)

typedef struct ogs_pfcp_node_s {
    ogs_lnode_t     lnode;          /* A node of list_t */

    ogs_sockaddr_t  *config_addr; /* Configured addresses */
    ogs_pfcp_node_id_t node_id;     /* PFCP node ID */

    /* List of addresses:: final merged address list */
    ogs_sockaddr_t  *addr_list;

     /*
     * Iterator for round-robin sendto operations.
     * Points to the current address in the round-robin sequence.
     */
    ogs_sockaddr_t  *current_addr;

    /* Timestamp of last DNS refresh for FQDN nodes. */
    ogs_time_t      last_dns_refresh;

    ogs_list_t      local_list;
    ogs_list_t      remote_list;

    ogs_fsm_t       sm;             /* A state machine */
    ogs_timer_t     *t_association; /* timer to retry to associate peer node */
    ogs_timer_t     *t_no_heartbeat; /* heartbeat timer to check aliveness */

    uint16_t        tac[OGS_MAX_NUM_OF_TAI];
    uint8_t         num_of_tac;
    const char*     dnn[OGS_MAX_NUM_OF_DNN];
    uint8_t         num_of_dnn;
    uint32_t        e_cell_id[OGS_MAX_NUM_OF_CELL_ID];
    uint8_t         num_of_e_cell_id;
    uint64_t        nr_cell_id[OGS_MAX_NUM_OF_CELL_ID];
    uint8_t         num_of_nr_cell_id;

    uint32_t        remote_recovery; /* UTC time */
    bool            restoration_required;

    ogs_pfcp_up_function_features_t up_function_features;
    int up_function_features_len;

    /* What the peer CP function said in its association messages (TS 29.244 clause 5.22) */
    ogs_pfcp_cp_function_features_t cp_function_features;
    char            smf_set_id[OGS_MAX_FQDN_LEN];   /* empty: none given */

    /* The alternative SMFs (PFCP entities) the CP function gave in the Alternative SMF IP Address IEs of its association messages */
#define OGS_PFCP_MAX_ALT_SMF 8
    struct {
        ogs_ip_t    ip;
        bool        ppe;                        /* Preferred PFCP Entity */
    } alt_smf[OGS_PFCP_MAX_ALT_SMF];
    int             num_of_alt_smf;

    /* A PFCP entity of the SMF set of an association with the SSET feature (TS 29.244 clause 5.22.2): the association it belongs to; NULL for every other node */
    struct ogs_pfcp_node_s *sset_parent;
} ogs_pfcp_node_t;

typedef enum {
    OGS_PFCP_OBJ_BASE = 0,

    OGS_PFCP_OBJ_SESS_TYPE,
    OGS_PFCP_OBJ_PDR_TYPE,
    OGS_PFCP_OBJ_MBS_N19MB_TYPE,    /* the N19mb DL tunnel of an MBS session */

    OGS_PFCP_OBJ_TOP,
} ogs_pfcp_object_type_e;

typedef struct ogs_pfcp_object_s {
    ogs_lnode_t lnode;
    ogs_pfcp_object_type_e type;
} ogs_pfcp_object_t;

typedef struct ogs_pfcp_sess_s ogs_pfcp_sess_t;
#define OGS_PFCP_MAX_RTP_PAYLOAD_TYPE   16

/*
 * The IP Multicast Addressing Info IEs of a PDR, one for each IP multicast flow (or set of flows), each with the source specific
 * addresses of the flow. The 8 and 8 are the room of the repeated IEs in the message (ogs_tlv_desc_more8).
 * Basis: 3GPP TS 29.244 V19.6.0, clause 7.5.2.2.
 */
#define OGS_PFCP_MAX_NUM_OF_IP_MULTICAST_FLOW       8
#define OGS_PFCP_MAX_NUM_OF_IP_MULTICAST_SOURCE     8

typedef struct ogs_pfcp_ip_multicast_addressing_info_s {
    ogs_pfcp_ip_multicast_address_t ip_multicast_address;
    int                             ip_multicast_address_len;
    struct {
        ogs_pfcp_source_ip_address_t    addr;
        int                             len;
    } source_ip_address[OGS_PFCP_MAX_NUM_OF_IP_MULTICAST_SOURCE];
    int                             num_of_source_ip_address;
} ogs_pfcp_ip_multicast_addressing_info_t;

/*
 * A pre-defined PDR, configured in the UP function (clause 5.19): the traffic it matches is named by the Predefined Rules Name that
 * a Create PDR IE activates. It matches the packets of one IP protocol (the IPv4 Protocol or the last IPv6 Next Header) and, when
 * it has ICMP types, of these ICMP or ICMPv6 types.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 5.19.
 */
#define OGS_PFCP_MAX_NUM_OF_ACTIVATED_PREDEFINED_RULES  8   /* the room of the repeated IEs in the message (ogs_tlv_desc_more8) */
#define OGS_PFCP_MAX_NUM_OF_PREDEFINED_ICMP_TYPE        8

typedef struct ogs_pfcp_predefined_pdr_s {
    ogs_lnode_t     lnode;
    char            *name;
    uint8_t         ip_protocol;
    int             num_of_icmp_type;
    uint8_t         icmp_type[OGS_PFCP_MAX_NUM_OF_PREDEFINED_ICMP_TYPE];
} ogs_pfcp_predefined_pdr_t;

typedef struct ogs_pfcp_pdr_s ogs_pfcp_pdr_t;
typedef struct ogs_pfcp_far_s ogs_pfcp_far_t;
typedef struct ogs_pfcp_urr_s ogs_pfcp_urr_t;
typedef struct ogs_pfcp_qer_s ogs_pfcp_qer_t;
typedef struct ogs_pfcp_bar_s ogs_pfcp_bar_t;
typedef struct ogs_pfcp_srr_s ogs_pfcp_srr_t;

typedef struct ogs_pfcp_pdr_s {
    ogs_pfcp_object_t       obj;

    ogs_pool_id_t           *teid_node;  /* A node of TEID */
    ogs_pool_id_t           teid;

    ogs_lnode_t             to_create_node;
    ogs_lnode_t             to_modify_node;

    struct {
        struct {
            int len;
            uint32_t key;
        } teid;
    } hash;

    uint8_t                 *id_node;      /* Pool-Node for ID */
    ogs_pfcp_pdr_id_t       id;
    ogs_pfcp_precedence_t   precedence;
    ogs_pfcp_interface_t    src_if;

    bool src_if_type_presence;
    ogs_pfcp_3gpp_interface_type_t src_if_type;

    union {
        char *apn;
        char *dnn;
    };

    ogs_pfcp_ue_ip_addr_t   ue_ip_addr;
    int                     ue_ip_addr_len;

    char                    **ipv4_framed_routes;
    char                    **ipv6_framed_routes;

    ogs_pfcp_f_teid_t       f_teid;
    int                     f_teid_len;

    bool                    chid;
    uint8_t                 choose_id;

    /*
     * MBS Session Identifier and Area Session ID of the PDI of a downlink PDR that receives the data of an MBS session
     * over N19mb: the octets as the SMF sent them, which identify the MBS session.
     */
    struct {
        bool                presence;
        uint8_t             id[OGS_PFCP_MAX_MBS_SESSION_ID_LEN];
        int                 id_len;
        bool                area_session_id_presence;   /* a location dependent MBS service */
        uint16_t            area_session_id;
    } mbs;

    ogs_pfcp_outer_header_removal_t outer_header_removal;
    int                     outer_header_removal_len;

    /*
     * Packet Replication and Detection Carry-On Information (clause 8.2.130, 5G VN group communication): a PDR that has it may overlap
     * the PDRs of other PFCP sessions. priueai: a packet from the PDU session of this PFCP session is not copied for the PDR; prin19i and
     * prin6i: the same for a packet from N19 and from N6; dcaroni: the packet detection goes on with the PDRs of other PFCP sessions.
     */
    struct {
        bool                presence;
        bool                priueai;
        bool                prin19i;
        bool                prin6i;
        bool                dcaroni;
    } carry_on;

    uint8_t                 qfi;

    ogs_pfcp_far_t          *far;

    int                     num_of_urr;
    ogs_pfcp_urr_t          *urr[OGS_MAX_NUM_OF_URR];

    ogs_pfcp_qer_t          *qer;
    /* The QERs of the PDR after the first: the PDR is associated with a list of QERs, qer and then qer_more in the order of the QER ID IEs
     * (the QER of the Session-AMBR, which all the PDRs of the non-GBR QoS flows share, is one of them). The clause sets no number; a PDR
     * names the QERs of its session at most, and the message that carries the list holds OGS_MAX_NUM_OF_QER_IN_PDR QER ID IEs, so the
     * list is as long as that. TS 29.244 V19.6.0, clause 7.5.2.2. */
    int                     num_of_qer_more;
    ogs_pfcp_qer_t          *qer_more[OGS_MAX_NUM_OF_QER_IN_PDR - 1];

    int                     num_of_flow;
    struct {
        union {
            struct {
    ED7(uint8_t     spare1:2;,
        uint8_t     smmii:1;,
        uint8_t     bid:1;,
        uint8_t     fl:1;,
        uint8_t     spi:1;,
        uint8_t     ttc:1;,
        uint8_t     fd:1;)
            };
            uint8_t flags;
        };
        char *description;
        uint32_t sdf_filter_id;
        /* with smmii: the (S)RTP Multiplexed Media Identification Information of the filter, owned by whoever fills the PDR */
        uint8_t num_of_mpx;
        ogs_pfcp_mpx_t *mpx;
    } flow[OGS_MAX_NUM_OF_FLOW_IN_PDR];;

    /*
     * Protocol Description of the downlink traffic (TS 29.244 V19.6.0 table 7.5.2.2-7). It is not used to match packets, it assists the
     * identification of PDU Sets. The payload types are the ones the UP function may parse; none means that it parses all RTP packets.
     */
    struct {
        bool                presence;
        uint8_t             transport_protocol;     /* Media Transport Protocol, clause 8.2.233 */
        uint8_t             rtp_he_type;            /* RTP Header Extension Type, clause 8.2.234; 0 if no extension is described */
        uint8_t             rtp_he_id;              /* RTP Header Extension ID, clause 8.2.235 */
        int                 num_of_payload_type;
        uint8_t             payload_type[OGS_PFCP_MAX_RTP_PAYLOAD_TYPE];
        uint8_t             payload_format;         /* RTP Payload Format, clause 8.2.237 */
    } protocol_description;

    ogs_list_t              rule_list;      /* Rule List */

    /* The names of the pre-defined PDRs that the PDR activates (Activate Predefined Rules IEs); the allocated copies */
    char                    *predefined_rules_name[OGS_PFCP_MAX_NUM_OF_ACTIVATED_PREDEFINED_RULES];
    int                     num_of_predefined_rules;

    /* PDI IP Multicast Addressing Info grouped IEs, one for each IP multicast flow; the room is allocated with the first one */
    ogs_pfcp_ip_multicast_addressing_info_t *ip_multicast_addressing_info;
    int                     num_of_ip_multicast_addressing_info;

    /* Related Context */
    ogs_pfcp_sess_t         *sess;
    void                    *gnode;         /* For CP-Function */
} ogs_pfcp_pdr_t;

typedef struct ogs_pfcp_far_hash_f_teid_s {
    uint32_t teid;
    uint32_t addr[4];
} ogs_pfcp_far_hash_f_teid_t;

/*
 * One remote GTP-U peer of an MBS session's FAR for unicast transport: an Add MBS Unicast Parameters IE
 * (TS 29.244 Table 7.5.2.3-6), identified by its MBS Unicast Parameters ID within the FAR.
 */
typedef struct ogs_pfcp_mbs_unicast_s {
    ogs_lnode_t             lnode;
    ogs_pfcp_far_t          *far;
    uint16_t                id;
    ogs_pfcp_interface_t    dst_if;
    char                    *dnn;                   /* Network Instance */
    ogs_pfcp_outer_header_creation_t outer_header_creation; /* the F-TEID of the peer */
    bool                    transport_level_marking;
    uint8_t                 tos;
    uint8_t                 tos_mask;
    void                    *gnode;
    bool                    error_reported;         /* the CP function was told of an Error Indication of the peer */
} ogs_pfcp_mbs_unicast_t;

typedef struct ogs_pfcp_far_s {
    ogs_lnode_t             lnode;

    struct {
        struct {
            int len;
            ogs_pfcp_far_hash_f_teid_t key;
        } f_teid;

        struct {
            int len;
            uint32_t key;
        } teid;
    } hash;

    union {
        char *apn;
        char *dnn;
    };

    uint8_t                 *id_node;      /* Pool-Node for ID */
    ogs_pfcp_far_id_t       id;
    ogs_pfcp_apply_action_t apply_action;
    ogs_pfcp_interface_t    dst_if;

    bool dst_if_type_presence;
    ogs_pfcp_3gpp_interface_type_t dst_if_type;

    ogs_pfcp_outer_header_creation_t outer_header_creation;
    int                     outer_header_creation_len;

    /* The FAR was created with MBS Multicast Parameters (TS 29.244 Table 7.5.2.3-1): the destination interface,
     * the outer header and the marking of the multicast transport, which an Update FAR cannot carry */
    bool                    mbs_multicast_parameters;

    /* Transport Level Marking of the MBS Multicast Parameters: the DSCP octet and its mask (0xFC) */
    bool                    transport_level_marking;
    uint8_t                 tos;
    uint8_t                 tos_mask;

    ogs_pfcp_smreq_flags_t  smreq_flags;

    ogs_list_t              mbs_unicast_list;       /* ogs_pfcp_mbs_unicast_t: the remote GTP-U peers of MBSU */

    uint32_t                num_of_buffered_gtpu;
    ogs_pkbuf_t             *buffered_gtpu[OGS_MAX_NUM_OF_GTPU_BUFFER];
    uint16_t                buffered_gtpu_pdr_id[OGS_MAX_NUM_OF_GTPU_BUFFER];   /* the PDR that matched it */

    struct {
        bool prepared;
    } handover; /* Saved from N2-Handover Request Acknowledge */

    /* Related Context */
    ogs_pfcp_sess_t         *sess;
    void                    *gnode;
} ogs_pfcp_far_t;

typedef struct ogs_pfcp_urr_s {
    ogs_lnode_t             lnode;

    uint8_t                 *id_node;      /* Pool-Node for ID */
    ogs_pfcp_urr_id_t       id;

    ogs_pfcp_measurement_method_t meas_method;
    ogs_pfcp_reporting_triggers_t rep_triggers;
    ogs_pfcp_measurement_information_t meas_info;
    ogs_pfcp_measurement_period_t meas_period;

    /* The UP function does not measure the usage of the URR now (Inactive Measurement, or the pause of charging of an ASPOC URR) */
    bool                    inactive;

    ogs_pfcp_volume_threshold_t vol_threshold;
    ogs_pfcp_volume_quota_t vol_quota;

    ogs_pfcp_event_threshold_t event_threshold;
    ogs_pfcp_event_quota_t event_quota;

    ogs_pfcp_time_threshold_t time_threshold;
    ogs_pfcp_time_quota_t time_quota;

    ogs_pfcp_quota_holding_time_t quota_holding_time;

    ogs_pfcp_dropped_dl_traffic_threshold_t dropped_dl_traffic_threshold;

    ogs_pfcp_quota_validity_time_t quota_validity_time;

    ogs_pfcp_sess_t         *sess;
} ogs_pfcp_urr_t;

typedef struct ogs_pfcp_qer_s {
    ogs_lnode_t             lnode;

    uint8_t                 *id_node;      /* Pool-Node for ID */
    ogs_pfcp_qer_id_t       id;

    ogs_pfcp_gate_status_t  gate_status;
    ogs_pfcp_bitrate_t      mbr;
    ogs_pfcp_bitrate_t      gbr;

    /*
     * Averaging Window of the QER in milliseconds (IE 8.2.115, TS 29.244 V19.6.0), 0 when the CP function did not provide one, and the state
     * with which the UP function enforces the maximum bit rate of each direction (0 uplink, 1 downlink): the bytes that may still be sent
     * and the time at which they were last counted
     */
    uint32_t                averaging_window;
    struct {
        double              tokens;
        ogs_time_t          last;
    } meter[2];

    uint8_t                 qfi;

    /*
     * ECN marking for L4S (QER Indications EML4S, TS 29.244 V19.6.0 clause 8.2.216) and what the UPF marks: the percentage of the IP
     * packets in hundredths of a percent, from the congestion information of the NG-RAN (TS 38.415 clauses 5.5.3.25 and 5.5.3.26)
     */
    bool                    ecn_marking_l4s;
    uint16_t                ecn_ul;
    uint16_t                ecn_dl;

    /*
     * PDU Set marking of the downlink packets of the QoS flow (QER Indications PDUSM, TS 29.244 V19.6.0 clauses 8.2.216 and 5.38.3) and the
     * state of the UPF that identifies the PDU Sets: the timestamp of the RTP packets of the PDU Set in progress, its sequence number and the
     * number of PDUs so far.
     */
    bool                    pdu_set_marking;
    /*
     * Data Burst Size and Time to Next Burst marking requested by the SMF (QER Indications DBSMI and TNBMI, TS 29.244 V19.6.0 clauses
     * 8.2.216, 5.38.5.2 and 5.38.5.3); only a UPF that has the DYNTR feature is asked
     */
    bool                    data_burst_size_marking;
    bool                    time_to_next_burst_marking;
    struct {
        bool                active;
        uint32_t            rtp_timestamp;
        uint16_t            pssn;
        uint8_t             psn;
        bool                rtp_timestamp_known;    /* a PDU Set has been marked, so the next one counts on */
    } pdu_set;
    /* what the packet in hand gets: set by the UPF, taken by the encapsulation */
    struct {
        bool                presence;
        bool                end_pdu;
        uint16_t            pssn;
        uint8_t             psi;
        uint8_t             psn;
        bool                pssize_presence;
        uint32_t            pssize;
    } pdu_set_mark;

    /* IQFISN of the QER Indications: the MB-UPF inserts the DL MBS QFI Sequence Number of the flow */
    bool                    insert_mbs_qfi_sn;
    uint32_t                mbs_qfi_sn;     /* the number of the next packet of the flow */

    ogs_pfcp_sess_t         *sess;
} ogs_pfcp_qer_t;

typedef struct ogs_pfcp_bar_s {
    ogs_lnode_t             lnode;

    uint8_t                 *id_node;      /* Pool-Node for ID */
    ogs_pfcp_bar_id_t       id;

    ogs_pfcp_sess_t         *sess;
} ogs_pfcp_bar_t;

/* A Session Reporting Rule (TS 29.244 V19.6.0 clause 7.5.2.9): here with the QoS monitoring control of one QoS flow */
typedef struct ogs_pfcp_srr_s {
    ogs_lnode_t         lnode;
    ogs_pfcp_sess_t     *sess;
    uint8_t             id;
    bool                qos_monitoring_presence;
    ogs_pfcp_qos_monitoring_control_t qos_monitoring;
} ogs_pfcp_srr_t;

typedef struct ogs_pfcp_sess_s {
    ogs_pfcp_object_t   obj;

    ogs_list_t          pdr_list;       /* PDR List */
    ogs_list_t          far_list;       /* FAR List */
    ogs_list_t          urr_list;       /* URR List */
    ogs_list_t          qer_list;       /* QER List */
    ogs_list_t          srr_list;       /* SRR List */
    ogs_pfcp_bar_t      *bar;           /* BAR Item */

    OGS_POOL(pdr_id_pool, uint8_t);
    OGS_POOL(far_id_pool, uint8_t);
    OGS_POOL(urr_id_pool, uint8_t);
    OGS_POOL(qer_id_pool, uint8_t);
    OGS_POOL(bar_id_pool, uint8_t);
} ogs_pfcp_sess_t;

typedef struct ogs_pfcp_subnet_s ogs_pfcp_subnet_t;
typedef struct ogs_pfcp_ue_ip_s {
    uint32_t        addr[4];
    bool            static_ip;

    /* Related Context */
    ogs_pfcp_subnet_t    *subnet;
} ogs_pfcp_ue_ip_t;

typedef struct ogs_pfcp_dev_s {
    ogs_lnode_t     lnode;

    char            ifname[OGS_MAX_IFNAME_LEN];
    ogs_socket_t    fd;

    ogs_poll_t      *poll;
    bool            is_tap;
    uint8_t         mac_addr[6];
} ogs_pfcp_dev_t;

typedef struct ogs_pfcp_subnet_s {
    ogs_lnode_t     lnode;

    ogs_ipsubnet_t  sub;                    /* Subnet : 2001:db8:cafe::0/48 */
    ogs_ipsubnet_t  gw;                     /* Gateway : 2001:db8:cafe::1 */
    char            dnn[OGS_MAX_DNN_LEN+1]; /* DNN : "internet", "volte", .. */

#define OGS_MAX_NUM_OF_SUBNET_RANGE 16
    struct {
        const char *low;
        const char *high;
    } range[OGS_MAX_NUM_OF_SUBNET_RANGE];
    int num_of_range;

    int             family;         /* AF_INET or AF_INET6 */
    uint8_t         prefixlen;      /* prefixlen */
    OGS_POOL(pool, ogs_pfcp_ue_ip_t);

    ogs_pfcp_dev_t  *dev;           /* Related Context */
} ogs_pfcp_subnet_t;

typedef struct ogs_pfcp_rule_s {
    ogs_lnode_t lnode;

    union {
        struct {
ED7(uint8_t     spare1:2;,
    uint8_t     smmii:1;,
    uint8_t     bid:1;,
    uint8_t     fl:1;,
    uint8_t     spi:1;,
    uint8_t     ttc:1;,
    uint8_t     fd:1;)
        };
        uint8_t flags;
    };

    ogs_ipfw_rule_t ipfw;
    uint32_t sdf_filter_id;

    /* (S)RTP Multiplexed Media Identification Information of the filter (TS 29.244 V19.6.0 clause 8.2.5): a packet matches the rule if it matches one instance */
    uint8_t num_of_mpx;
    ogs_pfcp_mpx_t *mpx;

    /* Related Context */
    ogs_pfcp_pdr_t  *pdr;
} ogs_pfcp_rule_t;

void ogs_pfcp_context_init(void);
void ogs_pfcp_context_final(void);
ogs_pfcp_context_t *ogs_pfcp_self(void);
int ogs_pfcp_context_parse_config(const char *local, const char *remote);

ogs_pfcp_node_t *ogs_pfcp_node_new(ogs_sockaddr_t *config_addr);
void ogs_pfcp_node_free(ogs_pfcp_node_t *node);

ogs_pfcp_node_t *ogs_pfcp_node_add(ogs_list_t *list,
    ogs_pfcp_node_id_t *node_id, ogs_sockaddr_t *from);
ogs_pfcp_node_t *ogs_pfcp_node_find(ogs_list_t *list,
    ogs_pfcp_node_id_t *node_id, ogs_sockaddr_t *from);
int ogs_pfcp_node_merge(ogs_pfcp_node_t *node,
    ogs_pfcp_node_id_t *node_id, ogs_sockaddr_t *from);
void ogs_pfcp_node_remove(ogs_list_t *list, ogs_pfcp_node_t *node);
void ogs_pfcp_node_remove_all(ogs_list_t *list);
bool ogs_pfcp_node_id_compare(
        const ogs_pfcp_node_id_t *id1, const ogs_pfcp_node_id_t *id2);

ogs_gtpu_resource_t *ogs_pfcp_find_gtpu_resource(ogs_list_t *list,
        char *dnn, ogs_pfcp_interface_t source_interface);
int ogs_pfcp_setup_far_gtpu_node(ogs_pfcp_far_t *far);
int ogs_pfcp_setup_pdr_gtpu_node(ogs_pfcp_pdr_t *pdr);

void ogs_pfcp_sess_clear(ogs_pfcp_sess_t *sess);

ogs_pfcp_pdr_t *ogs_pfcp_pdr_add(ogs_pfcp_sess_t *sess);
ogs_pfcp_pdr_t *ogs_pfcp_pdr_find(
        ogs_pfcp_sess_t *sess, ogs_pfcp_pdr_id_t id);
ogs_pfcp_pdr_t *ogs_pfcp_pdr_find_or_add(
        ogs_pfcp_sess_t *sess, ogs_pfcp_pdr_id_t id);

int ogs_pfcp_pdr_swap_teid(ogs_pfcp_pdr_t *pdr);

/*
 * Fills the Local F-TEID the UP function allocates for a CHOOSE request: the address of the GTP-U resource (or of the
 * GTP-U socket) of the address families that are requested, and the TEID derived from the one of the pool.
 */
uint8_t ogs_pfcp_local_f_teid_choose(ogs_pfcp_f_teid_t *f_teid, int *f_teid_len,
        char *dnn, uint8_t src_if, uint32_t teid);
/* A TEID of the pool that does not belong to a PDR, e.g. the N19mb DL tunnel of an MBS session shared by PFCP sessions */
bool ogs_pfcp_teid_alloc(ogs_pool_id_t **node, uint32_t *teid);
void ogs_pfcp_teid_free(ogs_pool_id_t *node);
/* The object that receives the packets of a TEID that is not one of a PDR; the hash keeps the pointer to the TEID, which has to stay
 * where it is until the entry is deleted */
void ogs_pfcp_object_teid_hash_add(const uint32_t *teid, ogs_pfcp_object_t *object);
void ogs_pfcp_object_teid_hash_del(const uint32_t *teid);

uint8_t ogs_pfcp_object_teid_hash_set(
        ogs_pfcp_object_type_e type, ogs_pfcp_pdr_t *pdr,
        bool restoration_indication);
ogs_pfcp_object_t *ogs_pfcp_object_find_by_teid(uint32_t teid);
int ogs_pfcp_object_count_by_teid(ogs_pfcp_sess_t *sess, uint32_t teid);

ogs_pfcp_pdr_t *ogs_pfcp_pdr_find_by_choose_id(
        ogs_pfcp_sess_t *sess, uint8_t choose_id);

void ogs_pfcp_pdr_reorder_by_precedence(
        ogs_pfcp_pdr_t *pdr, ogs_pfcp_precedence_t precedence);
void ogs_pfcp_pdr_associate_far(ogs_pfcp_pdr_t *pdr, ogs_pfcp_far_t *far);
void ogs_pfcp_pdr_associate_urr(ogs_pfcp_pdr_t *pdr, ogs_pfcp_urr_t *urr);
void ogs_pfcp_pdr_associate_qer(ogs_pfcp_pdr_t *pdr, ogs_pfcp_qer_t *qer);
/* Another QER of the list of the PDR, after the one that ogs_pfcp_pdr_associate_qer() gave it; a QER that the list has already is not
 * listed twice */
void ogs_pfcp_pdr_associate_more_qer(ogs_pfcp_pdr_t *pdr, ogs_pfcp_qer_t *qer);
/* The list of the PDR holds its first QER only */
void ogs_pfcp_pdr_clear_more_qers(ogs_pfcp_pdr_t *pdr);
/* Whether the QER is in the list of the PDR, as its first or as another one */
bool ogs_pfcp_pdr_lists_qer(const ogs_pfcp_pdr_t *pdr, const ogs_pfcp_qer_t *qer);
void ogs_pfcp_pdr_remove(ogs_pfcp_pdr_t *pdr);

/* The next free IP Multicast Addressing Info of the PDR (zeroed), or NULL when the PDR has all of them */
ogs_pfcp_ip_multicast_addressing_info_t *ogs_pfcp_pdr_add_ip_multicast_addressing_info(ogs_pfcp_pdr_t *pdr);
/* The PDR has none of them any more */
void ogs_pfcp_pdr_clear_ip_multicast_addressing_info(ogs_pfcp_pdr_t *pdr);
void ogs_pfcp_pdr_remove_all(ogs_pfcp_sess_t *sess);

ogs_pfcp_far_t *ogs_pfcp_far_add(ogs_pfcp_sess_t *sess);
ogs_pfcp_far_t *ogs_pfcp_far_find(
        ogs_pfcp_sess_t *sess, ogs_pfcp_far_id_t id);
ogs_pfcp_far_t *ogs_pfcp_far_find_or_add(
        ogs_pfcp_sess_t *sess, ogs_pfcp_far_id_t id);

void ogs_pfcp_far_f_teid_hash_set(ogs_pfcp_far_t *far);
/* The TEID and the address (network byte order, 4 or 16 octets in \p addr, their number in \p len) that a GTP-U Error
 * Indication is about. Returns false for a message without them. */
bool ogs_pfcp_parse_gtpu_error_indication(
        ogs_pkbuf_t *pkbuf, uint32_t *teid, uint32_t *addr, uint16_t *len);
ogs_pfcp_far_t *ogs_pfcp_far_find_by_gtpu_error_indication(
        ogs_pkbuf_t *pkbuf);
ogs_pfcp_far_t *ogs_pfcp_far_find_by_pfcp_session_report(
        ogs_pfcp_sess_t *sess,
        ogs_pfcp_tlv_error_indication_report_t *error_indication_report);

void ogs_pfcp_far_teid_hash_set(ogs_pfcp_far_t *far);
ogs_pfcp_far_t *ogs_pfcp_far_find_by_teid(uint32_t teid);

void ogs_pfcp_far_remove(ogs_pfcp_far_t *far);
void ogs_pfcp_far_remove_all(ogs_pfcp_sess_t *sess);

ogs_pfcp_mbs_unicast_t *ogs_pfcp_mbs_unicast_find(ogs_pfcp_far_t *far, uint16_t id);
ogs_pfcp_mbs_unicast_t *ogs_pfcp_mbs_unicast_add(ogs_pfcp_far_t *far, uint16_t id);
/* Unlinks from the FAR and frees */
void ogs_pfcp_mbs_unicast_remove(ogs_pfcp_mbs_unicast_t *mu);
/* Frees an entry that is not in a FAR's list */
void ogs_pfcp_mbs_unicast_free(ogs_pfcp_mbs_unicast_t *mu);
void ogs_pfcp_mbs_unicast_remove_all(ogs_pfcp_far_t *far);
int ogs_pfcp_setup_mbs_unicast_gtpu_node(ogs_pfcp_mbs_unicast_t *mu);

ogs_pfcp_urr_t *ogs_pfcp_urr_add(ogs_pfcp_sess_t *sess);
ogs_pfcp_srr_t *ogs_pfcp_srr_find(ogs_pfcp_sess_t *sess, uint8_t id);
ogs_pfcp_srr_t *ogs_pfcp_srr_find_or_add(ogs_pfcp_sess_t *sess, uint8_t id);
void ogs_pfcp_srr_remove(ogs_pfcp_srr_t *srr);
void ogs_pfcp_srr_remove_all(ogs_pfcp_sess_t *sess);

ogs_pfcp_urr_t *ogs_pfcp_urr_find(
        ogs_pfcp_sess_t *sess, ogs_pfcp_urr_id_t id);
ogs_pfcp_urr_t *ogs_pfcp_urr_find_or_add(
        ogs_pfcp_sess_t *sess, ogs_pfcp_urr_id_t id);
void ogs_pfcp_urr_remove(ogs_pfcp_urr_t *urr);
void ogs_pfcp_urr_remove_all(ogs_pfcp_sess_t *sess);

ogs_pfcp_qer_t *ogs_pfcp_qer_add(ogs_pfcp_sess_t *sess);

/*
 * Enforcement of the maximum bit rate of a QER (TS 29.244 V19.6.0 clause 7.5.2.5, Create QER, Maximum Bitrate: "When present, this IE
 * shall indicate the uplink and/or downlink maximum bit rate to be enforced for packets matching the PDR."). The bytes that the QER may
 * send in the direction accumulate at the maximum bit rate up to what its averaging window allows (the Averaging Window of the QER, else
 * default_window_ms); a packet that finds fewer bytes than its length is not allowed. Returns true when the packet may be forwarded.
 */
bool ogs_pfcp_qer_rate_allow(ogs_pfcp_qer_t *qer, bool downlink, uint32_t octets, ogs_time_t now, uint32_t default_window_ms);
ogs_pfcp_qer_t *ogs_pfcp_qer_find(
        ogs_pfcp_sess_t *sess, ogs_pfcp_qer_id_t id);
ogs_pfcp_qer_t *ogs_pfcp_qer_find_or_add(
        ogs_pfcp_sess_t *sess, ogs_pfcp_qer_id_t id);
void ogs_pfcp_qer_remove(ogs_pfcp_qer_t *qer);
void ogs_pfcp_qer_remove_all(ogs_pfcp_sess_t *sess);

ogs_pfcp_bar_t *ogs_pfcp_bar_new(ogs_pfcp_sess_t *sess);
void ogs_pfcp_bar_delete(ogs_pfcp_bar_t *bar);

/* The pre-defined PDRs of the UP function (the CP function has none): add, find by name, remove all */
ogs_pfcp_predefined_pdr_t *ogs_pfcp_predefined_pdr_add(
        const char *name, uint8_t ip_protocol, const uint8_t *icmp_type, int num_of_icmp_type);
ogs_pfcp_predefined_pdr_t *ogs_pfcp_predefined_pdr_find(const char *name);
void ogs_pfcp_predefined_pdr_remove_all(void);

/* The name of a pre-defined PDR that the PDR activates: false when the name is already there or the PDR has no room for another */
bool ogs_pfcp_pdr_activate_predefined_rules(ogs_pfcp_pdr_t *pdr, const char *name);
void ogs_pfcp_pdr_deactivate_predefined_rules(ogs_pfcp_pdr_t *pdr, const char *name);

/*
 * Whether the packet is one the PDR identifies by its filters: the SDF filters of the PDI (the rule list) and, when the PDR activates
 * pre-defined PDRs, one of those. A PDR with neither identifies every packet that its traffic endpoint and QFI matched.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 5.19.
 */
bool ogs_pfcp_pdr_packet_matches(ogs_pfcp_pdr_t *pdr, ogs_pkbuf_t *pkbuf);

ogs_pfcp_rule_t *ogs_pfcp_rule_add(ogs_pfcp_pdr_t *pdr);
ogs_pfcp_rule_t *ogs_pfcp_rule_find_by_sdf_filter_id(
        ogs_pfcp_sess_t *sess, uint32_t sdf_filter_id);
void ogs_pfcp_rule_remove(ogs_pfcp_rule_t *rule);
void ogs_pfcp_rule_remove_all(ogs_pfcp_pdr_t *pdr);

int ogs_pfcp_ue_pool_generate(void);
ogs_pfcp_ue_ip_t *ogs_pfcp_ue_ip_alloc(
        uint8_t *cause_value, int family, const char *dnn, uint8_t *addr);
void ogs_pfcp_ue_ip_free(ogs_pfcp_ue_ip_t *ip);

ogs_pfcp_dev_t *ogs_pfcp_dev_add(const char *ifname);
void ogs_pfcp_dev_remove(ogs_pfcp_dev_t *dev);
void ogs_pfcp_dev_remove_all(void);
ogs_pfcp_dev_t *ogs_pfcp_dev_find_by_ifname(const char *ifname);

ogs_pfcp_subnet_t *ogs_pfcp_subnet_add(
        const char *ipstr, const char *mask_or_numbits,
        const char *gateway, const char *dnn, const char *ifname);
ogs_pfcp_subnet_t *ogs_pfcp_subnet_next(ogs_pfcp_subnet_t *subnet);
void ogs_pfcp_subnet_remove(ogs_pfcp_subnet_t *subnet);
void ogs_pfcp_subnet_remove_all(void);
ogs_pfcp_subnet_t *ogs_pfcp_find_subnet(int family);
ogs_pfcp_subnet_t *ogs_pfcp_find_subnet_by_dnn(int family, const char *dnn);

void ogs_pfcp_pool_init(ogs_pfcp_sess_t *sess);
void ogs_pfcp_pool_final(ogs_pfcp_sess_t *sess);

ogs_ssm_t *ogs_pfcp_llssm_add(void);
/* The low layer SSM the CP function asked for (MBS restoration): NULL if the pool is exhausted or the destination is
 * in use by another low layer SSM. */
ogs_ssm_t *ogs_pfcp_llssm_add_requested(const ogs_ip_t *dest_ip_addr, const ogs_ip_t *src_ip_addr);
bool ogs_pfcp_llssm_dest_in_use(const ogs_ip_t *dest_ip_addr);
void ogs_pfcp_llssm_remove(ogs_ssm_t *ll_ssm);
void ogs_pfcp_llssm_remove_all(void);

#ifdef __cplusplus
}
#endif

#endif /* OGS_PFCP_CONTEXT_H */
