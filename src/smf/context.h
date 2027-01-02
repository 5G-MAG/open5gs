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
/* The Area Of Interest subscription of a PDU session for an MBS session (mbs-aoi.h) */
typedef struct smf_mbs_aoi_s smf_mbs_aoi_t;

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
    ogs_list_t      smf_mbs_ctx_subsc_list; /* list of smf_mbs_ctx_subsc_t, the subscriptions to the events of multicast MBS session contexts */
    uint32_t        next_mbs_ctx_subsc_id;

    /* This MB-SMF instance's own configured coverage (smf.yaml mbs.serviceArea.taiList), TAI-list
     * only -- see smf_mbs_service_area_reduce()'s own scope note. NULL (the default) means
     * unconfigured: no coverage restriction, matching behaviour before this option existed. No
     * clause, config option or documented default exists for what an unconfigured MB-SMF's own
     * coverage should be (rule 12), so none is invented here. */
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

    /* The operator's policy to pause the charging of a PDU session when downlink data arrives for it and it has no N3 tunnel (smf.yaml
     * `pauseOfCharging`); false when not configured. */
    bool pause_of_charging;

    /* This SMF supports HR-SBO (smf.yaml `hrSbo`): as a V-SMF it asks the H-SMF to authorize the breakout, as an H-SMF it answers the request;
     * hr_sbo_authorize (`hrSboAuthorize`) is the H-SMF's policy to authorize (default false). */
    bool hr_sbo;
    bool hr_sbo_authorize;

    /* This SMF is a CUC for the TSN in the transport network (smf.yaml `tsnCuc`): it talks to the CN-TL of the UPF; default false */
    bool tsn_cuc;

    /* The MBS FSA IDs the MB-SMF selects for a broadcast MBS session whose Create request has none (smf.yaml
     * `mbsFsaIds`, smf_mbs_fsa_id_t entries); empty when not configured, and then it selects none. */
    ogs_list_t mbs_fsa_id_list;

    /* Operator policy (smf.yaml `mbsAcceptForeignTmgi`): the MB-SMF accepts, for a location dependent broadcast MBS
     * session, a TMGI that another MB-SMF allocated. On unless configured off. */
    bool mbs_accept_foreign_tmgi;

    /* The Area Session IDs that the MB-SMF allocates (smf.yaml `mbsAreaSessionIdRange`) */
    uint16_t mbs_area_session_id_first;
    uint16_t mbs_area_session_id_last;

    /* The TMGIs that the AFs are configured with and that NG-RAN maps to each other (smf.yaml `mbsAssociatedTmgi`) */
    int num_of_mbs_associated_tmgi;
    struct {
        bool has_plmn;              /* false: the PLMN of the MB-SMF */
        ogs_plmn_id_t plmn_id;
        char mbs_service_id[7];     /* six hexadecimal digits, upper case */
    } mbs_associated_tmgi[7];

    /* The grace period, in seconds, after which the SMF removes a UE that left all MBS service areas of a multicast MBS session
     * from it (smf.yaml `mbsOutsideAreaGraceTimer`); unset when not configured, and then the SMF does not remove the UE. 0 removes it
     * at once. Basis: 3GPP TS 23.247 V19.3.0, clauses 7.2.4.2.6 and 7.2.4.3.5. */
    bool has_mbs_outside_area_grace;
    int mbs_outside_area_grace;

    /* Seconds a TMGI stays allocated from its allocation or refresh (smf.yaml `mbsTmgiValidity`) */
    int mbs_tmgi_validity;

    /* Whether the MB-SMF requests MBS policies of a PCF (smf.yaml `mbsPolicyControl`), and what it does with an
     * MBS session the PCF denies (`failureAction`). Off unless configured. */
    bool mbs_pcf_enabled;
    smf_mbs_pcf_failure_action_e mbs_pcf_failure_action;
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
     * distinguishable from mbsAllowed=false alone), so this slice does not
     * attempt that distinction: any successfully-parsed response, however
     * unfavourable its content, sets this true. See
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

#define SMF_SESS_CLEAR(__sESS) \
    do { \
        smf_ue_t *smf_ue = NULL; \
        ogs_assert(__sESS); \
        smf_ue = smf_ue_find_by_id((__sESS)->smf_ue_id); \
        ogs_assert(smf_ue); \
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

#include "iptv.h"
#include "vn-group.h"
#include "charging-pause.h"
#include "hr-sbo.h"
#include "tsn-cuc.h"
#include "umic.h"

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

    /* The lease of the IPv4 address that an external DHCPv4 server gave (TS 29.561 clause 10.2.2), see dhcp4-client.c */
    struct smf_dhcp4_lease_s *dhcp4;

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
        bool            tsn_bridge_trigger; /* TSN_BRIDGE_INFO armed by the PCF: the UMIC of the UPF goes to it (clause 4.2.4.23) */
    } policy; /* Saved from N7 or Gx */

    smf_iptv_sess_t iptv;       /* the IPTV service of the PDU session (src/smf/iptv.c) */
    smf_vn_sess_t   vn;         /* the 5G VN group communication of the PDU session (src/smf/vn-group.c) */
    bool            charging_paused;    /* the charging of the PDU session is paused: the UP function stopped its usage measurement */
    bool            hrsbo_allowed;      /* V-SMF: the AMF says that the breakout for the HR session in the VPLMN is allowed */
    bool            hrsbo_auth_requested;   /* H-SMF: the V-SMF requested the authorization of the breakout */
    bool            hr_sbo_mode;        /* V-SMF: the H-SMF authorized the breakout, the PDU session works in HR-SBO mode */
    smf_umic_sess_t umic;               /* the UMIC that the PCF gave and the UPF has not got yet (src/smf/umic.c) */
    smf_tsn_sess_t  tsn;                /* the SMF/CUC of the TSN in the transport network: the CN-TL of the PDU session (src/smf/tsn-cuc.c) */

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
        /* the same for the MBS Support Indicator (TS 38.413 V19.4.0 clause 8.4.2.2), which decides 5GC Individual MBS traffic delivery */
        bool mbs_known;
        bool mbs_ngran_supported;
        bool mbs_ngran_rrc_inactive;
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
    } charging;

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
    /* the Area Of Interest subscriptions at the AMF for the multicast MBS sessions the PDU session joined (list of smf_mbs_aoi_t,
     * src/smf/mbs-aoi.c), and the serial of the next one */
    ogs_list_t      mbs_aoi_list;
    uint32_t        mbs_aoi_serial;
    bool            binding_install_deferred; /* a decision that removed and created flows: the creations follow the removal */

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
    ogs_sbi_xact_t *pending_modification_xact;


    /* TEST-ONLY, NON-STANDARD BRIDGE (src/smf/test-only-mbs-join.h). Set the
     * first time test_only_mbs_join_trigger() is considered for this PDU
     * session (smf_gsm_state_wait_pfcp_establishment(), src/smf/gsm-sm.c),
     * regardless of whether it actually fired -- guards against re-firing
     * on every later, unrelated event that might revisit that same code
     * path. false (the default) for every session while this bridge is
     * unconfigured. */
    bool test_only_mbs_join_fired;

    /* The multicast MBS session information entries of the Requested MBS container of the PDU SESSION ESTABLISHMENT REQUEST
     * (smf_mbs_nas_session_info_t, mbs-nas.h), kept until the PDU SESSION ESTABLISHMENT ACCEPT answers them: the UE that joins
     * multicast MBS sessions together with the establishment of the PDU session gets the decision per session in the Received
     * MBS container of the ACCEPT. Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.1.3. */
    ogs_list_t mbs_join_request_list;
    bool mbs_join_decided;

    /* The QoS flows of this PDU session that are dedicated for multicast (smf_mbs_assoc_flow_t, mbs-qosflow.h): one for each QoS flow of a
     * multicast MBS session that the PDU session joined. Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.1.3. */
    ogs_list_t mbs_assoc_flow_list;

    /* The multicast MBS sessions of the join requests that this process holds no session of and whose context of another MB-SMF is
     * still being got (mbs-ctxcons.h): how many are pending, and whether the PDU SESSION ESTABLISHMENT ACCEPT is put off for them.
     * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.1.3. */
    int mbs_cons_wait;
    bool mbs_establishment_parked;

    /* What the NG-RAN node of the PDU session said of its support of MBS in its last PDU session resource response (MBS Support
     * Indicator, smf_mbs_ngran_support_e of mbs-indiv.h): the MBS session data of a joined multicast MBS session is delivered
     * individually, over the N3 tunnel of the PDU session, when it does not. Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.1.3. */
    int mbs_ngran_support;

    /* The Path Switch Request of an Xn handover came from a target NG-RAN node that supports MBS while the source node did not: the
     * modification of the PDU session at the target node is sent once the Path Switch Request Acknowledge is (mbs-mobility.h). */
    bool mbs_path_switch_pending;

    /* Whether the NG-RAN node of the PDU session said, in the MBS Support Indicator, that it supports multicast reception in RRC_INACTIVE
     * state (the value of the indicator is multicast_supported_with_reception_in_RRC_inactive). Basis: 3GPP TS 23.247 V19.3.0, clause 6.17. */
    bool mbs_ngran_rrc_inactive;
} smf_sess_t;

/* The Priority Level of the ARP of an MBS QoS flow that the AF gave none for: the NG-RAN node is told this one (ngap-build.c) and so
 * is an NF Service Consumer of the context (mbs-ctxsubsc.c); the flow can pre-empt none and is not pre-emptable. */
#define SMF_MBS_DEFAULT_ARP_PRIORITY_LEVEL 8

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
    /* The MBS Session-AMBR in bit/s of a non-GBR flow, else 0. The MB-UPF enforces it on the QER of the flow when this is
     * the only non-GBR flow of the session, and on one QER that the PDRs of all the non-GBR flows name when there are two
     * or more (ambr_shared, smf_mbs_qos_flows_set_session_ambr()). */
    uint64_t session_ambr;
    bool ambr_shared;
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
    /* The other QoS parameters of the flow that NG-RAN takes in the 5QI descriptor (TS 38.413 clauses 9.3.1.28 and
     * 9.3.1.18): the Priority Level, the Averaging Window (of a GBR flow) and the Maximum Data Burst Volume that differ
     * from those of the 5QI, and, for a dynamically assigned 5QI, its MBS QoS Characteristics */
    bool has_priority_level;
    uint8_t priority_level;
    bool has_aver_window;
    uint16_t aver_window;
    bool has_max_data_burst_vol;
    uint32_t max_data_burst_vol;     /* bytes, up to 2000000 */
    bool dynamic_5qi;
    bool delay_critical;
    uint16_t packet_delay_budget;   /* ms */
    uint8_t per_scalar;             /* the packet error rate is per_scalar x 10^-per_exponent */
    uint8_t per_exponent;
} smf_mbs_qos_flow_t;

void smf_mbs_qos_flow_free(smf_mbs_qos_flow_t *flow);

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
    uint16_t set_id;            /* the AMF Set ID is 10 bits, TS 29.571 V19.8.0 clause 5.3.2 (AmfSetId) */
    uint8_t region_id;          /* the AMF Region ID is 8 bits */
    bool has_plmn;              /* the PLMN of the first GUAMI of the profile */
    ogs_plmn_id_t plmn_id;
} smf_mbs_amf_set_t;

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

    /* The Create of the entry was sent to an AMF that serves this TAI of the MBS service area, one that no other AMF of
     * the session served (TS 23.247 V19.3.0 clause 7.3.1 step 2: the AMF(s) are discovered from the MBS service area). */
    bool has_tai;
    ogs_5gs_tai_t tai;

    /* The MB-SMF sent the ContextRelease of the entry because the AMF serves none of the TAIs of the new MBS service area and has not answered
     * yet: the AMF is not sent a ContextUpdate, nor a second release, and it does not serve a TAI of the area for the session (TS 23.247
     * V19.3.0 clause 7.3.3). */
    bool releasing;
} smf_mbs_amf_t;

/* An N3mb DL tunnel of an NG-RAN node that wants the session by unicast transport (TS 23.247 V18.8.0 cl. 7.3.1 step
 * 7: "N3mb DL Tunnel Info and corresponding NG-RAN ID"), and the MBS Unicast Parameters ID it has at the MB-UPF. */
typedef struct smf_mbs_dl_tunnel_s {
    ogs_lnode_t lnode;

    char *ran_id;               /* the NG-RAN node: its GlobalRanNodeId as the AMF sent it (JSON text) */
    uint32_t amf_id;            /* the entry of the AMF that gave the tunnel (0: not known) */
    int mb_upf;                 /* the MB-UPF that sends to it: 0 the session's own, n the n-th leg (smf_mbs_leg_t) */
    ogs_ip_t addr;              /* transport layer address of the tunnel */
    uint32_t teid;
    uint16_t unicast_params_id; /* MBS Unicast Parameters ID, from 1 */
} smf_mbs_dl_tunnel_t;

/* The N19mb DL tunnel of a UPF that receives the data of a multicast MBS session for the PDU sessions it serves (5GC Individual MBS
 * traffic delivery): the one tunnel per UPF that the UPF allocated and the SMF gave to the MB-SMF. The UPF is named by its PFCP node,
 * a pointer that is only compared. */
typedef struct smf_mbs_n19mb_upf_s {
    ogs_lnode_t lnode;

    const ogs_pfcp_node_t *node;
    ogs_ip_t addr;
    uint32_t teid;
    bool started;               /* the MB-SMF was asked to send the MBS session data to it */
} smf_mbs_n19mb_upf_t;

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
    int not_found_answers;          /* the 404 answers without a cause that tells the subscription is gone, in a row */
} smf_mbs_subsc_t;

/* A subscription to the events of a multicast MBS session context (ContextStatusSubscribe), the resource
 * /mbs-sessions/contexts/subscriptions/{subscriptionId}. It is about the MBS session (its TMGI or SSM), so for a location
 * dependent session it covers all its parts.
 * Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.9.2. */
#define SMF_MBS_CTX_EVENT(type) ((uint32_t)1 << (type))
typedef struct smf_mbs_ctx_subsc_s {
    ogs_lnode_t lnode;

    char *id;                       /* subscriptionId */
    bool has_tmgi;
    ogs_tmgi_t tmgi;                /* mbs_service_id is a copy */
    bool has_ssm;
    ogs_ssm_t ssm;
    uint32_t events;                /* SMF_MBS_CTX_EVENT(OpenAPI_context_status_event_type_e) of the events subscribed */
    uint32_t one_time;              /* the events of that mask subscribed with the ONE_TIME reporting mode */
    char *notify_uri;
    char *notify_correlation_id;
    char *expiry_time;              /* DateTime, NULL for none */
    char *nf_instance_id;           /* of the subscribing NF */
    ogs_sbi_client_t *client;       /* of the notification URI */
} smf_mbs_ctx_subsc_t;

/* What the N3mb DL tunnels of an MBS session changed by, for the MB-UPF to be told (one entry for each NG-RAN node
 * whose tunnel came, went or changed). */
typedef struct smf_mbs_tunnel_change_s {
    bool has_add;               /* a tunnel to give the MB-UPF */
    ogs_ip_t add_addr;
    uint32_t add_teid;
    uint16_t add_id;            /* its MBS Unicast Parameters ID */
    bool has_remove;            /* a tunnel to take from the MB-UPF */
    uint16_t remove_id;
    int mb_upf;                 /* the MB-UPF that is told: 0 the session's own, n the n-th leg (smf_mbs_leg_t) */
} smf_mbs_tunnel_change_t;

#define SMF_MBS_MAX_TUNNEL_CHANGES 16   /* more than the n2MbsSmInfoList of one answer holds (1..10) */
typedef struct smf_mbs_tunnel_changes_s {
    int count;
    smf_mbs_tunnel_change_t change[SMF_MBS_MAX_TUNNEL_CHANGES];
} smf_mbs_tunnel_changes_t;

/*
 * Another MB-UPF of an MBS session (a leg): the session has one MB-UPF in the fields of smf_mbs_sess_t that carry its N4mb
 * session (pfcp_node, smf_n4mb_seid, upf_n4mb_seid, c_teid, upf_n3mb_addr, ll_ssm, ingress_tun_addr), and a leg for each MB-UPF
 * that the MB-SMF found besides it to cover the whole MBS service area. The rules of the PFCP session (PDRs, FARs, QERs, URRs) are
 * the session's: every MB-UPF is given the same ones. While a message of a leg is handled or built, the leg is swapped into the
 * fields of the session (smf_mbs_sess_leg_enter()), so that the code of the N4mb session of the session serves every MB-UPF.
 * Basis: 3GPP TS 29.571 V19.8.0, clause 5.9.4.6.
 */
typedef struct smf_mbs_leg_s {
    ogs_lnode_t lnode;

    ogs_5gs_tai_t *tai;         /* the tracking areas of the MBS service area that the MB-UPF serves */
    int num_tai;

    /* the N4mb state of the MB-UPF: the fields of smf_mbs_sess_t of the same names */
    ogs_pfcp_node_t *pfcp_node;
    ogs_pool_id_t *smf_n4mb_seid_node;
    uint64_t smf_n4mb_seid;
    uint64_t upf_n4mb_seid;
    uint32_t c_teid;
    ogs_sockaddr_t *upf_n3mb_addr;
    ogs_sockaddr_t *upf_n3mb_addr6;
    ogs_ssm_t ll_ssm;
    bool ingress_tun_addr_req;
    ogs_sockaddr_t *ingress_tun_addr;

    /* the state that the PFCP rules of the session have at the MB-UPF: the Apply Action of the FARs (the FARs are the session's, and
     * they have the Apply Action of the MB-UPF in hand), and the restoration of its PFCP session with the N3mb DL tunnel changes that
     * wait for it */
    uint16_t apply_action;
    bool restoring;
    bool relocating;
    smf_mbs_tunnel_changes_t deferred_tunnel_changes;

    /* not swapped: the MB-UPF was taken for the MBS service area of an Update that waits for its answer to the establishment (added), or
     * serves nothing of the area any more and its N4mb session is being deleted (releasing) */
    bool added;
    bool releasing;

    /* not swapped: the SEID of the leg, in the memory the SEID table reads it from */
    uint64_t seid_key;
} smf_mbs_leg_t;

typedef struct smf_mbs_sess_s {
    ogs_lnode_t lnode;      /* A node of list_t */

    ogs_sbi_object_t sbi;
    ogs_pool_id_t id;

    uint32_t index;         /* An index of this node */
    char *mbs_session_ref;  /* mbsSessionRef */

    ogs_mbs_session_id_t mbs_session_id;
    // expiration_time is stored in TMGI
    ogs_tmgi_t *tmgi;
    bool tmgi_allocated;
    bool tmgi_alloc_req;    /* the TMGI was allocated for the TMGI allocation request of the Create */
    ogs_ssm_t *ssm;
    char *service_type;

    /* The AMFs the broadcast MBS session context was asked of (TS 23.247 V18.8.0 cl. 7.3.1 step 7: "The MB-SMF
     * stores the AMF(s) which responds success in the MBS Session Context as the downstream nodes."). An entry
     * has an mbs_context_ref once its AMF answered the Namf_MBSBroadcast ContextCreate with "201 Created". */
    ogs_list_t amf_list;
    uint32_t next_amf_id;

    /* The TAI of the MBS service area that the AMF of the next ContextCreate is discovered for (smf_mbs_sess_create_more_contexts()),
     * and the TAIs for which no AMF was found: they are not asked for again. */
    bool has_create_tai;
    ogs_5gs_tai_t create_tai;
    /* The NF instance ID of the AMF that the ContextCreate that is being sent goes to, when the MB-SMF chose the AMF from the NF
     * profiles it holds (smf_mbs_sess_select_amfs()); NULL while the AMF is discovered at the NRF. Only valid while the sender runs. */
    const char *create_instance_id;
#define SMF_MBS_MAX_UNSERVED_TAIS 32
    ogs_5gs_tai_t unserved_tai[SMF_MBS_MAX_UNSERVED_TAIS];
    int num_unserved_tais;

    /* The broadcast context of the session is to be created again: the AMF that held it is gone. Cleared when an AMF
     * answers the ContextCreate with 201 Created. */
    bool broadcast_context_pending;

    /* every AMF that holds a context has reported the start complete: the session has started */
    bool started;

    /* The NG-RAN nodes that established shared delivery of a multicast session and the AMFs they did it through (list
     * of smf_mbs_shared_node_t); empty for a broadcast session, whose AMFs are in amf_list */
    ogs_list_t shared_node_list;

    /* the N3mb DL tunnels the NG-RANs gave (unicast transport between the MB-UPF and the NG-RAN) */
    ogs_list_t dl_tunnel_list;
    uint16_t next_dl_tunnel_id;

    /* the N19mb DL tunnels of the UPFs that receive the session for the PDU sessions that joined it (list of smf_mbs_n19mb_upf_t) */
    ogs_list_t n19mb_upf_list;

    /* the security context of a multicast MBS session (MSK, MTK and their identifiers), as the MBSF gave it; NULL for none */
    OpenAPI_mbs_security_context_t *security_context;

    // Multicast specific
    OpenAPI_mbs_session_activity_status_e activity_status;
    /* The multicast MBS session is inactive because the MB-UPF reported user plane inactivity: its FARs buffer with NOCP,
     * and the MB-UPF's DL data report activates it again (TS 29.244 V19.6.0 clause 5.34.2.4). False for one that the AF
     * deactivated, whose FARs drop. */
    bool dl_data_activation;
    /* The MB-SMF told the MB-UPF to delete the DL N3mb and N19mb F-TEIDs it holds at the deactivation (the DETEID flag); the stored
     * tunnels (dl_tunnel_list) are provisioned again at the activation (TS 29.244 V19.6.0 clause 5.34.2.4). */
    bool dl_fteids_deleted;
    /* The last SMF that was subscribed to the context of the multicast MBS session unsubscribed, and the session uses multicast transport
     * over N6mb: the MB-UPF was told to stop forwarding its data until an SMF subscribes again (TS 23.247 V19.3.0 clause 7.2.2.2 step 12). */
    bool no_smf_subscribed;
    const char *state;

    ogs_pfcp_sess_t pfcp;   /* PFCP session context */
    /* The QER with the MBS Session-AMBR as Maximum Bitrate, which the PDRs of all the non-GBR flows name next to their own
     * QER; NULL unless the session has two or more non-GBR flows and an MBS Session-AMBR (TS 29.244 V19.6.0 clause 7.5.2.5) */
    ogs_pfcp_qer_t *shared_qer;

    ogs_pool_id_t *smf_n4mb_seid_node; /* A node of SMF-N4mb-SEID */
    uint64_t smf_n4mb_seid; /* SMF N4mb SEID is derived from NODE */
    uint64_t smf_n4mb_seid_key; /* the memory the SEID table reads the SMF N4mb SEID of the session from */
    uint64_t upf_n4mb_seid; /* UPF N4mb SEID is received from Peer */

    uint32_t c_teid; /* C-TEID */

    ogs_sockaddr_t *upf_n3mb_addr; /* UPF N3mb IPv4 */
    ogs_sockaddr_t *upf_n3mb_addr6; /* UPF N3mb IPv6 */

    ogs_ssm_t ll_ssm; /* lower layer SSM N3mb IPv4/IPv6 */

    ogs_pfcp_node_t *pfcp_node;

    /* The MB-UPFs besides the one of the session (smf_mbs_leg_t, mbs-legs.c), the one whose N4mb state is in the fields of the session
     * while a message of it is handled (NULL: the session's own), and the answers that are due: the N4mb Session Establishment Requests
     * of the Create (the consumer is answered when the last one is), whether one of them failed, and the stream of the consumer; the N4mb
     * Session Deletion Requests (the session is released when the last one is answered). */
    ogs_list_t leg_list;
    smf_mbs_leg_t *leg;
    int est_pending;
    bool est_failed;
    ogs_pool_id_t est_stream_id;
    int del_pending;

    /* An Update whose MBS service area needs MB-UPFs that the session has not (smf_mbs_sess_legs_add_for_area()) waits for the answers of
     * their N4mb Session Establishments: how many are due, whether one was refused, and the Update as its patch items in JSON and the
     * stream of the consumer */
    int add_pending;
    bool add_failed;
    bool legs_added;        /* MB-UPFs were taken for an Update that has not been applied: the MB-UPFs are reselected when it is or is not */
    char *add_patch_json;
    ogs_pool_id_t add_patch_stream_id;

    char *dnn;

    /* MBS start time and MBS termination time of the Create request (DateTime), echoed in the representation */
    char *start_time;
    char *termination_time;

    /* S_NSSAI, set when the Create request carried one (has_s_nssai) */
    bool has_s_nssai;
    ogs_s_nssai_t s_nssai;

    /* MBS UDP Tunnel */
    bool ingress_tun_addr_req;
    ogs_sockaddr_t *ingress_tun_addr;

    /* Service Areas. mbs_service_area is the area the session runs with: the requested one reduced to the
     * coverage of this MB-SMF when it was not entirely covered (service_area_reduced), see
     * smf_mbs_service_area_reduce(). */
    ogs_mbs_service_area_t *mbs_service_area;
    bool service_area_reduced;

    /* The session has an entry in the mbsSessionList of the MbSmfInfo of the MB-SMF profile (see mbs-nrf.h); the MB-SMF then
     * updates the profile when the session or the service area of this part of it goes (TS 23.247 V19.3.0 clause 7.1.2). */
    bool nrf_listed;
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
    bool pcf_closing;           /* the association is deleted because the session ended without a Release request */
    ogs_pool_id_t pcf_stream_id;
    ogs_timer_t *pcf_timer;
    int pcf_serial;
    /* the builder of the request in flight and whether it has data of its own, and the redirections of it followed (src/smf/mbs-pcf.c) */
    ogs_sbi_request_t *(*pcf_build)(struct smf_mbs_sess_s *mbs_sess, void *data);
    bool pcf_build_has_data;
    int pcf_redirects;
    char *pcf_patch_json;       /* the Update waiting for the answer of the PCF: its patch items, as a JSON array */
    char *pcf_report_json;      /* the MbsErrorReport that waits to be sent to the PCF, as JSON */
    char *pcf_report_sent;      /* the one that is in flight */
    ogs_list_t retained_list;    /* smf_mbs_retained_t (src/smf/mbs-retained.c): the removals of QoS flows that an MB-UPF has not taken yet */
    struct smf_mbs_pcc_s *pcc;  /* the MBS PCC rules of the MBS Policy Decision of the PCF (src/smf/mbs-pcc.c), NULL for none */

    /* The charging session of the MBS session at the CHF (src/smf/mbs-chf.c), NULL when MBS charging does not use a CHF */
    struct smf_mbs_chf_s *chf;

    /* contactPcfInd of the last Update (TS 29.532 V18.6.0 cl. 5.3.2.3.1) */
    bool has_contact_pcf_ind;
    bool contact_pcf_ind;

    /* TS 29.532 MbsSession.mbsFsaIdList, parsed from the Create/Update request -- see
     * smf_nmbsmf_handle_mbs_session_create()'s own comment for what this closes. */
    ogs_list_t mbs_fsa_id_list;

    /* The features of the Nmbsmf_MBSSession API negotiated by the Create request (mbs-features.h): the ones the consumer
     * indicated in supportedFeatures and this MB-SMF supports; 0 when it indicated none */
    uint64_t supported_features;

    /* TS 29.532 MbsSession.nrRedCapUeInfo of a broadcast session, from the Create request or the last Update */
    smf_mbs_nr_red_cap_e nr_red_cap_ue_info;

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

    /* BUG FIX: confirmed live this session -- MBSF's own delete-cascade sends up to three duplicate
     * Nmbsmf_MBSSession Release requests for the exact same distribution session (same URL,
     * same timestamp), which made smf_nmbsmf_handle_mbs_session_release() fire the AMF/UPF release
     * requests below multiple times concurrently for the same still-live session object, and appears to
     * have caused SMF to segfault (confirmed via dmesg). This flag makes that handler idempotent: once
     * the real release chain has been triggered once for a session, any further duplicate release
     * request is a safe no-op instead of re-entering the release logic on a session that may already be
     * mid-teardown (or already freed, by the time a duplicate call is dispatched). */
    bool release_triggered;

    /* What the usage reports of the MB-UPF added up to (TS 29.244 clause 5.34.2.5): the reports taken in and the
     * volume of MBS data they measured, in octets; kept as data (no CHF client) */
    uint32_t usage_reports;
    uint64_t usage_total_volume;
    uint64_t usage_downlink_volume;

    /* The PFCP session of the MBS session is being restored at the MB-UPF after an MB-UPF restart (TS 23.527 V18.6.0
     * clause 8.2.2): the establishment request carries the MBS RESTI flag and what the session used before. */
    bool restoring;
    /* The PFCP session of the MBS session is being established at an alternative MB-UPF after the MB-UPF that served
     * it failed (TS 23.527 V18.6.0 clause 8.2.3): new addresses are asked for, and the DL tunnels are given. */
    bool relocating;
    /* the N3mb DL tunnel changes that came while the restoration was pending, for the MB-UPF to be given once the
     * PFCP session is restored (smf_mbs_sess_send_tunnel_changes()) */
    smf_mbs_tunnel_changes_t deferred_tunnel_changes;

    /* Not 0: the session is the stand-in of the context of a multicast MBS session that another MB-SMF holds (smf_mbs_ctx_cons_t, its
     * pool ID is this): it is in no list and no hash table of this SMF, and has what the 5GC Individual MBS traffic delivery works on
     * (mbs-indiv.h): the TMGI, the multicast QoS flows, the transport address, the PDU sessions that joined, the UPFs' tunnels. */
    ogs_pool_id_t cons_id;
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
/* The UE is removed from the multicast MBS sessions that the PDU session joined (the PDU session stays) */
void smf_sess_leave_mbs_sessions(smf_sess_t *sess);
/* The UE attached in E-UTRAN: its PDU sessions in 5GC leave the multicast MBS sessions (they stay) */
void smf_ue_leave_mbs_sessions_of_5gs_sessions(smf_ue_t *smf_ue);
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

void smf_sess_create_indirect_data_forwarding(smf_sess_t *sess);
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
/* The same for a PDU session whose IPv4 address and parameters came from a DHCPv4 server (dhcp4-client.h): its DNS servers and MTU */
int smf_pco_build_sess(smf_sess_t *sess, uint8_t *pco_buf, uint8_t *buffer, int length);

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
bool smf_mbs_accepts_foreign_tmgi(void);
/* The room of the profile at the NRF: the range of the PLMN of the MB-SMF, and a range for each TMGI of another PLMN (at most 8) */
#define SMF_MBS_MAX_ASSOCIATED_TMGI     7
/*
 * The configuration smf.mbsAssociatedTmgi, one TMGI per call: six hexadecimal digits (the MBS Service ID, in the PLMN of the MB-SMF), or
 * the PLMN (5 or 6 digits), a dash and the MBS Service ID. False is returned for any other text, a TMGI that is set already and a
 * list that is full.
 */
bool smf_mbs_associated_tmgi_configure(const char *text);
void smf_mbs_associated_tmgi_reset(void);
/* Whether \p tmgi is one of those TMGIs (the MBS Service ID without regard to the case, and the PLMN) */
bool smf_mbs_tmgi_is_associated(const ogs_tmgi_t *tmgi);
/* The \p index-th TMGI of the list: its PLMN (that of the MB-SMF when the entry names none; false if it has none) and MBS Service ID */
bool smf_mbs_associated_tmgi_at(int index, ogs_plmn_id_t *plmn_id, uint32_t *mbs_service_id);
bool smf_mbs_tmgi_validity_configure(const char *value);
int smf_mbs_tmgi_validity(void);
/* Adds a TMGI that another MB-SMF allocated, as received in a Create request, to the TMGIs of this MB-SMF (it has no
 * expiration time here). Returns NULL, with nothing added, when the MBS Service ID is not six hexadecimal digits or
 * the pool of TMGIs is full; \p invalid says which. */
ogs_tmgi_t *smf_tmgi_add_foreign(const ogs_tmgi_t *received, bool *invalid);
ogs_tmgi_t *smf_tmgi_allocate(char *expiration_time);
char *smf_tmgi_pick_mbs_service_id(
        ogs_list_t *tmgi_list, const ogs_plmn_id_t *plmn_id, uint32_t start);
int smf_tmgi_reclaim_expired(void);
void smf_tmgi_deallocate(ogs_tmgi_t *tmgi);
void smf_tmgi_deallocate_all(void);
ogs_tmgi_t *smf_tmgi_find_by_tmgi(ogs_tmgi_t *tmgi_to_find);
bool smf_tmgi_is_expired(ogs_tmgi_t *tmgi);

/* Why smf_mbs_sess_create() returned NULL. */
typedef enum smf_mbs_sess_create_result_e {
    SMF_MBS_SESS_CREATE_OK = 0,
    SMF_MBS_SESS_CREATE_POOL_FULL,                      /* no free MBS session: not a collision */
    SMF_MBS_SESS_CREATE_ALREADY_CREATED,                /* the MBS session already exists */
    SMF_MBS_SESS_CREATE_OVERLAPPING_MBS_SERVICE_AREA,   /* its area overlaps that of a session with the same ID */
    SMF_MBS_SESS_CREATE_NO_AREA_SESSION_ID,             /* the MBS session has all those of this MB-SMF */
    SMF_MBS_SESS_CREATE_SSM_OF_OTHER_AREA,              /* the SSM of a part of the location dependent MBS session in another area */
} smf_mbs_sess_create_result_e;

ogs_sockaddr_t smf_pfcp_node_addr(ogs_pfcp_node_t *node);
smf_mbs_sess_t *smf_mbs_sess_create(ogs_tmgi_t *tmgi, bool tmgi_allocated_for_mbs_session, ogs_ssm_t *ssm, const char *service_type,
                                    ogs_mbs_service_area_t *mbs_service_area, ogs_ext_mbs_service_area_t *ext_mbs_service_area,
                                    bool location_dependent, smf_mbs_sess_create_result_e *result);
void smf_mbs_sess_release(smf_mbs_sess_t *smf_mbs_sess);
void smf_mbs_sess_keep_tmgi(smf_mbs_sess_t *smf_mbs_sess);

smf_mbs_sess_t *smf_mbs_sess_find_by_id(ogs_pool_id_t id);
/* The stand-in of the context of another MB-SMF (cons_id of the session), and its end */
smf_mbs_sess_t *smf_mbs_sess_stand_in_add(ogs_pool_id_t cons_id);
void smf_mbs_sess_stand_in_remove(smf_mbs_sess_t *stand_in);
smf_mbs_sess_t *smf_mbs_sess_find_by_mbs_session_ref(char *mbs_session_ref);
smf_mbs_sess_t *smf_mbs_sess_find_by_seid(uint64_t seid);
/* A SEID of the SMF for another N4mb session of \p mbs_sess (the session of a leg, mbs-legs.h): found by smf_mbs_sess_find_by_seid() */
uint64_t smf_mbs_sess_seid_new(smf_mbs_sess_t *mbs_sess, ogs_pool_id_t **node, uint64_t *key);
void smf_mbs_sess_seid_free(ogs_pool_id_t *node, uint64_t seid);
smf_mbs_sess_t *smf_mbs_sess_find_by_tmgi(ogs_tmgi_t *tmgi_to_find);
smf_mbs_amf_t *smf_mbs_sess_amf_add(smf_mbs_sess_t *mbs_sess);
smf_mbs_amf_t *smf_mbs_sess_amf_find(smf_mbs_sess_t *mbs_sess, uint32_t id);
void smf_mbs_sess_amf_remove(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf);

/*
 * The AMFs of a broadcast MBS session by the TAIs of its MBS service area (src/smf/mbs-amf-area.c; TS 23.247 V19.3.0
 * clauses 7.3.1 and 7.3.3: the MB-SMF discovers the AMF(s) from the MBS service area and sends the ContextCreate to each of
 * them). The AMFs whose NF profiles the MB-SMF holds and that support the MBS broadcast service are selected for the TAIs of
 * the area together and their Creates go out in parallel; a TAI that no such profile lists is asked of the AMF that the NRF
 * discovers for it: the first Create is for the first TAI of the area; once its AMF has answered, the TAIs that no AMF of the
 * session serves are asked of another AMF, one Create at a time.
 */

/* The first TAI of the MBS service area of \p mbs_sess (the TAI list, then the NCGI TAI list); false when it has none */
bool smf_mbs_sess_first_area_tai(const smf_mbs_sess_t *mbs_sess, ogs_5gs_tai_t *tai);

/* The AMF that a ContextCreate is sent to, chosen from the NF profiles that the MB-SMF holds: the NF instance ID, and the first TAI
 * of the area that the AMF is chosen for */
#define SMF_MBS_MAX_AMF_CHOICES 16
typedef struct smf_mbs_amf_choice_s {
    const char *instance_id;
    bool has_tai;
    ogs_5gs_tai_t tai;
} smf_mbs_amf_choice_t;

/* Chooses AMFs for the TAIs of the MBS service area of \p mbs_sess that no AMF of the session serves and that were not found an
 * AMF for: registered AMF instances whose NF profile offers the Namf_MBSBroadcast service and lists the TAI (a profile with no TAI
 * serves any), the one that serves most of the TAIs that are left first, until every TAI that has a profile is served, at most
 * \p max. Fills \p choice and returns the number of AMFs. None is chosen while a Create that was discovered for a TAI waits for
 * its answer. */
int smf_mbs_sess_select_amfs(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_choice_t *choice, int max);

/* Sends the ContextCreate of a session that has no context: to every AMF that smf_mbs_sess_select_amfs() chooses, all at once
 * (mbs_sess->create_instance_id while each sender runs); when it chooses none, to the AMF discovered for the first TAI of the
 * area. Returns OGS_OK when a Create was sent. */
int smf_mbs_sess_send_creates(smf_mbs_sess_t *mbs_sess);

/* A TAI of the MBS service area that no AMF of the session serves and that was not found an AMF for. False while an entry is
 * waiting for the answer of a Create that was discovered for a TAI, when the session has no entry, and when it has no such TAI. An entry serves a TAI when
 * the NF profile of its AMF lists it (a profile with no TAI serves any), or when nothing is known of the AMF. */
bool smf_mbs_sess_uncovered_tai(smf_mbs_sess_t *mbs_sess, ogs_5gs_tai_t *tai);

/* No AMF is to be asked for \p tai any more */
void smf_mbs_sess_note_unserved_tai(smf_mbs_sess_t *mbs_sess, const ogs_5gs_tai_t *tai);

/* Sends the ContextCreates of the TAIs that no AMF of the session serves: to the AMFs that smf_mbs_sess_select_amfs() chooses, all at
 * once, and then, for a TAI that no known profile lists, the Create for the TAI that smf_mbs_sess_uncovered_tai() gives
 * (mbs_sess->create_tai while the sender runs). A Create that cannot be sent leaves its TAI without an AMF and the next one is
 * asked for. Returns the number of Creates sent, 0 when none was needed. */
int smf_mbs_sess_create_more_contexts(smf_mbs_sess_t *mbs_sess);

/* The MBS service area of \p mbs_sess changed: the TAIs that were left without an AMF are asked for again, and the TAIs of the
 * new area that no AMF of the session serves are asked of the AMF that serves them. */
void smf_mbs_sess_area_changed(smf_mbs_sess_t *mbs_sess);

/* The AMF of the entry \p amf answered its ContextCreate with 201 Created, and the entry is bound to its instance: a TAI that
 * its profile does not list stays without an AMF, and the next TAI that no AMF serves is asked for. */
void smf_mbs_amf_create_answered(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf);

/* Whether the Create of \p amf is for a TAI that the AMFs that answered do not serve: the session has a context in another AMF */
bool smf_mbs_amf_create_is_additional(const smf_mbs_sess_t *mbs_sess, const smf_mbs_amf_t *amf);

/* The Create of \p amf failed (refused, or no answer): the entry is dropped; a Create for another TAI leaves that TAI without
 * an AMF and the session goes on, the first Create is asked for again as smf_mbs_context_create_failed() says. */
void smf_mbs_amf_create_failed(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf);

/* The ContextCreate sender of the MB-SMF (src/smf/mbs-restore.c; a test replaces it) */
int smf_mbs_context_create_send(smf_mbs_sess_t *mbs_sess);

/* The MBS service area of \p mbs_sess changed: the ContextRelease goes to each AMF of the session whose context is bound to an AMF that serves
 * none of the TAIs of the new area (the NF profile of the AMF lists TAIs and none is one of the area), and the entry is marked releasing; the
 * entry is dropped when the AMF answers. An area that has no TAI, an AMF whose profile lists no TAI, and an entry bound to no known instance
 * are not released. Returns the number of releases sent. Call it before the ContextUpdate goes to the other AMFs. */
int smf_mbs_sess_release_amfs_outside_area(smf_mbs_sess_t *mbs_sess);

/* The ContextRelease sender of the MB-SMF (src/smf/mbs-restore.c; a test replaces it) */
int smf_mbs_context_release_send(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf);
/* The ContextRelease sender, replaceable for a test that has no SBI (NULL: the real one) */
void smf_mbs_set_context_release_sender(int (*sender)(smf_mbs_sess_t *, smf_mbs_amf_t *));
/* The N3mb DL tunnel of an NG-RAN node: made, or replaced when the node gave another one; *changed tells whether
 * it is new or another one. */
smf_mbs_dl_tunnel_t *smf_mbs_sess_dl_tunnel_set(smf_mbs_sess_t *mbs_sess, const char *ran_id,
        const ogs_ip_t *addr, uint32_t teid, bool *changed);
smf_mbs_dl_tunnel_t *smf_mbs_sess_dl_tunnel_find(smf_mbs_sess_t *mbs_sess, const char *ran_id);
/* Whether a tunnel before \p tunnel in the list of the session has the same MBS Unicast Parameters ID: NG-RAN nodes that
 * share a common user plane entity give the same tunnel, which the MB-UPF has once, under one ID. */
bool smf_mbs_sess_dl_tunnel_id_given_before(smf_mbs_sess_t *mbs_sess, const smf_mbs_dl_tunnel_t *tunnel);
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
/* Whether the areaSessionId of a request is a Uint16 (TS 29.571 V19.8.0 clause 5.9.2) */
bool smf_mbs_area_session_id_is_valid(int area_session_id);
/* Whether the MBS session is the one of the NID of a request: always when the request has none (\p nid NULL) */
bool smf_mbs_sess_has_nid(const smf_mbs_sess_t *mbs_sess, const char *nid);
/* Whether the MBS session (a part of a location dependent session too) has the TMGI \p tmgi */
bool smf_mbs_sess_has_tmgi(smf_mbs_sess_t *mbs_sess, ogs_tmgi_t *tmgi);
/* The next part of the location dependent MBS session \p mbs_sess after \p part (the first one when \p part is NULL): the
 * other sessions of its TMGI and NID, one that is being released left out. NULL when there is no more, or when the
 * session is not location dependent. */
smf_mbs_sess_t *smf_mbs_sess_next_part(const smf_mbs_sess_t *mbs_sess, smf_mbs_sess_t *part);
/* The part of a location dependent MBS session of \p tmgi whose MBS service area covers the TAI \p tai or the NR cell
 * \p cgi (TS 23.247 V19.3.0 clause 7.2.4.2.1); NULL when none does */
smf_mbs_sess_t *smf_mbs_sess_find_by_tmgi_and_location(ogs_tmgi_t *tmgi, const ogs_5gs_tai_t *tai,
        const ogs_nr_cgi_t *cgi);
/* Whether the TAI or the NR cell lies in the MBS service area (its TAIs and its cells) */
bool smf_mbs_service_area_covers(const ogs_mbs_service_area_t *area, const ogs_5gs_tai_t *tai, const ogs_nr_cgi_t *cgi);
/* The MBS session of \p tmgi (the part, for a location dependent one) that the PDU session \p sess_id joined */
/* Whether \p area overlaps the MBS service area of another part of the location dependent MBS session of \p mbs_sess */
bool smf_mbs_sess_area_overlaps_another_part(smf_mbs_sess_t *mbs_sess, const ogs_mbs_service_area_t *area);
smf_mbs_sess_t *smf_mbs_sess_find_joined_by_tmgi(ogs_tmgi_t *tmgi, ogs_pool_id_t sess_id);
/* Returns false when no MB-UPF is configured */
/* Whether a PFCP peer is associated, the MB-UPFs of the MB-SMF being its PFCP peers */
bool smf_mbs_upf_any_associated(void);
bool smf_mbs_sess_select_upf(smf_mbs_sess_t *mbs_sess);

/*
 * The MB-UPFs that together serve the MBS service area of the session, where no single one does: each part is an MB-UPF (a PFCP node) and
 * the tracking areas of the area that it is to serve. Every tracking area of the area (the TAIs, and the TAI of each cell list) is in at most
 * one part, because an AMF of an AMF set must receive one MBS Session Information Request Transfer only; a tracking area that no MB-UPF serves
 * is in no part (\p uncovered counts them). A node that has neither TACs nor NR cells in its configuration serves any tracking area.
 * Basis: 3GPP TS 29.571 V19.8.0, clause 5.9.4.6, NOTE 2.
 */
#define SMF_MBS_MAX_UPF_PARTS 16
typedef struct smf_mbs_upf_part_s {
    ogs_pfcp_node_t *node;
    int num_unit;           /* the tracking areas of the part */
    const ogs_tai_t **tai;  /* the TAI of each, valid as long as the service area is */
} smf_mbs_upf_part_t;

/* Whether the MB-UPF \p node can serve the tracking area \p tai: its TAC is among the node's, or the node has none in its configuration */
bool smf_mbs_node_serves_5gs_tai(const ogs_pfcp_node_t *node, const ogs_5gs_tai_t *tai);

/* Fills \p parts (at most \p max) and returns their number: the MB-UPF that serves the most of the tracking areas that no part has, again and
 * again (among those that serve the DNN of the session, when some do); so 1 when a single MB-UPF serves the whole area, 0 when the
 * session has no service area or no node serves any of it. Free the parts with smf_mbs_upf_parts_free(). */
int smf_mbs_sess_select_upf_cover(const smf_mbs_sess_t *mbs_sess, smf_mbs_upf_part_t *parts, int max, int *uncovered);
/* The same for the MBS service area \p area, which is not the one of the session yet: the one that an Update gives it. The MB-UPF that the
 * session has (the one in the fields of the session, no leg in hand) is the first part when it serves any of the area. */
int smf_mbs_sess_select_upf_cover_of_area(const smf_mbs_sess_t *mbs_sess, const ogs_mbs_service_area_t *area,
        smf_mbs_upf_part_t *parts, int max, int *uncovered);
void smf_mbs_upf_parts_free(smf_mbs_upf_part_t *parts, int num);

smf_mbs_subsc_t *smf_mbs_subsc_add(smf_mbs_sess_t *mbs_sess, uint32_t events, const char *notify_uri,
        const char *notify_correlation_id, const char *expiry_time, const char *nf_instance_id);
smf_mbs_subsc_t *smf_mbs_subsc_find_by_id(const char *id);
void smf_mbs_subsc_remove(smf_mbs_subsc_t *subsc);
void smf_mbs_subsc_remove_all(smf_mbs_sess_t *mbs_sess);
/* Whether the subscription is past the expiry time, "after which the subscription becomes invalid" */
bool smf_mbs_subsc_is_expired(const smf_mbs_subsc_t *subsc);
/* Sets the notification URI (and its client); false if it is not a URI a client can be made for */
bool smf_mbs_subsc_set_notify_uri(smf_mbs_subsc_t *subsc, const char *notify_uri);

/* The subscriptions to the events of a multicast MBS session context. \p tmgi or \p ssm, whichever the request gave,
 * names the MBS session (the TMGI is copied). Returns NULL, with nothing added, when \p notify_uri is not a URI to notify. */
smf_mbs_ctx_subsc_t *smf_mbs_ctx_subsc_add(const ogs_tmgi_t *tmgi, const ogs_ssm_t *ssm, uint32_t events,
        uint32_t one_time, const char *notify_uri, const char *notify_correlation_id, const char *expiry_time,
        const char *nf_instance_id);
smf_mbs_ctx_subsc_t *smf_mbs_ctx_subsc_find_by_id(const char *id);
void smf_mbs_ctx_subsc_remove(smf_mbs_ctx_subsc_t *subsc);
bool smf_mbs_ctx_subsc_is_expired(const smf_mbs_ctx_subsc_t *subsc);
bool smf_mbs_ctx_subsc_set_notify_uri(smf_mbs_ctx_subsc_t *subsc, const char *notify_uri);
/* Whether \p mbs_sess is (a part of) the MBS session the subscription is about */
bool smf_mbs_ctx_subsc_is_about(const smf_mbs_ctx_subsc_t *subsc, const smf_mbs_sess_t *mbs_sess);
/* The MBS session of the SSM \p ssm (the first part of it for a location dependent one), NULL when none */
smf_mbs_sess_t *smf_mbs_sess_find_by_ssm(const ogs_ssm_t *ssm);
/* Provisions the user plane of the session: a PDR, a FAR and a QER for each MBS QoS flow. Returns false, with
 * nothing provisioned, when no MB-UPF is configured (the session has no pfcp_node then) or there are more flows than the
 * QERs of a PFCP session (OGS_MAX_NUM_OF_QER). */
bool smf_mbs_sess_create_mbs_data_forwarding(smf_mbs_sess_t *mbs_sess);

/* Gives the MBS Session-AMBR \p ambr to the non-GBR flows of \p flows, for the MB-UPF to enforce: on the QER of the flow
 * when there is one non-GBR flow, on a QER that the PDRs of all of them name when there are more. */
void smf_mbs_qos_flows_set_session_ambr(ogs_list_t *flows, uint64_t ambr);
/* The QERs that the user plane rules of \p flows need: one for each flow and one more for the Session-AMBR of two or more
 * non-GBR flows. A PFCP session holds OGS_MAX_NUM_OF_QER QERs. */
int smf_mbs_qos_flows_num_qers(const ogs_list_t *flows);

/* Whether the QERs of \p new_flows fit a PFCP session: the QERs that the session holds now (the flows that go are taken
 * out after the new ones are made, and the QER of the Session-AMBR with them) and those that come are in it together for one
 * message. A session that the MB-UPF does not know yet (\p announced false) has no flows that go. */
bool smf_mbs_sess_flows_fit(smf_mbs_sess_t *mbs_sess, ogs_list_t *new_flows, bool announced);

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
    bool updated_mbr_removed[OGS_MAX_NUM_OF_PDR];   /* the QER had a Maximum Bitrate that is gone */
    bool updated_gbr_removed[OGS_MAX_NUM_OF_PDR];   /* the QER had a Guaranteed Bitrate that is gone */
    bool qos_changed;       /* a flow that stays has other QoS parameters (5QI, ARP, bit rates, Averaging Window...) */
    int num_modified;       /* those flows */
    uint8_t modified_qfi[OGS_MAX_NUM_OF_PDR];
    /* The QER of the Session-AMBR that the PDRs of two or more non-GBR flows name (smf_mbs_sess_t.shared_qer): created,
     * with another Maximum Bitrate, or the identifier of the one that is gone (0 for none) */
    bool shared_qer_created;
    bool shared_qer_updated;
    uint32_t shared_qer_removed_id;
    /* The PDRs of flows that stay whose list of QERs is another one (a PDR that is added has its list in its Create PDR) */
    int num_requalified;
    ogs_pfcp_pdr_t *requalified[OGS_MAX_NUM_OF_PDR];
} smf_mbs_flow_change_t;

bool smf_mbs_sess_replace_flows(smf_mbs_sess_t *mbs_sess, ogs_list_t *new_flows, smf_mbs_flow_change_t *change);

/* The first of two replacements of the flows that one change takes when the flows that go and those that come do not fit one N4mb
 * message (smf_mbs_sess_flows_fit()) but \p new_flows fit alone: the flows of \p new_flows that the session has stay (with their
 * new parameters) and the others go, as the change \p first says; \p new_flows is not touched, and replacing the flows by it then
 * adds those that come. Returns false, changing nothing, when the first part cannot be made. */
bool smf_mbs_sess_split_flows(smf_mbs_sess_t *mbs_sess, ogs_list_t *new_flows, smf_mbs_flow_change_t *first);

bool smf_context_have_matching_mbs_session_id(smf_mbs_sess_t *mbs_session);

/* Whether \p area names no TAI and no cell */
bool smf_mbs_service_area_is_empty(const ogs_mbs_service_area_t *area);
/* Whether \p area concerns an NG-RAN node that supports MBS in the \p num tracking areas \p tais: a TAI of the area, or the TAI of
 * a cell it names, is one of them. An area that is an NR NTN intended service area only is not told apart by the MB-SMF
 * (TS 29.571 clause 5.9.4.4: it is transferred transparently), so it concerns every node. */
bool smf_mbs_service_area_concerns_tais(const ogs_mbs_service_area_t *area, const ogs_5gs_tai_t *tais, int num);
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
