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

#ifndef AMF_CONTEXT_H
#define AMF_CONTEXT_H

#include "ogs-app.h"
#include "ogs-sbi.h"
#include "ogs-sctp.h"
#include "ogs-ngap.h"
#include "ogs-nas-5gs.h"

#include "amf-sm.h"
#include "timer.h"
#include "metrics.h"

#ifdef __cplusplus
extern "C" {
#endif

extern int __amf_log_domain;
extern int __gmm_log_domain;

#undef OGS_LOG_DOMAIN
#define OGS_LOG_DOMAIN __amf_log_domain

/*
 * The Additional ULI of a UE that is served by an MBSR: the NR CGI and the TAI that the IAB-donor-CU gives in the User
 * Location Information of the N2 message (TS 23.501 V19.9.0 clause 5.35A.6). Not present when the message does not give it.
 */
typedef struct amf_additional_uli_s {
    bool            present;
    ogs_5gs_tai_t   tai;
    ogs_nr_cgi_t    cgi;
} amf_additional_uli_t;

typedef struct ran_ue_s ran_ue_t;

/* The most CAG Identifiers of a cell that are kept (maxnoofCAGSperCell of TS 38.413) */
#define AMF_MAX_NUM_OF_CELL_CAG_ID 64

typedef struct amf_ue_s amf_ue_t;

typedef uint32_t amf_m_tmsi_t;

typedef enum {
    UE_CONTEXT_INITIAL_STATE = 0,
    UE_CONTEXT_TRANSFER_OLD_AMF_STATE,
    UE_CONTEXT_TRANSFER_NEW_AMF_STATE,
    REGISTRATION_STATUS_UPDATE_OLD_AMF_STATE,
    REGISTRATION_STATUS_UPDATE_NEW_AMF_STATE,
} amf_ue_context_transfer_state_t;

typedef struct amf_context_s {
    /* Served GUAMI */
    int num_of_served_guami;
    ogs_guami_t served_guami[OGS_MAX_NUM_OF_SERVED_GUAMI];

    /* Served TAI */
    int num_of_served_tai;
    struct {
        ogs_5gs_tai0_list_t list0;
        ogs_5gs_tai1_list_t list1;
        ogs_5gs_tai2_list_t list2;
    } served_tai[OGS_MAX_NUM_OF_SUPPORTED_TA];

    /* PLMN Support */
    int num_of_plmn_support;
    struct {
        ogs_plmn_id_t plmn_id;
        int num_of_s_nssai;
        ogs_s_nssai_t s_nssai[OGS_MAX_NUM_OF_SLICE_SUPPORT];
    } plmn_support[OGS_MAX_NUM_OF_PLMN];

    /* Access Control */
    int             default_reject_cause;
    int             num_of_access_control;
    struct {
        int reject_cause;
        ogs_plmn_id_t plmn_id;
    } access_control[OGS_MAX_NUM_OF_PLMN];

    /* defined in 'nas_ies.h'
     * #define NAS_SECURITY_ALGORITHMS_EIA0        0
     * #define NAS_SECURITY_ALGORITHMS_128_EEA1    1
     * #define NAS_SECURITY_ALGORITHMS_128_EEA2    2
     * #define NAS_SECURITY_ALGORITHMS_128_EEA3    3 */
    int             num_of_ciphering_order;
    uint8_t         ciphering_order[OGS_MAX_NUM_OF_ALGORITHM];
    /* defined in 'nas_ies.h'
     * #define NAS_SECURITY_ALGORITHMS_EIA0        0
     * #define NAS_SECURITY_ALGORITHMS_128_EIA1    1
     * #define NAS_SECURITY_ALGORITHMS_128_EIA1    2
     * #define NAS_SECURITY_ALGORITHMS_128_EIA3    3 */
    int             num_of_integrity_order;
    uint8_t         integrity_order[OGS_MAX_NUM_OF_ALGORITHM];

    /* Network Name */    
    ogs_nas_network_name_t short_name;  /* Network short name */
    ogs_nas_network_name_t full_name;   /* Network Full Name */

    /* AMF Name */
    const char *amf_name;

    /* NGSetupResponse */
    uint8_t         relative_capacity;

    /* amf.mbs.report_required_release: report a release that an NG-RAN asked for to the MB-SMF in an operationEvents
     * attribute (TS 29.518 V18.14.0 cl. 5.6.2.5: "based on operator's policy, the AMF may: report ..."); false
     * unless configured. */
    bool            mbs_report_required_release;

    /* amf.mbs.restoration: how a Broadcast MBS session is restored in an NG-RAN that restarts or that gets into
     * service to serve a TAI of its service area (TS 23.527 V18.6.0 cl. 8.3.2: "may be restored by the AMF as specified
     * in clause 8.3.2.2 or by the MB-SMF as specified in clause 8.3.2.3"; cl. 8.3.1: "Restoration procedures for NG-RAN
     * failure with or without restart are optional to support."). None unless configured. */
    enum {
        AMF_MBS_RESTORATION_NONE = 0,
        AMF_MBS_RESTORATION_BY_AMF,
        AMF_MBS_RESTORATION_BY_MBSMF,
    }               mbs_restoration;

    /* amf.mbs.reestablish_after: seconds after which the AMF sets a Broadcast MBS session up again in an NG-RAN that
     * asked for its release (TS 29.518 V18.14.0 cl. 5.6.2.5: "attempt to re-establish the MBS session after some
     * operator configurable time in these NG-RANs by performing the Broadcast MBS session restoration by AMF procedure
     * specified in clause 8.3.2.2 of TS 23.527"). No document gives a value: without the key the AMF does not
     * re-establish. */
    bool            mbs_reestablish;
    uint32_t        mbs_reestablish_after;

    /* amf.mbs.report_ng_ran_failure: report an NG-RAN whose association is lost to the MB-SMF for each Broadcast MBS
     * session it served (TS 23.527 V18.6.0 cl. 8.3.3, optional to support); false unless configured. */
    bool            mbs_report_ng_ran_failure;

    /* amf.mbs.n2_failure_list_in_response: the failures of the NG-RAN nodes of an N2MessageTransfer request that the AMF knows when it
     * answers 200 OK are the failureList of the answer, not notified besides (TS 29.518 V19.8.0 cl. 5.7.2.2 allows either); false
     * unless configured: the failures are notified. */
    bool            mbs_n2_failure_list_in_response;

    /* amf.mbs.gnb_ids_without_mbs: the gNB IDs of the NG-RAN nodes that do not support MBS, by configuration. A multicast
     * session reaches the UEs that these nodes serve by a Paging message for each UE instead of a Multicast Group Paging
     * (TS 23.247 V19.3.0, clause 7.2.5.2). NG Setup does not say whether a node supports MBS, so none unless configured. */
#define AMF_MAX_NUM_OF_GNB_WITHOUT_MBS 256
    uint32_t        mbs_gnb_id_without_mbs[AMF_MAX_NUM_OF_GNB_WITHOUT_MBS];
    int             mbs_num_of_gnb_without_mbs;

    /* amf.mbs.paging_strategy: the paging strategies for the multicast MBS sessions, by the most demanding 5QI and ARP of the
     * session that the request of the EnableGroupReachability gives; the first entry that matches the request is the strategy.
     * Basis: 3GPP TS 23.247 V19.3.0, clause 6.12. */
#define AMF_MAX_NUM_OF_MBS_PAGING_STRATEGY 16
#define AMF_MAX_NUM_OF_MBS_PAGING_MATCH 16
    struct amf_mbs_paging_strategy_s {
        int         num_of_five_qi;                 /* 0: any 5QI */
        uint16_t    five_qi[AMF_MAX_NUM_OF_MBS_PAGING_MATCH];
        int         num_of_arp_priority_level;      /* 0: any priority level of the ARP */
        uint8_t     arp_priority_level[AMF_MAX_NUM_OF_MBS_PAGING_MATCH];
        uint32_t    retransmissions;                /* further pagings after the first, each after \p interval */
        uint32_t    interval;                       /* seconds */
        uint8_t     paging_priority;                /* 1 to 8: the Paging Priority of the Paging of a UE; 0: none */
    } mbs_paging_strategy[AMF_MAX_NUM_OF_MBS_PAGING_STRATEGY];
    int             mbs_num_of_paging_strategy;

    /* amf.mbsr: the operator configuration of the MBSR authorization (TS 23.501 V19.9.0 cl. 5.35A.4); the defaults are
     * set in amf_context_init(). */
    struct {
        /* whether the AMF tells the NG-RAN nodes, in the NG SETUP RESPONSE, that it supports the mobile IAB (false unless
         * configured) */
        bool        supported;
        /* how the MBSR is told that its authorization changed: UE Configuration Update (default) or Deregistration */
        enum {
            AMF_MBSR_UPDATE_BY_CONFIGURATION_UPDATE = 0,
            AMF_MBSR_UPDATE_BY_DEREGISTRATION,
        } update;
        /* whether the PLMN allows an MBSR-UE that is not authorized as MBSR to be registered, and to remain registered */
        bool        register_not_authorized;
        /* the 5GMM cause of the Registration Reject, and of the Deregistration without re-registration required, for
         * an MBSR-UE that the PLMN does not allow */
        int         reject_cause;
        /* seconds that the AMF waits for the NG-RAN node to complete the operation for a non-authorized MBSR before it
         * deregisters the MBSR */
        int         deregistration_delay;
        /* amf.mbsr.area_code: the TAIs that an Area Code of the mbsrLocationAreas of mbsrOperationAllowed is interpreted
         * into; no document says where the interpretation comes from, so none unless configured.
         * Basis: 3GPP TS 23.502 V19.10.0, clause 5.2.3.3.1. */
#define AMF_MAX_NUM_OF_MBSR_AREA_CODE   32
#define AMF_MAX_LEN_OF_MBSR_AREA_CODE   64
#define AMF_MAX_NUM_OF_MBSR_AREA_TAI    64
        int         num_of_area_code;
        struct {
            char            code[AMF_MAX_LEN_OF_MBSR_AREA_CODE + 1];
            int             num_of_tai;
            ogs_5gs_tai_t   tai[AMF_MAX_NUM_OF_MBSR_AREA_TAI];
        } area_code[AMF_MAX_NUM_OF_MBSR_AREA_CODE];
        /* whether the AMF considers the Additional ULI of a UE served by an MBSR when it determines the presence of the
         * UE in an Area Of Interest; the clause makes it optional, so true unless configured.
         * Basis: 3GPP TS 23.502 V19.10.0, clause D.1. */
        bool        additional_uli;
        /* amf.mbsr.oam_dnn: the DNN of the PDU session that provides OAM access to an MBSR; empty (none) unless configured. No
         * document says how the AMF knows which PDU session of an MBSR gives OAM access.
         * Basis: 3GPP TS 23.501 V19.9.0, clause 5.35A.4. */
        char        oam_dnn[OGS_MAX_DNN_LEN + 1];
    } mbsr;

    /*
     * Registration with AMF re-allocation (TS 23.502 V19.10.0 clause 4.2.2.2.3).
     *
     * accept: amf.reroute.accept, this AMF is a target AMF: it registers a default notification subscription for the
     *         N1_MESSAGES notification type and the 5GMM N1 message class at the NRF (TS 29.518 V19.8.0 clause
     *         5.2.2.3.5.2), and continues the Registration of a UE with the Registration Request that an initial AMF
     *         forwards with Namf_Communication_N1MessageNotify.
     * nssf:   amf.reroute.nssf, this AMF is an initial AMF: when it cannot serve the S-NSSAI(s) of the Requested NSSAI that
     *         the subscription permits, it asks the NSSF (Nnssf_NSSelection_Get) and forwards the Registration Request to a
     *         target AMF of the AMF Set that the NSSF names.
     * No document gives a value of either, so both are false unless configured.
     */
    struct {
        bool        accept;
        bool        nssf;
    } reroute;

    /* Generator for unique identification */
    uint64_t        amf_ue_ngap_id; /* amf_ue_ngap_id generator */

    ogs_list_t      gnb_list;       /* GNB NGAP Client List */
    ogs_list_t      amf_ue_list;

    ogs_hash_t      *gnb_addr_hash; /* hash table for GNB Address */
    ogs_hash_t      *gnb_id_hash;   /* hash table for GNB-ID */
    ogs_hash_t      *guti_ue_hash;  /* hash table (GUTI : AMF_UE) */
    ogs_hash_t      *suci_hash;     /* hash table (SUCI) */
    ogs_hash_t      *supi_hash;     /* hash table (SUPI) */

    uint16_t        ngap_port;      /* Default NGAP Port */

    ogs_list_t      ngap_list;      /* AMF NGAP IPv4 Server List */
    ogs_list_t      ngap_list6;     /* AMF NGAP IPv6 Server List */

    struct {
        struct {
            ogs_time_t value;       /* Timer Value(Seconds) */
        } t3502, t3512;
    } time;

    ogs_list_t      amf_mbs_context_list;
    ogs_list_t      amf_mbs_multicast_gnb_context_list;
    ogs_list_t      amf_mbs_comm_pending_list;  /* amf_mbs_comm_pending_t */
    ogs_list_t      amf_mbs_comm_transfer_list; /* amf_mbs_comm_transfer_t */

} amf_context_t;

/* A pending UE reachability notification: which MBS session, and where to report it. */
typedef struct amf_mbs_reachability_s {
    ogs_lnode_t         lnode;

    ogs_tmgi_t          tmgi;       /* mbs_service_id is owned here */
    char                *notify_uri;
    ogs_sbi_client_t    *client;
} amf_mbs_reachability_t;

typedef struct amf_gnb_s {
    ogs_lnode_t     lnode;

    ogs_pool_id_t   id;

    ogs_fsm_t       sm;         /* A state machine */

    bool            gnb_id_presence;
    uint32_t        gnb_id;     /* gNB_ID received from gNB */
    uint8_t         gnb_id_length; /* gNB-ID BIT STRING length(22..32) */
    /* Optional human-readable RAN node name from the NGSetupRequest
     * RANNodeName IE (NGAP id_RANNodeName).  Empty string when the gNB
     * doesn't include the IE.  Capped at 64 octets to match the typical
     * deployment use of short identifiers; the spec PrintableString
     * upper bound is 150 but real-world names are short. */
    char            ran_node_name[64];
    uint8_t         gnb_id_buf[4];      /* gNB ID bit string of the NG Setup Request, as received */
    uint8_t         gnb_id_bit_length;  /* its length in bits (22 to 32) */
    ogs_plmn_id_t   plmn_id;    /* gNB PLMN-ID received from gNB */
    ogs_sctp_sock_t sctp;       /* SCTP socket */

    struct {
        bool ng_setup_success;  /* gNB NGAP Setup complete successfuly */
    } state;

    int             max_num_of_ostreams;/* SCTP Max num of outbound streams */
    uint16_t        ostream_id;         /* gnb_ostream_id generator */

    int             num_of_supported_ta_list;
    struct {
        ogs_uint24_t tac;
        int num_of_bplmn_list;
        struct {
            ogs_plmn_id_t plmn_id;
            int num_of_s_nssai;
            ogs_s_nssai_t s_nssai[OGS_MAX_NUM_OF_SLICE_SUPPORT];
        } bplmn_list[OGS_MAX_NUM_OF_BPLMN];
    } supported_ta_list[OGS_MAX_NUM_OF_SUPPORTED_TA];

    OpenAPI_rat_type_e rat_type;

    ogs_pkbuf_t     *ng_reset_ack; /* Reset message */

    ogs_list_t      ran_ue_list;

} amf_gnb_t;

struct ran_ue_s {
    ogs_lnode_t     lnode;
    uint32_t        index;
    ogs_pool_id_t   id;

    /* UE identity */
#define INVALID_UE_NGAP_ID 0xffffffffffffffffULL /* Initial value of ran_ue_ngap_id */
    uint64_t        ran_ue_ngap_id; /* RAN-UE-NGAP-ID received from RAN */
#define MAX_AMF_UE_NGAP_ID 0xffffffffffULL
    uint64_t        amf_ue_ngap_id; /* AMF-UE-NGAP-ID received from AMF */

    uint16_t        gnb_ostream_id; /* SCTP output stream id for eNB */

    /* UE context */
    bool            ue_context_requested;
    bool            initial_context_setup_request_sent;

    /* The NG-RAN node sent the Mobile IAB Node Indication of this NG connection (the UE is a mobile IAB-MT, an MBSR) */
    bool            mobile_iab_node;

    /* The AMF name of the initial AMF that forwarded the Registration Request to this AMF with Namf_Communication_N1MessageNotify:
     * the first message of this AMF to the NG-RAN node carries it in the Old AMF IE, then it is cleared. NULL when none.
     * Basis: 3GPP TS 23.502 V19.10.0, clause 4.2.2.2.3. */
    char            *initial_amf_name;

#define CONTEXT_SETUP_ESTABLISHED(__aMF) \
    CM_CONNECTED(__aMF) && \
    (ran_ue_find_by_id((__aMF)->ran_ue_id)-> \
     initial_context_setup_response_received == true)
    bool            initial_context_setup_response_received;
    bool            ue_ambr_sent;
    /* The 5G-TMSI of the Core Network Assistance Information for RRC
     * INACTIVE given to the NG-RAN node, if given */
    bool            cn_assist_info_sent;
    uint32_t        cn_assist_info_m_tmsi;

    /* Handover Info */
    ogs_pool_id_t   source_ue_id;
    ogs_pool_id_t   target_ue_id;

    /* Use amf_ue->nr_tai, amf_ue->nr_cgi.
     * Do not access ran_ue->saved.tai ran_ue->saved.nr_cgi.
     * 
     * Save TAI and CGI. And then, this will copy 'amf_ue_t' context later */
    struct {
        ogs_5gs_tai_t   nr_tai;
        ogs_nr_cgi_t    nr_cgi;
        uint8_t         nr_cgi_gnb_id_length;
        amf_additional_uli_t additional_uli;
        /* CAG Identifier(s) of the cell, from the NPN Access Information IE of the Initial UE Message (none: the cell is
         * not a CAG cell) */
        int             num_of_cag_id;
        uint32_t        cag_id[AMF_MAX_NUM_OF_CELL_CAG_ID];
    } saved;

    /* NG Holding timer for removing this context */
    ogs_timer_t     *t_ng_holding;

    /* Store by UE Context Release Command
     * Retrieve by UE Context Release Complete */
#define NGAP_UE_CTX_REL_INVALID_ACTION                      0
#define NGAP_UE_CTX_REL_NG_CONTEXT_REMOVE                   1
#define NGAP_UE_CTX_REL_NG_REMOVE_AND_UNLINK                2
#define NGAP_UE_CTX_REL_UE_CONTEXT_REMOVE                   3
#define NGAP_UE_CTX_REL_NG_HANDOVER_COMPLETE                4
#define NGAP_UE_CTX_REL_NG_HANDOVER_CANCEL                  5
#define NGAP_UE_CTX_REL_NG_HANDOVER_FAILURE                 6
    uint8_t         ue_ctx_rel_action;

    bool            part_of_ng_reset_requested;

    struct {
        uint16_t    activated; /* Activated PSI Mask */
    } psimask;

    /* UEContextReleaseRequest or InitialContextSetupFailure */
    struct {
        NGAP_Cause_PR group;
        long cause;
    } deactivation;

    /* Related Context */
    ogs_pool_id_t   gnb_id;
    ogs_pool_id_t   amf_ue_id;
}; 

typedef struct amf_ue_memento_s {
    /* UE security capability info: supported security features. */
    ogs_nas_ue_security_capability_t ue_security_capability;
    /* UE network capability info: supported network features. */
    ogs_nas_ue_network_capability_t ue_network_capability;

    /* Random challenge value */
    uint8_t rand[OGS_RAND_LEN];
    /* Authentication token */
    uint8_t autn[OGS_AUTN_LEN];
    /* Expected auth response. */
    uint8_t xres_star[OGS_MAX_RES_LEN];

    /* NAS backoff parameter value. */
    uint8_t abba[OGS_NAS_MAX_ABBA_LEN];
    uint8_t abba_len;

    /* Hash of XRES*. */
    uint8_t hxres_star[OGS_MAX_RES_LEN];
    /* Key for AMF derived from NAS key. */
    uint8_t kamf[OGS_SHA256_DIGEST_SIZE];

    /* Integrity and ciphering keys */
    uint8_t knas_int[OGS_SHA256_DIGEST_SIZE/2];
    uint8_t knas_enc[OGS_SHA256_DIGEST_SIZE/2];
    /* Downlink counter */
    uint32_t dl_count;
    /* Uplink counter (24-bit stored in uint32_t) */
    uint32_t ul_count;
    /* gNB key derived from kasme */
    uint8_t kgnb[OGS_SHA256_DIGEST_SIZE];

    /*
     * Next Hop Channing Counter
     *
     * Note that the "nhcc" field is not included in the backup
     * because it is a transient counter used only during next-hop key
     * derivation. In our design, only the persistent keying material
     * and related values that are required to recreate the security context
     * are backed up. The nhcc value is recalculated or updated dynamically
     * when the next hop key is derived (e.g. via ogs_kdf_nh_enb()),
     * so it is not necessary to store it in the backup.
     *
     * If there is a requirement to preserve the exact nhcc value across state
     * transitions, you could add it to the backup structure, but typically
     * it is treated as a computed, temporary value that can be reinitialized
     * safely without compromising the security context.
     * struct {
     *   ED2(uint8_t nhcc_spare:5;,
     *   uint8_t nhcc:3;)
     * };
     */

    /* Next hop key */
    uint8_t         nh[OGS_SHA256_DIGEST_SIZE];

    /* Selected algorithms (set by UDM/subscription) */
    uint8_t         selected_enc_algorithm;
    uint8_t         selected_int_algorithm;
} amf_ue_memento_t;

struct amf_ue_s {
    ogs_sbi_object_t sbi;
    ogs_pool_id_t id;

    ogs_fsm_t sm;

    struct {
        uint8_t message_type; /* Type of last specific NAS message received */
        int access_type; /* 3GPP or Non-3GPP */

        struct {
        ED3(uint8_t tsc:1;,
            uint8_t ksi:3;,
            uint8_t spare:4;)
        } amf, ue;

        ogs_nas_5gs_registration_type_t registration;
        ogs_nas_de_registration_type_t de_registration;

        struct {
        ED4(uint8_t uplink_data_status:1;,
            uint8_t pdu_session_status:1;,
            uint8_t allowed_pdu_session_status:1;,
            uint8_t reserved:5;)
        } present;

    } __attribute__ ((packed)) nas;

    /* UE identity */
#define AMF_UE_HAVE_SUCI(__aMF) \
    ((__aMF) && ((__aMF)->suci))
#define AMF_UE_HAVE_SUPI(__aMF) \
    ((__aMF) && ((__aMF)->supi))
    char            *suci; /* TS33.501 : SUCI */
    char            *supi; /* TS33.501 : SUPI */
    ogs_nas_5gs_mobile_identity_suci_t nas_mobile_identity_suci;

    /* Home PLMN ID */
    ogs_plmn_id_t   home_plmn_id;

    char            *pei;
    uint8_t         masked_imeisv[OGS_MAX_IMEISV_LEN];
    int             masked_imeisv_len;
    char            imeisv_bcd[OGS_MAX_IMEISV_BCD_LEN+1];
    ogs_nas_mobile_identity_imeisv_t nas_mobile_identity_imeisv;

    int             num_of_msisdn;
    char            *msisdn[OGS_MAX_NUM_OF_MSISDN];

    /* MBSR: mbsrOperationAllowed of the Access and Mobility Subscription data (TS 29.503 clause 6.1.6.2.103), and
     * whether the UE has indicated itself as a mobile IAB node on its NG connection (node) */
    struct {
        bool allowed;
        bool restricted;    /* with location or time information, evaluated by amf_ue_mbsr_authorization() */
        bool node;
        int indicated;      /* the MBSRAI that the UE has last been told (AMF_MBSR_*) */
        bool tell_ran;      /* the DOWNLINK NAS TRANSPORT that is built carries the status to the NG-RAN node too */
        bool deregistering; /* the NG-RAN node has been told of the new status and the AMF waits to deregister the MBSR */
        bool dereg_given;   /* a Network-initiated Deregistration that waits for the NG-RAN node has its reason and cause (below) */
        OpenAPI_deregistration_reason_e dereg_reason;
        ogs_nas_5gmm_cause_t dereg_cause;
        OpenAPI_mbsr_operation_allowed_t *operation_allowed; /* the data as the subscription (or the old AMF) gave them */
    } mbsr;

    /* Registration with AMF re-allocation, the initial AMF: the Registration Request of the UE as the AMF received it
     * (kept only when amf.reroute.nssf is set), the one that is forwarded to the target AMF */
    ogs_pkbuf_t     *registration_request;
    int             registration_state; /* the state of the Registration that waits for the NSSF */

    struct {
        amf_m_tmsi_t *m_tmsi;
        ogs_nas_5gs_guti_t guti;
    } current, next;

    /* UE context transfer and Registration status update */
    ogs_nas_5gs_guti_t old_guti;
    amf_ue_context_transfer_state_t amf_ue_context_transfer_state;
    OpenAPI_list_t *to_release_session_list;

    /* UE Info */
    ogs_guami_t     *guami;
    uint16_t        gnb_ostream_id;
    ogs_5gs_tai_t   nr_tai;
    ogs_nr_cgi_t    nr_cgi;
    uint8_t         nr_cgi_gnb_id_length;
    amf_additional_uli_t additional_uli;    /* of the last N2 message that gave the User Location Information */
    ogs_time_t      ue_location_timestamp;
    ogs_plmn_id_t   last_visited_plmn_id;
    ogs_nas_ue_usage_setting_t ue_usage_setting;

    /* 5GS DRX parameters accepted for the UE, TS 24.501 V19.8.0 clause 9.11.3.2A */
#define AMF_UE_HAS_DRX(__aMF) \
    ((__aMF)->drx.value >= 1 && (__aMF)->drx.value <= 4)
    struct {
        bool requested;             /* in the last Registration Request */
        uint8_t value;              /* 1 to 4: 32 to 256 radio frames; 0: none */
    } drx;

    struct {
        int num_of_s_nssai;
        ogs_nas_s_nssai_ie_t s_nssai[OGS_MAX_NUM_OF_SLICE];
    } requested_nssai, allowed_nssai;

    struct {
        int num_of_s_nssai;
        ogs_nas_rejected_s_nssai_t s_nssai[OGS_MAX_NUM_OF_SLICE];
    } rejected_nssai;

    /* PCF sends the RESPONSE
     * of [POST] /npcf-am-polocy-control/v1/policies */
#define PCF_AM_POLICY_ASSOCIATED(__aMF) \
    ((__aMF) && ((__aMF)->policy_association.id))
#define PCF_AM_POLICY_CLEAR(__aMF) \
    do { \
        ogs_assert((__aMF)); \
        if ((__aMF)->policy_association.resource_uri) \
            ogs_free((__aMF)->policy_association.resource_uri); \
        (__aMF)->policy_association.resource_uri = NULL; \
        if ((__aMF)->policy_association.id) \
            ogs_free((__aMF)->policy_association.id); \
        (__aMF)->policy_association.id = NULL; \
    } while(0)
#define PCF_AM_POLICY_STORE(__aMF, __rESOURCE_URI, __iD) \
    do { \
        ogs_assert((__aMF)); \
        ogs_assert((__rESOURCE_URI)); \
        ogs_assert((__iD)); \
        PCF_AM_POLICY_CLEAR(__aMF); \
        (__aMF)->policy_association.resource_uri = ogs_strdup(__rESOURCE_URI); \
        ogs_assert((__aMF)->policy_association.resource_uri); \
        (__aMF)->policy_association.id = ogs_strdup(__iD); \
        ogs_assert((__aMF)->policy_association.id); \
    } while(0)
    struct {
        char *resource_uri;
        char *id;
        ogs_sbi_client_t *client;
    } policy_association;

    /* 5GMM Capability */
    struct {
        bool lte_positioning_protocol_capability;
        bool ho_attach;
        bool s1_mode;
        bool closed_access_group;   /* Closed Access Group (CAG) capability, TS 24.501 V19.9.0 clause 9.11.3.1 */
    } gmm_capability;

#define SECURITY_CONTEXT_IS_VALID(__aMF) \
    ((__aMF) && \
    ((__aMF)->security_context_available == 1) && \
     ((__aMF)->mac_failed == 0) && \
     ((__aMF)->nas.ue.ksi != OGS_NAS_KSI_NO_KEY_IS_AVAILABLE))
#define CLEAR_SECURITY_CONTEXT(__aMF) \
    do { \
        ogs_assert((__aMF)); \
        (__aMF)->security_context_available = 0; \
        (__aMF)->mac_failed = 0; \
    } while(0)
    int             security_context_available;
    int             mac_failed;

    /* Authentication synch failure counter */
    uint8_t auth_synch_fail_count;

    /* flag: 1 = allow restoration of context, 0 = disallow */
    bool            can_restore_context;

    /* Memento of context fields */
    amf_ue_memento_t memento;

    /* Security Context */
    ogs_nas_ue_security_capability_t ue_security_capability;
    ogs_nas_ue_network_capability_t ue_network_capability;

    /* Transient Path Switch state */
    bool send_ue_security_capability_in_path_switch_ack;
#define CHECK_5G_AKA_CONFIRMATION(__aMF) \
    ((__aMF) && ((__aMF)->confirmation_for_5g_aka.resource_uri))
#define STORE_5G_AKA_CONFIRMATION(__aMF, __rESOURCE_URI) \
    do { \
        ogs_assert((__aMF)); \
        CLEAR_5G_AKA_CONFIRMATION(__aMF); \
        (__aMF)->confirmation_for_5g_aka.resource_uri = \
            ogs_strdup(__rESOURCE_URI); \
        ogs_assert((__aMF)->confirmation_for_5g_aka.resource_uri); \
    } while(0)
#define CLEAR_5G_AKA_CONFIRMATION(__aMF) \
    do { \
        ogs_assert((__aMF)); \
        if ((__aMF)->confirmation_for_5g_aka.resource_uri) \
            ogs_free((__aMF)->confirmation_for_5g_aka.resource_uri); \
        (__aMF)->confirmation_for_5g_aka.resource_uri = NULL; \
    } while(0)
    struct {
        char *resource_uri;
        ogs_sbi_client_t *client;
    } confirmation_for_5g_aka;
    /* Random challenge value */
    uint8_t         rand[OGS_RAND_LEN];
    /* Authentication token */
    uint8_t         autn[OGS_AUTN_LEN];
    /* Expected auth response. */
    uint8_t         xres_star[OGS_MAX_RES_LEN];

    /* NAS backoff parameter value. */
    uint8_t         abba[OGS_NAS_MAX_ABBA_LEN];
    uint8_t         abba_len;

    /* Hash of XRES*. */
    uint8_t         hxres_star[OGS_MAX_RES_LEN];
    /* Key for AMF derived from NAS key. */
    uint8_t         kamf[OGS_SHA256_DIGEST_SIZE];
    OpenAPI_auth_result_e auth_result;

    /* Integrity and ciphering keys */
    uint8_t         knas_int[OGS_SHA256_DIGEST_SIZE/2];
    uint8_t         knas_enc[OGS_SHA256_DIGEST_SIZE/2];
    /* Downlink counter */
    uint32_t        dl_count;
    /* Uplink counter (24-bit stored in uint32_t) */
    union {
        struct {
        ED3(uint8_t spare;,
            uint16_t overflow;,
            uint8_t sqn;)
        } __attribute__ ((packed));
        uint32_t i32;
    } ul_count;
    /* gNB key derived from kasme */
    uint8_t         kgnb[OGS_SHA256_DIGEST_SIZE];

    struct {
    ED2(uint8_t nhcc_spare:5;,
        uint8_t nhcc:3;) /* Next Hop Channing Counter */
    };
    /* Next hop key */
    uint8_t         nh[OGS_SHA256_DIGEST_SIZE]; /* NH Security Key */

    /* Selected algorithms (set by UDM/subscription) */
    /* defined in 'lib/nas/common/types.h'
     * #define OGS_NAS_SECURITY_ALGORITHMS_NEA0        0
     * #define OGS_NAS_SECURITY_ALGORITHMS_128_NEA1    1
     * #define OGS_NAS_SECURITY_ALGORITHMS_128_NEA2    2
     * #define OGS_NAS_SECURITY_ALGORITHMS_128_NEA3    3 */
    uint8_t         selected_enc_algorithm;
    /* defined in 'lib/nas/common/types.h'
     * #define OGS_NAS_SECURITY_ALGORITHMS_NIA0        0
     * #define OGS_NAS_SECURITY_ALGORITHMS_128_NIA1    1
     * #define OGS_NAS_SECURITY_ALGORITHMS_128_NIA1    2
     * #define OGS_NAS_SECURITY_ALGORITHMS_128_NIA3    3 */
    uint8_t         selected_int_algorithm;

    /* SubscribedInfo */
    ogs_bitrate_t   ue_ambr;
    int num_of_slice;
    OpenAPI_list_t *rat_restrictions;
    ogs_slice_data_t slice[OGS_MAX_NUM_OF_SLICE];

    /* The QMC job of the UE, from the qmcConfigInfo of its Access and Mobility Subscription Data (TS 29.503 V19.7.0
     * table 6.1.6.2.4-1); NULL if it has none. It is given to the NG-RAN node in the QMC Configuration Information
     * IE (see qmc.h). */
    OpenAPI_qmc_config_info_t *qmc_config_info;

    /* The CAG information of the subscription (cagData of the Access and Mobility Subscription Data, TS 29.503 V19.7.0
     * clause 6.1.6.2.36); NULL if the subscription has none. See cag.h. */
    OpenAPI_cag_data_t *cag_data;

    /* The Mobility Restriction List with the Allowed CAG list goes to the NG-RAN node in the next DOWNLINK NAS TRANSPORT (it
     * changed). See cag.h. */
    bool cag_mrl_pending;

    /* The update of the CAG information of the UE (see cag.h) */
    struct {
        /* the time stamp (provisioningTime) of the CAG information that the UE has been given and has not acknowledged yet; the
         * UDM is told when the UE has acknowledged it; NULL if there is none */
        char *ack_provisioning_time;
        /* the NAS signalling connection is released when the UE has acknowledged (a CAG Identifier was removed) */
        bool release_after_update;
        /* what the NG-RAN node was given last in the Mobility Restriction List, to find what a change of the time validity
         * changes: the CAG Identifiers allowed for the serving PLMN and the CAG-only indication */
        bool ran_known;
        bool ran_only;
        int num_of_ran_id;
        uint32_t ran_id[AMF_MAX_NUM_OF_CELL_CAG_ID];
    } cag;

    uint64_t        am_policy_control_features; /* SBI Features */

    /* One entry per multicast MBS session this UE is being paged for, added when the AMF answers
     * Namf_MT EnableGroupReachability with this UE in CM-IDLE and the request carried a
     * reachabilityNotifyUri, removed when the UE becomes CM-CONNECTED and the notification is sent
     * (TS 23.247 cl.7.2.5.2 steps 5 and 6). A list rather than a single entry because two sessions
     * can activate while the same UE is idle. */
    ogs_list_t      mbs_reachability_list;

#define CM_CONNECTED(__aMF) \
    ((__aMF) && \
     ((__aMF)->ran_ue_id >= OGS_MIN_POOL_ID) && \
     ((__aMF)->ran_ue_id <= OGS_MAX_POOL_ID) && \
     (ran_ue_find_by_id((__aMF)->ran_ue_id)))
#define CM_IDLE(__aMF) \
    ((__aMF) && \
     (((__aMF)->ran_ue_id < OGS_MIN_POOL_ID) || \
      ((__aMF)->ran_ue_id > OGS_MAX_POOL_ID) || \
      (ran_ue_find_by_id((__aMF)->ran_ue_id) == NULL)))
    /* NG UE context */
    ogs_pool_id_t   ran_ue_id;

#define HOLDING_NG_CONTEXT(__aMF) \
    do { \
        ran_ue_t *ran_ue_holding = NULL; \
        \
        ran_ue_holding = ran_ue_find_by_id((__aMF)->ran_ue_holding_id); \
        if (ran_ue_holding) { \
            int r; \
            ogs_warn("[%s] Holding NG context already exists", \
                    (__aMF)->suci); \
            ogs_warn("[%s]    RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld]", \
                    (__aMF)->suci, \
                    (long long)ran_ue_holding->ran_ue_ngap_id, \
                    (long long)ran_ue_holding->amf_ue_ngap_id); \
            r = ngap_send_ran_ue_context_release_command( \
                    ran_ue_holding, \
                    NGAP_Cause_PR_nas, NGAP_CauseNas_normal_release, \
                    NGAP_UE_CTX_REL_NG_CONTEXT_REMOVE, 0); \
            ogs_expect(r == OGS_OK); \
        } else if ((__aMF)->ran_ue_holding_id != OGS_INVALID_POOL_ID) { \
            ogs_warn("[%s] Holding NG context has already been removed", \
                    (__aMF)->suci); \
        } \
        (__aMF)->ran_ue_holding_id = OGS_INVALID_POOL_ID; \
        \
        ran_ue_holding = ran_ue_find_by_id((__aMF)->ran_ue_id); \
        if (ran_ue_holding) { \
            ran_ue_holding->amf_ue_id = OGS_INVALID_POOL_ID; \
            \
            ogs_warn("[%s] Holding NG Context", (__aMF)->suci); \
            ogs_warn("[%s]    RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld]", \
                    (__aMF)->suci, \
                    (long long)ran_ue_holding->ran_ue_ngap_id, \
                    (long long)ran_ue_holding->amf_ue_ngap_id); \
            \
            ran_ue_holding->ue_ctx_rel_action = \
                NGAP_UE_CTX_REL_NG_CONTEXT_REMOVE; \
            ogs_timer_start(ran_ue_holding->t_ng_holding, \
                    amf_timer_cfg(AMF_TIMER_NG_HOLDING)->duration); \
            \
            (__aMF)->ran_ue_holding_id = (__aMF)->ran_ue_id; \
        } else \
            ogs_error("[%s] NG Context has already been removed", \
                    (__aMF)->suci); \
    } while(0)
#define CLEAR_NG_CONTEXT(__aMF) \
    do { \
        ran_ue_t *ran_ue_holding = NULL; \
        \
        ran_ue_holding = ran_ue_find_by_id((__aMF)->ran_ue_holding_id); \
        if (ran_ue_holding) { \
            int r; \
            ogs_warn("[%s] Clear NG Context", (__aMF)->suci); \
            ogs_warn("[%s]    RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld]", \
                    (__aMF)->suci, \
                    (long long)ran_ue_holding->ran_ue_ngap_id, \
                    (long long)ran_ue_holding->amf_ue_ngap_id); \
            \
            r = ngap_send_ran_ue_context_release_command( \
                    ran_ue_holding, \
                    NGAP_Cause_PR_nas, NGAP_CauseNas_normal_release, \
                    NGAP_UE_CTX_REL_NG_CONTEXT_REMOVE, 0); \
            ogs_expect(r == OGS_OK); \
            ogs_assert(r != OGS_ERROR); \
        } \
        (__aMF)->ran_ue_holding_id = OGS_INVALID_POOL_ID; \
    } while(0)
    ogs_pool_id_t   ran_ue_holding_id;

#define CLEAR_AMF_UE_ALL_TIMERS(__aMF) \
    do { \
        CLEAR_AMF_UE_TIMER((__aMF)->t3513); \
        CLEAR_AMF_UE_TIMER((__aMF)->t3522); \
        CLEAR_AMF_UE_TIMER((__aMF)->t3550); \
        CLEAR_AMF_UE_TIMER((__aMF)->t3555); \
        CLEAR_AMF_UE_TIMER((__aMF)->t3560); \
        CLEAR_AMF_UE_TIMER((__aMF)->t3570); \
        CLEAR_AMF_UE_TIMER((__aMF)->mobile_reachable); \
        CLEAR_AMF_UE_TIMER((__aMF)->implicit_deregistration); \
        CLEAR_AMF_UE_TIMER((__aMF)->mbsr_deregistration); \
        CLEAR_AMF_UE_TIMER((__aMF)->cag_validity); \
    } while(0);
#define CLEAR_AMF_UE_TIMER(__aMF_UE_TIMER) \
    do { \
        ogs_timer_stop((__aMF_UE_TIMER).timer); \
        if ((__aMF_UE_TIMER).pkbuf) { \
            ogs_pkbuf_free((__aMF_UE_TIMER).pkbuf); \
            (__aMF_UE_TIMER).pkbuf = NULL; \
        } \
        (__aMF_UE_TIMER).retry_count = 0; \
    } while(0);
    struct {
        ogs_pkbuf_t     *pkbuf;
        ogs_timer_t     *timer;
        uint32_t        retry_count;;
    } t3513, t3522, t3550, t3555, t3560, t3570, mobile_reachable, implicit_deregistration, mbsr_deregistration, cag_validity;

    /* UE Radio Capability */
    OCTET_STRING_t  ueRadioCapability;

    /* Handover Info */
    struct {
        NGAP_HandoverType_t type;
        OCTET_STRING_t container;
        NGAP_Cause_PR group;
        long cause;

        /* An MBSR (a mobile IAB-MT) that operates without PDU sessions hands over with a dummy PDU session: its PDU
         * session information goes to the target NG-RAN node and to no SMF. dummy_transfer is the transfer container of
         * the HANDOVER REQUIRED item, dummy_path_switch the PATH SWITCH REQUEST that carried the dummy item. */
        bool dummy_pdu_session;
        NGAP_PDUSessionID_t dummy_psi;
        OCTET_STRING_t dummy_transfer;
        bool dummy_path_switch;

        /* This AMF is the target AMF of an N2 handover with AMF relocation: the Namf_Communication_CreateUEContext
         * request of the source AMF waits for the HANDOVER REQUEST ACKNOWLEDGE of the target NG-RAN node (stream_id
         * is the deferred SBI stream, looked up again with ogs_sbi_stream_find_by_id()), and n2_notify_uri is the
         * callback URI of the source AMF for the N2 Information Notification. */
        struct {
            bool target_amf;
            ogs_pool_id_t stream_id;
            char *n2_notify_uri;
        } relocation;
    } handover;

    /* SubscriptionId of Subscription to Data Change Notification to UDM */
#define UDM_SDM_SUBSCRIBED(__aMF) \
    ((__aMF) && ((__aMF)->data_change_subscription.id))
#define UDM_SDM_CLEAR(__aMF) \
    do { \
        ogs_assert((__aMF)); \
        if ((__aMF)->data_change_subscription.resource_uri) \
            ogs_free((__aMF)->data_change_subscription.resource_uri); \
        (__aMF)->data_change_subscription.resource_uri = NULL; \
        if ((__aMF)->data_change_subscription.id) \
            ogs_free((__aMF)->data_change_subscription.id); \
        (__aMF)->data_change_subscription.id = NULL; \
    } while(0)
#define UDM_SDM_STORE(__aMF, __rESOURCE_URI, __iD) \
    do { \
        ogs_assert((__aMF)); \
        ogs_assert((__rESOURCE_URI)); \
        ogs_assert((__iD)); \
        UDM_SDM_CLEAR(__aMF); \
        (__aMF)->data_change_subscription.resource_uri = \
            ogs_strdup(__rESOURCE_URI); \
        ogs_assert((__aMF)->data_change_subscription.resource_uri); \
        (__aMF)->data_change_subscription.id = ogs_strdup(__iD); \
        ogs_assert((__aMF)->data_change_subscription.id); \
    } while(0)
    struct {
        char *resource_uri;
        char *id;
        ogs_sbi_client_t *client;
    } data_change_subscription;

    struct {
        /*
         * De-Registered Request
         * De-Registered Accept
         */
        bool n1_done;

        /*
         * Nudm_SDM_Unsubscribe
         * PATCH Nudm_UECM/registration/amf-3gpp-access
         * PDU Session Release
         * N4 Release
         * DELETE Nbpsf-management
         * DELETE Npcf-am_policy-control
         */
        bool sbi_done;
    } explict_de_registered;

    ogs_list_t      sess_list;
};

typedef struct amf_sess_s {
    ogs_sbi_object_t sbi;
    ogs_pool_id_t id;

    uint8_t psi;            /* PDU Session Identity */
    uint8_t pti;            /* Procedure Trasaction Identity */
    uint8_t request_type;   /* Request type */

    /*
     * Multi-access PDU session: the AMF holds the state of the user plane resources per access, no traffic is steered.
     * Assumption: the second access is only simulated (owner decision F01/Q14, MA PDU session: NAS and session state only);
     * the 3GPP flag follows the N2 resources, the non-3GPP flag is given by the caller that knows the other access.
     */
    struct {
        bool is_ma;             /* the PDU session was requested as an MA PDU session */
        bool up_3gpp;           /* user plane resources are being established or established over 3GPP access */
        bool up_non_3gpp;       /* user plane resources are being established or established over non-3GPP access */
    } ma;

#define SESSION_CONTEXT_IN_SMF(__sESS)  \
    ((__sESS) && (__sESS)->sm_context_ref)
#define STORE_SESSION_CONTEXT(__sESS, __rESOURCE_URI, __rEF) \
    do { \
        ogs_assert(__sESS); \
        ogs_assert(__rESOURCE_URI); \
        ogs_assert(__rEF); \
        CLEAR_SESSION_CONTEXT(__sESS); \
        (__sESS)->sm_context_resource_uri = ogs_strdup(__rESOURCE_URI); \
        ogs_assert((__sESS)->sm_context_resource_uri); \
        (__sESS)->sm_context_ref = ogs_strdup(__rEF); \
        ogs_assert((__sESS)->sm_context_ref); \
    } while(0);
#define CLEAR_SESSION_CONTEXT(__sESS) \
    do { \
        ogs_assert(__sESS); \
        if ((__sESS)->sm_context_ref) \
            ogs_free((__sESS)->sm_context_ref); \
        (__sESS)->sm_context_ref = NULL; \
        if ((__sESS)->sm_context_resource_uri) \
            ogs_free((__sESS)->sm_context_resource_uri); \
        (__sESS)->sm_context_resource_uri = NULL; \
    } while(0);

    /* SMF sends the RESPONSE
     * of [POST] /nsmf-pdusession/v1/sm-contexts */
    char *sm_context_resource_uri;
    char *sm_context_ref;
    struct {
        ogs_sbi_client_t *client;
    } sm_context;

    bool pdu_session_release_complete_received;
    bool pdu_session_resource_release_response_received;

    /* SMF sends the REQUEST
     * of [POST] /namf-comm/v1/ue-contexts/{supi}/n1-n2-messages */
    ogs_pkbuf_t *pdu_session_establishment_accept;

    /*
     * [AMF]
     *   1. PDUSessionResourceReleaseResponse
     *      REQUEST [POST] /nsmf-pdusession/v1/sm-contexts/{smContextRef}/modify
     *   2. PDU Session release complete
     *      REQUEST [POST] /nsmf-pdusession/v1/sm-contexts/{smContextRef}/modify
     *
     * [SMF]
     *   1. RESPONSE /nsmf-pdusession/v1/sm-contexts/{smContextRef}/modify
     *      sess->n2_released = true;
     *
     *   2. RESPONSE /nsmf-pdusession/v1/sm-contexts/{smContextRef}/modify
     *      sess->n1_released = true;
     *
     *   3. NOTIFY /namf-callback/v1/{supi}/sm-context-status/{psi})
     *      sess->resource_status = OpenAPI_resource_status_RELEASED;
     *
     * if (sess->n1_released == true &&
     *     sess->n2_released == true &&
     *     sess->resource_status == OpenAPI_resource_status_RELEASED) {
     *
     *     REMOVE_SESSION_CONTEXT()
     * }
     */
    OpenAPI_resource_status_e resource_status;
    bool n1_released;
    bool n2_released;

    /*
     * To check if Reactivation Request has been used.
     *
     * During the PFCP recovery process,
     * when a Reactivation Request is sent to PDU session release command,
     * the UE simultaneously sends PDU session release complete and
     * PDU session establishment request.
     *
     * In this case, old_gsm_type is PDU session release command and
     * current_gsm_type is PDU session establishment request.
     */
    uint8_t old_gsm_type, current_gsm_type;

    struct {
        ogs_pkbuf_t *pdu_session_resource_setup_request;
        ogs_pkbuf_t *pdu_session_resource_modification_command;
        ogs_pkbuf_t *path_switch_request_ack;
        ogs_pkbuf_t *handover_request;
        ogs_pkbuf_t *handover_command;
    } transfer;
#define AMF_SESS_STORE_N2_TRANSFER(__sESS, __n2Type, __n2Buf) \
    do { \
        ogs_assert(__sESS); \
        if ((__sESS)->transfer.__n2Type) { \
            amf_ue_t *amf_ue = amf_ue_find_by_id((__sESS)->amf_ue_id); \
            if (amf_ue) \
                ogs_warn("[%s:%d] " \
                        "N2 transfer message duplicated. Overwritten", \
                        amf_ue->supi, (__sESS)->psi); \
            ogs_pkbuf_free((__sESS)->transfer.__n2Type); \
        } \
        (__sESS)->transfer.__n2Type = __n2Buf; \
        ogs_assert((__sESS)->transfer.__n2Type); \
    } while(0);

#define AMF_SESS_CLEAR_N2_TRANSFER(__sESS, __n2Type) \
    do { \
        if ((__sESS)->transfer.__n2Type) \
            ogs_pkbuf_free((__sESS)->transfer.__n2Type); \
        (__sESS)->transfer.__n2Type = NULL; \
    } while(0);

#define AMF_UE_CLEAR_N2_TRANSFER(__aMF, __n2Type) \
    do { \
        amf_sess_t *sess = NULL; \
        ogs_list_for_each(&((__aMF)->sess_list), sess) { \
            AMF_SESS_CLEAR_N2_TRANSFER(sess, __n2Type) \
        } \
    } while(0);

    struct {
        /* Paging Ongoing */
        bool ongoing;
        /* Location in N1N2MessageTransferRspData */
        char *location;
        /* last Received n1-n2-trasfer-failure-notification-uri from SMF */
        char *n1n2_failure_txf_notif_uri;
        /* notification client */
        ogs_sbi_client_t *client;
    } paging;
#define AMF_SESS_STORE_PAGING_INFO(__sESS, __lOCATION, __uRI) \
    do { \
        ogs_assert(__sESS); \
        ogs_assert(__lOCATION); \
        AMF_SESS_CLEAR_PAGING_INFO(__sESS) \
        (__sESS)->paging.ongoing = true; \
        ((__sESS)->paging.location) = ogs_strdup(__lOCATION); \
        ogs_assert((__sESS)->paging.location); \
        if (__uRI) { \
            ((__sESS)->paging.n1n2_failure_txf_notif_uri) = ogs_strdup(__uRI); \
            ogs_assert((__sESS)->paging.n1n2_failure_txf_notif_uri); \
        } \
    } while(0);
#define AMF_SESS_CLEAR_PAGING_INFO(__sESS) \
    do { \
        if ((__sESS)->paging.ongoing == true) { \
            ogs_assert((__sESS)->paging.location); \
            ogs_free((__sESS)->paging.location); \
            ((__sESS)->paging.location) = NULL; \
            if ((__sESS)->paging.n1n2_failure_txf_notif_uri) { \
                ogs_free((__sESS)->paging.n1n2_failure_txf_notif_uri); \
                ((__sESS)->paging.n1n2_failure_txf_notif_uri) = NULL; \
            } \
            ((__sESS)->paging.ongoing) = false; \
        } \
    } while(0);
#define AMF_UE_CLEAR_PAGING_INFO(__aMF) \
    do { \
        amf_sess_t *sess = NULL; \
        ogs_list_for_each(&((__aMF)->sess_list), sess) { \
            AMF_SESS_CLEAR_PAGING_INFO(sess); \
        } \
    } while(0);

    struct {
        uint8_t type;
        ogs_pkbuf_t *n1buf;
        ogs_pkbuf_t *n2buf;
    } gsm_message;

#define AMF_SESS_STORE_5GSM_MESSAGE(__sESS, __tYPE, __n1Buf, __n2Buf) \
    do { \
        amf_ue_t *amf_ue = NULL; \
        ogs_assert(__sESS); \
        amf_ue = amf_ue_find_by_id((__sESS)->amf_ue_id); \
        if ((__sESS)->gsm_message.n1buf) { \
            if (amf_ue) \
                ogs_warn("[%s:%d] N1 message duplicated. Overwritten", \
                        amf_ue->supi, (__sESS)->psi); \
            ogs_pkbuf_free((__sESS)->gsm_message.n1buf); \
        } \
        (__sESS)->gsm_message.n1buf = __n1Buf; \
        \
        if ((__sESS)->gsm_message.n2buf) { \
            if (amf_ue) \
                ogs_warn("[%s:%d] N2 message duplicated. Overwritten", \
                        amf_ue->supi, (__sESS)->psi); \
            ogs_pkbuf_free((__sESS)->gsm_message.n2buf); \
        } \
        (__sESS)->gsm_message.n2buf = __n2Buf; \
        \
        ogs_assert((__sESS)->gsm_message.n1buf || (__sESS)->gsm_message.n2buf); \
        \
        (__sESS)->gsm_message.type = __tYPE; \
    } while(0);

#define AMF_SESS_CLEAR_5GSM_MESSAGE(__sESS) \
    do { \
        if ((__sESS)->gsm_message.n1buf) \
            ogs_pkbuf_free((__sESS)->gsm_message.n1buf); \
        (__sESS)->gsm_message.n1buf = NULL; \
        if ((__sESS)->gsm_message.n2buf) \
            ogs_pkbuf_free((__sESS)->gsm_message.n2buf); \
        (__sESS)->gsm_message.n2buf = NULL; \
        (__sESS)->gsm_message.type = 0; \
    } while(0);

#define AMF_UE_CLEAR_5GSM_MESSAGE(__aMF) \
    do { \
        amf_sess_t *sess = NULL; \
        ogs_list_for_each(&((__aMF)->sess_list), sess) { \
            AMF_SESS_CLEAR_5GSM_MESSAGE(sess) \
        } \
    } while(0);

    struct {
        char *nsi_id;
        char *nrf_uri;
        struct {
            ogs_sbi_client_t *client;
        } nrf;
        char *hnrf_uri;
    } nssf;

    /* last payload for sending back to the UE */
    uint8_t         payload_container_type;
    ogs_pkbuf_t     *payload_container;

    /* amf_bearer_first(sess) : Default Bearer Context */
    ogs_list_t      bearer_list;

    /* AMF-UE identifier associated with this session. */
    ogs_pool_id_t   amf_ue_id;

    /*
     * RAN-UE identifier currently associated with this session.
     *
     * NOTE:
     * This field represents the latest RAN UE NGAP ID known for the session.
     * It may change during procedures such as NG context release and
     * re-establishment.
     *
     * IMPORTANT:
     * - During SBI Client operations (e.g., AMF sending requests to SMF/PCF),
     *   the RAN-UE may change before the asynchronous SBI response arrives.
     *   To avoid using a stale or incorrect RAN-UE, the SBI transaction
     *   (ogs_sbi_xact_t) stores a snapshot in xact->user_data.
     *
     *   When handling SBI Client responses, the AMF MUST use the snapshot
     *   stored in the SBI transaction instead of this session field.
     *
     * - For SBI Server operations (e.g., Namf callbacks where the AMF
     *   receives requests from SMF), there is no transaction-specific
     *   snapshot. In such cases, the current session value (sess->ran_ue_id)
     *   is used.
     *
     * This design helps prevent RAN-UE mismatches observed in Issue #2839,
     * where concurrent UE procedures could result in NAS being sent to the
     * wrong RAN UE.
     */
    ogs_pool_id_t   ran_ue_id;

    ogs_s_nssai_t s_nssai;
    ogs_s_nssai_t mapped_hplmn;
    bool mapped_hplmn_presence;
    char *dnn;
    bool lbo_roaming_allowed;

} amf_sess_t;

/*
 * One N2 MBS Session Management container received from an NG-RAN node (the transfer IE of a Broadcast Session
 * Setup, Modification or Release response or failure), held until it is sent to the MB-SMF together with the
 * identity of the NG-RAN node that generated it (TS 29.518 cl. 5.6.2.2: "the AMF shall insert the identifier of
 * the NG-RAN node that generated it in the corresponding entry of the n2MbsSmInfoList attribute").
 */
typedef struct amf_mbs_n2_info_s {
    ogs_lnode_t lnode;

    OpenAPI_ngap_ie_type_e ngap_ie_type;
    ogs_pkbuf_t *pkbuf;                 /* the transfer IE, as received */

    ogs_plmn_id_t ran_plmn_id;          /* Global RAN Node ID of the NG-RAN node (a gNB) */
    uint8_t ran_gnb_id_buf[4];
    uint8_t ran_gnb_id_bit_length;
} amf_mbs_n2_info_t;

/* The NGAP procedure of a request to a gNB: the only thing that tells which request its answer is for, besides the order */
typedef enum {
    AMF_MBS_REQUEST_SETUP,
    AMF_MBS_REQUEST_MODIFICATION,
} amf_mbs_request_e;

/* What a request was sent for: amf_mbs_context_t.operation of the ContextCreate or of the ContextUpdate, or the
 * restoration of the session, whose answer neither of them waits for (TS 23.527 V19.5.0 cl. 8.3.2.2 step 4) */
#define AMF_MBS_OPERATION_RESTORATION   0
#define AMF_MBS_OPERATION_CREATE        1
/* The release of a context in a gNB that goes on with other Area Session IDs of the session: a Modification Request whose
 * answer is not one of the answers that a ContextCreate or ContextUpdate waits for */
#define AMF_MBS_OPERATION_RELEASE       (UINT32_MAX - 1)

/* A Broadcast Session Setup or Modification Request that the gNB has not answered */
typedef struct amf_mbs_gnb_request_s {
    ogs_lnode_t lnode;
    amf_mbs_request_e type;
    uint32_t operation;
    uint64_t order;         /* greater than that of any earlier request, of this context or of another */
    /* A Modification Request that gives a gNB, which has the session for other contexts, the Area Session IDs of this one */
    bool joins;
} amf_mbs_gnb_request_t;

/* A gNB that a Broadcast Session Setup or Modification Request of a context has been sent to */
typedef struct amf_mbs_gnb_s {
    ogs_lnode_t lnode;

    ogs_pool_id_t gnb_id;   /* amf_gnb_t.id; the gNB may have disconnected since */

    /* The requests that the gNB has not answered, amf_mbs_gnb_request_t, the oldest first */
    ogs_list_t request_list;
    /* The gNB answered the last Setup Request with a failure and no later request succeeded: it does not serve the
     * session. */
    bool setup_failed;
    /* The gNB sent a BROADCAST SESSION RELEASE REQUIRED for the session (TS 38.413 V18.8.0 cl. 8.17.4); the AMF
     * has released the session in it, and released is set once that release has been answered (or could not be
     * sent). */
    bool release_required;
    bool released;
    /* The AMF has released the session in the gNB because it left the MBS service area (TS 23.247 V18.8.0 cl. 7.3.3
     * step 3), and area_release_pending is set until the gNB has answered that release. The gNB holds no session. */
    bool area_released;
    bool area_release_pending;
    /* The ContextRelease of the context has sent the gNB a Broadcast Session Release Request that it has not answered */
    bool release_sent;

    /* The monotonic time at which the session is set up again in the gNB after it asked for the release, 0 for none
     * (amf.mbs.reestablish_after) */
    ogs_time_t reestablish_at;

    /* The Global RAN Node ID of the gNB, kept as the gNB had it, to find the record again when the gNB connects anew
     * (amf_gnb_t.id then differs) */
    ogs_plmn_id_t ran_plmn_id;
    uint8_t ran_gnb_id_buf[4];
    uint8_t ran_gnb_id_bit_length;
} amf_mbs_gnb_t;

typedef struct amf_mbs_context_s {
    ogs_lnode_t lnode;      /* A node of list_t */

    uint32_t index;         /* An index of this node */
    char *mbs_context_ref;  /* mbsContextRef */

    ogs_tmgi_t tmgi;
    /*
     * The NID of the MBS Session ID of an MBS session in an SNPN (11 hexadecimal digits, as the request gave them), NULL
     * for a session in a PLMN. The TMGI and the NID together identify the MBS session.
     */
    char *nid;
    char *service_type; /* To differenciate between BROADCAST and MULTICAST sessions */

    /*
     * ContextCreateReqData's own S-NSSAI and MBS Service Area (both TAI list and NCGI-TAI list), as
     * actually received from the MB-SMF -- both mandatory fields of the request
     * (amf_namf_handle_mbs_broadcast_context_create() already validates their presence). Used by
     * ngap_build_broadcast_session_setup_request() instead of the hardcoded values it used before.
     */
    ogs_s_nssai_t s_nssai;
    ogs_mbs_service_area_t *mbs_service_area; /* NULL if the request instead used mbsServiceAreaInfoList */

    /*
     * mbsServiceAreaInfoList of the request: the Area Session IDs and their MBS service areas of a location dependent
     * session (TS 29.518 V18.14.0 Table 6.5.6.2.2-1: "List of MBS service areas and their related Area Session IDs", 1..N),
     * kept in the order received; items are amf_mbs_area_item_t. location_dependent is false (and the list empty) when
     * the request instead used mbsServiceArea. mbs_service_area is then the union of the areas of the items, which the
     * choice of the NG-RANs uses. area_session_id is the ID of the first item.
     */
    bool location_dependent;
    uint16_t area_session_id;
    ogs_list_t area_items;

    /*
     * BUG FIX: Namf_MBSBroadcast_ContextCreate used to send its 201 Created SBI response
     * immediately after broadcasting the NGAP BROADCAST SESSION SETUP REQUEST to every gNB, never
     * waiting for any of them to actually respond -- see amf_namf_handle_mbs_broadcast_context_create()'s
     * own comment. Per TS 29.518 V18.14.0 clause 5.6.2.2 step 2a: "The AMF should respond success
     * when it receives the first successful response from the NG-RAN(s)." stream_id holds the
     * deferred SBI stream (looked up again via ogs_sbi_stream_find_by_id(), the same safe idiom
     * amf-sm.c itself uses, since the raw pointer could be invalidated while we wait) until
     * ngap_handle_broadcast_session_setup_response() completes it on the first response;
     * OGS_INVALID_POOL_ID once the response has been sent (or never set at all, e.g. a stale
     * context found via a late/duplicate response after the client already gave up).
     */
    ogs_pool_id_t stream_id;

    /*
     * B-2: Namf_MBSBroadcast_ContextStatusNotify (TS 29.518 V18.14.0 clause 5.6.2.5). Two obligations,
     * each quoted contiguously rather than joined by elisions:
     *
     *   "the AMF shall transfer such information by sending one or more
     *   Namf_MBSBroadcast_ContextStatusNotify requests to the MB-SMF"
     *
     *   "When the AMF receives the response from all NG-RANs, the AMF shall include an indication of
     *   the completion of the operation in the Namf_MBSBroadcast_ContextStatusNotify request."
     *
     * The first applies on receipt of subsequent responses from other NG-RANs after the 201 Created
     * response, where additional information needs transferring to the MB-SMF.
     *
     * notify_client is the NF Service Consumer's own caller-supplied notify_uri (ContextCreateReqData,
     * not a discovered NF), set up the same way sess->paging.client is for N1N2MessageTransfer
     * (namf-handler.c).
     */
    ogs_sbi_client_t *notify_client;
    char *notify_uri;       /* the consumer's notifyUri: the target of every ContextStatusNotify request */

    /*
     * The last operation of the consumer that sent requests to the NG-RANs: AMF_MBS_OPERATION_CREATE, and one more with
     * each ContextUpdate. An operation is complete when no gNB has a request of it left to answer; it can be answered to
     * the consumer, and be followed by the next one, before that.
     */
    uint32_t operation;

    /* The Release Requests that the ContextRelease sent, and their answers */
    uint32_t gnb_request_count;
    uint32_t gnb_response_count;

    /*
     * Set while a ContextRelease waits for the first NG-RAN release response: TS 23.247 V18.8.0 cl. 7.3.2
     * puts "The NG-RAN reports successful release ... to the AMF(s)" (step 7) before "The AMF sends
     * Namf_MBSBroadcast_ContextRelease response" (step 8). stream_id then holds the consumer's DELETE.
     */
    bool release_pending;

    /*
     * Containers received before the deferred ContextCreate or ContextUpdate response could be sent (a Setup or
     * Modification Failure Transfer that preceded the first success): sent with that response (TS 29.518
     * cl. 5.6.2.2: the 201 Created "may contain one or more N2 MBS Session Management containers"). Items are
     * amf_mbs_n2_info_t.
     */
    ogs_list_t pending_n2_info_list;

    /*
     * The gNBs that have been involved in the session: those a Broadcast Session Setup or Modification Request has
     * been sent to. TS 23.247 V18.8.0 cl. 7.3.2 step 4: "The AMF sends an N2 message to all RAN nodes that have been
     * involved to release MBS session." Items are amf_mbs_gnb_t.
     */
    ogs_list_t involved_gnb_list;

    /*
     * The last N2 MBS SM container (the MBS Session Setup or Modification Request Transfer IE) received from the
     * MB-SMF, in a ContextCreate or in a ContextUpdate that carried one. TS 23.527 V18.6.0 cl. 8.3.2.2 step 1:
     * "The AMF stores the last N2 MBS SM container (i.e. MBS Session Setup or Modification Request Transfer IE
     * defined in 3GPP TS 38.413 [11]) received from the MB-SMF during the establishment of the broadcast MBS session
     * or during a broadcast MBS session update." NULL until one has been stored.
     */
    ogs_pkbuf_t *n2_mbs_sm_request;
    uint64_t n2_mbs_sm_request_order;   /* greater than that of any container stored before, of this context or of another */

    /*
     * The Associated Session ID of the ContextCreate (TS 29.518 V18.14.0 cl. 5.6.2.2: "The NF Service Consumer may also
     * include the MBS associated session ID to enable NG-RAN to identify the multiple MBS sessions delivering the same
     * content when AF creates multiple broadcast MBS Sessions via different Core Networks to deliver the same
     * content."), as the octets of the NGAP Associated Session ID IE of every Broadcast Session Setup Request of the
     * session, the restoration of the session in a gNB included. NULL, with a length of 0, when the ContextCreate
     * carried none.
     */
    uint8_t *associated_session_id;
    size_t associated_session_id_len;

    /*
     * The maximum response time of the last ContextCreate or ContextUpdate that carried maxResponseTime, the operation
     * response_operation (TS 29.518 V19.8.0 cl. 5.6.2.2: "since the reception of the Namf_MBSBroadcast_ContextCreate
     * Request"). response_deadline guards against an event of a timer that was stopped or of a context that has been
     * replaced since.
     */
    ogs_timer_t *t_response;
    ogs_timer_t *t_reestablish;     /* armed for the earliest amf_mbs_gnb_t.reestablish_at */
    ogs_time_t response_deadline;
    uint32_t response_operation;

    /*
     * The AMF set (TS 23.527 V19.5.0 cl. 8.3.2.4): the AMF that holds the context keeps a copy of it in the other AMFs
     * of its AMF set, so that one of them can become the AMF of the broadcast MBS session when it fails (namf-mbs-set.c).
     * standby is true in such a copy: it is no context of an NG-RAN procedure, nothing is sent to an NG-RAN for it, and
     * owner_instance_id is the NF instance ID of the AMF that holds the context. The copy has the mbsContextRef of the
     * context (the MB-SMF addresses the AMF that took over with it). holder_instance_id are the AMFs that hold a copy.
     */
#define AMF_MBS_SET_MAX_HOLDERS 16
    bool standby;
    char *owner_instance_id;
    char *holder_instance_id[AMF_MBS_SET_MAX_HOLDERS];
    int num_holders;

} amf_mbs_context_t;

/*
 * TS 23.247 V18.8.0 cl.7.2.1.4's own shared-delivery tracking, per (multicast MBS session, NG-RAN node)
 * pair -- more than one gNB can independently join the same multicast session, each needing its own
 * tracked entry, unlike amf_mbs_context_t above (Broadcast, one context per TMGI, one deferred response
 * for a request sent to every connected gNB at once). Not a Broadcast/Multicast merge of that struct:
 * the two track genuinely different shapes (RULES.md rule 6).
 */
typedef struct amf_mbs_multicast_gnb_context_s {
    /*
     * ogs_sbi_object_t first, matching amf_ue_t/amf_sess_t exactly (context.h's own layout for both) --
     * required, not stylistic: amf_nnrf_handle_nf_discover() and amf_sbi_select_nf() cast a bare
     * ogs_sbi_object_t* back to the owning struct, which is only well-defined when the embedded object
     * sits at offset 0. Its own ogs_lnode_t (ogs_sbi_object_t's first member) doubles as this struct's
     * own list node for the same reason amf_ue_t/amf_sess_t declare no separate one -- one list
     * membership, not two competing ones.
     *
     * Discovery cache and transaction list for this entry's own Nmbsmf_MBSSession_ContextUpdate calls
     * to MB-SMF -- this entry has a lasting relationship with MB-SMF for as long as shared delivery to
     * this gNB stays established, not a one-shot call.
     */
    ogs_sbi_object_t sbi;

    /*
     * ogs_pool_id_t/ogs_pool_id_calloc(), not the plain index/ogs_pool_alloc() style
     * amf_mbs_context_t uses above -- this struct must survive an async Nmbsmf_MBSSession_ContextUpdate
     * SBI round trip (ogs_sbi_xact_add()'s own sbi_object_id is exactly this id, re-resolved via
     * amf_mbs_multicast_gnb_context_find_by_id() once the response arrives, the same safety idiom
     * amf_ue_t/amf_gnb_t/ran_ue_t already use for the same reason). amf_mbs_context_t's own TMGI-lookup
     * correlation doesn't need this because it never keeps an SBI transaction open across the call --
     * its own stream_id instead defers an already-received SBI request's response, not an outbound one.
     */
    ogs_pool_id_t id;

    /*
     * TS 23.247 V18.8.0 cl.7.2.1.4's own shared-delivery tracking, per (multicast MBS session, NG-RAN
     * node) pair -- more than one gNB can independently join the same multicast session, each needing
     * its own tracked entry, unlike amf_mbs_context_t above (Broadcast, one context per TMGI, one
     * deferred response for a request sent to every connected gNB at once). Not a Broadcast/Multicast
     * merge of that struct: the two track genuinely different shapes (RULES.md rule 6).
     */
    ogs_tmgi_t tmgi;
    /* The NID that identifies the MBS session together with the TMGI in an SNPN, as 11 hexadecimal digits; NULL for none (a PLMN).
     * Basis: 3GPP TS 29.571 V19.8.0, clause 5.9.4.1. */
    char *nid;
    bool has_area_session_id;
    uint16_t area_session_id;

    /* The NG-RAN node this shared-delivery tunnel is established towards -- looked up again via
     * amf_gnb_find_by_id() when needed, the same safe idiom amf_mbs_context_t's own stream_id
     * comment already established, since the raw gNB could disconnect while this entry exists. */
    ogs_pool_id_t gnb_id;

    /* The Global RAN Node ID of the node, kept as the node had it: the association may end and the node connect anew
     * (amf_gnb_t.id then differs), and the MB-SMF is told this identity (TS 23.527 V18.6.0 cl. 8.4.1.1: "each AMF
     * involved in the establishment of shared delivery stores in its multicast MBS session context the RAN-ID of the
     * NG-RAN nodes that have established shared delivery via this AMF") */
    ogs_plmn_id_t ran_plmn_id;
    uint8_t ran_gnb_id_buf[4];
    uint8_t ran_gnb_id_bit_length;

    /* The MB-SMF answered the ContextUpdate of the Distribution Setup with success: the node has established shared
     * delivery of the session through this AMF. Until then the entry is a setup under way. */
    bool established;

    /* The node asked to release the shared delivery (TS 38.413 V19.4.0 clause 8.18.2) and the AMF waits for the MB-SMF's
     * answer to the ContextUpdate that tells it: the entry goes, and the node is answered, with that answer (TS 23.247
     * V19.3.0 clause 7.2.2.4 steps 3 to 7). leave_ind: the ContextUpdate carries the leave indication, as the node is the
     * last one of the AMF for the session (and area). n2_transfer: the node's MBS Distribution Release Request Transfer,
     * relayed as received (TS 29.532 V19.3.0 clause 5.3.2.5.1). */
    bool leaving;
    bool leave_ind;
    ogs_pkbuf_t *n2_transfer;
} amf_mbs_multicast_gnb_context_t;

/*
 * An N2 message of a multicast MBS session that was handed to an NG-RAN node for an N2MessageTransfer request that had a
 * notification URI: if the node answers with a failure, the AMF notifies it there (TS 23.527 V18.6.0 clause 8.4.1.2: "the
 * AMF shall notify a failure received from an NG RAN node towards the MB-SMF by sending an Namf_MBSCommunication_Notify
 * request to the notification URI that was received in the request."). One for each (session, area, NG-RAN node); a later
 * request for the same replaces it, an answer of the node removes it.
 */
typedef struct amf_mbs_comm_pending_s {
    ogs_lnode_t lnode;

    ogs_tmgi_t tmgi;
    char *nid;          /* the NID of the MBS session in an SNPN; NULL for none */
    bool has_area_session_id;
    uint16_t area_session_id;

    /* the Global RAN Node ID of the node, as for the entries of the shared delivery registry */
    ogs_plmn_id_t ran_plmn_id;
    uint8_t ran_gnb_id_buf[4];
    uint8_t ran_gnb_id_bit_length;

    char *notify_uri;
    char *notify_correlation_id;    /* NULL when the request had none */
} amf_mbs_comm_pending_t;

/*
 * An N2MessageTransfer request of a multicast MBS session whose response waits for the NG-RAN nodes it was handed to
 * (TS 29.518 V19.8.0 clause 5.7.2.2: "The AMF should respond success when it receives the first successful response
 * from the NG-RAN(s).").
 */
typedef struct amf_mbs_comm_transfer_s {
    ogs_lnode_t lnode;

    uint32_t id;                /* of no other transfer of this AMF */
    ogs_timer_t *timer;         /* the time the nodes have to answer */

    ogs_pool_id_t stream_id;
    ogs_tmgi_t tmgi;
    char *nid;          /* the NID of the MBS session in an SNPN; NULL for none */
    bool has_area_session_id;
    uint16_t area_session_id;
    OpenAPI_mbs_ngap_ie_type_e ngap_ie_type;    /* the N2 message the answers are to */

    /* what the response says once it is sent */
    OpenAPI_n2_information_transfer_result_e result;
    uint64_t features;
    bool responded;

    /* the NG-RAN nodes (amf_gnb_t ids) that have not answered yet */
    ogs_pool_id_t *awaited;
    int num_of_awaited;
    int max_num_of_awaited;

    /* the failures (OpenAPI_ran_failure_t) that the 200 OK is to carry as its failureList, while it is not sent; NULL for none */
    OpenAPI_list_t *failures;
} amf_mbs_comm_transfer_t;

void amf_context_init(void);
void amf_context_final(void);
amf_context_t *amf_self(void);

int amf_context_parse_config(void);
int amf_context_nf_info(void);

amf_gnb_t *amf_gnb_add(ogs_sock_t *sock, ogs_sockaddr_t *addr);
void amf_gnb_remove(amf_gnb_t *gnb);
void amf_gnb_remove_all(void);
amf_gnb_t *amf_gnb_find_by_addr(ogs_sockaddr_t *addr);
amf_gnb_t *amf_gnb_find_by_gnb_id(uint32_t gnb_id);
int amf_gnb_set_gnb_id(amf_gnb_t *gnb, uint32_t gnb_id, uint8_t gnb_id_length);
int amf_gnb_sock_type(ogs_sock_t *sock);
amf_gnb_t *amf_gnb_find_by_id(ogs_pool_id_t id);

ran_ue_t *ran_ue_add(amf_gnb_t *gnb, uint64_t ran_ue_ngap_id);
void ran_ue_remove(ran_ue_t *ran_ue);
void ran_ue_switch_to_gnb(ran_ue_t *ran_ue, amf_gnb_t *new_gnb);
ran_ue_t *ran_ue_find_by_ran_ue_ngap_id(
        amf_gnb_t *gnb, uint64_t ran_ue_ngap_id);
ran_ue_t *ran_ue_find(uint32_t index);
ran_ue_t *ran_ue_find_by_amf_ue_ngap_id(uint64_t amf_ue_ngap_id);
ran_ue_t *ran_ue_find_by_id(ogs_pool_id_t id);

void amf_ue_new_guti(amf_ue_t *amf_ue);
void amf_ue_confirm_guti(amf_ue_t *amf_ue);

amf_ue_t *amf_ue_add(ran_ue_t *ran_ue);
void amf_ue_remove(amf_ue_t *amf_ue);
void amf_ue_remove_all(void);

void amf_ue_fsm_init(amf_ue_t *amf_ue);
void amf_ue_fsm_fini(amf_ue_t *amf_ue);

amf_ue_t *amf_ue_find_by_guti(ogs_nas_5gs_guti_t *nas_guti);
amf_ue_t *amf_ue_find_by_suci(char *suci);
amf_ue_t *amf_ue_find_by_supi(char *supi);
amf_ue_t *amf_ue_find_by_ue_context_id(char *ue_context_id);

amf_ue_t *amf_ue_find_by_message(ogs_nas_5gs_message_t *message);
void amf_ue_set_suci(amf_ue_t *amf_ue,
        ogs_nas_5gs_mobile_identity_t *mobile_identity);
void amf_ue_set_supi(amf_ue_t *amf_ue, char *supi);

OpenAPI_rat_type_e amf_ue_rat_type(amf_ue_t *amf_ue);

/* 
 * o RECV Initial UE-Message : S-TMSI
 * o RECV Attach Request : IMSI, GUTI
 * o RECV TAU Request : GUTI
 * ### AMF_UE_ASSOCIATE_GNB_UE() ###
 * ### AMF_UE_ECM_CONNECTED() ###
 *
 * o RECV Initial Context Setup Failure in EMM Registered State
 * ### AMF_UE_DEASSOCIATE_GNB_UE() ###
 * ### GNB_UE_REMOVE() ###
 * ### AMF_UE_DEASSOCIATE() ###
 *
 * o SEND UE Context Release Command with NO_ACTION
 *   - RECV UE Context Release Complete
 * ### GNB_UE_REMOVE() ###
 * ### AMF_UE_DEASSOCIATE() ###
 *
 * o SEND UE Context Release Command with REMOVE_AMF_UE_CONTEXT
 *   - RECV UE Context Release Complete
 * ### GNB_UE_REMOVE() ###
 * ### AMF_UE_REMOVE() ###
 *
 *
 * o RECV Handover Required
 * ### SOURCE_UE_ASSOCIATE_TARGET_UE() ####
 *   - SEND Handover Request
 *
 * o RECV Handover Notify
 * ### AMF_UE_ASSOCIATE_GNB_UE(TARGET) ###
 * ### AMF_UE_ECM_CONNECTED(TARGET) ###
 *   - Modify Bearer Request/Response
 *   - UE Context Release Command/Complete
 * ### SOURCE_UE_DEASSOCIATE_TARGET_UE() ####
 * ### GNB_UE_REMOVE() ####
 *   - Delete Indirect Data Forwarding Tunnel Request/Response
 *
 * o RECV Handover Cancel
 *   - UE Context Release Command/Complete
 * ### SOURCE_UE_DEASSOCIATE_TARGET_UE() ####
 * ### GNB_UE_REMOVE() ####
 *   - Delete Indirect Data Forwarding Tunnel Request/Response
 *
 * o RECV Handover Failure
 *   - UE Context Release Command/Complete
 * ### SOURCE_UE_DEASSOCIATE_TARGET_UE() ####
 * ### GNB_UE_REMOVE() ####
 *   - Delete Indirect Data Forwarding Tunnel Request/Response
 */
void amf_ue_associate_ran_ue(amf_ue_t *amf_ue, ran_ue_t *ran_ue);
void amf_ue_deassociate_ran_ue(amf_ue_t *amf_ue, ran_ue_t *ran_ue);

/* Pending UE reachability notifications (TS 23.247 cl.7.2.5.2 steps 5 to 6) */
void amf_ue_add_mbs_reachability(
        amf_ue_t *amf_ue, ogs_tmgi_t *tmgi, char *notify_uri);
void amf_ue_remove_all_mbs_reachability(amf_ue_t *amf_ue);
void source_ue_associate_target_ue(ran_ue_t *source_ue, ran_ue_t *target_ue);
void source_ue_deassociate_target_ue(ran_ue_t *ran_ue);

amf_sess_t *amf_sess_add(amf_ue_t *amf_ue, uint8_t psi);

/*
 * If there is SBI transaction,
 * we will not remove session context at this point.
 */
#define AMF_SESS_CLEAR(__sESS) \
    do { \
        ogs_sbi_object_t *sbi_object = NULL; \
        ogs_assert(__sESS); \
        sbi_object = &(__sESS)->sbi; \
        ogs_assert(sbi_object); \
        \
        if (ogs_list_count(&sbi_object->xact_list)) { \
            ogs_sbi_xact_t *xact = NULL; \
            ogs_error("SBI running [%d]", \
                    ogs_list_count(&sbi_object->xact_list)); \
            ogs_list_for_each(&sbi_object->xact_list, xact) \
                OGS_SBI_XACT_LOG(xact); \
        } else { \
            amf_sess_remove(__sESS); \
        } \
    } while(0)
void amf_sess_remove(amf_sess_t *sess);
void amf_sess_remove_all(amf_ue_t *amf_ue);
amf_sess_t *amf_sess_find_by_psi(amf_ue_t *amf_ue, uint8_t psi);
amf_sess_t *amf_sess_find_by_dnn(amf_ue_t *amf_ue, char *dnn);

amf_ue_t *amf_ue_find_by_id(ogs_pool_id_t id);
amf_sess_t *amf_sess_find_by_id(ogs_pool_id_t id);

#define AMF_SESSION_SYNC_DONE(__aMF, __sTATE) \
    (amf_sess_xact_state_count(__aMF, __sTATE) == 0)
int amf_sess_xact_count(amf_ue_t *amf_ue);
int amf_sess_xact_state_count(amf_ue_t *amf_ue, int state);

#define AMF_SESSION_RELEASE_PENDING(__aMF) \
    (amf_ue_have_session_release_pending(__aMF) == true)

#define PDU_RES_SETUP_REQ_TRANSFER_NEEDED(__aMF) \
    (amf_pdu_res_setup_req_transfer_needed(__aMF) == true)
bool amf_pdu_res_setup_req_transfer_needed(amf_ue_t *amf_ue);
#define HANDOVER_REQUEST_TRANSFER_NEEDED(__aMF) \
    (amf_handover_request_transfer_needed(__aMF) == true)
bool amf_handover_request_transfer_needed(amf_ue_t *amf_ue);

/* The UE is an MBSR (mobile IAB-MT) without PDU sessions that hands over with a dummy PDU session (PDU session identity
 * 0, "no PDU session identity assigned"): \p count is the length of the PDU session list of the HANDOVER REQUIRED or of
 * the PATH SWITCH REQUEST and \p psi the PDU session identity of its first item */
bool amf_ue_mbsr_dummy_pdu_session(amf_ue_t *amf_ue, int count, NGAP_PDUSessionID_t psi);

#define PAGING_ONGOING(__aMF) \
    (amf_paging_ongoing(__aMF) == true)
bool amf_paging_ongoing(amf_ue_t *amf_ue);
#define DOWNLINK_SIGNALLING_PENDING(__aMF) \
    (amf_downlink_signalling_pending(__aMF) == true)
bool amf_downlink_signalling_pending(amf_ue_t *amf_ue);

int amf_find_served_tai(ogs_5gs_tai_t *nr_tai);
/* The TAIs of the registration area of a UE last seen in \p nr_tai: those of the served TAI entry that holds it, the TAI list
 * that the Registration Accept gives. At most \p max are written to \p out; returns their number, -1 when no served TAI
 * holds \p nr_tai. */
int amf_registration_area_tais(const ogs_5gs_tai_t *nr_tai, ogs_5gs_tai_t *out, int max);
/* Whether \p gnb is one of the NG-RAN nodes that the configuration says do not support MBS (amf.mbs.gnb_ids_without_mbs) */
bool amf_gnb_without_mbs(const amf_gnb_t *gnb);
/* The paging strategy (amf.mbs.paging_strategy) of a multicast MBS session whose most demanding 5QI is \p five_qi and whose most
 * demanding ARP has the priority level \p arp_priority_level, when the request gave them; NULL when no entry matches. An entry that
 * names 5QIs does not match a request without a 5QI, one that names priority levels does not match a request without an ARP. */
typedef struct amf_mbs_paging_strategy_s amf_mbs_paging_strategy_t;
const amf_mbs_paging_strategy_t *amf_mbs_paging_strategy_find(bool has_five_qi, int five_qi, bool has_arp,
        int arp_priority_level);

/* The MBSRAI values of the Feature authorization indication (TS 24.501 clause 9.11.3.105) */
#define AMF_MBSR_NO_INFORMATION     0
#define AMF_MBSR_NOT_AUTHORIZED     1   /* not authorized to operate as MBSR but allowed to operate as a UE */
#define AMF_MBSR_AUTHORIZED         2
void amf_ue_set_mbsr_operation_allowed(
        amf_ue_t *amf_ue, OpenAPI_mbsr_operation_allowed_t *mbsr_operation_allowed);
/* The MBSR authorization of the UE, for the UE that indicated itself as a mobile IAB node on its NG connection */
int amf_ue_mbsr_authorization(amf_ue_t *amf_ue);
/* Whether the Area Code \p code is configured (amf.mbsr.area_code) with the TAI of the PLMN \p plmn_id and the TAC \p tac */
bool amf_mbsr_area_code_has_tai(const char *code, const ogs_plmn_id_t *plmn_id, uint32_t tac);
/* Whether the Registration of the UE is rejected because it is an MBSR that is not authorized and the PLMN, by the
 * operator configuration, does not allow such an MBSR-UE to be registered */
bool amf_ue_mbsr_registration_refused(amf_ue_t *amf_ue);
/* The largest number of TAIs of a Registration Area */
#define AMF_MAX_NUM_OF_RA_TAI ((2 * OGS_MAX_NUM_OF_TAI + 1) * OGS_MAX_NUM_OF_TAI)
/* Whether the gNB has one of the TAIs */
bool amf_gnb_supports_tai(const amf_gnb_t *gnb, const ogs_5gs_tai_t *tai, int num_of_tai);
ogs_s_nssai_t *amf_find_s_nssai(
        ogs_plmn_id_t *served_plmn_id, ogs_s_nssai_t *s_nssai);

amf_m_tmsi_t *amf_m_tmsi_alloc(void);
int amf_m_tmsi_free(amf_m_tmsi_t *tmsi);

uint8_t amf_selected_int_algorithm(amf_ue_t *amf_ue);
uint8_t amf_selected_enc_algorithm(amf_ue_t *amf_ue);

void amf_ue_save_memento(amf_ue_t *amf_ue, amf_ue_memento_t *memento);
void amf_ue_restore_memento(amf_ue_t *amf_ue, const amf_ue_memento_t *memento);

void amf_clear_subscribed_info(amf_ue_t *amf_ue);

bool amf_update_allowed_nssai(amf_ue_t *amf_ue);
bool amf_ue_requested_slice_not_served(amf_ue_t *amf_ue);
bool amf_ue_is_rat_restricted(amf_ue_t *amf_ue);
int amf_instance_get_load(void);
void amf_ue_save_to_release_session_list(amf_ue_t *amf_ue);

amf_mbs_context_t *amf_mbs_context_create(ogs_tmgi_t *tmgi);
amf_mbs_context_t *amf_mbs_context_find_by_ref(const char *mbs_context_ref);
amf_mbs_context_t *amf_mbs_context_find_by_tmgi(const ogs_tmgi_t *tmgi);
amf_mbs_context_t *amf_mbs_context_find_by_session(
        const ogs_tmgi_t *tmgi, const char *nid, const uint16_t *area_session_ids, int num_area_session_ids);
bool amf_mbs_context_area_sessions_taken(const amf_mbs_context_t *amf_mbs_context, ogs_list_t *items);
amf_mbs_context_t *amf_mbs_context_find_for_gnb(const ogs_tmgi_t *tmgi, const char *nid, amf_gnb_t *gnb);
amf_mbs_context_t *amf_mbs_context_find_awaiting(
        const ogs_tmgi_t *tmgi, const char *nid, amf_gnb_t *gnb, amf_mbs_request_e type);
bool amf_mbs_context_serves_area_session(const amf_mbs_context_t *amf_mbs_context, uint16_t area_session_id);
bool amf_mbs_session_id_same(const ogs_tmgi_t *tmgi_a, const char *nid_a, const ogs_tmgi_t *tmgi_b, const char *nid_b);
bool amf_mbs_context_shares_gnb(const amf_mbs_context_t *amf_mbs_context, amf_gnb_t *gnb);
void amf_mbs_context_areas_in_gnb(
        const amf_mbs_context_t *amf_mbs_context, amf_gnb_t *gnb, bool own, ogs_list_t *items);
void amf_mbs_context_areas_in_gnb_free(ogs_list_t *items);
bool amf_mbs_context_set_nid(amf_mbs_context_t *amf_mbs_context, const char *nid);
amf_mbs_context_t *amf_mbs_context_find_by_index(uint32_t index);
void amf_mbs_context_remove(amf_mbs_context_t *amf_mbs_context);

amf_mbs_n2_info_t *amf_mbs_n2_info_create(amf_gnb_t *gnb,
        OpenAPI_ngap_ie_type_e ngap_ie_type, const uint8_t *transfer, size_t transfer_len);
amf_mbs_gnb_t *amf_mbs_context_involve_gnb(amf_mbs_context_t *amf_mbs_context, amf_gnb_t *gnb);
amf_mbs_gnb_t *amf_mbs_context_find_involved_gnb(amf_mbs_context_t *amf_mbs_context, amf_gnb_t *gnb);
ogs_time_t amf_mbs_context_earliest_reestablish(amf_mbs_context_t *amf_mbs_context);
void amf_mbs_gnb_add_request(amf_mbs_gnb_t *involved, amf_mbs_request_e type, uint32_t operation);
/* The answer to the oldest request of \p type has come: takes the request out and gives its operation in \p operation.
 * False when the gNB owes no such answer. */
bool amf_mbs_gnb_take_answer(amf_mbs_gnb_t *involved, amf_mbs_request_e type, uint32_t *operation);
/* Whether the request that the next answer to \p type is for has amf_mbs_gnb_request_t.joins */
bool amf_mbs_gnb_answer_joins(const amf_mbs_gnb_t *involved, amf_mbs_request_e type);
/* Whether the gNB has been sent a Modification Request, which it has not answered, that releases the context in it */
bool amf_mbs_gnb_releases_areas(const amf_mbs_gnb_t *involved);
void amf_mbs_gnb_forget_requests(amf_mbs_gnb_t *involved);
bool amf_mbs_context_operation_is_complete(amf_mbs_context_t *amf_mbs_context, uint32_t operation);
/*
 * The release the ContextRelease sent to the gNB of \p involved has been answered (or the gNB is lost): counts it.
 * Returns false when no release was waiting for it. \p first is set when it is the first answer, \p last when every
 * gNB the release was sent to has answered.
 */
bool amf_mbs_context_release_answered(amf_mbs_context_t *amf_mbs_context, amf_mbs_gnb_t *involved, bool *first, bool *last);
bool amf_mbs_gnb_holds_session(const amf_mbs_gnb_t *involved);
bool amf_mbs_gnb_has_ran_id(const amf_mbs_gnb_t *involved, const amf_gnb_t *gnb);
amf_mbs_gnb_t *amf_mbs_context_find_stale_involved_gnb(amf_mbs_context_t *amf_mbs_context, amf_gnb_t *gnb);
bool amf_mbs_context_store_n2_container(amf_mbs_context_t *amf_mbs_context, const ogs_pkbuf_t *container);
bool amf_mbs_context_set_associated_session_id(
        amf_mbs_context_t *amf_mbs_context, OpenAPI_associated_session_id_t *associated_session_id);
/*
 * The service area of a context as an update applies it, with what is needed to put the earlier one back: an update that
 * is refused after the area was replaced must leave the area as it was (all or none).
 */
typedef struct amf_mbs_area_undo_s {
    bool applied;                       /* amf_mbs_context_apply_area() has been called, and not undone or kept */
    ogs_mbs_service_area_t *old_area;   /* the area replaced, owned here; NULL if none was replaced */
    bool replaced;                      /* the area was replaced */
    ogs_list_t old_items;               /* the items replaced, owned here */
    bool items_replaced;
    bool old_location_dependent;
    uint16_t old_area_session_id;
} amf_mbs_area_undo_t;

/* One Area Session ID of a location dependent session and its MBS service area (NULL when the request gave none) */
typedef struct amf_mbs_area_item_s {
    ogs_lnode_t lnode;
    uint16_t area_session_id;
    ogs_mbs_service_area_t *area;
} amf_mbs_area_item_t;

void amf_mbs_area_items_free(ogs_list_t *items);
void amf_mbs_context_apply_area(amf_mbs_context_t *amf_mbs_context, bool carries_area, ogs_mbs_service_area_t *new_area,
        ogs_list_t *new_items, amf_mbs_area_undo_t *undo);
void amf_mbs_context_undo_area(amf_mbs_context_t *amf_mbs_context, amf_mbs_area_undo_t *undo);
void amf_mbs_context_keep_area(amf_mbs_area_undo_t *undo);
void amf_mbs_n2_info_free(amf_mbs_n2_info_t *n2_info);
void amf_mbs_n2_info_remove_all(ogs_list_t *n2_info_list);
/* Moves the items of \p n2_info_list after its first \p keep to \p rest, in order (\p rest is appended to) */
void amf_mbs_n2_info_split(ogs_list_t *n2_info_list, ogs_list_t *rest, int keep);
/* The entry of \p gnb (the node, not the association: found again when the node connects anew) for the session */
/* Whether two NIDs of an MBS session in an SNPN (NULL for none) are the same: both absent, or the same hexadecimal digits in either case */
bool amf_mbs_nid_same(const char *a, const char *b);
amf_mbs_multicast_gnb_context_t *amf_mbs_multicast_gnb_context_create(
        const ogs_tmgi_t *tmgi, const char *nid, bool has_area_session_id, uint16_t area_session_id,
        const amf_gnb_t *gnb);
amf_mbs_multicast_gnb_context_t *amf_mbs_multicast_gnb_context_find(
        const ogs_tmgi_t *tmgi, const char *nid, bool has_area_session_id, uint16_t area_session_id,
        const amf_gnb_t *gnb);
/* TS 23.247 V19.3.0 clause 7.2.2.4 step 6: "The AMF removes the information of the RAN node from the context of the multicast
 * MBS session (or location dependent part of the multicast MBS session if an Area Session ID was received)." Returns
 * false when the node had no entry for the session (or area). */
bool amf_mbs_multicast_gnb_context_release(
        const ogs_tmgi_t *tmgi, const char *nid, bool has_area_session_id, uint16_t area_session_id, const amf_gnb_t *gnb);
/* Whether no other entry of the AMF, but those leaving, is for the session (and area) of \p ctx */
bool amf_mbs_multicast_gnb_context_is_last(const amf_mbs_multicast_gnb_context_t *ctx);
amf_mbs_multicast_gnb_context_t *amf_mbs_multicast_gnb_context_find_by_id(ogs_pool_id_t id);
/* The ContextUpdate of the entry got no answer from an MB-SMF: a setup fails, a release is answered all the same */
void amf_mbs_multicast_gnb_context_fail_update(amf_mbs_multicast_gnb_context_t *ctx);
/* The node of the entry is answered with a DISTRIBUTION RELEASE RESPONSE and the entry goes */
void amf_mbs_multicast_gnb_context_end_release(amf_mbs_multicast_gnb_context_t *ctx);
void amf_mbs_multicast_gnb_context_remove(amf_mbs_multicast_gnb_context_t *ctx);

/* Records that an N2 message of the session (and area) was handed to \p gnb for a request with \p notify_uri (and the
 * correlation ID, NULL for none); replaces the record the node has for the session and area. */
void amf_mbs_comm_pending_set(const ogs_tmgi_t *tmgi, const char *nid, bool has_area_session_id, uint16_t area_session_id,
        const amf_gnb_t *gnb, const char *notify_uri, const char *notify_correlation_id);
/* The record of \p gnb for the session, the latest set when the node has several areas of it; NULL for none */
amf_mbs_comm_pending_t *amf_mbs_comm_pending_find(const ogs_tmgi_t *tmgi, const char *nid, const amf_gnb_t *gnb);
void amf_mbs_comm_pending_remove(amf_mbs_comm_pending_t *pending);
/* A transfer for the request on \p stream_id that can wait for each NG-RAN node connected now */
amf_mbs_comm_transfer_t *amf_mbs_comm_transfer_add(ogs_pool_id_t stream_id, const ogs_tmgi_t *tmgi, const char *nid,
        bool has_area_session_id, uint16_t area_session_id, OpenAPI_mbs_ngap_ie_type_e ngap_ie_type);
amf_mbs_comm_transfer_t *amf_mbs_comm_transfer_find_by_id(uint32_t id);
void amf_mbs_comm_transfer_remove(amf_mbs_comm_transfer_t *transfer);

#ifdef __cplusplus
}
#endif

#endif /* AMF_CONTEXT_H */
