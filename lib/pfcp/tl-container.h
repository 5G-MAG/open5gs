/*
 * The TL-Container of the PFCP messages between the SMF/CUC and the CN-TL of the UPF: the Get and Set Request and Response messages of the
 * protocol between the SMF/CUC and the AN-TL and CN-TL (TS 29.585 V19.0.0 clauses 7 and 8). The TL-Container IE of PFCP carries one of them as an
 * octet string (TS 29.244 V19.6.0 clauses 5.26A.1 and 8.2.230).
 */

#ifndef OGS_PFCP_TL_CONTAINER_H
#define OGS_PFCP_TL_CONTAINER_H

#ifdef __cplusplus
extern "C" {
#endif

/* The message types (clause 7.2) and the Cause values that the codec names (clause 8.2.2) */
#define OGS_PFCP_TL_GET_REQUEST         1
#define OGS_PFCP_TL_GET_RESPONSE        2
#define OGS_PFCP_TL_SET_REQUEST         3
#define OGS_PFCP_TL_SET_RESPONSE        4

#define OGS_PFCP_TL_CAUSE_ACCEPTED      1
#define OGS_PFCP_TL_CAUSE_REJECTED      64
#define OGS_PFCP_TL_CAUSE_INTERFACE_UNAVAILABLE 72

/* Requested ES Parameters (clause 8.2.3) */
#define OGS_PFCP_TL_REQUEST_ITF_ID      0x01
#define OGS_PFCP_TL_REQUEST_ITF_CAP     0x02

#define OGS_PFCP_TL_MAX_INTERFACE       4
#define OGS_PFCP_TL_MAX_NAME            32

typedef struct ogs_pfcp_tl_vlan_s {
    bool        present;
    uint8_t     pcp;                    /* 0 to 7 */
    uint16_t    vid;                    /* 0 to 4095 */
} ogs_pfcp_tl_vlan_t;

typedef struct ogs_pfcp_tl_interface_s {
    uint8_t     mac[6];
    char        name[OGS_PFCP_TL_MAX_NAME + 1];     /* empty: none */
} ogs_pfcp_tl_interface_t;

/* The Interface Configuration group of an Add TN Stream Configuration (Table 7.3.3.1-5) */
typedef struct ogs_pfcp_tl_interface_config_s {
    bool        has_src_mac;
    uint8_t     src_mac[6];
    bool        has_dst_mac;
    uint8_t     dst_mac[6];
    ogs_pfcp_tl_vlan_t vlan;
    bool        has_time_aware_offset;
    uint32_t    time_aware_offset;
} ogs_pfcp_tl_interface_config_t;

/* An Add TN Stream Configuration IE (Table 7.3.3.1-2): the stream is identified by a Data Frame Specification with an IPv4 destination address */
typedef struct ogs_pfcp_tl_stream_s {
    uint8_t     stream_mac[6];          /* TN Stream ID: a MAC address and a unique ID (clause 8.2.6) */
    uint16_t    unique_id;

    bool        has_dst_ipv4;           /* Data Frame Specification: the destination IPv4 address of the GTP-U tunnel of the stream */
    uint32_t    dst_ipv4;               /* network order */

    uint8_t     interface_mac[6];       /* Interface ID: the interface/port of the ES that transfers the stream */
    char        interface_name[OGS_PFCP_TL_MAX_NAME + 1];

    bool        has_config;
    ogs_pfcp_tl_interface_config_t config;

    bool        has_other;              /* Other Parameters for Gate Control Information Calculation (clause 8.2.15) */
    bool        has_interval;
    uint32_t    interval_numerator, interval_denominator;
    bool        has_max_frame_size;
    uint16_t    max_frame_size;
} ogs_pfcp_tl_stream_t;

typedef struct ogs_pfcp_tl_message_s {
    uint8_t     type;
    uint32_t    sequence;               /* 24 bits */

    uint8_t     requested;              /* Get Request: Requested ES Parameters */

    uint8_t     cause;                  /* Get Response and Set Response */
    int         num_of_interface;       /* Get Response: Interface IDs */
    ogs_pfcp_tl_interface_t interface[OGS_PFCP_TL_MAX_INTERFACE];
    bool        has_capabilities;       /* Get Response: Interface Capabilities */
    bool        vlan_tag_capable;
    bool        has_buffer_capability;
    uint16_t    buffer_capability;      /* ms */

    bool        has_delete;             /* Set Request: Delete TN Stream Configuration */
    uint8_t     delete_stream_mac[6];
    uint16_t    delete_unique_id;
    bool        has_add;                /* Set Request: Add TN Stream Configuration */
    ogs_pfcp_tl_stream_t add;
} ogs_pfcp_tl_message_t;

/* Encodes a message into buf; the length of the message, or -1 when it does not fit or is not a message of the protocol */
int ogs_pfcp_tl_encode(const ogs_pfcp_tl_message_t *message, uint8_t *buf, size_t size);

/* Decodes a message; OGS_OK, or OGS_ERROR for a message of the wrong version, a message that is too short and an IE of invalid length */
int ogs_pfcp_tl_decode(ogs_pfcp_tl_message_t *message, const uint8_t *buf, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* OGS_PFCP_TL_CONTAINER_H */
