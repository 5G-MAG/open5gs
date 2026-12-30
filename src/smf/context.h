/*
 * Copyright (C) 2019-2025 by Sukchan Lee <acetcom@gmail.com>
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

#ifndef SMF_CONTEXT_H
#define SMF_CONTEXT_H

#include "smf-config.h"

#include "ogs-gtp.h"
#include "ogs-diameter-gx.h"
#include "ogs-diameter-gy.h"
#include "ogs-diameter-rx.h"
#include "ogs-diameter-s6b.h"
#include "ogs-pfcp.h"
#include "ogs-sbi.h"
#include "ogs-app.h"
#include "ogs-ngap.h"
#include "ogs-nas-5gs.h"
#include "ipfw/ogs-ipfw.h"

#include "timer.h"
#include "smf-sm.h"
#include "metrics.h"

#if HAVE_NET_IF_H
#include <net/if.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

extern int __smf_log_domain;
extern int __gsm_log_domain;

#undef OGS_LOG_DOMAIN
#define OGS_LOG_DOMAIN __smf_log_domain

extern const char smf_mbs_sess_multicast_state_configured[];
extern const char smf_mbs_sess_multicast_state_active[];
extern const char smf_mbs_sess_multicast_state_inactive[];

typedef enum {
    SMF_CTF_ENABLED_AUTO = 0,
    SMF_CTF_ENABLED_YES,
    SMF_CTF_ENABLED_NO,
} smf_ctf_enabled_mode_e;

typedef struct smf_ctf_config_s {
    smf_ctf_enabled_mode_e enabled;
} smf_ctf_config_t;

int smf_ctf_config_init(smf_ctf_config_t *ctf_config);

typedef struct smf_nsmf_pdusession_param_s {
    OpenAPI_request_indication_e request_indication;

    OpenAPI_cause_e cause;

    struct {
        int group;
        int value;
    } ngap_cause;

    int gmm_cause;
    int gsm_cause;

    struct {
    ED4(uint8_t serving_network:1;,
        uint8_t ue_location:1;,
        uint8_t ue_timezone:1;,
        uint8_t spare:4;)
    };

    uint32_t dl_teid;
    ogs_ip_t dl_ip;

    OpenAPI_access_type_e an_type;
    OpenAPI_rat_type_e rat_type;

    OpenAPI_up_cnx_state_e up_cnx_state;

#define QOS_RULE_CODE_FROM_PFCP_FLAGS(pfcp_flags) \
        (pfcp_flags & OGS_PFCP_MODIFY_CREATE) ? \
            OGS_NAS_QOS_CODE_CREATE_NEW_QOS_RULE : \
        (pfcp_flags & OGS_PFCP_MODIFY_REMOVE) ? \
            OGS_NAS_QOS_CODE_DELETE_EXISTING_QOS_RULE : \
        (pfcp_flags & OGS_PFCP_MODIFY_TFT_NEW) ? \
            OGS_NAS_QOS_CODE_CREATE_NEW_QOS_RULE : \
        (pfcp_flags & OGS_PFCP_MODIFY_TFT_ADD) ? \
            OGS_NAS_QOS_CODE_MODIFY_EXISTING_QOS_RULE_AND_ADD_PACKET_FILTERS : \
        (pfcp_flags & OGS_PFCP_MODIFY_TFT_REPLACE) ? \
            OGS_NAS_QOS_CODE_MODIFY_EXISTING_QOS_RULE_AND_REPLACE_ALL_PACKET_FILTERS : \
        (pfcp_flags & OGS_PFCP_MODIFY_TFT_DELETE) ? \
            OGS_NAS_QOS_CODE_MODIFY_EXISTING_QOS_RULE_AND_DELETE_PACKET_FILTERS : 0
    uint8_t qos_rule_code;
#define QOS_RULE_FLOW_DESCRIPTION_CODE_FROM_PFCP_FLAGS(pfcp_flags) \
        (pfcp_flags & OGS_PFCP_MODIFY_CREATE) ? \
            OGS_NAS_CREATE_NEW_QOS_FLOW_DESCRIPTION : \
        (pfcp_flags & OGS_PFCP_MODIFY_REMOVE) ? \
            OGS_NAS_DELETE_NEW_QOS_FLOW_DESCRIPTION : \
        (pfcp_flags & OGS_PFCP_MODIFY_QOS_MODIFY) ? \
            OGS_NAS_MODIFY_NEW_QOS_FLOW_DESCRIPTION : 0
    uint8_t qos_flow_description_code;

    uint64_t pfcp_flags;

} smf_nsmf_pdusession_param_t;
typedef struct smf_mbs_sess_s smf_mbs_sess_t;

typedef struct smf_mbs_sess_lnode_s {
    ogs_lnode_t     node;
    smf_mbs_sess_t *mbs_session; // weak link, not freed with node
} smf_mbs_sess_lnode_t;

/* What the MB-SMF does with an MBS session for which the PCF answered MBS_POLICY_CONTEXT_DENIED */
typedef enum smf_mbs_pcf_failure_action_e {
    SMF_MBS_PCF_FAILURE_ACTION_NONE = 0,   /* not configured */
    SMF_MBS_PCF_FAILURE_ACTION_REJECT,
    SMF_MBS_PCF_FAILURE_ACTION_ALLOW,
} smf_mbs_pcf_failure_action_e;

typedef struct smf_context_s {
    /*
     * The features of Npcf_SMPolicyControl that the SMF offers beyond the ones it acts on (policy_features of the configuration; the
     * numbers of TS 29.512 table 5.8-1, the second word for the ones above 64). For tests and interoperability only: the user plane
     * does not act on them.
     */
    uint64_t            extra_policy_features;
    uint64_t            extra_policy_features_hi;

    /* IP multicast over the PDU sessions (smf.iptv) */
    struct {
        bool enabled;
        char mld_rule[OGS_MAX_DNN_LEN+1];   /* the predefined rule of the UPF that matches MLD */
    } iptv;

    smf_ctf_config_t    ctf_config;
    const char*         diam_conf_path;   /* SMF Diameter conf path */
    ogs_diam_config_t   *diam_config;     /* SMF Diameter config */

#define MAX_NUM_OF_DNS              2
    const char      *dns[MAX_NUM_OF_DNS];
    const char      *dns6[MAX_NUM_OF_DNS];

#define MAX_NUM_OF_P_CSCF           16
    char            *p_cscf[MAX_NUM_OF_P_CSCF];
    int             num_of_p_cscf;
    int             p_cscf_index;
    char            *p_cscf6[MAX_NUM_OF_P_CSCF];
    int             num_of_p_cscf6;
    int             p_cscf6_index;

    ogs_list_t      sgw_s5c_list;   /* SGW GTPC Node List */
    ogs_list_t      ip_pool_list;

    ogs_hash_t      *supi_hash;     /* hash table (SUPI) */
    ogs_hash_t      *imsi_hash;     /* hash table (IMSI) */
    ogs_hash_t      *ipv4_hash;     /* hash table (IPv4 Address) */
    ogs_hash_t      *ipv6_hash;     /* hash table (IPv6 Address) */
    ogs_hash_t      *smf_n4_seid_hash; /* hash table (SMF-N4-SEID) */
    ogs_hash_t      *smf_n4mb_seid_hash; /* hash table (SMF-N4mb-SEID): smf_mbs_upf_t */
    ogs_hash_t      *n1n2message_hash; /* hash table (N1N2Message Location) */
    ogs_hash_t	    *smf_mbs_sessions_by_ssm; /* hash table of SSM => ogs_list_t of smf_mbs_sess_lnode_t items */
    ogs_hash_t      *smf_mbs_sessions_by_tmgi; /* hash table of TMGI => ogs_list_t of smf_mbs_sess_lnode_t items */

    uint16_t        mtu;            /* MTU to advertise in PCO */

    struct  {
        const char *integrity_protection_indication;
        const char *confidentiality_protection_indication;
        const char *maximum_integrity_protected_data_rate_uplink;
        const char *maximum_integrity_protected_data_rate_downlink;
    } security_indication;

#define SMF_UE_IS_LAST_SESSION(__sMF) \
     ((__sMF) && (ogs_list_count(&(__sMF)->sess_list)) == 1)
    ogs_list_t      smf_ue_list;

    ogs_list_t      tmgi_list;         /* list of ogs_tmgi_t */
    ogs_list_t      smf_mbs_sess_list; /* list of smf_mbs_sess_t */
    ogs_list_t      smf_mbs_subsc_list; /* list of smf_mbs_subsc_t, the status subscriptions of MBS sessions */
    uint32_t        next_mbs_subsc_id;

    /* The service area of this MB-SMF (smf.mbsServiceArea.taiList), a list of TAIs. NULL when it is not configured: no
     * clause gives a default, and nothing is restricted (smf_mbs_service_area_reduce()). */
    ogs_mbs_service_area_t *mbs_service_area;

    /* NID of the SNPN this MB-SMF belongs to (smf.yaml `nid`, 11 hexadecimal digits); NULL for a PLMN,
     * which has none. TS 23.003 V18.8.0 cl. 30.2: "In a SNPN (Stand-alone Non-Public Network), TMGI is
     * used together with NID (Network Identifier) to identify an MBS Session." */
    char *nid;

    /* Maximum response time the MB-SMF asks the AMF to apply to a Namf_MBSBroadcast ContextCreate (smf.yaml
     * `maxResponseTime`, seconds); unset when not configured, and then not sent. */
    bool has_mbs_max_response_time;
    int mbs_max_response_time;

    /* Time, in seconds, after which the MB-SMF restores a broadcast MBS session in an NG-RAN that required its
     * release (smf.yaml `ngranRestoreDelay`); unset when not configured, and then the MB-SMF does not. */
    bool has_mbs_ngran_restore_delay;
    int mbs_ngran_restore_delay;
    /* The time the MB-SMF waits before it asks an AMF again for the broadcast context of a session whose Create failed
     * (smf.yaml `mbsContextRetryDelay`); unset when not configured, and then the MB-SMF asks again only when an AMF
     * registers or the previous Create timed out. */
    bool has_mbs_context_retry_delay;
    int mbs_context_retry_delay;

    /* Seconds for another AMF of the set to take over the broadcast contexts of an AMF that failed, before the MB-SMF gives them
     * to one (smf.yaml `mbsAmfChangeWait`), 0 for none */
    int mbs_amf_change_wait;

    /* The MBS FSA IDs the MB-SMF selects for a broadcast MBS session whose Create request has none (smf.yaml
     * `mbsFsaIds`, smf_mbs_fsa_id_t entries); empty when not configured, and then it selects none. */
    ogs_list_t mbs_fsa_id_list;

    /* Operator policy (smf.yaml `mbsAcceptForeignTmgi`): the MB-SMF accepts, for a location dependent broadcast MBS
     * session, a TMGI that another MB-SMF allocated. On unless configured. */
    bool mbs_accept_foreign_tmgi;

    /* The Area Session IDs that the MB-SMF allocates (smf.yaml `mbsAreaSessionIdRange`) */
    uint16_t mbs_area_session_id_first;
    uint16_t mbs_area_session_id_last;

    /* The release of an active multicast MBS session deactivates it in the NG-RAN first (smf.yaml `mbsDeactivateOnRelease`).
     * Off unless configured. */
    bool mbs_deactivate_on_release;

    /* Seconds a TMGI stays allocated from its allocation or refresh (smf.yaml `mbsTmgiValidity`) */
    int mbs_tmgi_validity;

    /* smf.mbsInactivityTime: seconds without MBS data after which a multicast MBS session is deactivated, 0 when it is not
     * (mbs-activity.h) */
    uint32_t mbs_inactivity_time;

    /* smf.mbsDeleteInactiveTunnels: an MB-UPF does not keep the DL tunnels of an inactive multicast MBS session */
    bool mbs_delete_inactive_tunnels;

    /* Whether the MB-SMF requests MBS policies of a PCF (smf.yaml `mbsPolicyControl`), and what it does with an
     * MBS session the PCF denies (`failureAction`). Off unless configured. */
    bool mbs_pcf_enabled;
    smf_mbs_pcf_failure_action_e mbs_pcf_failure_action;
    /* Whether the SMF prepares 5GC Individual MBS traffic delivery for the UEs that join a multicast MBS session, and by which
     * transport the UPF gets the data over N19mb (smf.yaml `mbsIndividualDelivery`). Off unless configured. */
    bool mbs_individual_delivery;
    bool mbs_n19mb_multicast;
    /* the UPF goes on receiving an MBS session over N19mb while it is inactive, and discards it (`keepN19mbWhenInactive`) */
    bool mbs_keep_n19mb;
    /* How long a UE stays in a multicast MBS session whose MBS service area it is out of (smf.yaml `mbsOutOfAreaGracePeriod`);
     * 0, when it is not configured: without limit */
    ogs_time_t mbs_out_of_area_grace_period;
    /* How long before the start time of a multicast MBS session a UE can join it (smf.yaml `mbsJoinAhead`); without limit when it
     * is not configured */
    bool has_mbs_join_ahead;
    ogs_time_t mbs_join_ahead;
    /* TEST-ONLY, NON-STANDARD BRIDGE (smf.yaml test_only_mbs_join.tmgi). See
     * src/smf/test-only-mbs-join.h's own top-of-file comment for what this
     * is, why it exists, and why it MUST NOT be used outside
     * test/development. NULL (the default): unconfigured, behaviour
     * unchanged from before this option existed. Not freed in
     * smf_context_final() -- matching this same struct's own existing
     * mbs_service_area field just above, also parsed-once and never freed
     * there. */
    ogs_tmgi_t *test_only_mbs_join_tmgi;
} smf_context_t;

typedef struct smf_gtp_node_s {
    ogs_gtp_node_t *gnode;
    ogs_metrics_inst_t *metrics[_SMF_METR_GTP_NODE_MAX];
} smf_gtp_node_t;

typedef struct smf_ue_s {
    ogs_lnode_t lnode;
    ogs_pool_id_t id;

    /* SUPI */
    char *supi;

    /* GPSI */
    char *gpsi;

    /* IMSI */
    uint8_t imsi[OGS_MAX_IMSI_LEN];
    int imsi_len;
    char imsi_bcd[OGS_MAX_IMSI_BCD_LEN+1];

    /* MSISDN */
    uint8_t msisdn[OGS_MAX_MSISDN_LEN];
    int msisdn_len;
    char msisdn_bcd[OGS_MAX_MSISDN_BCD_LEN+1];

    /* IMEI */
    uint8_t imeisv[OGS_MAX_IMEISV_LEN];
    int imeisv_len;
    char  imeisv_bcd[OGS_MAX_IMEISV_BCD_LEN+1];

    ogs_list_t sess_list;

    /* TS 23.247 V18.8.0 cl.6.4.2, "MBS subscription data in UDM" -- fetched
     * once via Nudm_SDM_Get (proactively, at PDU Session Establishment time,
     * see gsm_handle_pdu_session_establishment_request(), src/smf/gsm-
     * handler.c) and cached here, keyed by SUPI only like the UDM's own
     * copy (no per-session sub-key). Consulted synchronously by a later
     * join request -- smf_ue_mbs_join_authorized(), src/smf/mbs-join.h.
     *
     * mbs_subscription_data_valid distinguishes "never fetched, or the
     * fetch failed" (false, mbs_subscription_data is NULL) from "fetched
     * and the UDM holds no MBS subscription at all for this SUPI" -- the
     * latter is not representable by this OpenAPI type on its own (an empty
     * body and a genuine "not allowed" response are not obviously
     * distinguishable from mbsAllowed=false alone), so any response that
     * parses, whatever its content, sets this true. See
     * smf_nudm_sdm_handle_mbs_data(), src/smf/nudm-handler.c. */
    OpenAPI_mbs_subscription_data_t *mbs_subscription_data;
    bool mbs_subscription_data_valid;

    /* TS 23.247 V18.8.0 clause 7.2.1.2 step 4: "subscribes to be notified when
     * this subscription data is modified using Nudm_SDM_Subscribe". The data
     * above is the UE's (keyed by SUPI, whatever the number of its PDU
     * sessions), so the subscription is the UE's too: one at a time, made
     * once the first fetch has answered (smf_nudm_sdm_handle_mbs_data(),
     * src/smf/nudm-handler.c) and removed when the last PDU session of the UE
     * goes (SMF_SESS_CLEAR below).
     *
     * pending: the request is out and not answered. resource_uri and id: the
     * Location of the subscription at the UDM and its subscription id.
     * client: the client of that Location, held until the UE is removed. */
    struct {
        bool pending;
        char *resource_uri;
        char *id;
        ogs_sbi_client_t *client;
    } mbs_data_subscription;
} smf_ue_t;

/* The Nudm_SDM_Unsubscribe of the subscription for a change of the MBS subscription data of \p smf_ue, if the UE holds one.
 * Returns true if the request was sent. */
bool smf_nudm_sdm_unsubscribe_mbs_data(smf_ue_t *smf_ue);
/* The Namf_EventExposure_Unsubscribe of the subscriptions of the PDU session \p sess (mbs-location.h) */
void smf_mbs_location_unsubscribe_all(smf_sess_t *sess);

#define SMF_SESS_CLEAR(__sESS) \
    do { \
        smf_ue_t *smf_ue = NULL; \
        ogs_assert(__sESS); \
        smf_ue = smf_ue_find_by_id((__sESS)->smf_ue_id); \
        ogs_assert(smf_ue); \
        smf_mbs_location_unsubscribe_all(__sESS); \
        smf_metrics_inst_by_slice_add(&(__sESS)->serving_plmn_id, \
                &(__sESS)->s_nssai, SMF_METR_GAUGE_SM_SESSIONNBR, -1); \
        if (SMF_UE_IS_LAST_SESSION(smf_ue)) { \
            smf_nudm_sdm_unsubscribe_mbs_data(smf_ue); \
            smf_ue_remove(smf_ue); \
        } else \
            smf_sess_remove(__sESS); \
    } while(0)

typedef struct smf_bearer_s smf_bearer_t;
typedef struct smf_sess_s smf_sess_t;
typedef struct smf_iptv_s smf_iptv_t;

typedef struct smf_pf_s {
    ogs_lnode_t     lnode;
    ogs_lnode_t     to_add_node;

    ogs_pool_id_t   id;

ED3(uint8_t spare:2;,
    uint8_t direction:2;,
    uint8_t identifier:4;)

    uint8_t precedence;             /* Only used in EPC */

    uint32_t sdf_filter_id;         /* SDF Filter ID */

    uint8_t *identifier_node;       /* Pool-Node for Identifier */
    uint8_t *precedence_node;       /* Pool-Node for Precedence */

    ogs_ipfw_rule_t ipfw_rule;
    char *flow_description;

    /* the (S)RTP multiplexed media identification information of the flow for the downlink and the uplink filter (TS 29.244 V19.6.0 clause 8.2.5) */
    uint8_t num_of_mpx_dl, num_of_mpx_ul;
    ogs_pfcp_mpx_t *mpx_dl, *mpx_ul;

    ogs_pool_id_t bearer_id;
} smf_pf_t;

typedef struct smf_bearer_s {
    ogs_lnode_t     lnode;          /**< A node of list_t */
    ogs_pool_id_t   id;

    ogs_lnode_t     to_modify_node;
    ogs_lnode_t     to_delete_node;

    ogs_pfcp_pdr_t  *dl_pdr;
    ogs_pfcp_pdr_t  *ul_pdr;
    ogs_pfcp_far_t  *dl_far;
    ogs_pfcp_far_t  *ul_far;
    ogs_pfcp_urr_t  *urr;
    ogs_pfcp_qer_t  *qer;

#define SMF_IS_QOF_FLOW(__bEARER) ((__bEARER)->qfi_node)
    uint8_t         *qfi_node;      /* Pool-Node for 5GC-QFI */
    uint8_t         qfi;            /* 5G Core QFI */
    uint8_t         ebi;            /* EPC EBI */

    uint32_t        pgw_s5u_teid;   /* PGW-S5U TEID */
    ogs_sockaddr_t  *pgw_s5u_addr;  /* PGW-S5U IPv4 */
    ogs_sockaddr_t  *pgw_s5u_addr6; /* PGW-S5U IPv6 */

    uint32_t        sgw_s5u_teid;   /* SGW-S5U TEID */
    ogs_ip_t        sgw_s5u_ip;     /* SGW-S5U IPv4/IPv6 */

    struct {
        char        *name;          /* EPC: PCC Rule Name */
        char        *id;            /* 5GC: PCC Rule Id */
        char        *um_id;         /* 5GC: the usage monitoring data of the rule */
        int         flow_status;    /* 5GC: the gate of the flows as the Flow-Status AVP (TS 29.214) */
    } pcc_rule;
    ogs_qos_t       qos;            /* QoS Information */

    /*
     * The Alternative QoS parameter sets and the PDU Set QoS parameters of the rule (TS 29.512 V19.7.0 clauses 4.2.6.2.1 and 4.2.6.6.2) that the
     * NG-RAN is told with the QoS profile; the position in the list of the sets is the index that the NG-RAN answers with.
     */
    ogs_alt_qos_t   alt_qos;
    ogs_pdu_set_qos_t pdu_set_dl, pdu_set_ul;
    long            alt_current;    /* the alternative set that the NG-RAN fulfils at the setup or the modification (its index in the list), 0 for the QoS of the rule */

    /*
     * QoS monitoring of the packet delay of the flow (TS 29.512 V19.7.0 clause 4.2.3.25; TS 29.244 V19.6.0 clause 5.39.2): what the
     * rule asks for, whether the UPF has it as a Session Reporting Rule (the SRR ID is the QFI), and what is still to be told.
     */
    struct {
        bool                presence;
        ogs_pfcp_qos_monitoring_control_t control;
        bool                created;
        bool                to_send;
    } qos_mon;

    /*
     * ECN marking for L4S at the UPF (TS 29.512 V19.7.0 clause 4.2.6.2.21): what the rule indicates (OGS_PCC_RULE_L4S_*), what the
     * NG-RAN is asked for with ECN Marking at UPF Request (TS 38.413 V19.1.0 clause 9.3.1.266), the activation status it answered
     * with, and whether the PCF was told that the marking is not available.
     */
    struct {
        int                 ind;
        bool                stop;       /* the rule no longer indicates it: the NG-RAN is told to stop */
        int                 ran_status;
        bool                reported_unavailable;
    } l4s;

    OGS_POOL(pf_identifier_pool, uint8_t);

    /* Packet Filter List */
    ogs_list_t      pf_list;
    ogs_list_t      pf_to_add_list;

    uint8_t num_of_pf_to_delete;
    uint8_t pf_to_delete[OGS_MAX_NUM_OF_FLOW_IN_NAS];

    ogs_pool_id_t   sess_id;
} smf_bearer_t;

#define SMF_SESS(pfcp_sess) ogs_container_of(pfcp_sess, smf_sess_t, pfcp)
/* What the NG-RAN node that serves a PDU session said of MBS (MBS Support Indicator, TS 38.413 V19.4.0 clause 9.3.1.210) */
typedef enum smf_ran_mbs_support_e {
    SMF_RAN_MBS_UNKNOWN = 0,
    SMF_RAN_MBS_NOT_SUPPORTED,
    SMF_RAN_MBS_SUPPORTED,
    SMF_RAN_MBS_SUPPORTED_IN_RRC_INACTIVE,
} smf_ran_mbs_support_e;

typedef struct smf_sess_s {
    ogs_sbi_object_t sbi;
    ogs_pool_id_t id;

    uint32_t        index;              /* An index of this node */
    ogs_pool_id_t   *smf_n4_seid_node;  /* A node of SMF-N4-SEID */

    ogs_fsm_t       sm;             /* A state machine */
    struct {
        bool gx_ccr_init_in_flight; /* Waiting for Gx CCA */
        uint32_t gx_cca_init_err; /* Gx CCA RXed error code */
        bool gy_ccr_init_in_flight; /* Waiting for Gy CCA */
        uint32_t gy_cca_init_err; /* Gy CCA RXed error code */
        bool s6b_aar_in_flight; /* Waiting for S6B AAR */
        uint32_t s6b_aaa_err; /* S6B AAA RXed error code */
        bool gx_ccr_term_in_flight; /* Waiting for Gx CCA */
        uint32_t gx_cca_term_err; /* Gx CCA RXed error code */
        bool gy_ccr_term_in_flight; /* Waiting for Gy CCA */
        uint32_t gy_cca_term_err; /* Gy CCA RXed error code */
        bool s6b_str_in_flight; /* Waiting for S6B CCA */
        uint32_t s6b_sta_err; /* S6B CCA RXed error code */
    } sm_data;

    bool            epc;            /**< EPC or 5GC */

    ogs_pfcp_sess_t pfcp;           /* PFCP session context */

    bool            pdu_set_ran_supported; /* the NG-RAN gave the PDU Set based Handling Indicator (TS 38.413 V19.1.0 clause 9.3.1.268) */
    uint64_t        smpolicycontrol_features; /* SBI features */
    uint64_t        smpolicycontrol_features_hi; /* the features above number 64 (OGS_SBI_FEATURES_HI_SET) */

    uint32_t        smf_n4_teid;    /* SMF-N4-TEID is derived from NODE */

    uint32_t        sgw_s5c_teid;   /* SGW-S5C-TEID is received from SGW */
    ogs_ip_t        sgw_s5c_ip;     /* SGW-S5C IPv4/IPv6 */

    uint64_t        smf_n4_seid;    /* SMF SEID is derived from NODE */
    uint64_t        upf_n4_seid;    /* UPF SEID is received from Peer */

    uint32_t        local_dl_teid;      /* Local Downlink TEID */
    ogs_sockaddr_t  *local_dl_addr;     /* Local Downlink IPv4 */
    ogs_sockaddr_t  *local_dl_addr6;    /* Local Downlink IPv6 */
    uint32_t        remote_dl_teid;     /* Remote Downlink TEID */
    ogs_ip_t        remote_dl_ip;       /* Remote Downlink IPv4/IPv6 */
    uint32_t        local_ul_teid;      /* Local Uplink TEID */
    ogs_sockaddr_t  *local_ul_addr;     /* Local Uplink IPv4 */
    ogs_sockaddr_t  *local_ul_addr6;    /* Local Uplink IPv6 */
    uint32_t        remote_ul_teid;     /* Remote Uplink TEID */
    ogs_ip_t        remote_ul_ip;       /* Remote Uplink IPv4/IPv6 */

    char            *gx_sid;        /* Gx Session ID */
    char            *gy_sid;        /* Gx Session ID */
    char            *s6b_sid;       /* S6b Session ID */

    OGS_POOL(pf_precedence_pool, uint8_t);

#define CLEAR_QOS_FLOW_ID(__sESS) \
    do { \
        ogs_assert((__sESS)); \
        smf_qfi_pool_final(__sESS); \
        smf_qfi_pool_init(__sESS); \
    } while(0)
    OGS_POOL(qfi_pool, uint8_t);

    uint8_t         psi; /* PDU session identity */
    uint8_t         pti; /* 5GS-NAS : Procedure transaction identity */
    /* That of the UE-requested modification whose N2 SM information the NG-RAN has not answered, 0 without one */
    uint8_t         pti_awaiting_ran;
    uint8_t         request_type;   /* Request type */

    char            *sm_context_ref; /* smContextRef */
    char            *sm_context_status_uri; /* SmContextStatusNotification */
    struct {
        ogs_sbi_client_t *client;
    } namf;

#define PDU_SESSION_IN_VSMF(__sESS)  \
    ((__sESS) && (__sESS)->pdu_session_ref)
#define STORE_PDU_SESSION(__sESS, __rESOURCE_URI, __rEF) \
    do { \
        ogs_assert(__sESS); \
        ogs_assert(__rESOURCE_URI); \
        ogs_assert(__rEF); \
        CLEAR_PDU_SESSION(__sESS); \
        (__sESS)->pdu_session_resource_uri = ogs_strdup(__rESOURCE_URI); \
        ogs_assert((__sESS)->pdu_session_resource_uri); \
        (__sESS)->pdu_session_ref = ogs_strdup(__rEF); \
        ogs_assert((__sESS)->pdu_session_ref); \
    } while(0);
#define CLEAR_PDU_SESSION(__sESS) \
    do { \
        ogs_assert(__sESS); \
        if ((__sESS)->pdu_session_ref) \
            ogs_free((__sESS)->pdu_session_ref); \
        (__sESS)->pdu_session_ref = NULL; \
        if ((__sESS)->pdu_session_resource_uri) \
            ogs_free((__sESS)->pdu_session_resource_uri); \
        (__sESS)->pdu_session_resource_uri = NULL; \
    } while(0);
    char *pdu_session_ref;
    char *pdu_session_resource_uri;

    /* SMF sends the RESPONSE
     * of [POST] /nsmf-pdusession/v1/pdu-sessions */
    struct {
        ogs_sbi_client_t *client;
    } pdu_session;

    /* PCF sends the RESPONSE
     * of [POST] /npcf-smpolocycontrol/v1/policies */
#define PCF_SM_POLICY_ASSOCIATED(__sESS) \
    ((__sESS) && ((__sESS)->policy_association.id))
#define PCF_SM_POLICY_CLEAR(__sESS) \
    do { \
        ogs_assert((__sESS)); \
        if ((__sESS)->policy_association.resource_uri) \
            ogs_free((__sESS)->policy_association.resource_uri); \
        (__sESS)->policy_association.resource_uri = NULL; \
        if ((__sESS)->policy_association.id) \
            ogs_free((__sESS)->policy_association.id); \
        (__sESS)->policy_association.id = NULL; \
    } while(0)
#define PCF_SM_POLICY_STORE(__sESS, __rESOURCE_URI, __iD) \
    do { \
        ogs_assert((__sESS)); \
        ogs_assert((__rESOURCE_URI)); \
        ogs_assert((__iD)); \
        PCF_SM_POLICY_CLEAR(__sESS); \
        (__sESS)->policy_association.resource_uri = ogs_strdup(__rESOURCE_URI); \
        ogs_assert((__sESS)->policy_association.resource_uri); \
        (__sESS)->policy_association.id = ogs_strdup(__iD); \
        ogs_assert((__sESS)->policy_association.id); \
    } while(0)
    struct {
        char *resource_uri;
        char *id;
        ogs_sbi_client_t *client;
    } policy_association;

    /* SubscriptionId of Subscription to Data Change Notification to UDM */
#define UDM_SDM_SUBSCRIBED(__sESS) \
    ((__sESS) && ((__sESS)->data_change_subscription.id))
#define UDM_SDM_CLEAR(__sESS) \
    do { \
        ogs_assert((__sESS)); \
        if ((__sESS)->data_change_subscription.resource_uri) \
            ogs_free((__sESS)->data_change_subscription.resource_uri); \
        (__sESS)->data_change_subscription.resource_uri = NULL; \
        if ((__sESS)->data_change_subscription.id) \
            ogs_free((__sESS)->data_change_subscription.id); \
        (__sESS)->data_change_subscription.id = NULL; \
    } while(0)
#define UDM_SDM_STORE(__sESS, __rESOURCE_URI, __iD) \
    do { \
        ogs_assert((__sESS)); \
        ogs_assert((__rESOURCE_URI)); \
        ogs_assert((__iD)); \
        UDM_SDM_CLEAR(__sESS); \
        (__sESS)->data_change_subscription.resource_uri = \
            ogs_strdup(__rESOURCE_URI); \
        ogs_assert((__sESS)->data_change_subscription.resource_uri); \
        (__sESS)->data_change_subscription.id = ogs_strdup(__iD); \
        ogs_assert((__sESS)->data_change_subscription.id); \
    } while(0)
    struct {
        char *resource_uri;
        char *id;
        ogs_sbi_client_t *client;
    } data_change_subscription;

    OpenAPI_up_cnx_state_e up_cnx_state;

    /* Serving PLMN ID & Home PLMN ID */
    ogs_plmn_id_t serving_plmn_id;
    ogs_plmn_id_t home_plmn_id;

    /* LTE Location */
    ogs_eps_tai_t   e_tai;
    ogs_e_cgi_t     e_cgi;

    /* NR Location */
    ogs_5gs_tai_t   nr_tai;
    ogs_nr_cgi_t    nr_cgi;
    ogs_time_t      ue_location_timestamp;

#define HOME_ROUTED_ROAMING_IN_VSMF(__sESS) \
    ((__sESS) && (__sESS)->h_smf_uri)
    char            *h_smf_uri;
    struct {
        ogs_sbi_client_t *client;
    } h_smf;

    char            *h_smf_id;

    /* Saved from H-SMF */
    ogs_nas_extended_protocol_configuration_options_t
        h_smf_extended_protocol_configuration_options;
    ogs_nas_5gsm_cause_t h_smf_gsm_cause;

    /* Saved from H-SMF */
#define CLEAR_QOS_FLOWS_SETUP_LIST(__lIST) \
    do { \
        OpenAPI_lnode_t *node = NULL; \
        OpenAPI_list_for_each((__lIST), node) { \
            OpenAPI_qos_flow_setup_item_t *qosFlowSetupItem = node->data; \
            if (qosFlowSetupItem) \
                OpenAPI_qos_flow_setup_item_free(qosFlowSetupItem); \
        } \
        OpenAPI_list_free((__lIST)); \
        (__lIST) = NULL; \
    } while(0)
    OpenAPI_list_t *h_smf_qos_flows_setup_list;
#define CLEAR_QOS_FLOWS_ADD_MOD_REQUEST_LIST(__lIST) \
    do { \
        OpenAPI_lnode_t *node = NULL; \
        OpenAPI_list_for_each((__lIST), node) { \
            OpenAPI_qos_flow_add_modify_request_item_t \
                *qosFlowAddModifyRequestItem = node->data; \
            if (qosFlowAddModifyRequestItem) \
                OpenAPI_qos_flow_add_modify_request_item_free( \
                        qosFlowAddModifyRequestItem); \
        } \
        OpenAPI_list_free((__lIST)); \
        (__lIST) = NULL; \
    } while(0)
    OpenAPI_list_t *h_smf_qos_flows_add_mod_request_list;
#define CLEAR_QOS_FLOWS_REL_REQUEST_LIST(__lIST) \
    do { \
        OpenAPI_lnode_t *node = NULL; \
        OpenAPI_list_for_each((__lIST), node) { \
            OpenAPI_qos_flow_release_request_item_t \
                *qosFlowReleaseRequestItem = node->data; \
            if (qosFlowReleaseRequestItem) \
                OpenAPI_qos_flow_release_request_item_free( \
                        qosFlowReleaseRequestItem); \
        } \
        OpenAPI_list_free((__lIST)); \
        (__lIST) = NULL; \
    } while(0)
    OpenAPI_list_t *h_smf_qos_flows_rel_request_list;

#define HOME_ROUTED_ROAMING_IN_HSMF(__sESS) \
    ((__sESS) && (__sESS)->vsmf_pdu_session_uri)
    char            *vsmf_pdu_session_uri;
    struct {
        ogs_sbi_client_t *client;
    } v_smf;

    /*
     * Keeps the n1SmMsg Content (n1smbuf) in the context of the V-SMF
     * for use when creating the n1SmBufFromUe to send to the H-SMF.
     */
    ogs_pkbuf_t     *n1SmBufFromUe;

    /* PCF ID */
    char            *pcf_id;

    /* Serving NF (AMF) Id */
    char            *amf_nf_id;

    /* Guami */
    ogs_guami_t     guami;

    /* Integrity protection maximum data rate */
    struct {
        OpenAPI_max_integrity_protected_data_rate_e mbr_dl;
        OpenAPI_max_integrity_protected_data_rate_e mbr_ul;
    } integrity_protection;

    /* S_NSSAI */
    ogs_s_nssai_t s_nssai;
    ogs_s_nssai_t mapped_hplmn;
    bool mapped_hplmn_presence;

    /* PDN Configuration */
    ogs_session_t session;
    /* The Internal Group IDs of the subscription, for the PCF; NULL if none */
    OpenAPI_list_t *internal_group_ids;
    uint8_t ue_session_type;
    uint8_t ue_ssc_mode;

    /* PDN Address Allocation (PAA) */
    ogs_paa_t paa;

    /* DNN */
    char *full_dnn;

    ogs_pfcp_ue_ip_t *ipv4;
    ogs_pfcp_ue_ip_t *ipv6;

    /* AN Type */
    OpenAPI_access_type_e an_type;

    /* RAT Type */
    uint8_t gtp_rat_type;
    OpenAPI_rat_type_e sbi_rat_type;

    struct {
        uint8_t version; /* GTPC version */
        ogs_tlv_octet_t ue_pco;
        ogs_tlv_octet_t ue_apco;
        ogs_tlv_octet_t ue_epco;
        ogs_tlv_octet_t user_location_information;
        ogs_tlv_octet_t ue_timezone;
        ogs_tlv_octet_t charging_characteristics;
        bool create_session_response_apn_ambr;
        bool create_session_response_bearer_qos;
        uint8_t selection_mode; /* OGS_GTP{1,2}_SELECTION_MODE_*, same in GTPv1C and 2C. */
        struct {
            uint8_t nsapi;
            ogs_gtp1_common_flags_t common_flags;
            ogs_tlv_octet_t qos; /* Encoded GTPv1C "QoS Profile" IE */
            ogs_gtp1_qos_profile_decoded_t qos_pdec;
            bool peer_supports_apn_ambr;
        } v1;  /* GTPv1C specific fields */
    } gtp; /* Saved from S5-C/Gn */

    struct {
        uint64_t ul_octets;
        uint64_t dl_octets;
        ogs_time_t duration;
        uint32_t reporting_reason; /* OGS_DIAM_GY_REPORTING_REASON_* */
        /* Whether Gy Final-Unit-Indication was received.
         * Triggers session release upon Rx of next PFCP Report Req */
        bool final_unit;
        /* Snapshot of measurement when last report was sent: */
        struct {
            uint64_t ul_octets;
            uint64_t dl_octets;
            ogs_time_t duration;
        } last_report;
    } gy;

    struct {
        ogs_nas_extended_protocol_configuration_options_t ue_epco;
        ogs_nas_requested_mbs_container_t requested_mbs_container;
    } nas; /* Saved from NAS-5GS */

    struct {
        ogs_pcc_rule_t  pcc_rule[OGS_MAX_NUM_OF_PCC_RULE];
        int             num_of_pcc_rule;

        /* The PCC rules for which the PCF asked for the report SUCC_RES_ALLO (TS 29.512 V19.7.0 clause 4.2.4.14) */
        char            *succ_res_allo_rule_id[OGS_MAX_NUM_OF_PCC_RULE];
        int             num_of_succ_res_allo_rule;

        /* The usage monitoring control instances of the PCF (TS 29.512 V19.7.0 clause 4.2.4.10): one URR each */
#define SMF_MAX_NUM_OF_UM 8
        struct {
            char            *id;                /* umId */
            ogs_pfcp_urr_t  *urr;
            uint64_t        volume_threshold;
            uint64_t        volume_threshold_uplink;
            uint64_t        volume_threshold_downlink;
            uint32_t        time_threshold;
            bool            created;            /* the URR exists at the UPF */
            bool            armed;              /* the thresholds are given to the UPF */
            bool            update_pending;     /* Update URR with the thresholds has to go */
            bool            query_pending;      /* the PCF asked for the usage (lastReqUsageData) */
            bool            query_inflight;     /* a Query URR was sent and its usage report is not in yet */
            bool            pdr_pending;        /* the PDRs of the rules have to be told the URR */
            uint64_t        used_total;         /* the usage reported by the UPF since the last report to the PCF */
            uint64_t        used_uplink;
            uint64_t        used_downlink;
            uint32_t        used_time;
        } um[SMF_MAX_NUM_OF_UM];
        int             num_of_um;
        bool            l4s_trigger;        /* L4S_SUPP armed by the PCF: the availability of ECN marking is reported to it (clause 4.2.6.2.21) */
        bool            qos_mon_trigger;    /* QOS_MONITORING armed by the PCF: the reports go to it (clause 4.2.4.24) */
    } policy; /* Saved from N7 or Gx */

    smf_iptv_t      *iptv;              /* IP multicast over the PDU session (iptv.c), NULL without rules for it */

    /* Paging */
    struct {
        char *n1n2message_location;
    } paging;

    /* State */
#define SMF_NGAP_STATE_NONE                                     0
#define SMF_NGAP_STATE_DELETE_TRIGGER_UE_REQUESTED              1
#define SMF_NGAP_STATE_DELETE_TRIGGER_PCF_INITIATED             2
#define SMF_NGAP_STATE_ERROR_INDICATION_RECEIVED_FROM_5G_AN     3
#define SMF_NGAP_STATE_DELETE_TRIGGER_SMF_INITIATED             4
    struct {
        int pdu_session_resource_release;
    } ngap_state;

    /* Handover */
    struct {
        bool prepared;
        /* what the target NG-RAN node said of PDU Set based Handling in the Handover Request Acknowledge: applied when the handover completes */
        bool pdu_set_known;
        bool pdu_set_ran_supported;
        /* and what it said of MBS */
        bool mbs_support_known;
        smf_ran_mbs_support_e ran_mbs_support;
        bool data_forwarding_not_possible;
        bool indirect_data_forwarding;

        /* NG-U UP Transport Information Saved Temporally */
        uint32_t gnb_n3_teid;
        ogs_ip_t gnb_n3_ip;

        /* Indirect DL Forwarding */
        uint32_t local_dl_teid;
        ogs_sockaddr_t *local_dl_addr;
        ogs_sockaddr_t *local_dl_addr6;
        uint32_t remote_dl_teid;
        ogs_ip_t remote_dl_ip;
    } handover;

    /* Charging */
    struct {
        uint32_t id;
        ogs_time_t start_time;
    } charging;
    struct smf_pdu_charging_s *pdu_charging;    /* at the CHF, of the multicast MBS sessions (pdu-charging.h) */

    /* AAA Node Identifier */
    struct {
        char *name;
        char *realm;
    } aaa_server_identifier;

    /* Data Forwarding between the CP and UP functions */
    ogs_pfcp_pdr_t  *cp2up_pdr;
    ogs_pfcp_pdr_t  *up2cp_pdr;
    ogs_pfcp_far_t  *cp2up_far;
    ogs_pfcp_far_t  *up2cp_far;

    ogs_list_t      bearer_list;

    ogs_list_t      pdr_to_modify_list;
    ogs_list_t      qos_flow_to_modify_list;
    /* the Requested MBS container (mbs-nas.h) of a request with QoS operations, until the UPF takes them */
    ogs_list_t      mbs_request_list;
    /* the released MBS sessions (mbs-nas.h) that the UE is still to be informed of */
    ogs_list_t      mbs_removal_list;
    /* the MBS sessions (mbs-nas.h) that the NG-RAN was told to remove the UE from, until it answers */
    ogs_list_t      mbs_removal_sent_list;
    /* the PDU SESSION MODIFICATION COMMANDs that the UE did not answer (gsm-command.h) */
    ogs_list_t      gsm_command_list;
    /* a joined MBS session is now the one of another Area Session ID, which the NG-RAN of the active user plane was not told */
    bool            mbs_area_session_changed;
    /* 5GC Individual MBS traffic delivery (mbs-individual.h): what the NG-RAN node that serves the PDU session said of MBS, the
     * associated QoS flows of the MBS sessions it joined (list of smf_mbs_assoc_t), and whether the UPF goes on until the NG-RAN
     * node answers the MBS sessions that it was sent */
    smf_ran_mbs_support_e ran_mbs_support;
    ogs_list_t      mbs_assoc_list;
    /* The location of the UE for the MBS sessions with an MBS service area (mbs-location.h) */
    ogs_list_t      mbs_location_list;
    bool            mbs_individual_until_ran_answers;
    /* the FAR that drops the data of the inactive MBS sessions that its UPF goes on receiving, 0 for none, and the request that
     * created it, while it is not answered */
    ogs_pfcp_far_id_t mbs_drop_far_id;
    uint32_t        mbs_drop_far_xid;
    bool            binding_waits_for_upf;  /* the PCC rules in policy are bound after its answer (binding.h) */

    ogs_gtp_node_t  *gnode;
    ogs_pfcp_node_t *pfcp_node;

    ogs_pool_id_t smf_ue_id;

    OpenAPI_resource_status_e resource_status;
    bool n1_released;
    bool n2_released;
/*
 * Section 4.3.3.3 'UE or network requested PDU Session Modification
 * (home-routed roaming)'
 * - Step 1a: Nsmf_PDUSession_UpdateSMContext Request (AMF -> V-SMF):
 * - Step 4a: Nsmf_PDUSession_UpdateSMContext Response (V-SMF -> AMF):
 */
    ogs_pool_id_t amf_to_vsmf_modify_stream_id;
/*
 * Section 4.3.3.3 'UE or network requested PDU Session Modification
 * (home-routed roaming)'
 * - Step 3:  Nsmf_PDUSession_UpdateSMContext Request (V-SMF -> H-SMF):
 * - Step 15: Nsmf_PDUSession_UpdateSMContext Response (V-SMF -> H-SMF):
 */
    ogs_pool_id_t vsmf_to_hsmf_modify_stream_id;
/*
 * Section 4.3.4.3 'UE or network requested PDU Session Release for
 * Home-routed Roaming'
 * - Step 1a: Nsmf_PDUSession_UpdateSMContext Request (AMF -> V-SMF):
 * - Step 5b: Nsmf_PDUSession_UpdateSMContext Response (V-SMF -> AMF):
 */
    ogs_pool_id_t amf_to_vsmf_release_stream_id;
/*
 * Section 4.3.4.3 'UE or network requested PDU Session Release for
 * Home-routed Roaming'
 * - Step 3a: Nsmf_PDUSession_UpdateSMContext Request (V-SMF -> H-SMF):
 * - Step 14: Nsmf_PDUSession_UpdateSMContext Response (V-SMF -> H-SMF):
 */
    ogs_pool_id_t vsmf_to_hsmf_release_stream_id;

    smf_nsmf_pdusession_param_t nsmf_param;

    bool establishment_accept_sent;
    /* The fetch of the MBS subscription data at the establishment is not answered, and the PDU SESSION ESTABLISHMENT ACCEPT waits
     * for it to answer the joins of the request */
    bool mbs_data_awaited;
    bool accept_waits_for_mbs_data;
    /* The NG-RAN has not answered the set up of the PDU session at its establishment */
    bool awaits_first_setup;
    ogs_sbi_xact_t *pending_modification_xact;


    /* TEST-ONLY, NON-STANDARD BRIDGE (src/smf/test-only-mbs-join.h). Set the
     * first time test_only_mbs_join_trigger() is considered for this PDU
     * session (smf_gsm_state_wait_pfcp_establishment(), src/smf/gsm-sm.c),
     * regardless of whether it actually fired -- guards against re-firing
     * on every later, unrelated event that might revisit that same code
     * path. false (the default) for every session while this bridge is
     * unconfigured. */
    bool test_only_mbs_join_fired;
} smf_sess_t;

/* TS 29.571 MbsQoSReq, as carried per media component in TS 29.532's MbsSession.mbsServInfo.mbsMediaComps
 * (MBS Session Create/Update request). qfi is not part of that schema -- it is locally assigned, one per
 * media component in map-iteration order, matching the same "sequential small integer" convention this
 * SMF's own regular-PDU-session QFI handling already uses (see smf_qos_flow_add()). */
typedef struct smf_mbs_qos_flow_s {
    ogs_lnode_t lnode;
    uint8_t qfi;
    uint8_t five_qi;
    /* The reqMbsArp of the mbsQoSReq (TS 29.571 MbsQoSReq), when the AF gave one */
    bool arp_present;
    uint8_t arp_priority_level;
    bool arp_may_preempt;
    bool arp_preemptable;
    /* A GBR flow, and its MFBR and GFBR in the downlink in bit/s (guarBitRate and maxBitRate of the mbsQoSReq) */
    bool gbr;
    uint64_t mfbr;
    uint64_t gfbr;
    /* The Maximum Packet Loss Rate in the downlink that the MB-SMF gave for a GBR flow, in tenths of percent */
    bool max_packet_loss_rate_present;
    uint16_t max_packet_loss_rate;
    /* The MBS Session-AMBR in bit/s, of a non-GBR flow; 0 for none */
    uint64_t session_ambr;
    /* The 5QI Priority Level (0 for none), the Averaging Window in ms and the Maximum Data Burst Volume in octets that
     * the PCF gave for the flow */
    uint8_t priority_level;
    bool aver_window_present;
    uint16_t aver_window;
    bool max_data_burst_vol_present;
    uint32_t max_data_burst_vol;
    /* A 5QI the PCF assigned dynamically, and its QoS characteristics (TS 29.537 MbsQosChar) */
    bool dynamic_5qi;
    bool delay_critical;
    uint16_t packet_delay_budget;               /* ms */
    uint8_t packet_error_scalar;
    uint8_t packet_error_exponent;
    /* The identifiers of the MBS PCC rules bound to the flow, one per line; NULL when no rule gave the flow. Their
     * precedence is the Precedence of the PDR. */
    char *pcc_rules;
    uint32_t precedence;
    /* The key of the media component in mbsMediaComps (the mbsMedCompNum attribute) that gave the flow, NULL
     * for the default flow of a session without MBS service information. An update keeps the QFI and the user
     * plane rules of the flow with the same key. */
    char *med_comp_num;
    /* The mbsFlowDescs of the media component: the SDF filters of the PDR of the flow. A flow without them matches
     * every packet of the session. */
    int num_of_flow_desc;
    char *flow_desc[OGS_MAX_NUM_OF_FLOW_IN_PDR];
    /* The downlink PDR of the flow in the PFCP session (its FAR and QER are the PDR's own) */
    ogs_pfcp_pdr_t *pdr;
} smf_mbs_qos_flow_t;

void smf_mbs_qos_flow_free(smf_mbs_qos_flow_t *flow);
/* Whether both have the binding parameters of a PCC rule: 5QI, ARP, Priority Level, Averaging Window, Maximum Data Burst
 * Volume (TS 23.503 clause 6.1.3.2.4) */
bool smf_mbs_qos_flow_same_binding(const smf_mbs_qos_flow_t *a, const smf_mbs_qos_flow_t *b);

/* TS 29.571 MbsFsaId (a 24-bit value, hex-encoded on the wire), as carried in TS 29.532's
 * MbsSession.mbsFsaIdList (MBS Session Create/Update request). */
/* TS 29.571 NrRedCapUeInfo of an MbsSession: NONE when the attribute is absent or holds a value this MB-SMF does
 * not know (the type is an anyOf of an enumeration and a string). */
typedef enum smf_mbs_nr_red_cap_e {
    SMF_MBS_NR_RED_CAP_NONE = 0,
    SMF_MBS_NR_RED_CAP_UE_ONLY,                 /* "NR_REDCAP_UE_ONLY" */
    SMF_MBS_NR_RED_CAP_BOTH,                    /* "BOTH_NR_REDCAP_UE_AND_NON_REDCAP_UE" */
    SMF_MBS_NR_RED_CAP_NON_REDCAP_UE_ONLY,      /* "NON_REDCAP_UE_ONLY" */
} smf_mbs_nr_red_cap_e;

typedef struct smf_mbs_fsa_id_s {
    ogs_lnode_t lnode;
    ogs_uint24_t id;
} smf_mbs_fsa_id_t;

/* An AMF of the broadcast MBS session context of an MBS session */
/* The AMF set of an AMF instance, from the amfInfo of its NF profile */
typedef struct smf_mbs_amf_set_s {
    bool known;
    uint8_t set_id;
    uint16_t region_id;
    bool has_plmn;              /* the PLMN of the first GUAMI of the profile */
    ogs_plmn_id_t plmn_id;
} smf_mbs_amf_set_t;

typedef struct smf_mbs_upf_s smf_mbs_upf_t;

typedef struct smf_mbs_amf_s {
    ogs_lnode_t lnode;

    /* Identifies the entry in the session. It is carried in the notification URI given to the AMF, so that a
     * Namf_MBSBroadcast ContextStatusNotify tells which AMF sent it, and in the SBI transaction of each request. */
    uint32_t id;

    /* mbsContextRef assigned by the AMF in the Location header of the 201 Created response (TS 29.518 V18.14.0
     * cl. 5.6.2.2), so that the context can be addressed again (DELETE /namf-mbs-bc/v1/mbs-contexts/{ref}, POST
     * .../{ref}/update). NULL until the AMF answered. */
    char *mbs_context_ref;

    /* The NRF instance of the AMF that holds the context, found from the address in the Location header of the 201
     * Created response; every later request about the context is addressed to that instance (the discovery option
     * 3gpp-Sbi-Discovery-target-nf-instance-id, TS 29.500 V18.10.0 cl. 6.10.3.2). NULL when the AMF could not be told
     * from the address. */
    char *nf_instance_id;

    ogs_time_t created_at;  /* when the AMF nf_instance_id got the context: created, or taken over from another one */

    /* The AMF reported that the start of the broadcast MBS session is complete (TS 29.518 V18.14.0 table 6.5.6.2.3-1
     * operationStatus: MBS_SESSION_START_COMPLETE) */
    bool start_complete;

    /* The AMF set of the instance the context is bound to (amfSetId and amfRegionId of its NF profile, read when the
     * context was bound: the profile is gone from the NF instances when the instance leaves the NRF), so that an
     * alternative AMF of the same set can be selected when it fails (TS 23.527 V18.6.0 cl. 8.3.2.4 step 7). */
    smf_mbs_amf_set_t amf_set;

    /* A ContextUpdate that hands the context to an alternative AMF (noNgapSignallingInd true) has been sent and is not
     * answered yet. */
    bool takeover;
    bool takeover_overtaken;    /* another AMF told, before that answer, that it has the context */

    /* It serves no TAI of the MBS service area any more: its context is being released */
    bool leaving;

    smf_mbs_upf_t *upf;         /* the MB-UPF of the MBS session that serves its NG-RAN nodes */

    /* What its ContextCreate, which is not answered yet, does not say: another MBS service area, or other N2 information (the MB-UPF
     * among them) */
    bool area_changed;
    bool n2_info_changed;
} smf_mbs_amf_t;

/* An N3mb DL tunnel of an NG-RAN node that wants the session by unicast transport (TS 23.247 V18.8.0 cl. 7.3.1 step
 * 7: "N3mb DL Tunnel Info and corresponding NG-RAN ID"), and the MBS Unicast Parameters ID it has at the MB-UPF. */
typedef struct smf_mbs_dl_tunnel_s {
    ogs_lnode_t lnode;

    char *ran_id;               /* the NG-RAN node: its GlobalRanNodeId as the AMF sent it (JSON text) */
    uint32_t amf_id;            /* the entry of the AMF that gave the tunnel (0: not known) */
    ogs_ip_t addr;              /* transport layer address of the tunnel */
    uint32_t teid;
    uint16_t unicast_params_id; /* MBS Unicast Parameters ID, from 1: the same for the nodes with the same tunnel */
    ogs_pool_id_t setup_id;     /* the ContextUpdate for which the MB-UPF was asked to set the tunnel up */
#define SMF_MBS_MAX_NUM_OF_WAITING 8
    ogs_pool_id_t waiting[SMF_MBS_MAX_NUM_OF_WAITING];  /* the ContextUpdates that wait for that */
    int num_of_waiting;
    ogs_mbs_service_area_t *node_tais;  /* the TAI MBS Support List of the NG-RAN node, NULL without one */
    bool n19mb;                 /* the N19mb DL tunnel of a UPF, which ran_id names, and not one of an NG-RAN node */
    smf_mbs_upf_t *upf;         /* the MB-UPF of the MBS session that sends to it */
} smf_mbs_dl_tunnel_t;

/* The N19mb DL tunnel of a UPF that delivers a multicast MBS session to PDU sessions of this SMF (TS 29.244 V19.6.0 clause
 * 5.34.3.2) */
typedef struct smf_mbs_n19mb_s {
    ogs_lnode_t lnode;

    ogs_pfcp_node_t *upf;       /* only to compare */
    ogs_pfcp_f_teid_t f_teid;   /* the TEID in host byte order */
    int f_teid_len;
    bool forgotten;             /* the UPF may not have it: no PDU session is given it */
    bool told;                  /* the MB-SMF has it: without it, no PDU session is given it either */
} smf_mbs_n19mb_t;

/* The most AMF instances of one multicast MBS session that are sent a request at once */
#define SMF_MBS_MAX_SHARED_AMFS 16

/* An NG-RAN node that established shared delivery of a multicast MBS session, with the AMF through which it did
 * (TS 23.527 V18.6.0 cl. 8.4.1.2: "the MB-SMF stores, for each AMF involved in the establishment of shared delivery, the
 * list of NG-RAN Node IDs having shared delivery established through the AMF"; cl. 8.4.1.1: "the MB-SMF stores in its
 * multicast MBS session context the NF Instance ID of each AMF involved in the establishment of shared delivery") */
typedef struct smf_mbs_shared_node_s {
    ogs_lnode_t lnode;

    char *amf_instance_id;      /* NF Instance ID of the AMF (nfcInstanceId of its ContextUpdate) */
    char *ran_id;               /* the NG-RAN node: its GlobalRanNodeId as the AMF sent it (JSON text) */
    smf_mbs_amf_set_t amf_set;  /* the AMF set of the AMF, read when the node set up the shared delivery */
    smf_mbs_upf_t *upf;         /* the MB-UPF of the MBS session that serves the NG-RAN nodes of the AMF */
} smf_mbs_shared_node_t;

/* A status subscription of an MBS session (TS 29.532 V18.6.0 cl. 5.3.2.6, StatusSubscribe), the resource
 * /mbs-sessions/subscriptions/{subscriptionId} */
#define SMF_MBS_EVENT(type) ((uint32_t)1 << (type))
typedef struct smf_mbs_subsc_s {
    ogs_lnode_t lnode;

    char *id;                       /* subscriptionId */
    ogs_pool_id_t mbs_sess_id;      /* the MBS session (the part of it, for a location dependent one) */
    uint32_t events;                /* SMF_MBS_EVENT(OpenAPI_mbs_session_event_type_e) of the events subscribed */
    char *notify_uri;
    char *notify_correlation_id;
    char *expiry_time;              /* DateTime, NULL for none */
    char *nf_instance_id;           /* of the subscribing NF */
    ogs_sbi_client_t *client;       /* of the notification URI */
} smf_mbs_subsc_t;

/* What the N3mb DL tunnels of an MBS session changed by, for the MB-UPF to be told (one entry for each NG-RAN node
 * whose tunnel came, went or changed). */
typedef struct smf_mbs_tunnel_change_s {
    smf_mbs_upf_t *upf;         /* the one that is told */
    bool has_add;               /* a tunnel to give the MB-UPF */
    ogs_ip_t add_addr;
    uint32_t add_teid;
    uint16_t add_id;            /* its MBS Unicast Parameters ID */
    bool has_remove;            /* a tunnel to take from the MB-UPF */
    uint16_t remove_id;
} smf_mbs_tunnel_change_t;

#define SMF_MBS_MAX_TUNNEL_CHANGES 16   /* more than the n2MbsSmInfoList of one answer holds (1..10) */
typedef struct smf_mbs_tunnel_changes_s {
    int count;
    smf_mbs_tunnel_change_t change[SMF_MBS_MAX_TUNNEL_CHANGES];

    /* The ContextUpdate that is answered when the MB-UPF has answered the last change: its stream, and
     * OGS_PFCP_MODIFY_MBS_SHARED_SETUP or _RELEASE. 0 for none. */
    ogs_pool_id_t stream_id;
    uint64_t modify_flags;
} smf_mbs_tunnel_changes_t;

/* Add MBS Unicast Parameters a Create FAR holds: the size of the array in lib/pfcp; the tunnels beyond them are given
 * by the modification that follows */
#define SMF_N4MB_MAX_UNICAST_PARAMS 8

/* The MB-UPFs that an MBS session can have */
#define SMF_MBS_MAX_NUM_OF_UPF 8

/* An MB-UPF of an MBS session, with its N4mb session. The rules (PDR, FAR, QER, URR) are those of the MBS session, the same in
 * each of its MB-UPFs, but for the Apply Action and the tunnels of the FARs. */
struct smf_mbs_upf_s {
    ogs_lnode_t lnode;
    smf_mbs_sess_t *mbs_sess;

    ogs_pfcp_node_t *pfcp_node;     /* NULL until it is selected */

    ogs_pool_id_t *smf_n4mb_seid_node; /* A node of SMF-N4mb-SEID */
    uint64_t smf_n4mb_seid; /* SMF N4mb SEID is derived from NODE */
    uint64_t upf_n4mb_seid; /* UPF N4mb SEID is received from Peer */

    uint32_t c_teid; /* C-TEID */
    ogs_ssm_t ll_ssm; /* lower layer SSM N3mb IPv4/IPv6 */

    ogs_sockaddr_t *upf_n3mb_addr; /* UPF N3mb IPv4 */
    ogs_sockaddr_t *upf_n3mb_addr6; /* UPF N3mb IPv6 */

    ogs_sockaddr_t *ingress_tun_addr;   /* MBS UDP Tunnel */

    ogs_pfcp_apply_action_t apply_action;   /* of every FAR while the session is active */
    bool without_tunnels;   /* the session is inactive and the DL tunnels are not at the MB-UPF (smf.mbsDeleteInactiveTunnels) */

    bool establishing;      /* the N4mb Session Establishment Request of a new one is not answered yet */
    bool deleting;          /* nor its N4mb Session Deletion Request: it serves nothing any more */
    bool added;             /* for the MBS service area of an Update that is not applied yet: it serves nothing so far */
    uint64_t usage_total_volume, usage_downlink_volume;     /* what it has reported, from what the session had before it */
    ogs_time_t inactivity_reported_at;      /* its last report of inactivity */

    /* The PFCP session of the MBS session is being restored at the MB-UPF after an MB-UPF restart (TS 23.527 V19.5.0
     * clause 8.2.2): the establishment request carries the MBS RESTI flag and what the session used before. */
    bool restoring;
    /* The PFCP session of the MBS session is being established at an alternative MB-UPF after the MB-UPF that served
     * it failed (TS 23.527 V19.5.0 clause 8.2.3): new addresses are asked for, and the DL tunnels are given. */
    bool relocating;
    /* the MBS Unicast Parameters IDs of the DL tunnels in the Create FARs of its last N4mb Session Establishment Request: when it
     * is accepted, the MB-UPF is told of what is different by then (smf_mbs_upf_send_missing_tunnels()) */
    uint16_t given_tunnel_id[SMF_N4MB_MAX_UNICAST_PARAMS];
    int num_of_given_tunnels;

    ogs_list_t removal_list;        /* the QoS flows that left the session and it may still have (mbs-removal.h) */
    ogs_timer_t *t_removal;
};

typedef struct smf_mbs_sess_s {
    ogs_lnode_t lnode;      /* A node of list_t */

    ogs_sbi_object_t sbi;
    ogs_pool_id_t id;

    uint32_t index;         /* An index of this node */
    char *mbs_session_ref;  /* mbsSessionRef */

    ogs_mbs_session_id_t mbs_session_id;
    // expiration_time is stored in TMGI
    ogs_tmgi_t *tmgi;
    bool tmgi_allocated;    /* the TMGI goes with the session: smf_mbs_sess_keep_tmgi() */
    ogs_ssm_t *ssm;
    char *service_type;

    /* The AMFs the broadcast MBS session context was asked of (TS 23.247 V18.8.0 cl. 7.3.1 step 7: "The MB-SMF
     * stores the AMF(s) which responds success in the MBS Session Context as the downstream nodes."). An entry
     * has an mbs_context_ref once its AMF answered the Namf_MBSBroadcast ContextCreate with "201 Created". */
    ogs_list_t amf_list;
    uint32_t next_amf_id;

    /* The broadcast context of the session is to be created again: the AMF that held it is gone. Cleared when an AMF
     * answers the ContextCreate with 201 Created. */
    bool broadcast_context_pending;
    bool amf_discovery;                 /* the discovery of its AMFs has no answer yet (mbs-amf.h) */
    bool area_without_amf;              /* no AMF serves a part of the MBS service area */

    /* every AMF that holds a context has reported the start complete: the session has started */
    bool started;

    /* The NG-RAN nodes that established shared delivery of a multicast session and the AMFs they did it through (list
     * of smf_mbs_shared_node_t); empty for a broadcast session, whose AMFs are in amf_list */
    ogs_list_t shared_node_list;

    /* the N3mb DL tunnels the NG-RANs gave (unicast transport between the MB-UPF and the NG-RAN) */
    ogs_list_t dl_tunnel_list;
    uint16_t next_dl_tunnel_id;

    /* the N19mb DL tunnels of the UPFs of the PDU sessions (list of smf_mbs_n19mb_t, mbs-n19mb.h) */
    ogs_list_t n19mb_list;

    // Multicast specific
    OpenAPI_mbs_session_activity_status_e activity_status;
    OpenAPI_mbs_security_context_t *mbs_security_context;   /* NULL: the session is not protected (mbs-security.h) */
    bool inactive_by_traffic;               /* INACTIVE for want of MBS data: the MB-UPF buffers it and reports it */
    bool without_smfs;                      /* the last SMF with joined UEs has gone: the MB-UPF does not forward (mbs-activity.h) */
    const char *state;

    ogs_pfcp_sess_t pfcp;   /* the rules of the PFCP sessions at the MB-UPFs */
    ogs_pfcp_qer_t *ambr_qer;   /* that of the MBS Session-AMBR, NULL for none */

    /* The MB-UPFs of the session (list of smf_mbs_upf_t), and the first of them, which is always there */
    ogs_list_t upf_list;
    smf_mbs_upf_t *upf;

    char *dnn;

    /* MBS start time and MBS termination time of the Create request (DateTime), echoed in the representation */
    char *start_time;
    char *termination_time;

    /* S_NSSAI, set when the Create request carried one (has_s_nssai) */
    bool has_s_nssai;
    ogs_s_nssai_t s_nssai;

    bool ingress_tun_addr_req;  /* MBS UDP Tunnel */

    /* Service Areas. mbs_service_area is the area the session runs with: the requested one reduced to the
     * coverage of this MB-SMF when it was not entirely covered (service_area_reduced), see
     * smf_mbs_service_area_reduce(). */
    ogs_mbs_service_area_t *mbs_service_area;
    bool service_area_reduced;
    ogs_ext_mbs_service_area_t *ext_mbs_service_area;

    /* TS 29.532 MbsSession.mbsServInfo.mbsMediaComps[*].mbsQoSReq, parsed from the Create/Update
     * request -- see smf_nmbsmf_handle_mbs_session_create()'s own comment for what this closes. */
    ogs_list_t mbs_qos_flow_list;

    /* The MBS service information and the MBS service area as the consumer sent them (JSON), the documents a
     * later Update modifies (RFC 6902 addresses members of the representation the consumer holds, not of the
     * reduced area this MB-SMF runs with). NULL when the request carried none. */
    char *mbs_serv_info_json;
    char *mbs_service_area_json;

    /* The MBS Policy Association at the PCF (src/smf/mbs-pcf.c): the mbsPolicyId of the Individual MBS Policy resource
     * (NULL when there is none), the request to the PCF in flight (smf_mbs_pcf_op_e, 0 for none) with the stream of
     * the consumer's request it answers, the timer that bounds it, and the counter of the exchanges. */
    char *pcf_policy_id;
    int pcf_pending;
    struct smf_mbs_pcc_s *pcc;  /* the MBS policy decision the PCF gave (src/smf/mbs-pcc.c), NULL for none */
    bool pcf_closing;           /* the association is deleted because the session ended without a Release request */
    ogs_pool_id_t pcf_stream_id;
    ogs_timer_t *pcf_timer;
    int pcf_serial;
    ogs_sbi_client_t *pcf_client;   /* the PCF with the association, when a redirection named it; NULL: the discovered one */
    uint32_t pcf_exchange_key;      /* of the exchange that does not go through the discovery, 0 for none */
    int pcf_reports;            /* the reports of failures sent since the last Update of the consumer */
    bool pcf_read_due;          /* the policy is to be read when the MB-UPFs can be told of it */
    char *pcf_patch_json;       /* the Update waiting for the answer of the PCF: its patch items, as a JSON array */

    /* The Update waiting for the MB-UPFs that its MBS service area needs: its patch items, as a JSON array, the consumer, and
     * whether policies of the PCF came with it */
    char *upf_patch_json;
    ogs_pool_id_t upf_patch_stream_id;
    bool upf_patch_has_policies;

    /* The charging session of the MBS session at the CHF (src/smf/mbs-chf.c), NULL when MBS charging does not use a CHF */
    struct smf_mbs_chf_s *chf;

    /* contactPcfInd of the last Update (TS 29.532 V18.6.0 cl. 5.3.2.3.1) */
    bool has_contact_pcf_ind;
    bool contact_pcf_ind;

    /* TS 29.532 MbsSession.mbsFsaIdList, parsed from the Create/Update request -- see
     * smf_nmbsmf_handle_mbs_session_create()'s own comment for what this closes. */
    ogs_list_t mbs_fsa_id_list;

    /* TS 29.532 MbsSession.nrRedCapUeInfo of a broadcast session, from the Create request or the last Update */
    smf_mbs_nr_red_cap_e nr_red_cap_ue_info;

    /* The features of TS 29.532 V19.3.0 table 6.2.8-1 that the consumer also has, if it sent supportedFeatures */
    bool features_negotiated;
    uint64_t features;

    /* TS 23.247 cl.7.2.1.3, the UE-initiated multicast session join relay: which UE PDU sessions
     * (identified by smf_sess_t's own stable pool id, not a raw pointer -- see mbs-join.h for why)
     * have joined this MBS session. List of smf_mbs_join_t (mbs-join.h). Managed via
     * smf_mbs_sess_add_joined_ue()/smf_mbs_sess_remove_joined_ue(). */
    ogs_list_t joined_sess_list;

    /* TS 29.532 V18.6.0 cl.5.3.2.2.1: "For a location dependent MBS service, the MB-SMF shall allocate
     * a unique Area Session ID within the MBS session for the MBS Service Area." smf_mbs_sess_create()
     * allocates it: the lowest value from 1 that no other location dependent session of the TMGI holds. */
    bool location_dependent;
    uint16_t area_session_id;

    /* TS 29.532 V18.6.0 table 6.2.6.2.4-1 (MbsSessionExtension), areaSessionPolicyId: "This IE shall be present for a
     * location-dependent MBS session if the AF/NEF/MBSF has obtained the Area Session Policy ID from the PCF"; from
     * the Create request. TS 23.247 V18.8.0 cl. 7.1.1.3 step 22: when it is there, "the MB-SMF provides that received
     * Area Session Policy ID" to the PCF; when it is not, "the MB-SMF uses its assigned Area Session ID as Area
     * Session Policy ID". */
    bool has_area_session_policy_id;
    uint16_t area_session_policy_id;

    /* TS 29.532 V18.6.0 cl. 5.3.2.2.1: "Associated Session ID to enable NG-RAN to identify multiple MBS sessions
     * delivering the same content when an AF creates multiple broadcast MBS Sessions via different Core Networks in
     * network sharing scenarios" (broadcast); from the Create request, NULL when there is none. TS 23.247 V18.8.0
     * cl. 7.3.1a, step 2: "The MB-SMF includes Associated Session ID in the N2 SM information in
     * Namf_MBSBroadcast_ContextCreate." */
    OpenAPI_associated_session_id_t *associated_session_id;
    /* TS 29.532 ExtMbsSession.anyUeInd, echoed back from the Create request
     * (smf_nmbsmf_handle_mbs_session_create(), src/smf/nmbsmf-handler.c) --
     * TS 23.247 V18.8.0 cl.7.2.1.3 step 4's own "Any UE indication if
     * received from the MB-SMF", consulted by
     * smf_ue_mbs_join_authorized() (src/smf/mbs-join.h) alongside the UDM
     * subscription data. */
    bool any_ue_ind;

    /* A copy of the context of a session of another MB-SMF (mbs-subsc-copy.h), 0 for a session of this MB-SMF */
    uint32_t context_copy_id;

    /* A multicast session that is created, in the mbsSessionList of the MB-SMF in the NRF (mbs-nrf.h) */
    bool served;

    /* The release of the session has begun. A consumer can send the same Release request more than once at the same
     * time: the first one releases the session and the others are answered without touching it. */
    bool release_triggered;

    /* What the usage reports of the MB-UPF added up to (TS 29.244 clause 5.34.2.5): the reports taken in and the
     * volume of MBS data they measured, in octets; kept as data (no CHF client) */
    uint32_t usage_reports;
    uint64_t usage_total_volume;
    uint64_t usage_downlink_volume;
} smf_mbs_sess_t;

// NOTE (borieher): Not defined in the specs, default to 2 extra hours
#define OGS_DEFAULT_EXPIRATION_TIME_VALIDITY 7200

void smf_context_init(void);
void smf_context_final(void);
smf_context_t *smf_self(void);

int smf_context_parse_config(void);

int smf_use_gy_iface(void);

smf_gtp_node_t *smf_gtp_node_new(ogs_gtp_node_t *gnode);
void smf_gtp_node_free(smf_gtp_node_t *smf_gnode);

smf_ue_t *smf_ue_add_by_supi(char *supi);
smf_ue_t *smf_ue_add_by_imsi(uint8_t *imsi, int imsi_len);
void smf_ue_remove(smf_ue_t *smf_ue);
void smf_ue_remove_all(void);
smf_ue_t *smf_ue_find_by_supi(char *supi);
smf_ue_t *smf_ue_find_by_imsi(uint8_t *imsi, int imsi_len);

smf_sess_t *smf_sess_add_by_gtp1_message(ogs_gtp1_message_t *message);
smf_sess_t *smf_sess_add_by_gtp2_message(ogs_gtp2_message_t *message);
smf_sess_t *smf_sess_add_by_apn(smf_ue_t *smf_ue, char *apn, uint8_t rat_type);

smf_sess_t *smf_sess_add_by_sm_context(ogs_sbi_message_t *message);
smf_sess_t *smf_sess_add_by_pdu_session(ogs_sbi_message_t *message);
smf_sess_t *smf_sess_add_by_psi(smf_ue_t *smf_ue, uint8_t psi);

void smf_sess_select_upf(smf_sess_t *sess);
uint8_t smf_sess_set_ue_ip(smf_sess_t *sess);
void smf_sess_set_paging_n1n2message_location(
        smf_sess_t *sess, char *n1n2message_location);

void smf_sess_remove(smf_sess_t *sess);
void smf_sess_remove_all(smf_ue_t *smf_ue);

smf_sess_t *smf_sess_find(uint32_t index);
smf_sess_t *smf_sess_find_by_teid(uint32_t teid);
smf_sess_t *smf_sess_find_by_seid(uint64_t seid);
smf_sess_t *smf_sess_find_by_apn(smf_ue_t *smf_ue, char *apn, uint8_t rat_type);
smf_sess_t *smf_sess_find_by_psi(smf_ue_t *smf_ue, uint8_t psi);
smf_sess_t *smf_sess_find_by_charging_id(uint32_t charging_id);
smf_sess_t *smf_sess_find_by_sm_context_ref(char *sm_context_ref);
smf_sess_t *smf_sess_find_by_pdu_session_ref(char *pdu_session_ref);
smf_sess_t *smf_sess_find_by_ipv4(uint32_t addr);
smf_sess_t *smf_sess_find_by_ipv6(uint32_t *addr6);
smf_sess_t *smf_sess_find_by_paging_n1n2message_location(
        char *n1n2message_location);

/* Another QoS flow leaves the PDRs that a handover may need: the rules of the MBS sessions are in the same PFCP session */
bool smf_sess_has_pdrs_for_qos_flow(smf_sess_t *sess);
/* The N2 handover that was prepared does not take place for the PDU session: what was kept for the target NG-RAN node goes */
void smf_sess_handover_forget(smf_sess_t *sess);
/* Returns false, with nothing created, when the PDU session has not the PDRs and FARs that it takes */
bool smf_sess_create_indirect_data_forwarding(smf_sess_t *sess);
bool smf_sess_have_indirect_data_forwarding(smf_sess_t *sess);
void smf_sess_delete_indirect_data_forwarding(smf_sess_t *sess);

void smf_sess_create_cp_up_data_forwarding(smf_sess_t *sess);
void smf_sess_delete_cp_up_data_forwarding(smf_sess_t *sess);

ogs_pcc_rule_t *smf_pcc_rule_find_by_id(smf_sess_t *sess, char *pcc_rule_id);

smf_bearer_t *smf_qos_flow_add(smf_sess_t *sess);
smf_bearer_t *smf_qos_flow_find_by_qfi(smf_sess_t *sess, uint8_t qfi);
smf_bearer_t *smf_qos_flow_find_by_pcc_rule_id(
        smf_sess_t *sess, char *pcc_rule_id);

smf_bearer_t *smf_vcn_tunnel_add(smf_sess_t *sess);

smf_bearer_t *smf_bearer_add(smf_sess_t *sess);
int smf_bearer_remove(smf_bearer_t *bearer);

/* The usage monitoring control instances of the session (TS 29.512 V19.7.0 clause 4.2.4.10) */
int smf_um_find(smf_sess_t *sess, const char *um_id);
int smf_um_find_by_urr(smf_sess_t *sess, uint32_t urr_id);
int smf_um_add(smf_sess_t *sess, const char *um_id);
/* Give the URR of the instance the thresholds of the PCF (armed) or none (not armed) */
void smf_um_urr_update(smf_sess_t *sess, int index);
void smf_um_report_unanswered_queries(smf_sess_t *sess);
void smf_bearer_remove_all(smf_sess_t *sess);
smf_bearer_t *smf_bearer_find_by_pgw_s5u_teid(
        smf_sess_t *sess, uint32_t pgw_s5u_teid);
smf_bearer_t *smf_bearer_find_by_ebi(smf_sess_t *sess, uint8_t ebi);
smf_bearer_t *smf_bearer_find_by_pcc_rule_name(
        smf_sess_t *sess, char *pcc_rule_name);
smf_bearer_t *smf_bearer_find_by_pdr_id(
        smf_sess_t *sess, ogs_pfcp_pdr_id_t pdr_id);
smf_bearer_t *smf_default_bearer_in_sess(smf_sess_t *sess);

void smf_bearer_tft_update(smf_bearer_t *bearer);
void smf_bearer_qos_update(smf_bearer_t *bearer);

smf_ue_t *smf_ue_find_by_id(ogs_pool_id_t id);
smf_sess_t *smf_sess_find_by_id(ogs_pool_id_t id);
smf_bearer_t *smf_bearer_find_by_id(ogs_pool_id_t id);
smf_bearer_t *smf_qos_flow_find_by_id(ogs_pool_id_t id);
smf_pf_t *smf_pf_find_by_id(ogs_pool_id_t id);

smf_pf_t *smf_pf_add(smf_bearer_t *bearer);
int smf_pf_remove(smf_pf_t *pf);
void smf_pf_remove_all(smf_bearer_t *bearer);
/* The (S)RTP multiplexed media information of a PCC rule flow, as the JSON text of its mpxMediaDlInfos and mpxMediaUlInfos (TS 29.512 V19.7.0 clause 4.2.6.10.5) */
void smf_pf_set_mpx(smf_pf_t *pf, const char *dl, const char *ul);
smf_pf_t *smf_pf_find_by_identifier(
        smf_bearer_t *bearer, uint8_t identifier);
smf_pf_t *smf_pf_find_by_flow(
    smf_bearer_t *bearer, uint8_t direction, char *flow_description);
smf_pf_t *smf_pf_first(smf_bearer_t *bearer);
smf_pf_t *smf_pf_next(smf_pf_t *pf);

int smf_pco_build(uint8_t *pco_buf, uint8_t *buffer, int length);

void smf_qfi_pool_init(smf_sess_t *sess);
void smf_qfi_pool_final(smf_sess_t *sess);

void smf_pf_identifier_pool_init(smf_bearer_t *bearer);
void smf_pf_identifier_pool_final(smf_bearer_t *bearer);

void smf_pf_precedence_pool_init(smf_sess_t *sess);
void smf_pf_precedence_pool_final(smf_sess_t *sess);

int smf_integrity_protection_indication_value2enum(const char *value);
int smf_confidentiality_protection_indication_value2enum(const char *value);
int smf_maximum_integrity_protected_data_rate_uplink_value2enum(
        const char *value);
int smf_maximum_integrity_protected_data_rate_downlink_value2enum(
        const char *value);
int smf_instance_get_load(void);

int smf_tmgi_count(void);
char *smf_tmgi_gen_expiration_time(int validity_seconds);
bool smf_tmgi_own_plmn(ogs_plmn_id_t *plmn_id);
bool smf_nid_is_valid(const char *nid);
bool smf_is_date_time(const char *date_time);
OpenAPI_snssai_t *smf_mbs_sess_build_snssai(const smf_mbs_sess_t *mbs_sess);
const ogs_s_nssai_t *smf_mbs_default_s_nssai(void);
OpenAPI_list_t *smf_mbs_sess_build_fsa_id_list(const smf_mbs_sess_t *mbs_sess);
OpenAPI_ext_mbs_session_t *smf_mbs_sess_build_representation(const smf_mbs_sess_t *mbs_sess,
        OpenAPI_mbs_service_area_t *red_mbs_serv_area, OpenAPI_mbs_session_subscription_t *mbs_session_subsc);
/* The ingress tunnel address of each MB-UPF of the session (TS 29.571 V19.8.0 clause 5.9.4.6, ingressTunAddr), NULL for none */
OpenAPI_list_t *smf_mbs_sess_build_ingress_tun_addr_list(const smf_mbs_sess_t *mbs_sess);
smf_mbs_nr_red_cap_e smf_mbs_nr_red_cap_from_string(const char *value);
const char *smf_own_nid(void);
bool smf_mbs_max_response_time(int *seconds);
bool smf_mbs_ngran_restore_delay(int *seconds);
bool smf_mbs_context_retry_delay(int *seconds);
/* Whether the MB-SMF requests MBS policies of a PCF; *action is then the configured failure action. */
bool smf_mbs_policy_control_enabled(smf_mbs_pcf_failure_action_e *action);
/* The configuration smf.mbsPolicyControl: \p enabled and \p failure_action are the texts of its two keys (NULL when
 * absent). Returns false, changing nothing, when they are not acceptable: enabled is "true" or "false"; with
 * enabled the failure action is "reject" or "allow" and has no default. */
bool smf_mbs_policy_control_configure(const char *enabled, const char *failure_action);
/* The configuration smf.mbsAcceptForeignTmgi: "true" or "false"; false is returned, and the setting left, for any other
 * text. */
bool smf_mbs_foreign_tmgi_configure(const char *value);
/* The configuration smf.mbsAreaSessionIdRange: two numbers from 0 to 65535, in order. Returns false, and the setting stays, for
 * anything else. */
bool smf_mbs_area_session_id_range_configure(const char *start, const char *end);
/* As smf.mbsAcceptForeignTmgi, for smf.mbsDeactivateOnRelease */
bool smf_mbs_deactivate_on_release_configure(const char *value);
/* The configuration smf.mbsIndividualDelivery: \p enabled "true" or "false", \p n19mb_transport "unicast" or "multicast",
 * either NULL when it is absent. Returns false, and the setting stays, for anything else or for a transport without enabled. */
bool smf_mbs_individual_delivery_configure(const char *enabled, const char *n19mb_transport, const char *keep_n19mb);
/* The configuration smf.mbsOutOfAreaGracePeriod, in seconds: 1 to 86400. Returns false, and the setting stays, for anything
 * else. */
bool smf_mbs_out_of_area_grace_period_configure(const char *value);
bool smf_mbs_join_ahead_configure(const char *value);
bool smf_mbs_accepts_foreign_tmgi(void);
bool smf_mbs_tmgi_validity_configure(const char *value);
int smf_mbs_tmgi_validity(void);
/* Adds a TMGI that another MB-SMF allocated, as received in a Create request, to the TMGIs of this MB-SMF (it has no
 * expiration time here). Returns NULL, with nothing added, when the MBS Service ID is not six hexadecimal digits or
 * the pool of TMGIs is full; \p invalid says which. */
ogs_tmgi_t *smf_tmgi_add_foreign(const ogs_tmgi_t *received, bool *invalid);
ogs_tmgi_t *smf_tmgi_allocate(char *expiration_time);
char *smf_tmgi_pick_mbs_service_id(
        ogs_list_t *tmgi_list, const ogs_plmn_id_t *plmn_id, uint32_t start);
/* The same among the MBS Service IDs \p first to \p last */
char *smf_tmgi_pick_mbs_service_id_in_range(ogs_list_t *tmgi_list, const ogs_plmn_id_t *plmn_id,
        uint32_t start, uint32_t first, uint32_t last);
int smf_tmgi_reclaim_expired(void);
void smf_tmgi_deallocate(ogs_tmgi_t *tmgi);
ogs_tmgi_t *smf_tmgi_find_by_tmgi(ogs_tmgi_t *tmgi_to_find);
bool smf_tmgi_is_expired(ogs_tmgi_t *tmgi);

/* Why smf_mbs_sess_create() returned NULL. */
typedef enum smf_mbs_sess_create_result_e {
    SMF_MBS_SESS_CREATE_OK = 0,
    SMF_MBS_SESS_CREATE_POOL_FULL,                      /* no free MBS session: not a collision */
    SMF_MBS_SESS_CREATE_ALREADY_CREATED,                /* the MBS session already exists */
    SMF_MBS_SESS_CREATE_OVERLAPPING_MBS_SERVICE_AREA,   /* its area overlaps that of a session with the same ID */
    SMF_MBS_SESS_CREATE_NO_AREA_SESSION_ID,             /* the MBS session has all those of this MB-SMF */
} smf_mbs_sess_create_result_e;

ogs_sockaddr_t smf_pfcp_node_addr(ogs_pfcp_node_t *node);
smf_mbs_sess_t *smf_mbs_sess_create(ogs_tmgi_t *tmgi, bool tmgi_allocated_for_mbs_session, ogs_ssm_t *ssm, const char *service_type,
                                    ogs_mbs_service_area_t *mbs_service_area, ogs_ext_mbs_service_area_t *ext_mbs_service_area,
                                    bool location_dependent, smf_mbs_sess_create_result_e *result);
/* The TMGI that the MB-SMF allocated for \p smf_mbs_sess is given to the NF that asked for it: it stays allocated after the
 * session, until it is deallocated or it expires */
void smf_mbs_sess_keep_tmgi(smf_mbs_sess_t *smf_mbs_sess);
/* The multicast session of another MB-SMF: no MB-UPF serves it from here, and no NF asks this one for it. \p tmgi and \p ssm
 * (NULL: none) are copied. NULL when there is no room. */
smf_mbs_sess_t *smf_mbs_sess_add_copy(const ogs_tmgi_t *tmgi, const ogs_ssm_t *ssm);
/* The one of the index, NULL when there is none or it is a session of this MB-SMF */
smf_mbs_sess_t *smf_mbs_sess_find_copy(uint32_t index);
void smf_mbs_sess_release(smf_mbs_sess_t *smf_mbs_sess);

smf_mbs_sess_t *smf_mbs_sess_find_by_id(ogs_pool_id_t id);
smf_mbs_sess_t *smf_mbs_sess_find_by_mbs_session_ref(char *mbs_session_ref);

/* The MB-UPFs of an MBS session: \p mbs_sess->upf is the first of the list that is not being deleted. The SEID is that of the
 * MB-SMF. */
smf_mbs_upf_t *smf_mbs_upf_add(smf_mbs_sess_t *mbs_sess);
void smf_mbs_upf_remove(smf_mbs_upf_t *upf);
void smf_mbs_sess_set_first_upf(smf_mbs_sess_t *mbs_sess);
smf_mbs_upf_t *smf_mbs_upf_find_by_seid(uint64_t seid);
/* The PFCP node of the MB-UPF, whose address is also that of N3mb until the MB-UPF gives another one */
void smf_mbs_upf_set_node(smf_mbs_upf_t *upf, ogs_pfcp_node_t *node);

smf_mbs_sess_t *smf_mbs_sess_find_by_tmgi(ogs_tmgi_t *tmgi_to_find);
smf_mbs_sess_t *smf_mbs_sess_find_by_ssm(const ogs_ssm_t *ssm);
smf_mbs_amf_t *smf_mbs_sess_amf_add(smf_mbs_sess_t *mbs_sess);
smf_mbs_amf_t *smf_mbs_sess_amf_find(smf_mbs_sess_t *mbs_sess, uint32_t id);
void smf_mbs_sess_amf_remove(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf);
/* The N3mb DL tunnel of an NG-RAN node: made, or replaced when the node gave another one; *changed tells whether
 * it is new or another one. */
smf_mbs_dl_tunnel_t *smf_mbs_sess_dl_tunnel_set(smf_mbs_sess_t *mbs_sess, const char *ran_id,
        const ogs_ip_t *addr, uint32_t teid, bool *changed);
smf_mbs_dl_tunnel_t *smf_mbs_sess_dl_tunnel_find(smf_mbs_sess_t *mbs_sess, const char *ran_id);
void smf_mbs_sess_dl_tunnel_remove(smf_mbs_sess_t *mbs_sess, smf_mbs_dl_tunnel_t *tunnel);

/* The NG-RAN node \p ran_id (GlobalRanNodeId as JSON text) has established shared delivery through the AMF instance
 * \p amf_instance_id: one entry for each pair (each AMF has its own list of NG-RAN Node IDs). Returns true when the
 * entry is new. */
bool smf_mbs_sess_shared_node_set(smf_mbs_sess_t *mbs_sess, const char *amf_instance_id, const char *ran_id);
smf_mbs_shared_node_t *smf_mbs_sess_shared_node_find(
        smf_mbs_sess_t *mbs_sess, const char *amf_instance_id, const char *ran_id);
void smf_mbs_sess_shared_node_remove(smf_mbs_sess_t *mbs_sess, smf_mbs_shared_node_t *node);
/* Takes the NG-RAN node out of the context, whatever AMF it is with. Returns the number of entries removed. */
int smf_mbs_sess_shared_node_remove_ran(smf_mbs_sess_t *mbs_sess, const char *ran_id);
/* The AMF instances of the shared delivery of the session, each once, in the order they were stored: up to \p max of
 * them go to \p ids (owned by the session). Returns how many there are in all. */
int smf_mbs_sess_shared_amf_instances(smf_mbs_sess_t *mbs_sess, const char **ids, int max);
/* Forgets the AMF instance and the NG-RAN nodes that are with it. Returns the number of nodes forgotten. */
int smf_mbs_sess_shared_amf_remove(smf_mbs_sess_t *mbs_sess, const char *amf_instance_id);
/* The AMF reported its broadcast MBS session context released: the entry goes. */
void smf_mbs_sess_context_released(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf);
/* An Area Session ID that no session can have, out of the range of a Uint16, finds none */
smf_mbs_sess_t *smf_mbs_sess_find_by_tmgi_and_area(ogs_tmgi_t *tmgi_to_find, bool has_area_session_id, int area_session_id);
/* The same of an mbsSessionId, whose TMGI or, without one, SSM names the MBS session (TS 29.571 V19.8.0 clause 5.9.4.1).
 * NULL also when it has neither, or its SSM is not one. */
smf_mbs_sess_t *smf_mbs_sess_find_by_mbs_session_id(
        OpenAPI_mbs_session_id_t *mbs_session_id, bool has_area_session_id, int area_session_id);
/* Whether the areaSessionId of a request is a Uint16 (TS 29.571 V19.8.0 clause 5.9.2) */
bool smf_mbs_area_session_id_is_valid(int area_session_id);
/* Whether the MBS session is provided at the TAI \p tai or the NR cell \p cgi: one without an MBS service area is everywhere */
bool smf_mbs_sess_serves_location(const smf_mbs_sess_t *mbs_sess, const ogs_5gs_tai_t *tai, const ogs_nr_cgi_t *cgi);
/* The part of a location dependent MBS session of \p tmgi whose MBS service area covers the TAI \p tai or the NR cell
 * \p cgi (TS 23.247 V19.3.0 clause 7.2.4.2.1); NULL when none does */
smf_mbs_sess_t *smf_mbs_sess_find_by_tmgi_and_location(ogs_tmgi_t *tmgi, const ogs_5gs_tai_t *tai,
        const ogs_nr_cgi_t *cgi);
/* The MBS session of \p tmgi (the part, for a location dependent one) that the PDU session \p sess_id joined */
bool smf_mbs_sess_same_tmgi(const smf_mbs_sess_t *mbs_sess, const ogs_tmgi_t *tmgi);
/* The other parts, with other Area Session IDs, that this MB-SMF has of the location dependent MBS session of \p mbs_sess: the
 * one after \p part, the first one with NULL. NULL when there are no more. A part in release is not one of them. */
smf_mbs_sess_t *smf_mbs_sess_next_part(const smf_mbs_sess_t *mbs_sess, smf_mbs_sess_t *part);
/* Whether \p area has a TA, or cells of a TA, of \p tais. True for one that gives neither: it cannot be told. */
bool smf_mbs_service_area_is_in_tais(const ogs_mbs_service_area_t *area, const ogs_mbs_service_area_t *tais);
/* Whether \p area overlaps the MBS service area of another part of the location dependent MBS session of \p mbs_sess */
bool smf_mbs_sess_area_overlaps_another_part(const smf_mbs_sess_t *mbs_sess, const ogs_mbs_service_area_t *area);
smf_mbs_sess_t *smf_mbs_sess_find_joined_by_tmgi(ogs_tmgi_t *tmgi, ogs_pool_id_t sess_id);
/* The location that the AMF gives of the UE of \p sess, if complete. Its joins go to the parts of the location dependent MBS
 * sessions that cover it. */
void smf_sess_set_location(smf_sess_t *sess, OpenAPI_nr_location_t *NrLocation);
/* Returns false when no MB-UPF is configured */
bool smf_mbs_sess_select_upf(smf_mbs_sess_t *mbs_sess);

smf_mbs_subsc_t *smf_mbs_subsc_add(smf_mbs_sess_t *mbs_sess, uint32_t events, const char *notify_uri,
        const char *notify_correlation_id, const char *expiry_time, const char *nf_instance_id);
smf_mbs_subsc_t *smf_mbs_subsc_find_by_id(const char *id);
void smf_mbs_subsc_remove(smf_mbs_subsc_t *subsc);
void smf_mbs_subsc_remove_all(smf_mbs_sess_t *mbs_sess);
/* Whether the subscription is past the expiry time, "after which the subscription becomes invalid" */
bool smf_mbs_subsc_is_expired(const smf_mbs_subsc_t *subsc);
/* The client of a notification URI, NULL if a client cannot be made for it */
/* Sets the notification URI (and its client); false if it is not a URI a client can be made for */
bool smf_mbs_subsc_set_notify_uri(smf_mbs_subsc_t *subsc, const char *notify_uri);
/* Provisions the user plane of the session: a PDR, a FAR and a QER for each MBS QoS flow. Returns false, with
 * nothing provisioned, when no MB-UPFs serve the session (it has no pfcp_node then) or there are more flows than
 * SMF_MBS_MAX_FLOWS: each has a QER, and the MBS Session-AMBR, that the PCF may give later, another. */
#define SMF_MBS_MAX_FLOWS (OGS_MAX_NUM_OF_QER - 1)
bool smf_mbs_sess_create_mbs_data_forwarding(smf_mbs_sess_t *mbs_sess);
/* The QoS flows of a session that the MB-UPF does not have yet are others, with their user plane. \p flows is consumed. */
void smf_mbs_sess_set_first_flows(smf_mbs_sess_t *mbs_sess, ogs_list_t *flows);

/* What the replacement of the QoS flows of an MBS session did to its user plane rules: the PDRs created (their
 * FAR and QER are the PDR's own) and the identifiers of the rules removed. */
typedef struct smf_mbs_flow_change_s {
    int num_added;
    ogs_pfcp_pdr_t *added[OGS_MAX_NUM_OF_PDR];
    int num_removed;
    struct {
        uint16_t pdr_id;
        uint32_t far_id;
        uint32_t qer_id;
        uint8_t qfi;
    } removed[OGS_MAX_NUM_OF_PDR];
    int num_updated;        /* flows that stay and whose QER has other bit rates */
    ogs_pfcp_pdr_t *updated[OGS_MAX_NUM_OF_PDR];
    int num_refiltered;     /* flows that stay and whose PDR has other SDF filters, another precedence or other QERs */
    ogs_pfcp_pdr_t *refiltered[OGS_MAX_NUM_OF_PDR];
    ogs_pfcp_qer_t *ambr_qer_added;     /* the QER of the MBS Session-AMBR came, */
    ogs_pfcp_qer_t *ambr_qer_updated;   /* has another bit rate */
    uint32_t ambr_qer_removed;          /* or went: its ID, 0 for none */
    bool qos_changed;       /* a flow that stays has another 5QI, ARP or flow bit rate */
    int num_modified;       /* those flows */
    uint8_t modified_qfi[OGS_MAX_NUM_OF_PDR];
} smf_mbs_flow_change_t;

bool smf_mbs_sess_replace_flows(smf_mbs_sess_t *mbs_sess, ogs_list_t *new_flows, smf_mbs_flow_change_t *change);

bool smf_context_have_matching_mbs_session_id(smf_mbs_sess_t *mbs_session);

/* Whether \p area names no TAI and no cell */
bool smf_mbs_service_area_is_empty(const ogs_mbs_service_area_t *area);
/* A copy of the MB-SMF service area (smf.yaml mbsServiceArea.taiList), NULL when none is configured */
ogs_mbs_service_area_t *smf_mbs_own_service_area(void);
bool smf_mbs_service_area_reduce(
        ogs_mbs_service_area_t *requested, ogs_mbs_service_area_t **reduced);

typedef enum smf_mbs_service_area_result_e {
    SMF_MBS_SERVICE_AREA_OK = 0,
    SMF_MBS_SERVICE_AREA_ERRONEOUS,     /* 400 ERROR_INPUT_PARAMETERS */
    SMF_MBS_SERVICE_AREA_DENIED,        /* 403 MBS_POLICY_CONTEXT_DENIED */
} smf_mbs_service_area_result_e;

/* Whether an MBS session can have the MBS service area \p *area a request gives it (\p in_request: the request has the
 * attribute), else why not in \p detail. A broadcast session without one is given the MB-SMF service area. */
smf_mbs_service_area_result_e smf_mbs_service_area_complete(ogs_mbs_service_area_t **area, bool in_request,
        const char *service_type, bool location_dependent, const char **detail);

#ifdef __cplusplus
}
#endif

#endif /* SMF_CONTEXT_H */
