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

#if !defined(OGS_PROTO_INSIDE) && !defined(OGS_PROTO_COMPILATION)
#error "This header cannot be included directly."
#endif

#ifndef OGS_PROTO_TYPES_H
#define OGS_PROTO_TYPES_H

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

#define OGS_MAX_NUM_OF_SESS             4   /* Num of APN(Session) per UE */
#define OGS_MAX_NUM_OF_BEARER           4   /* Num of Bearer per Session */
#define OGS_BEARER_PER_UE               8   /* Num of Bearer per UE */
#define OGS_MAX_NUM_OF_GTPU_BUFFER      64  /* Num of GTPU Buffer per UE */

/*
 * TS24.008
 * 10.5.6.12 Traffic Flow Template
 * Table 10.5.162: Traffic flow template information element
 *
 * Number of packet filters (octet 3)
 * The number of packet filters contains the binary coding
 * for the number of packet filters in the packet filter list.
 * The number of packet filters field is encoded in bits 4
 * through 1 of octet 3 where bit 4 is the most significant
 * and bit 1 is the least significant bit.
 *
 * For the "delete existing TFT" operation and
 * for the "no TFT operation", the number of packet filters shall be
 * coded as 0. For all other operations, the number of packet filters
 * shall be greater than 0 and less than or equal to 15.
 *
 * TS24.501
 * 9.11.4.13 QoS rules
 * Table 9.11.4.13.1: QoS rules information element
 *
 * For the "delete existing QoS rule" operation and for the "modify existing
 * QoS rule without modifying packet filters" operation, the number of packet
 * filters shall be coded as 0. For the "create new QoS rule" operation
 * and the "modify existing QoS rule and replace all packet filters" operation,
 * the number of packet filters shall be greater than or equal to 0
 * and less than or equal to 15. For all other operations, the number of packet
 * filters shall be greater than 0 and less than or equal to 15.
 *
 * The array of TLV messages is limited to 15.
 * So, Flow(PDI.SDF_Filter) in PDR is limited to 15.
 *
 * Therefore, we defined the maximum number of flows as 15.
 */
#define OGS_MAX_NUM_OF_FLOW_IN_PDR      15
#define OGS_MAX_NUM_OF_FLOW_IN_GTP      OGS_MAX_NUM_OF_FLOW_IN_PDR
#define OGS_MAX_NUM_OF_FLOW_IN_NAS      OGS_MAX_NUM_OF_FLOW_IN_PDR
#define OGS_MAX_NUM_OF_FLOW_IN_PCC_RULE OGS_MAX_NUM_OF_FLOW_IN_PDR
#define OGS_MAX_NUM_OF_FLOW_IN_MEDIA_SUB_COMPONENT OGS_MAX_NUM_OF_FLOW_IN_PDR
#define OGS_MAX_NUM_OF_FLOW_IN_BEARER   15

#define OGS_MAX_NUM_OF_GTPU_RESOURCE    4
#define OGS_MAX_NUM_OF_FRAMED_ROUTES_IN_PDI 8

#define OGS_PLMN_ID_LEN                 3
#define OGS_MAX_PLMN_ID_BCD_LEN         6

#define OGS_CHRGCHARS_LEN               2

#define OGS_MSIN_LEN                    5

#define OGS_BCD_TO_BUFFER_LEN(x)        (((x)+1)/2)
#define OGS_MAX_IMSI_BCD_LEN            15
#define OGS_MAX_IMSI_LEN                \
    OGS_BCD_TO_BUFFER_LEN(OGS_MAX_IMSI_BCD_LEN)

#define OGS_MAX_IMEISV_BCD_LEN          16
#define OGS_MAX_IMEISV_LEN              \
    OGS_BCD_TO_BUFFER_LEN(OGS_MAX_IMEISV_BCD_LEN)

#define OGS_MAX_MSISDN_BCD_LEN          15
#define OGS_MAX_MSISDN_LEN              \
    OGS_BCD_TO_BUFFER_LEN(OGS_MAX_MSISDN_BCD_LEN)

#define OGS_MAX_NUM_OF_CELL_ID          16
#define OGS_MAX_NUM_OF_ENB_ID           16
#define OGS_MAX_NUM_OF_DNN              16
#define OGS_MAX_NUM_OF_APN              OGS_MAX_NUM_OF_DNN
#define OGS_MAX_NUM_OF_HOSTNAME         16
#define OGS_MAX_DNN_LEN                 100
#define OGS_MAX_APN_LEN                 OGS_MAX_DNN_LEN
#define OGS_MAX_PCO_LEN                 251
#define OGS_MAX_EPCO_LEN                65535
#define OGS_MAX_FQDN_LEN                256

#define OGS_MAX_NUM_OF_ALGORITHM        8

#define OGS_MAX_5G_GUTI_LEN             28

#define OGS_MAX_NUM_OF_SERVED_GUMMEI    8   /* maxnoofRATs: 8 */
#define OGS_MAX_NUM_OF_SERVED_GUAMI     256 /* maxnoofServedGUAMIs: 256 */
#define OGS_MAX_NUM_OF_SUPPORTED_TA     256 /* maxnoofTACs: 256 */

/*
 * <December 3, 2023>
 * If I set it to 1024, the AMF crashes in the 'meson test -v registration'.
 * So for now, I will use 512. Once I figure out the cause of this problem,
 * I will try 1024.
 *
 * <December 4, 2023>
 * After increasing the delay in test/app/5gc-init.c from 300ms to 500ms,
 * the problem has been resolved. It seems that as the context memory increases,
 * it takes time for the AMF execution to be completed."
 */
#define OGS_MAX_NUM_OF_SLICE_SUPPORT    1024 /* maxnoofSliceItems: 1024 */

#define OGS_MAX_NUM_OF_PLMN_PER_MME     32  /* maxnoofPLMNs(MME): 32 */
#define OGS_MAX_NUM_OF_PLMN             12  /* maxnoofPLMNs(AMF): 12 */
#define OGS_MAX_NUM_OF_BPLMN            OGS_MAX_NUM_OF_PLMN

#define OGS_MAX_NUM_OF_TAI              16
#define OGS_MAX_NUM_OF_SLICE            8

#define OGS_NEXT_ID(__id, __min, __max) \
    ((__id) = ((__id) == (__max) ? (__min) : ((__id) + 1)))
#define OGS_COMPARE_ID(__id1, __id2, __max) \
    ((__id2) > (__id1) ? ((__id2) - (__id1) < ((__max)-1) ? -1 : 1) : \
     (__id1) > (__id2) ? ((__id1) - (__id2) < ((__max)-1) ? 1 : -1) : 0)

#define OGS_TIME_TO_BCD(x) \
    (((((x) % 10) << 4) & 0xf0) | (((x) / 10) & 0x0f))

/* 3GPP TS 24.007 Table 11.6: */
#define OGS_NAS_PROCEDURE_TRANSACTION_IDENTITY_UNASSIGNED 0
/* 3GPP TS 24.007 Table 11.2.3.1c.1: */
#define OGS_NAS_PDU_SESSION_IDENTITY_UNASSIGNED 0
#define OGS_NAS_PDU_SESSION_IDENTITY_MAX 255

bool ogs_pdu_session_id_is_valid(int psi);

#define OGS_ACCESS_TYPE_3GPP 1
#define OGS_ACCESS_TYPE_NON_3GPP 2
#define OGS_ACCESS_TYPE_BOTH_3GPP_AND_NON_3GPP 3

#define OGS_MAX_QOS_FLOW_ID             63

#define OGS_IMSI_STRING "imsi"
#define OGS_MSISDN_STRING "msisdn"
#define OGS_IMEISV_STRING "imeisv"

#define OGS_ACCESS_RESTRICTION_DATA_STRING "access_restriction_data"
#define OGS_SUBSCRIBER_STATUS_STRING "subscriber_status"
#define OGS_OPERATOR_DETERMINED_BARRING_STRING "operator_determined_barring"
#define OGS_NETWORK_ACCESS_MODE_STRING "network_access_mode"
#define OGS_SUBSCRIBED_RAU_TAU_TIMER_STRING "subscribed_rau_tau_timer"

#define OGS_SECURITY_STRING "security"
#define OGS_K_STRING "k"
#define OGS_OPC_STRING "opc"
#define OGS_OP_STRING "op"
#define OGS_AMF_STRING "amf"
#define OGS_RAND_STRING "rand"
#define OGS_SQN_STRING "sqn"

#define OGS_MME_HOST_STRING "mme_host"
#define OGS_MME_REALM_STRING "mme_realm"
#define OGS_MME_TIMESTAMP_STRING "mme_timestamp"
#define OGS_PURGE_FLAG_STRING "purge_flag"

#define OGS_AMBR_STRING "ambr"
#define OGS_DOWNLINK_STRING "downlink"
#define OGS_UPLINK_STRING "uplink"
#define OGS_VALUE_STRING "value"
#define OGS_UNIT_STRING "unit"

#define OGS_POLICY_STRING "policy"
#define OGS_SLICE_STRING "slice"
#define OGS_MBS_ALLOWED_STRING "mbs_allowed"
#define OGS_MBS_ALLOWED_SESSION_ID_STRING "mbs_allowed_session_id"
#define OGS_UE_MBS_ASSISTANCE_INFO_STRING "ue_mbs_assistance_info"
#define OGS_MBS_SERVICE_ID_STRING "mbs_service_id"
#define OGS_QMC_CONFIG_INFO_STRING "qmc_config_info"
#define OGS_MBSR_OPERATION_ALLOWED_STRING "mbsr_operation_allowed"
#define OGS_CAG_DATA_STRING "cag_data"
#define OGS_PP_DATA_STRING "pp_data"
#define OGS_MCC_STRING "mcc"
#define OGS_MNC_STRING "mnc"
#define OGS_SST_STRING "sst"
#define OGS_SD_STRING "sd"
#define OGS_DEFAULT_INDICATOR_STRING "default_indicator"
#define OGS_SESSION_STRING "session"
#define OGS_NAME_STRING "name"
#define OGS_TYPE_STRING "type"
#define OGS_LBO_ROAMING_ALLOWED_STRING "lbo_roaming_allowed"
#define OGS_QOS_STRING "qos"
#define OGS_INDEX_STRING "index"
#define OGS_ARP_STRING "arp"
#define OGS_PRIORITY_LEVEL_STRING "priority_level"
#define OGS_PRE_EMPTION_CAPABILITY_STRING "pre_emption_capability"
#define OGS_PRE_EMPTION_VULNERABILITY_STRING "pre_emption_vulnerability"

#define OGS_PCC_RULE_STRING "pcc_rule"
#define OGS_MBR_STRING "mbr"
#define OGS_GBR_STRING "gbr"
#define OGS_FLOW_STRING "flow"
#define OGS_DIRECTION_STRING "direction"
#define OGS_DESCRIPTION_STRING "description"

#define OGS_SMF_STRING "smf"
#define OGS_IPV4_STRING "ipv4"
#define OGS_IPV6_STRING "ipv6"
#define OGS_UE_STRING "ue"
#define OGS_IPV4_FRAMED_ROUTES_STRING "ipv4_framed_routes"
#define OGS_IPV6_FRAMED_ROUTES_STRING "ipv6_framed_routes"

/************************************
 * PLMN_ID Structure                */
typedef struct ogs_plmn_id_s {
ED2(uint8_t mcc2:4;,
    uint8_t mcc1:4;)
ED2(uint8_t mnc1:4;,
    uint8_t mcc3:4;)
ED2(uint8_t mnc3:4;,
    uint8_t mnc2:4;)
} __attribute__ ((packed)) ogs_plmn_id_t;

uint32_t ogs_plmn_id_hexdump(const void *plmn_id);

uint16_t ogs_plmn_id_mcc(const ogs_plmn_id_t *plmn_id);
uint16_t ogs_plmn_id_mnc(const ogs_plmn_id_t *plmn_id);
uint16_t ogs_plmn_id_mnc_len(const ogs_plmn_id_t *plmn_id);

void *ogs_plmn_id_build(ogs_plmn_id_t *plmn_id,
        uint16_t mcc, uint16_t mnc, uint16_t mnc_len);

char *ogs_plmn_id_mcc_string(const ogs_plmn_id_t *plmn_id);
char *ogs_plmn_id_mnc_string(const ogs_plmn_id_t *plmn_id);

#define OGS_PLMNIDSTRLEN    (sizeof(ogs_plmn_id_t)*2+1)
char *ogs_plmn_id_to_string(const ogs_plmn_id_t *plmn_id, char *buf);

char *ogs_serving_network_name_from_plmn_id(const ogs_plmn_id_t *plmn_id);
char *ogs_home_network_domain_from_plmn_id(const ogs_plmn_id_t *plmn_id);
char *ogs_epc_domain_from_plmn_id(const ogs_plmn_id_t *plmn_id);
char *ogs_nrf_fqdn_from_plmn_id(const ogs_plmn_id_t *plmn_id);
char *ogs_nssf_fqdn_from_plmn_id(const ogs_plmn_id_t *plmn_id);
char *ogs_dnn_oi_from_plmn_id(const ogs_plmn_id_t *plmn_id);
char *ogs_dnn_oi_from_fqdn(char *fqdn);
uint16_t ogs_plmn_id_mnc_from_fqdn(char *fqdn);
uint16_t ogs_plmn_id_mcc_from_fqdn(char *fqdn);

/*************************
 * NAS PLMN_ID Structure */
typedef struct ogs_nas_plmn_id_s {
ED2(uint8_t mcc2:4;,
    uint8_t mcc1:4;)
ED2(uint8_t mnc3:4;,
    uint8_t mcc3:4;)
ED2(uint8_t mnc2:4;,
    uint8_t mnc1:4;)
} __attribute__ ((packed)) ogs_nas_plmn_id_t;

void *ogs_nas_from_plmn_id(
        ogs_nas_plmn_id_t *ogs_nas_plmn_id, const ogs_plmn_id_t *plmn_id);
void *ogs_nas_to_plmn_id(
        ogs_plmn_id_t *plmn_id, const ogs_nas_plmn_id_t *ogs_nas_plmn_id);

/************************************
 * AMF_ID Structure                 */
typedef struct ogs_amf_id_s {
    uint8_t region;
    uint8_t set1;
ED2(uint8_t set2:2;,
    uint8_t pointer:6;)
} __attribute__ ((packed)) ogs_amf_id_t;

typedef struct ogs_guami_s {
    ogs_plmn_id_t plmn_id;
    ogs_amf_id_t amf_id;
} ogs_guami_t;

uint32_t ogs_amf_id_hexdump(const ogs_amf_id_t *amf_id);

ogs_amf_id_t *ogs_amf_id_from_string(ogs_amf_id_t *amf_id, const char *hex);
char *ogs_amf_id_to_string(const ogs_amf_id_t *amf_id);

uint8_t ogs_amf_region_id(const ogs_amf_id_t *amf_id);
uint16_t ogs_amf_set_id(const ogs_amf_id_t *amf_id);
uint8_t ogs_amf_pointer(const ogs_amf_id_t *amf_id);

ogs_amf_id_t *ogs_amf_id_build(ogs_amf_id_t *amf_id,
        uint8_t region, uint16_t set, uint8_t pointer);

/************************************
 * 9.11.3.4 5GS mobile identity
 * - Protection Scheme */
#define OGS_PROTECTION_SCHEME_NULL 0
#define OGS_PROTECTION_SCHEME_PROFILE_A 1
#define OGS_PROTECTION_SCHEME_PROFILE_B 2

/************************************
 * SUPI/GPSI/GUTI                   */
#define OGS_ID_SUPI_TYPE_IMSI "imsi"
#define OGS_ID_GPSI_TYPE_MSISDN "msisdn"
#define OGS_ID_SUPI_TYPE_IMEISV "imeisv"
#define OGS_ID_5G_GUTI_TYPE "5g-guti"
char *ogs_id_get_type(const char *str);
char *ogs_id_get_value(const char *str);
bool ogs_id_get_type_value(const char *str, char **type, char **value);
bool ogs_bcd_string_is_valid(const char *bcd, int max_len);
bool ogs_imsi_bcd_is_valid(const char *imsi_bcd);
bool ogs_imeisv_bcd_is_valid(const char *imeisv_bcd);
int ogs_supi_to_imsi_bcd(
        const char *supi, char *imsi_bcd, bool *imsi_supi);

/************************************
 * TAI Structure                    */
typedef struct ogs_eps_tai_s {
    ogs_plmn_id_t plmn_id;
    uint16_t tac;
} __attribute__ ((packed)) ogs_eps_tai_t;

typedef struct ogs_5gs_tai_s {
    ogs_plmn_id_t plmn_id;
    ogs_uint24_t tac;
} __attribute__ ((packed)) ogs_5gs_tai_t;

typedef struct ogs_e_cgi_s {
    ogs_plmn_id_t plmn_id;
    uint32_t cell_id; /* 28 bit */
} __attribute__ ((packed)) ogs_e_cgi_t;

typedef struct ogs_nr_cgi_s {
    ogs_plmn_id_t plmn_id;
    uint64_t cell_id; /* 36 bit */
} __attribute__ ((packed)) ogs_nr_cgi_t;

/************************************
 * S-NSSAI Structure                */
#define OGS_S_NSSAI_NO_SD_VALUE     0xffffff
typedef struct ogs_s_nssai_s {
    uint8_t sst;
    ogs_uint24_t sd;
} __attribute__ ((packed)) ogs_s_nssai_t;

char *ogs_s_nssai_sd_to_string(const ogs_uint24_t sd);
ogs_uint24_t ogs_s_nssai_sd_from_string(const char *hex);

/**************************************************
 * Common Structure
 * S1AP : 9.2.2.1 Transport Layer Address, See 36.414
 * GTP : 8.22 Fully Qualified TEID (F-TEID) */
#define OGS_IPV4_LEN                        4
#define OGS_IPV6_LEN                        16
#define OGS_IPV6_DEFAULT_PREFIX_LEN         64
#define OGS_IPV6_128_PREFIX_LEN             128
#define OGS_IPV4V6_LEN                      20
typedef struct ogs_ip_s {
    uint32_t addr;
    uint8_t addr6[OGS_IPV6_LEN];
    uint32_t len;
ED3(uint8_t ipv4:1;,
    uint8_t ipv6:1;,
    uint8_t reserved:6;)
} ogs_ip_t;

int ogs_ip_to_sockaddr(ogs_ip_t *ip, uint16_t port, ogs_sockaddr_t **list);
int ogs_sockaddr_to_ip(
        ogs_sockaddr_t *addr, ogs_sockaddr_t *addr6, ogs_ip_t *ip);

char *ogs_ipv4_to_string(uint32_t addr);
char *ogs_ipv6addr_to_string(const uint8_t *addr6);
char *ogs_ipv6prefix_to_string(const uint8_t *addr6, uint8_t prefixlen);
int ogs_ipv4_from_string(uint32_t *addr, const char *string);
int ogs_ipv6addr_from_string(uint8_t *addr6, const char *string);
int ogs_ipv6prefix_from_string(
        uint8_t *addr6, uint8_t *prefixlen, const char *string);

/**************************************************
 * GTPv1-C: TS 29.060 7.7.27 End User Address (EUA) */
#define OGS_PDP_EUA_ORG_ETSI 0
#define OGS_PDP_EUA_ORG_IETF 1
#define OGS_PDP_EUA_ETSI_PPP 1
#define OGS_PDP_EUA_IETF_IPV4 0x21
#define OGS_PDP_EUA_IETF_IPV6 0x57
#define OGS_PDP_EUA_IETF_IPV4V6 0x8D
typedef struct ogs_eua_s {
ED2(uint8_t spare:4;,
    uint8_t organization:4;)
    uint8_t type;
    union {
        /* PDU_SESSION_TYPE_IPV4 */
        uint32_t addr;

        /* PDU_SESSION_TYPE_IPV6 */
        uint8_t addr6[OGS_IPV6_LEN];

        /* PDU_SESSION_TYPE_IPV4V6 */
        struct {
            uint32_t addr;
            uint8_t addr6[OGS_IPV6_LEN];
        } __attribute__ ((packed)) both;
    };
} __attribute__ ((packed)) ogs_eua_t;

/**************************************************
 * GTPv2-C: TS 29.274 8.14 PDN Address Allocation (PAA) */
#define OGS_PAA_IPV4_LEN                                5
#define OGS_PAA_IPV6_LEN                                18
#define OGS_PAA_IPV4V6_LEN                              22
typedef struct ogs_paa_s {
ED2(uint8_t spare:5;,
/* 8.34 PDN Type  */
    uint8_t session_type:3;)
    union {
        /* PDU_SESSION_TYPE_IPV4 */
        uint32_t addr;

        /* PDU_SESSION_TYPE_IPV6 */
        struct {
            /* the IPv6 Prefix Length */
            uint8_t len;
            /* IPv6 Prefix and Interface Identifier */
            uint8_t addr6[OGS_IPV6_LEN];
        };

        /* PDU_SESSION_TYPE_IPV4V6 */
        struct {
            struct {
                /* the IPv6 Prefix Length */
                uint8_t len;
                /* IPv6 Prefix and Interface Identifier */
                uint8_t addr6[OGS_IPV6_LEN];
            };
            uint32_t addr;
        } __attribute__ ((packed)) both;
    };
} __attribute__ ((packed)) ogs_paa_t;

/*
 *  Bitrate Upper Bound According to 3GPP Standards
 *
 *  EPC (S1AP): 3GPP TS 36.413 §9.2.1.19 Bit Rate
 *      - Maximum allowed bitrate value specified for EPC
 *
 *  5GC (NGAP): 3GPP TS 38.414 §9.3.1.4 Bit Rate
 *      - Defines larger bitrate ceiling due to 5GC performance model
 *
 *  NOTE: These values represent the upper boundary (ceiling) of the encode
 *        bitrate field in each control-plane protocol.
 */
#define OGS_MAX_BITRATE_S1AP    10000000000UL        /* S1AP / EPC */
#define OGS_MAX_BITRATE_NGAP    4000000000000UL      /* NGAP / 5GC */


typedef struct ogs_bitrate_s {
    uint64_t downlink;        /* bits per seconds */
    uint64_t uplink;          /* bits per seconds */
} ogs_bitrate_t;

int ogs_check_br_conf(ogs_bitrate_t *br);

/**********************************
 * QoS Structure                 */
typedef struct ogs_qos_s {
#define OGS_QOS_INDEX_1                                       1
#define OGS_QOS_INDEX_2                                       2
#define OGS_QOS_INDEX_5                                       5
    uint8_t         index;

    struct {
    /* Values 1 to 8 should only be assigned for services that are
     * authorized to receive prioritized treatment within an operator domain.
     * Values 9 to 15 may be assigned to resources that are authorized
     * by the home network and thus applicable when a UE is roaming. */
        uint8_t     priority_level;
/*
 * Ch 7.3.40 Allocation-Retenion-Proirty in TS 29.272 V15.9.0
 *
 * If the Pre-emption-Capability AVP is not present in the
 * Allocation-Retention-Priority AVP, the default value shall be
 * PRE-EMPTION_CAPABILITY_DISABLED (1).
 *
 * If the Pre-emption-Vulnerability AVP is not present in the
 * Allocation-Retention-Priority AVP, the default value shall be
 * PRE-EMPTION_VULNERABILITY_ENABLED (0).
 *
 * However, to easily set up VoLTE service,
 * enable Pre-emption Capability/Vulnerablility
 * in Default Bearer
 */
#define OGS_EPC_PRE_EMPTION_DISABLED                        1
#define OGS_EPC_PRE_EMPTION_ENABLED                         0

#define OGS_5GC_PRE_EMPTION_DISABLED                        1
#define OGS_5GC_PRE_EMPTION_ENABLED                         2
        uint8_t     pre_emption_capability;
        uint8_t     pre_emption_vulnerability;
    } arp;

    ogs_bitrate_t   mbr;  /* Maxmimum Bit Rate (MBR) */
    ogs_bitrate_t   gbr;  /* Guaranteed Bit Rate (GBR) */
    bool            qnc;  /* QoS Notification Control: the access network notifies when the GFBR cannot be guaranteed (TS 29.512 table 5.6.2.6-1) */
} ogs_qos_t;

int ogs_check_qos_conf(ogs_qos_t *qos);

/**********************************
 * TS29.212
 * Ch 5.3.65 Flow-Direction AVP
 *
 * The Flow-Direction AVP (AVP code 1080) is of type Enumerated.
 * It indicates the direction/directions that a filter is applicable,
 * downlink only, uplink only or both down- and uplink (bidirectional).
 *
 *  UNSPECIFIED (0)
 *    The corresponding filter applies for traffic to the UE (downlink),
 *    but has no specific direction declared. The service data flow detection
 *    shall apply the filter for uplink traffic as if the filter was
 *    bidirectional. The PCRF shall not use the value UNSPECIFIED
 *    in filters created by the network in NW-initiated procedures.
 *    The PCRF shall only include the value UNSPECIFIED in filters
 *    in UE-initiated procedures if the same value is received from
 *    in the CCR request from the PCEF.
 *
 *  DOWNLINK (1)
 *    The corresponding filter applies for traffic to the UE.
 *
 *  UPLINK (2)
 *    The corresponding filter applies for traffic from the UE.
 *
 *  BIDIRECTIONAL (3)
 *    The corresponding filter applies for traffic both to and from the UE.
 *
 *  NOTE: The corresponding filter data is unidirectional. The filter
 *        for the opposite direction has the same parameters, but having
 *        the source and destination address/port parameters swapped.
 */
#define OGS_FLOW_UNSPECIFIED      0
#define OGS_FLOW_DOWNLINK_ONLY    1
#define OGS_FLOW_UPLINK_ONLY      2
#define OGS_FLOW_BIDIRECTIONAL    3
typedef struct ogs_flow_s {
    uint8_t direction;
    char *description;
} ogs_flow_t;

#define OGS_FLOW_FREE(__fLOW) \
    do { \
        if ((__fLOW)->description) { \
            ogs_free((__fLOW)->description); \
        } \
        else \
            ogs_assert_if_reached(); \
    } while(0)

/**********************************
 * TS29.212
 * Ch 5.3.2 Charging-Rule-Install AVP
 *
 * PCC Rule Structure
 */
/* PDU Set level QoS parameters (PduSetQosPara of TS 29.571): the delay budget in ms, the error rate as the string of PacketErrRate */
#define OGS_QOS_ERROR_RATE_LEN 8
typedef struct ogs_pdu_set_qos_s {
    bool presence;
    bool delay_budget_presence;
    uint32_t delay_budget;
    char error_rate[OGS_QOS_ERROR_RATE_LEN];
#define OGS_PDU_SET_HANDLING_NONE 0
#define OGS_PDU_SET_ALL_PDUS_NEEDED 1
#define OGS_PDU_SET_ALL_PDUS_NOT_NEEDED 2
    uint8_t handling_info;
    bool removed;       /* a null value of the update removes the parameters */
} ogs_pdu_set_qos_t;

#define OGS_MAX_NUM_OF_ALT_QOS 8
#define OGS_ALT_QOS_ID_LEN 96
/* The Alternative QoS parameter sets of a rule, highest priority first (TS 29.512 V19.7.0 clause 4.2.6.2.1, "refAltQosParams") */
typedef struct ogs_alt_qos_s {
    int num_of_set;
    struct {
        char id[OGS_ALT_QOS_ID_LEN];        /* qosId of the QosData of the set */
        char reference[OGS_ALT_QOS_ID_LEN]; /* the QoS reference of the AF that the set stands for, "" when none */
        bool pdb_presence;
        uint32_t pdb;                       /* packet delay budget in ms */
        char per[OGS_QOS_ERROR_RATE_LEN];   /* packet error rate, "" when absent */
        ogs_bitrate_t gbr;
        ogs_pdu_set_qos_t pdu_set_dl, pdu_set_ul;
    } set[OGS_MAX_NUM_OF_ALT_QOS];
} ogs_alt_qos_t;

typedef struct ogs_pcc_rule_s {
#define OGS_PCC_RULE_TYPE_INSTALL               1
#define OGS_PCC_RULE_TYPE_REMOVE                2
    uint8_t type;

    char *id;   /* 5GC */
    char *name; /* EPC */

    ogs_flow_t flow[OGS_MAX_NUM_OF_FLOW_IN_PCC_RULE];
    int num_of_flow;

    int flow_status;
    uint32_t precedence;
    uint32_t rating_group;

    /* 5GC: explicit indication of ECN marking for L4S support (l4sInd of the TrafficControlData of TS 29.512): 0 none, then UL, DL, UL and DL */
#define OGS_PCC_RULE_L4S_NONE 0
#define OGS_PCC_RULE_L4S_UL 1
#define OGS_PCC_RULE_L4S_DL 2
#define OGS_PCC_RULE_L4S_UL_DL 3
    int l4s_ind;

    char *um_id; /* 5GC: the usage monitoring data that the rule refers to (TS 29.512 clause 5.6.2.2 refUmData) */

    /* 5GC: QoS monitoring of the packet delay that the rule refers to (refQosMon, QosMonitoringData of TS 29.512); delays and thresholds in ms, times in s */
    struct {
        bool presence;
        bool dl_delay;
        bool ul_delay;
        bool rt_delay;
        bool event_triggered;
        bool periodic;
        bool thr_dl_presence;
        bool thr_ul_presence;
        bool thr_rt_presence;
        uint32_t thr_dl;
        uint32_t thr_ul;
        uint32_t thr_rt;
        bool wait_time_presence;
        uint32_t wait_time;
        bool rep_period_presence;
        uint32_t rep_period;
    } qos_mon;

    /*
     * 5GC: Alternative QoS parameter sets of the rule (refAltQosParams and the QosData they refer to, TS 29.512 V19.7.0 clauses 4.2.6.2.1 and
     * 5.6.2.7), the first set has the highest priority; PDU Set QoS parameters of the rule (pduSetQosDl and pduSetQosUl of its QosData, clause 4.2.6.6.2).
     */
    ogs_alt_qos_t alt_qos;
    ogs_pdu_set_qos_t pdu_set_dl, pdu_set_ul;

    /*
     * 5GC: the Protocol Description of the downlink and the uplink as JSON text, "" when none (protoDescDl and protoDescUl of the PCC rule,
     * TS 29.512 V19.7.0 clause 4.2.6.10.3); the indications of dynamically changing traffic characteristics (datBurstSizeInd and
     * timetoNextBurstInd of the TrafficControlData, expTranInd of the PCC rule, clauses 4.2.6.10.6, 4.2.6.10.9 and 4.2.6.10.7); the
     * (S)RTP Multiplexed Media Identification Information of each flow as JSON text of the arrays of MpxMediaInfo, parallel to flow[]
     * (mpxMediaUlInfos and mpxMediaDlInfos of its FlowInformation, clause 4.2.6.10.5).
     */
#define OGS_PROTO_DESC_LEN 1024
#define OGS_MPX_INFO_LEN 192
    char proto_desc_dl[OGS_PROTO_DESC_LEN];
    char proto_desc_ul[OGS_PROTO_DESC_LEN];
    bool dat_burst_size_ind;
    bool time_to_next_burst_ind;
    bool exp_tran_ind;
    struct {
        char ul[OGS_MPX_INFO_LEN];
        char dl[OGS_MPX_INFO_LEN];
    } mpx[OGS_MAX_NUM_OF_FLOW_IN_PCC_RULE];

    ogs_qos_t  qos;
} ogs_pcc_rule_t;

#define OGS_STORE_PCC_RULE(__dST, __sRC) \
    do { \
        int __iNDEX; \
        ogs_assert((__sRC) != NULL); \
        ogs_assert((__dST) != NULL); \
        OGS_PCC_RULE_FREE(__dST); \
        (__dST)->type = (__sRC)->type; \
        if ((__sRC)->name) { \
            (__dST)->name = ogs_strdup((__sRC)->name); \
            ogs_assert((__dST)->name); \
        } \
        if ((__sRC)->id) { \
            (__dST)->id = ogs_strdup((__sRC)->id); \
            ogs_assert((__dST)->id); \
        } \
        for (__iNDEX = 0; __iNDEX < (__sRC)->num_of_flow; __iNDEX++) { \
            (__dST)->flow[__iNDEX].direction = \
                (__sRC)->flow[__iNDEX].direction; \
            (__dST)->flow[__iNDEX].description = \
                ogs_strdup((__sRC)->flow[__iNDEX].description);  \
            ogs_assert((__dST)->flow[__iNDEX].description); \
        } \
        (__dST)->num_of_flow = (__sRC)->num_of_flow; \
        (__dST)->flow_status = (__sRC)->flow_status; \
        (__dST)->l4s_ind = (__sRC)->l4s_ind; \
        if ((__sRC)->um_id) { \
            (__dST)->um_id = ogs_strdup((__sRC)->um_id); \
            ogs_assert((__dST)->um_id); \
        } \
        (__dST)->precedence = (__sRC)->precedence; \
        memcpy(&(__dST)->qos_mon, &(__sRC)->qos_mon, sizeof((__sRC)->qos_mon)); \
        memcpy(&(__dST)->alt_qos, &(__sRC)->alt_qos, sizeof((__sRC)->alt_qos)); \
        memcpy(&(__dST)->pdu_set_dl, &(__sRC)->pdu_set_dl, sizeof((__sRC)->pdu_set_dl)); \
        memcpy(&(__dST)->pdu_set_ul, &(__sRC)->pdu_set_ul, sizeof((__sRC)->pdu_set_ul)); \
        memcpy((__dST)->proto_desc_dl, (__sRC)->proto_desc_dl, sizeof((__sRC)->proto_desc_dl)); \
        memcpy((__dST)->proto_desc_ul, (__sRC)->proto_desc_ul, sizeof((__sRC)->proto_desc_ul)); \
        (__dST)->dat_burst_size_ind = (__sRC)->dat_burst_size_ind; \
        (__dST)->time_to_next_burst_ind = (__sRC)->time_to_next_burst_ind; \
        (__dST)->exp_tran_ind = (__sRC)->exp_tran_ind; \
        memcpy((__dST)->mpx, (__sRC)->mpx, sizeof((__sRC)->mpx)); \
        memcpy(&(__dST)->qos, &(__sRC)->qos, sizeof(ogs_qos_t)); \
    } while(0)

#define OGS_PCC_RULE_FREE(__pCCrULE) \
    do { \
        int __pCCrULE_iNDEX; \
        ogs_assert((__pCCrULE) != NULL); \
        if ((__pCCrULE)->id) \
            ogs_free((__pCCrULE)->id); \
        if ((__pCCrULE)->name) \
            ogs_free((__pCCrULE)->name); \
        if ((__pCCrULE)->um_id) \
            ogs_free((__pCCrULE)->um_id); \
        for (__pCCrULE_iNDEX = 0; \
            __pCCrULE_iNDEX < (__pCCrULE)->num_of_flow; __pCCrULE_iNDEX++) { \
            OGS_FLOW_FREE(&((__pCCrULE)->flow[__pCCrULE_iNDEX])); \
        } \
        memset((__pCCrULE), 0, sizeof(ogs_pcc_rule_t)); \
    } while(0)

/**********************************
 * PDN Structure                 */
typedef struct ogs_session_s {
    char *name;

    uint32_t context_identifier; /* EPC */
    bool default_dnn_indicator; /* 5GC */

    uint8_t charging_characteristics[OGS_CHRGCHARS_LEN];
    bool charging_characteristics_presence;

#define OGS_PDU_SESSION_TYPE_IPV4                   1
#define OGS_PDU_SESSION_TYPE_IPV6                   2
#define OGS_PDU_SESSION_TYPE_IPV4V6                 3
#define OGS_PDU_SESSION_TYPE_UNSTRUCTURED           4
#define OGS_PDU_SESSION_TYPE_ETHERNET               5

#define OGS_PDU_SESSION_TYPE_TO_DIAMETER(x)         ((x)-1)
#define OGS_PDU_SESSION_TYPE_FROM_DIAMETER(x)       ((x)+1)
    uint8_t session_type;

    bool lbo_roaming_allowed; /* true: Allowed, false: Not allowed */

#define OGS_SSC_MODE_1                              1
#define OGS_SSC_MODE_2                              2
#define OGS_SSC_MODE_3                              3
    uint8_t ssc_mode;

    ogs_qos_t qos;
    ogs_bitrate_t ambr; /* APN-AMBR */

    ogs_ip_t ue_ip;
    char **ipv4_framed_routes;
    char **ipv6_framed_routes;
    ogs_ip_t smf_ip;
} ogs_session_t;

int ogs_fqdn_build(char *dst, const char *src, int len);
int ogs_fqdn_parse(char *dst, const char *src, int len);

/**************************************************
 * Protocol Configuration Options Structure
 * 8.13 Protocol Configuration Options (PCO)
 * 10.5.6.3 Protocol configuration options in 3GPP TS 24.008
 * RFC 3232 [103]
 * RFC 1661 [102] */
#define OGS_PCO_PPP_FOR_USE_WITH_IP_PDP_TYPE_OR_IP_PDN_TYPE 0

#define OGS_PCO_ID_INTERNET_PROTOCOL_CONTROL_PROTOCOL           0x8021
#define OGS_PCO_ID_PASSWORD_AUTHENTICATION_PROTOCOL             0xc023
#define OGS_PCO_ID_CHALLENGE_HANDSHAKE_AUTHENTICATION_PROTOCOL  0xc223
#define OGS_PCO_ID_P_CSCF_IPV6_ADDRESS_REQUEST                  0x0001
#define OGS_PCO_ID_DNS_SERVER_IPV6_ADDRESS_REQUEST              0x0003
#define OGS_PCO_ID_MS_SUPPORTS_BCM                              0x0005
#define OGS_PCO_ID_IP_ADDRESS_ALLOCATION_VIA_NAS_SIGNALLING     0x000a
#define OGS_PCO_ID_P_CSCF_IPV4_ADDRESS_REQUEST                  0x000c
#define OGS_PCO_ID_DNS_SERVER_IPV4_ADDRESS_REQUEST              0x000d
#define OGS_PCO_ID_IPV4_LINK_MTU_REQUEST                        0x0010
#define OGS_PCO_ID_MS_SUPPORT_LOCAL_ADDR_TFT_INDICATOR          0x0011
#define OGS_PCO_ID_P_CSCF_RE_SELECTION_SUPPORT                  0x0012

enum ogs_pco_ipcp_options {
    OGS_IPCP_OPT_IPADDR = 3,
    OGS_IPCP_OPT_PRIMARY_DNS = 129,
    OGS_IPCP_OPT_SECONDARY_DNS = 131,
};

typedef struct ogs_pco_ipcp_options_s {
    uint8_t type;
    uint8_t len;
    uint32_t addr;
} __attribute__ ((packed)) ogs_pco_ipcp_options_t;

#define OGS_PCO_MAX_NUM_OF_IPCP_OPTIONS 4
typedef struct ogs_pco_ipcp_s {
    uint8_t code;
    uint8_t identifier;
    uint16_t len;
    ogs_pco_ipcp_options_t options[OGS_PCO_MAX_NUM_OF_IPCP_OPTIONS];
} __attribute__ ((packed)) ogs_pco_ipcp_t;

typedef struct ogs_pco_pap_s {
    uint8_t code;
    uint8_t identifier;
    uint16_t len;
    uint8_t welcome_len;
    char welcome[255];
} __attribute__ ((packed)) ogs_pco_pap_t;

typedef struct ogs_pco_chap_s {
    uint8_t code;
    uint8_t identifier;
    uint16_t len;
} __attribute__ ((packed)) ogs_pco_chap_t;

typedef struct ogs_pco_id_s {
    uint16_t id;
    uint8_t len;
    void *data;
} ogs_pco_id_t;

#define OGS_MAX_NUM_OF_PROTOCOL_OR_CONTAINER_ID    32
typedef struct ogs_pco_s {
ED3(uint8_t ext:1;,
    uint8_t spare:4;,
    uint8_t configuration_protocol:3;)
    uint8_t num_of_id;
    ogs_pco_id_t ids[OGS_MAX_NUM_OF_PROTOCOL_OR_CONTAINER_ID];
} ogs_pco_t;

int ogs_pco_parse(ogs_pco_t *pco, unsigned char *data, int data_len);
int ogs_pco_build(unsigned char *data, int data_len, ogs_pco_t *pco);

/*
 * PFCP Specification
 *
 * TS29.244, Ch 8.2.82 User Plane IP Resource Information
 *
 * The following flags are coded within Octet 5:
 * - Bit 1 – V4: If this bit is set to "1", then the IPv4 address field
 *   shall be present, otherwise the IPv4 address field shall not be present.
 * - Bit 2 – V6: If this bit is set to "1", then the IPv6 address field
 *   shall be present, otherwise the IPv6 address field shall not be present.
 * - Bit 3-5 – TEID Range Indication (TEIDRI): the value of this field
 *   indicates the number of bits in the most significant octet of a TEID
 *   that are used to partition the TEID range,
 *   e.g. if this field is set to "4", then the first 4 bits in the TEID
 *   are used to partition the TEID range.
 * - Bit 6 – Associated Network Instance (ASSONI): if this bit is set to "1",
 *   then the Network Instance field shall be present, otherwise the Network
 *   Instance field shall not be present.
 * - Bit 7 – Associated Source Interface (ASSOSI): if this bit is set to "1",
 *   then the Source Interface field shall be present,
 *   otherwise the Source Interface field shall not be present.
 * - Bit 8: Spare, for future use and set to 0.
 *
 * At least one of the V4 and V6 flags shall be set to "1",
 * and both may be set to "1".
 *
 * If both the ASSONI and ASSOSI flags are set to "0", this shall indicate
 * that the User Plane IP Resource Information provided can be used
 * by CP function for any Network Instance and any Source Interface
 * of GTP-U user plane in the UP function.  Octet 6 (TEID Range) shall be
 * present if the TEID Range Indication is not set to zero and
 * shall contain a value of the bits which are used to partition the TEID range.
 * E.g. if the TEID Range Indication is set to "4", then Octet 6 shall be
 * one of values between 0 and 15. When TEID Range Indication is set to zero,
 * the Octet 6 shall not be present, the TEID is not partitioned,
 * i.e. all TEID values are available for use by the CP function.
 *
 * Octets "m to (m+3)" and/or "p to (p+15)" (IPv4 address / IPv6 address fields)
 * , if present, shall contain the respective IP address values.
 *
 * Octets "k to l", if present, shall contain a Network Instance value
 * as encoded in octet "5 to n+4" of the Figure 8.2.4-1 in clause 8.2.4,
 * identifying a Network Instance with which the IP address or TEID Range
 * is associated.
 *
 * Octet r, if present, shall contain a Source Interface value as encoded
 * in octet 5 of the Figure 8.2.2-1 in clause 8.2.2,
 * identifying the Source Interface with which the IP address or TEID Range
 * is associated.
 */

/* Flags(1) + TEID Range(1) + IPV4(4) + IPV6(16) + Source Interface(1) = 23 */
#define OGS_MAX_USER_PLANE_IP_RESOURCE_INFO_LEN \
    (23 + (OGS_MAX_APN_LEN+1))
typedef struct ogs_user_plane_ip_resource_info_s {
    union {
        struct {
ED6(uint8_t     spare:1;,
    uint8_t     assosi:1;,
    uint8_t     assoni:1;,
    uint8_t     teidri:3;,
    uint8_t     v6:1;,
    uint8_t     v4:1;)
        };
        uint8_t flags;
    };

    /*
     * OGS_PFCP-GTPU-TEID   = INDEX              | TEID_RANGE
     * INDEX                = OGS_PFCP-GTPU-TEID & ~TEID_RANGE
     */
#define OGS_PFCP_GTPU_TEID_TO_INDEX(__tEID, __iND, __rANGE) \
    (__tEID & ~(__rANGE << (32 - __iND)))
#define OGS_PFCP_GTPU_INDEX_TO_TEID(__iNDEX, __iND, __rANGE) \
    (__iNDEX | (__rANGE << (32 - __iND)))
    uint8_t     teid_range;
    uint32_t    addr;
    uint8_t     addr6[OGS_IPV6_LEN];
    char        network_instance[OGS_MAX_APN_LEN+1];
    uint8_t     source_interface;
} __attribute__ ((packed)) ogs_user_plane_ip_resource_info_t;

int ogs_sockaddr_to_user_plane_ip_resource_info(
    ogs_sockaddr_t *addr, ogs_sockaddr_t *addr6,
    ogs_user_plane_ip_resource_info_t *info);

typedef struct ogs_slice_data_s {
    ogs_s_nssai_t s_nssai;
    bool default_indicator;

    uint32_t context_identifier; /* EPC for checking default APN */

#define OGS_ALL_APN_CONFIGURATIONS_INCLUDED 0
#define OGS_MODIFIED_ADDED_APN_CONFIGURATIONS_INCLUDED 1
    uint32_t all_apn_config_inc;

    int num_of_session;
    ogs_session_t session[OGS_MAX_NUM_OF_SESS];
} ogs_slice_data_t;

ogs_slice_data_t *ogs_slice_find_by_s_nssai(
        ogs_slice_data_t *slice_data, int num_of_slice_data,
        ogs_s_nssai_t *s_nssai);

/* TS 23.247 V18.8.0 cl.6.4.2 "MBS subscription data in UDM", Table 6.4.2-2:
 * "MBS allowed" and "Allowed MBS Session ID(s)", keyed by SUPI only (no
 * sub-key). The list of the MBS Session IDs that are eligible for MBS
 * assistance (ueMbsAssistanceInfo of TS 29.503 V19.7.0 table 6.1.6.2.84-1)
 * has the same shape and is kept next to them (assumption A-D8, the
 * coordinator's decision D8: the MBS subscription data is an element of the
 * subscriber document, read by the same DBI path as the other subscription
 * data).
 *
 * The two sizes below intentionally restate, as plain numeric literals,
 * the values of two constants already established elsewhere in this same
 * file for the same kind of thing (both further down, so cannot be
 * referenced directly by a struct defined here):
 *   - OGS_MAX_MBS_SERVICE_ID_LEN (6) for the MBS Service ID string length,
 *   - OGS_MAX_NUM_OF_TMGI (20) for the list bound -- that constant's own
 *     comment reads "NOTE (borieher): Not defined in the specs, limited to
 *     20 for now". TS 23.247 cl.6.4.2 itself gives no maximum for the
 *     Allowed MBS Session ID(s) list; reusing this codebase's existing,
 *     equally-unsourced bound for a TMGI list of the same shape is an
 *     engineering choice (rule 12), not a spec-derived one, made to avoid
 *     inventing a second, different, arbitrary number for an equivalent
 *     list. */
#define OGS_MAX_NUM_OF_MBS_ALLOWED_SESSION_ID 20
typedef struct ogs_mbs_allowed_session_id_s {
    /* Hex-string form of the MBS Service ID -- matches OpenAPI_tmgi_t's own
     * mbs_service_id shape (plain string), not the packed NAS/NGAP form,
     * since this goes straight into JSON/BSON. */
    char mbs_service_id[6+1];
    char mcc[3+1];
    char mnc[3+1];
} ogs_mbs_allowed_session_id_t;

typedef struct ogs_subscription_data_s {
#define OGS_ACCESS_RESTRICTION_UTRAN_NOT_ALLOWED                (1)
#define OGS_ACCESS_RESTRICTION_GERAN_NOT_ALLOWED                (1<<1)
#define OGS_ACCESS_RESTRICTION_GAN_NOT_ALLOWED                  (1<<2)
#define OGS_ACCESS_RESTRICTION_I_HSPA_EVOLUTION_NOT_ALLOWED     (1<<3)
#define OGS_ACCESS_RESTRICTION_WB_E_UTRAN_NOT_ALLOWED           (1<<4)
#define OGS_ACCESS_RESTRICTION_HO_TO_NON_3GPP_ACCESS_NOT_ALLOWED (1<<5)
#define OGS_ACCESS_RESTRICTION_NB_IOT_NOT_ALLOWED               (1<<6)
    uint32_t                access_restriction_data;
#define OGS_SUBSCRIBER_STATUS_SERVICE_GRANTED                   0
#define OGS_SUBSCRIBER_STATUS_OPERATOR_DETERMINED_BARRING       1
    uint32_t                subscriber_status;
#define OGS_OP_DET_BARRING_ALL_PS_BARRED                                            (1<<0)
#define OGS_OP_DET_BARRING_ROAM_ACC_HPLMN_AP_BARRED                                 (1<<1)
#define OGS_OP_DET_BARRING_ROAM_ACC_VPLMN_AP_BARRED                                 (1<<2)
#define OGS_OP_DET_BARRING_ALL_OUT_CALLS                                            (1<<3)
#define OGS_OP_DET_BARRING_ALL_OUT_INT_CALLS                                        (1<<4)
#define OGS_OP_DET_BARRING_ALL_OUT_INT_CALLS_EXCL_HPLMN_COUNTRY                     (1<<5)
#define OGS_OP_DET_BARRING_ALL_OUT_INTERZONE_CALLS                                  (1<<6)
#define OGS_OP_DET_BARRING_ALL_OUT_INTERZONE_CALLS_EXCL_HPLMN_COUNTRY               (1<<7)
#define OGS_OPD_ETEBARRING_OUT_INT_CALLS_EXCL_EXCL_HPLMN_COUNTRY_AND_INTERZONE_CALLS (1<<8)
    uint32_t operator_determined_barring; /* 3GPP TS 29.272 7.3.30 */
#define OGS_NETWORK_ACCESS_MODE_PACKET_AND_CIRCUIT              0
#define OGS_NETWORK_ACCESS_MODE_RESERVED                        1
#define OGS_NETWORK_ACCESS_MODE_ONLY_PACKET                     2
    uint32_t                network_access_mode;

    ogs_bitrate_t           ambr;                           /* UE-AMBR */

#define OGS_RAU_TAU_DEFAULT_TIME                (12*60)     /* 12 min */
    uint32_t                subscribed_rau_tau_timer;       /* unit : seconds */

    int num_of_slice;
    ogs_slice_data_t slice[OGS_MAX_NUM_OF_SLICE];

    /* TS 23.247 V18.8.0 cl.6.4.2, see the struct comment above. */
    bool mbs_allowed;
    int num_of_mbs_allowed_session_id;
    ogs_mbs_allowed_session_id_t
        mbs_allowed_session_id[OGS_MAX_NUM_OF_MBS_ALLOWED_SESSION_ID];
    /* key "ue_mbs_assistance_info" of the subscriber document */
    int num_of_ue_mbs_assistance_info;
    ogs_mbs_allowed_session_id_t
        ue_mbs_assistance_info[OGS_MAX_NUM_OF_MBS_ALLOWED_SESSION_ID];

    /*
     * The QMC job of the UE (QoE measurement collection by signalling), as
     * the JSON text of a QmcConfigInfo of TS 29.571 V19.8.0 table 5.6.4.7-1;
     * NULL when the subscriber has none. NON-STANDARD: the key
     * "qmc_config_info" of the subscriber document, a document with the
     * members of QmcConfigInfo, is how a job is provisioned here. The
     * interface that gives a job to the UDM (the createMOI of a QMCJob,
     * TS 28.405 V19.4.0 clause 4.6.1.1 step 1) is management plane and is
     * not defined by the specifications held.
     */
    char *qmc_config_info;

    /*
     * Whether the UE is allowed for MBSR operation, as the JSON text of an
     * MbsrOperationAllowed of TS 29.503 V19.7.0 table 6.1.6.2.103-1; NULL
     * when the subscriber has none. NON-STANDARD: the key
     * "mbsr_operation_allowed" of the subscriber document, a document with
     * the members of MbsrOperationAllowed, is how it is provisioned here
     * (assumption A-D8): the specifications define the data, not an
     * interface that provisions it.
     */
    char *mbsr_operation_allowed;

    /*
     * The CAG information of the subscription (the Allowed CAG list per PLMN with its time validity, and the CAG-only indication),
     * as the JSON text of a CagData of TS 29.503 V19.7.0 clause 6.1.6.2.36; NULL when the subscriber has none. NON-STANDARD: the
     * key cag_data of the subscriber document, a document with the members of CagData (cagInfos, conditionalCagInfos,
     * provisioningTime), is how it is provisioned here.
     */
    char *cag_data;

    /*
     * The provisioned parameter data of the UE (PpData of TS 29.503 V19.7.0
     * table 6.5.6.2.2-1) as JSON text; NULL when the subscriber has none.
     * The member "pp_data" of the subscriber document, written by the
     * pp-data resource of the Nudr_DataRepository service (assumption A-D9).
     */
    char *pp_data;

    char *imsi;

#define OGS_MAX_NUM_OF_MSISDN                                   2
    int num_of_msisdn;
    struct {
        uint8_t buf[OGS_MAX_MSISDN_LEN];
        int len;
        char bcd[OGS_MAX_MSISDN_BCD_LEN+1];
    } msisdn[OGS_MAX_NUM_OF_MSISDN];

    char *mme_host;
    char *mme_realm;
    bool purge_flag;
} ogs_subscription_data_t;

void ogs_subscription_data_free(ogs_subscription_data_t *subscription_data);

typedef struct ogs_session_data_s {
    ogs_session_t session;
#define OGS_MAX_NUM_OF_PCC_RULE         8   /* Num of PCC Rule */
    ogs_pcc_rule_t pcc_rule[OGS_MAX_NUM_OF_PCC_RULE];
    int num_of_pcc_rule;
} ogs_session_data_t;

#define OGS_STORE_SESSION_DATA(__dST, __sRC) \
    do { \
        int rv, j; \
        ogs_assert((__dST) != NULL); \
        ogs_assert((__sRC) != NULL); \
        OGS_SESSION_DATA_FREE(__dST); \
        if ((__sRC)->session.name) { \
            (__dST)->session.name = ogs_strdup((__sRC)->session.name); \
            ogs_assert((__dST)->session.name); \
        } \
        (__dST)->session.session_type = (__sRC)->session.session_type; \
        memcpy(&(__dST)->session.ambr, &(__sRC)->session.ambr, \
                sizeof((__dST)->session.ambr)); \
        memcpy(&(__dST)->session.qos, &(__sRC)->session.qos, \
                sizeof((__dST)->session.qos)); \
        (__dST)->num_of_pcc_rule = (__sRC)->num_of_pcc_rule; \
        for (j = 0; j < (__dST)->num_of_pcc_rule; j++) { \
            rv = ogs_check_qos_conf(&(__sRC)->pcc_rule[j].qos); \
            ogs_assert(rv == OGS_OK); \
            OGS_STORE_PCC_RULE(&(__dST)->pcc_rule[j], &(__sRC)->pcc_rule[j]); \
        } \
    } while(0)

#define OGS_SESSION_DATA_FREE(__sESSdATA) \
    do { \
        int i; \
        ogs_assert((__sESSdATA) != NULL); \
        if ((__sESSdATA)->session.name) \
            ogs_free((__sESSdATA)->session.name); \
        for (i = 0; i < (__sESSdATA)->num_of_pcc_rule; i++) \
            OGS_PCC_RULE_FREE(&(__sESSdATA)->pcc_rule[i]); \
        memset((__sESSdATA), 0, sizeof(ogs_session_data_t)); \
    } while(0)

typedef struct ogs_media_sub_component_s {
    uint32_t            flow_number;
    bool                removed;    /* fStatus REMOVED (TS 29.514 V19.8.0 clause 4.2.3.2): its flows are not part of the PCC rule */
/*
 * TS29.214
 * 5.3.12 Flow-Usage AVP
 *   NO_INFORMATION(0)
 *   RTCP(1)
 *   AF_SIGNALLING(2)
 *
 * TS29.514
 * 5.6.3.14 Enumeration: FlowUsage
 *   NO_INFO : 1
 *   RTCP : 2
 *   AF_SIGNALLING : 3
 *
 * EPC and 5GC have different values for FlowUsage
 * At this point, we will use the 5GC value.
 */
#define OGS_FLOW_USAGE_NO_INFO          1
#define OGS_FLOW_USAGE_RTCP             2
#define OGS_FLOW_USAGE_AF_SIGNALLING    3
    uint32_t            flow_usage;
    ogs_flow_t          flow[OGS_MAX_NUM_OF_FLOW_IN_MEDIA_SUB_COMPONENT];
    int                 num_of_flow;
    /* mpxMediaUlInfos and mpxMediaDlInfos as JSON text of the arrays, NULL when none; they belong to the request and are freed with it */
    char                *mpx_ul;
    char                *mpx_dl;
} ogs_media_sub_component_t;

typedef struct ogs_media_component_s {
    uint32_t            media_component_number;
    uint32_t            media_type;

    uint64_t            max_requested_bandwidth_dl;
    uint64_t            max_requested_bandwidth_ul;
    uint64_t            min_requested_bandwidth_dl;
    uint64_t            min_requested_bandwidth_ul;
    uint64_t            rr_bandwidth;
    uint64_t            rs_bandwidth;

    int                 flow_status;
    int                 l4s_ind;        /* OGS_PCC_RULE_L4S_*: l4sInd of the media component */

    /* altSerReqs: the QoS references of the alternative service requirements, highest priority first (the strings belong to the request) */
    const char          *alt_ser_reqs[OGS_MAX_NUM_OF_ALT_QOS];
    int                 num_of_alt_ser_reqs;
#define OGS_MEDIA_ATTR_ABSENT 0
#define OGS_MEDIA_ATTR_PRESENT 1
#define OGS_MEDIA_ATTR_NULL 2   /* a null value of the update removes what was provisioned */
    int                 alt_ser_reqs_state;

    /* protoDescDl and protoDescUl as JSON text (NULL when none, owned by the request) with the state of the attribute */
    char                *proto_desc_dl, *proto_desc_ul;
    int                 proto_desc_dl_state, proto_desc_ul_state;
    /* datBurstSizeInd, timetoNextBurstInd and expTranInd: the state of the attribute and its value */
    int                 dat_burst_size_ind_state, time_to_next_burst_ind_state, exp_tran_ind_state;
    bool                dat_burst_size_ind, time_to_next_burst_ind, exp_tran_ind;
    ogs_pdu_set_qos_t   pdu_set_dl, pdu_set_ul;     /* pduSetQosDl and pduSetQosUl */

#define OGS_MAX_NUM_OF_MEDIA_SUB_COMPONENT     8
    ogs_media_sub_component_t sub[OGS_MAX_NUM_OF_MEDIA_SUB_COMPONENT];
    int                 num_of_sub;
} ogs_media_component_t;

#define OGS_MAX_NUM_OF_SPT 20
#define OGS_MAX_NUM_OF_IFC 20

/*
 * Defines matching mechanism type of SPT
 */
typedef enum {
    OGS_SPT_INVALID_TYPE,
    OGS_SPT_HAS_METHOD,
    OGS_SPT_HAS_SESSION_CASE,
    OGS_SPT_HAS_SIP_HEADER,
    OGS_SPT_HAS_SDP_LINE,
    OGS_SPT_HAS_REQUEST_URI,
} ogs_spt_type_e;

/**************************************************
 * Service Point Trigger Structure (SPT)         */
typedef struct ogs_spt_s {
    /* Matching mechanism type of SPT */
    ogs_spt_type_e type;
    /* Indicates if the Service Point Trigger instance is negated */
    int        condition_negated;
    /* The SPT group or list of SPT groups assigned to the SPT */
    int        group;
    /* The method of the SIP request */
    const char *method;
    /* The direction of the SIP request as evaluated by the S-CSCF */
    int        session_case;
    /* A header in the SIP request*/
    const char *header;
    /* Optionally the value of the header in the SIP request */
	const char *header_content;
    /* A SDP line within the body (if any) of a SIP request */
    const char *sdp_line;
    /* Optionally the value in the SDP line of a SIP request */
	const char *sdp_line_content;
    /* The request-URI of the SIP request */
    const char *request_uri;
} ogs_spt_t;

/*
 * Defines what logical operators should be used between SPTs belonging to
 * different groups
 */
typedef enum {
    OGS_DISJUNCTIVE_NORMAL_FORMAT,  /* an ORed set of ANDed subsets */
    OGS_CONJUNCTIVE_NORMAL_FORMAT   /* an ANDed set of ORed subsets */
} ogs_condition_type_cnf_e;

/**************************************************
 * Trigger Point Structure
 * Each TriggerPoint is made up of Service Point Trigger (SPTs) which are
 * individual rules that are matched or not matched, that are either combined
 * as logical AND or logical OR statements when evaluated.
 */
typedef struct ogs_trigger_point_s {
    int num_of_spt;
    ogs_condition_type_cnf_e condition_type_cnf;
    ogs_spt_t spt[OGS_MAX_NUM_OF_SPT];
} ogs_trigger_point_t;

/**************************************************
 * Application Server Structure                  */
typedef struct ogs_application_server_s {
    const char *server_name;
    int        default_handling;
} ogs_application_server_t;

/**************************************************
 * IFC Structure
 * 3GPP TS 29.562
 */
typedef struct ogs_ifc_s {
    /*
     * The priority of the IFC.
     * The higher the Priority Number the lower the priority of the Filter
     * Criteria is
     */
    int priority;
    /*
     * The conditions that should be checked to find out
     * if the indicated Application Server should be contacted or not
     */
    ogs_trigger_point_t trigger_point;
    /*
     * the Application Server which shall be triggered
     * if the conditions are met
     */
    ogs_application_server_t application_server;
} ogs_ifc_t;

typedef struct ogs_ims_data_s {
    int num_of_msisdn;
    struct {
        uint8_t buf[OGS_MAX_MSISDN_LEN];
        int len;
        char bcd[OGS_MAX_MSISDN_BCD_LEN+1];
    } msisdn[OGS_MAX_NUM_OF_MSISDN];

#define OGS_MAX_NUM_OF_MEDIA_COMPONENT 16
    ogs_media_component_t media_component[OGS_MAX_NUM_OF_MEDIA_COMPONENT];
    int num_of_media_component;

    int num_of_ifc;
    ogs_ifc_t ifc[OGS_MAX_NUM_OF_IFC];
} ogs_ims_data_t;

void ogs_ims_data_free(ogs_ims_data_t *ims_data);

int ogs_pcc_rule_num_of_flow_equal_to_media(
        ogs_pcc_rule_t *pcc_rule, ogs_media_component_t *media_component);
int ogs_pcc_rule_install_flow_from_media(
        ogs_pcc_rule_t *pcc_rule, ogs_media_component_t *media_component);
int ogs_pcc_rule_update_qos_from_media(
        ogs_pcc_rule_t *pcc_rule, ogs_media_component_t *media_component);

typedef struct ogs_datum_s {
    unsigned char *data;
    unsigned int size;
} ogs_datum_t;

typedef struct ogs_port_s {
    bool presence;
    uint16_t port;
} ogs_port_t;

/**************************************************
 * TMGI Structure
 * 3GPP TS 23.003 Ch. 15.2 - Structure of TMGI
 */
#define OGS_MAX_MBS_SERVICE_ID_LEN  6
#define OGS_MIN_MBS_SERVICE_ID      0x000000
#define OGS_MAX_MBS_SERVICE_ID      0xFFFFFF

typedef struct ogs_tmgi_s {
    ogs_lnode_t lnode;      /* A node of list_t */
    char *mbs_service_id;
    ogs_plmn_id_t plmn_id;
    char *expiration_time;
} ogs_tmgi_t;

/**************************************************
 * SSM Structure
 * 3GPP TS 23.247 Ch. 6.5.3 - Source Specific IP Multicast Address
 */
typedef struct ogs_ssm_s {
    ogs_lnode_t lnode;      /* A node of list_t */
    ogs_ip_t src_ip_addr;
    ogs_ip_t dest_ip_addr;
} ogs_ssm_t;

bool ogs_ssm_equal(const ogs_ssm_t *a, const ogs_ssm_t *b);

/***************************************************
 * Network Identifier
 * 3GPP TS 23.003 Ch. 12.7.1 - Network Identifier (NID)
 */
#define OGS_MAX_NID_LEN 11

/**********************************
 * MBS Session ID Structure
 * 3GPP TS 23.247 Ch. 6.5.1 - MBS Session ID
 */
typedef struct ogs_mbs_session_id_s {
    union {
        ogs_tmgi_t *tmgi;
        ogs_ssm_t *ssm;
    };
    char *nid;
ED3(uint8_t is_tmgi:1;,
    uint8_t is_ssm:1;,
    uint8_t spare:6;)
} ogs_mbs_session_id_t;

/***************************************************
 * NCGI
 * 3GPP TS 29.571 Ch. 5.4.4.6 - Ncgi
 */
typedef struct ogs_ncgi_s {
    ogs_lnode_t lnode;           /* A node of list_t */
    ogs_plmn_id_t plmn_id;
    char *nr_cell_id;
    char *nid;
} ogs_ncgi_t;

void ogs_ncgi_free(ogs_ncgi_t *ncgi);

/***************************************************
 * TAI
 * 3GPP TS 29.571 Ch. 5.4.4.4 - Tai
 */
typedef struct ogs_tai_s {
    ogs_lnode_t lnode;           /* A node of list_t */
    ogs_plmn_id_t plmn_id;
    char *tac;
    char *nid;
} ogs_tai_t;

void ogs_tai_free(ogs_tai_t *tai);

/***************************************************
 * NCGI TAI
 * 3GPP TS 29.571 Ch. 5.9.4.5 - NcgiTai
 */
typedef struct ogs_ncgi_tai_s {
    ogs_tai_t tai;        /* TAI contains a node of list_t */
    ogs_list_t cell_list; /* list of ogs_ncgi_t */
} ogs_ncgi_tai_t;

void ogs_ncgi_tai_free(ogs_ncgi_tai_t *ncgi_tai);

/***************************************************
 * MBS Service Area
 * 3GPP TS 29.571 Ch. 5.9.4.4 - MbsServiceArea
 */
typedef struct ogs_intended_service_area_s {
    ogs_lnode_t lnode;           /* A node of list_t */
    char *bytes;                 /* IntendedServiceArea: base64 text, kept as received (the MB-SMF and AMF only relay it) */
} ogs_intended_service_area_t;

/* TS 29.571 V19.8.0 clause 5.9.4.4: intendedServAreaList, "The NR NTN Intended Service Area ... contains information
 * that shall only be used by the NG-RAN, i.e. the MB-SMF and AMF shall transfer this information transparently." */
#define OGS_MAX_NUM_OF_INTENDED_SERVICE_AREA 65536  /* maxnoofIntendedAreasforMBS, TS 38.413 V19.4.0 clause 9.3.1.209 */

typedef struct ogs_mbs_service_area_s {
    ogs_lnode_t lnode;           /* A node of list_t */
    ogs_list_t *ncgi_tai_list;   /* list of ogs_ncgi_tai_t */
    ogs_list_t *tai_list;        /* list of ogs_tai_t */
    ogs_list_t *intended_area_list; /* list of ogs_intended_service_area_t, NULL when there is none */
} ogs_mbs_service_area_t;

/* Whether the NR NTN Intended Service Area lists of two service areas are the same, in order */
bool ogs_mbs_service_area_intended_equal(const ogs_mbs_service_area_t *a, const ogs_mbs_service_area_t *b);
int ogs_mbs_service_area_intended_count(const ogs_mbs_service_area_t *area);

void ogs_mbs_service_area_free(ogs_mbs_service_area_t *mbs_service_area);

/***************************************************
 * Supported Geographic Area Shapes
 * 3GPP TS 29.572 Ch. 6.1.6.3.4 - SupportedGADShapes
 */
typedef enum ogs_supported_gad_shapes_e {
    ogs_supported_gad_shape_POINT,
    ogs_supported_gad_shape_POINT_UNCERTAINTY_CIRCLE,
    ogs_supported_gad_shape_POINT_UNCERTAINTY_ELLIPSE,
    ogs_supported_gad_shape_POLYGON,
    ogs_supported_gad_shape_POINT_ALTITUDE,
    ogs_supported_gad_shape_POINT_ALTITUDE_UNCERTAINTY,
    ogs_supported_gad_shape_ELLIPSOID_ARC,
    ogs_supported_gad_shape_LOCAL_2D_POINT_UNCERTAINTY_ELLIPSE,
    ogs_supported_gad_shape_LOCAL_3D_POINT_UNCERTAINTY_ELLIPSOID,
    ogs_supported_gad_shape_DISTANCE_DIRECTION,
    ogs_supported_gad_shape_RELATIVE_2D_LOCATION_UNCERTAINTY_ELLIPSE,
    ogs_supported_gad_shape_RELATIVE_3D_LOCATION_UNCERTAINTY_ELLIPSOID
} ogs_supported_gad_shapes_t;

/***************************************************
 * Geographic Coordinate
 * 3GPP TS 29.572 Ch. 6.1.6.2.4 - GeographicCoordinates
 */
typedef struct ogs_geographic_coordinates_s {
    ogs_lnode_t lnode;	/* a node in an ogs_list_t */
    double lon; /* -180.0 to 180.0 */
    double lat; /* -90.0 to 90.0 */
} ogs_geographic_coordinates_t;

/***************************************************
 * Point (Geographic Area)
 * 3GPP TS 29.572 Ch. 6.1.6.2.6 - Point
 */
typedef struct ogs_point_s {
    /* shape property handled by ogs_geographic_area_t */
    ogs_geographic_coordinates_t point;
} ogs_point_t;

/***************************************************
 * Point Uncertainty Circle (Geographic Area)
 * 3GPP TS 29.572 Ch. 6.1.6.2.7 - PointUncertaintyCircle
 */
typedef struct ogs_point_uncertainty_circle_s {
    /* shape property handled by ogs_geographic_area_t */
    ogs_geographic_coordinates_t point;
    double uncertainty; /* minimum 0, measured in meters */
} ogs_point_uncertainty_circle_t;

/***************************************************
 * Uncertainty Ellipse
 * 3GPP TS 29.572 Ch. 6.1.6.2.22 - UncertaintyEllipse
 */
typedef struct ogs_uncertainty_ellipse_s {
    double semi_major;        /* minimum 0, measured in meters */
    double semi_minor;        /* minimum 0, measured in meters */
    int    orientation_major; /* 0 to 180, measured in degrees */
} ogs_uncertainty_ellipse_t;

/***************************************************
 * Point Uncertainty Ellipse (Geographic Area)
 * 3GPP TS 29.572 Ch. 6.1.6.2.8 - PointUncertaintyEllipse
 */
typedef struct ogs_point_uncertainty_ellipse_s {
    /* shape property handled by ogs_geographic_area_t */
    ogs_geographic_coordinates_t point;
    ogs_uncertainty_ellipse_t    uncertainty_ellipse;
    int                          confidence; /* 0 to 100, measured as a percentage */
} ogs_point_uncertainty_ellipse_t;

/***************************************************
 * Polygon (Geographic Area)
 * 3GPP TS 29.572 Ch. 6.1.6.2.9 - Polygon
 */
typedef struct ogs_polygon_s {
    /* shape property handled by ogs_geographic_area_t */
    ogs_list_t point_list; /* list of ogs_geographic_coordinates_t, 3 to 15 list entries */
} ogs_polygon_t;

/***************************************************
 * Point Altitude (Geographic Area)
 * 3GPP TS 29.572 Ch. 6.1.6.2.10 - PointAltitude
 */
typedef struct ogs_point_altitude_s {
    /* shape property handled by ogs_geographic_area_t */
    ogs_geographic_coordinates_t point;
    double altitude; /* -32767.0 to 32767.0, measured in meters */
} ogs_point_altitude_t;

/***************************************************
 * Point Altitude Uncertainty (Geographic Area)
 * 3GPP TS 29.572 Ch. 6.1.6.2.11 - PointAltitudeUncertainty
 */
typedef struct ogs_point_altitude_uncertainty_s {
    /* shape property handled by ogs_geographic_area_t */
    ogs_geographic_coordinates_t point;
    double                       altitude; /* -32767.0 to 32767.0, measured in meters */
    ogs_uncertainty_ellipse_t    uncertainty_ellipse;
    double                       uncertainty_altitude; /* minimum 0, measured in meters */
    int                          confidence; /* 0 to 100, measured as a percentage */
    int                          v_confidence; /* -1 for not present or 0 to 100, measured as a percentage */
} ogs_point_altitude_uncertainty_t;

/***************************************************
 * Ellipsoid Arc (Geographic Area)
 * 3GPP TS 29.572 Ch. 6.1.6.2.12 - EllipsoidArc
 */
typedef struct ogs_ellipsoid_arc_s {
    /* shape property handled by ogs_geographic_area_t */
    ogs_geographic_coordinates_t point;
    int                          inner_radius; /* 0 to 327675, measured in meters */
    double                       uncertainty_radius; /* minimum 0, measured in meters */
    int                          offset_angle; /* 0 to 360, measured in degrees */
    int                          included_angle; /* 0 to 360, measured in degrees */
    int                          confidence; /* 0 to 100, measured as a percentage */
} ogs_ellipsoid_arc_t;

/***************************************************
 * Geographic Area
 * 3GPP TS 29.572 Ch. 6.1.6.2.5 - GeographicArea
 */
typedef struct ogs_geographic_area_s {
    ogs_lnode_t lnode;			/* A node of list_t */
    ogs_supported_gad_shapes_t shape;
    union {
        ogs_point_t point;
        ogs_point_uncertainty_circle_t   point_uncertainty_circle;
        ogs_point_uncertainty_ellipse_t  point_uncertainty_ellipse;
        ogs_polygon_t                    polygon;
        ogs_point_altitude_t             point_altitude;
        ogs_point_altitude_uncertainty_t point_altitude_uncertainty;
        ogs_ellipsoid_arc_t              ellipsoid_arc;
    };
} ogs_geographic_area_t;

void ogs_geographic_area_free(ogs_geographic_area_t *geographic_area);

/***************************************************
 * Civic Address
 * 3GPP TS 29.572 Ch. 6.1.6.2.14 - CivicAddress
 */
typedef struct ogs_civic_address_s {
    ogs_lnode_t lnode;           /* A node of list_t */
    char *country;
    char *a[6];
    char *prd;
    char *pod;
    char *sts;
    char *hno;
    char *hns;
    char *lmk;
    char *loc;
    char *nam;
    char *pc;
    char *bld;
    char *unit;
    char *flr;
    char *room;
    char *plc;
    char *pcn;
    char *pobox;
    char *addcode;
    char *seat;
    char *rd;
    char *rdsec;
    char *rdbr;
    char *rdsubbr;
    char *prm;
    char *pom;
    char *usage_rules;
    char *method;
    char *provided_by;
} ogs_civic_address_t;

void ogs_civic_address_free(ogs_civic_address_t *civic_address);

/***************************************************
 * External MBS Service Area
 * 3GPP TS 29.571 Ch. 5.9.4.11 - ExternalMbsServiceArea
 */
typedef struct ogs_ext_mbs_service_area_s {
    ogs_lnode_t lnode;                /* A node of list_t */
    ogs_list_t *geographic_area_list; /* list of ogs_geographic_area_t */
    ogs_list_t *civic_address_list;   /* list of ogs_civic_address_t */
} ogs_ext_mbs_service_area_t;

void ogs_ext_mbs_service_area_free(ogs_ext_mbs_service_area_t *ext_mbs_service_area);

#ifdef __cplusplus
}
#endif

#endif /* OGS_PROTO_TYPES_H */
