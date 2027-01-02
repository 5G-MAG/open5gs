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

#if !defined(OGS_SBI_INSIDE) && !defined(OGS_SBI_COMPILATION)
#error "This header cannot be included directly."
#endif

#ifndef OGS_SBI_CONTEXT_H
#define OGS_SBI_CONTEXT_H

#ifdef __cplusplus
extern "C" {
#endif

#define OGS_MAX_NUM_OF_NF_INFO 8
#define OGS_MAX_NUM_OF_SCP_DOMAIN 8

typedef struct ogs_sbi_client_s ogs_sbi_client_t;
typedef struct ogs_sbi_smf_info_s ogs_sbi_smf_info_t;
typedef struct ogs_sbi_nf_instance_s ogs_sbi_nf_instance_t;

typedef enum {
    OGS_SBI_CLIENT_DELEGATED_AUTO = 0,
    OGS_SBI_CLIENT_DELEGATED_YES,
    OGS_SBI_CLIENT_DELEGATED_NO,
} ogs_sbi_client_delegated_mode_e;

/* To hold all delegated config under sbi.client.delegated */
typedef struct ogs_sbi_client_delegated_config_s {
    struct {
        ogs_sbi_client_delegated_mode_e nfm;  /* e.g. Registration, Heartbeat */
        ogs_sbi_client_delegated_mode_e disc; /* NF discovery */
    } nrf;
    struct {
        ogs_sbi_client_delegated_mode_e next; /* Next-hop SCP delegation */
    } scp;
} ogs_sbi_client_delegated_config_t;

typedef struct ogs_sbi_context_s {
    /* For sbi.client.delegated */
    ogs_sbi_client_delegated_config_t client_delegated_config;

#define OGS_HOME_NETWORK_PKI_VALUE_MIN 1
#define OGS_HOME_NETWORK_PKI_VALUE_MAX 254

    struct {
        uint8_t avail;
        uint8_t scheme;
        uint8_t key[OGS_ECCKEY_LEN]; /* 32 bytes Private Key */
    } hnet[OGS_HOME_NETWORK_PKI_VALUE_MAX+1]; /* PKI Value : 1 ~ 254 */

    struct {
        struct {
            OpenAPI_uri_scheme_e scheme;

            const char *private_key;
            const char *cert;
            const char *sslkeylog;

            bool verify_client;
            const char *verify_client_cacert;
        } server;
        struct {
            OpenAPI_uri_scheme_e scheme;

            bool insecure_skip_verify;
            const char *cacert;

            const char *private_key;
            const char *cert;
            const char *sslkeylog;
        } client;
    } tls;

    const char *local_if;

    ogs_list_t server_list;
    ogs_list_t client_list;

    ogs_uuid_t uuid;

    ogs_list_t nf_instance_list;
    ogs_list_t subscription_spec_list;
    ogs_list_t subscription_data_list;

    ogs_sbi_nf_instance_t *nf_instance;     /* SELF NF Instance */
    ogs_sbi_nf_instance_t *nrf_instance;    /* NRF Instance */
    ogs_sbi_nf_instance_t *scp_instance;    /* SCP Instance */
    ogs_sbi_nf_instance_t *sepp_instance;   /* SEPP Instance */

    const char *content_encoding;

    int num_of_service_name;
    OpenAPI_service_name_e service_name[OGS_SBI_MAX_NUM_OF_SERVICE_NAME];
} ogs_sbi_context_t;

/* TS29.510 6.1.6.2.99 CollocatedNfInstance */
typedef struct ogs_collocated_nf_instance_s {
    ogs_lnode_t lnode;

    char *nf_instance_id;
    OpenAPI_collocated_nf_type_e nf_type;
} ogs_collocated_nf_instance_t;

/*
 * A default notification subscription of an NF profile or of an NF service (DefaultNotificationSubscription, TS 29.510 V19.8.0
 * clause 6.1.6.2.2): the notification type, the callback URI and, for N1_MESSAGES, the N1 message class. json is the subscription with
 * every attribute it was registered with (the NRF returns it as it is); NULL for one an NF makes for itself.
 */
typedef struct ogs_sbi_default_notification_subscription_s {
    OpenAPI_notification_type_e notification_type;
    char *callback_uri;
    OpenAPI_n1_message_class_e n1_message_class;
    char *json;
} ogs_sbi_default_notification_subscription_t;

#define OGS_SBI_MAX_NUM_OF_DEFAULT_NOTIFICATION_SUBSCRIPTION 16

typedef struct ogs_sbi_nf_instance_s {
    ogs_lnode_t lnode;

    ogs_fsm_t sm;                           /* A state machine */
    ogs_timer_t *t_registration_interval;   /* timer to retry
                                               to register peer node */

    /*
     * Only for an NRF instance: the NF instance of this process that is
     * registered, kept alive and deregistered through it. NULL means the NF
     * instance of the process itself (ogs_sbi_self()->nf_instance).
     *
     * A process that has a second NF instance (the MB-SMF collocated with
     * the SMF) gets one more NRF instance, set up by
     * ogs_sbi_nrf_instance_add_for(), because every NF instance has its own
     * NFRegister, heart-beat and NFDeregister (TS 29.510 V19.8.0 clause 5.2.2).
     */
    struct ogs_sbi_nf_instance_s *registrant;
    struct {
        int heartbeat_interval;
        int validity_duration;
    } time;

    ogs_timer_t *t_heartbeat_interval;      /* heartbeat interval */
    ogs_timer_t *t_no_heartbeat;            /* check heartbeat */
    ogs_timer_t *t_validity;                /* check validation */

    /*
     * Issues #2034
     *
     * Other NF instances are obtained through NRF
     * or created directly through configuration files.
     *
     * Other NFs created by the config file should not be passed
     * through NRF discovery or anything like that.
     *
     * Since self-created NF Instances do not have an ID,
     * they are implemented to exclude them from NRF Discovery.
     */
#define NF_INSTANCE_EXCLUDED_FROM_DISCOVERY(__nFInstance) \
    (!(__nFInstance) || !((__nFInstance)->id))

#define NF_INSTANCE_ID(__nFInstance) \
    ((__nFInstance) ? ((__nFInstance)->id) : NULL)
#define NF_INSTANCE_ID_IS_SELF(_iD) \
    (_iD) && ogs_sbi_self()->nf_instance && \
        strcmp((_iD), ogs_sbi_self()->nf_instance->id) == 0
#define NF_INSTANCE_ID_IS_OTHERS(_iD) \
    (_iD) && ogs_sbi_self()->nf_instance && \
        strcmp((_iD), ogs_sbi_self()->nf_instance->id) != 0
    char *id;

#define NF_INSTANCE_TYPE(__nFInstance) \
    ((__nFInstance) ? ((__nFInstance)->nf_type) : OpenAPI_nf_type_NULL)
#define NF_INSTANCE_TYPE_IS_NRF(__nFInstance) \
    (NF_INSTANCE_TYPE(__nFInstance) == OpenAPI_nf_type_NRF)
    OpenAPI_nf_type_e nf_type;
    OpenAPI_nf_status_e nf_status;

    ogs_plmn_id_t plmn_id[OGS_MAX_NUM_OF_PLMN];
    int num_of_plmn_id;

    char *fqdn;
    char *locality;     /* the operator defined location of the NF instance (locality) */
    char *recovery_time;    /* when the NF was (re)started (recoveryTime), the text of the DateTime */
    char *hnrf_uri; /* NRF Only */

#define OGS_SBI_MAX_NUM_OF_IP_ADDRESS 8
    int num_of_ipv4;
    ogs_sockaddr_t *ipv4[OGS_SBI_MAX_NUM_OF_IP_ADDRESS];
    int num_of_ipv6;
    ogs_sockaddr_t *ipv6[OGS_SBI_MAX_NUM_OF_IP_ADDRESS];

    int num_of_allowed_nf_type;
#define OGS_SBI_MAX_NUM_OF_NF_TYPE 128
    OpenAPI_nf_type_e allowed_nf_type[OGS_SBI_MAX_NUM_OF_NF_TYPE];

    /*
     * TS 33.518 4.2.2.2.1 - NF discovery authorization for specific slice
     *
     * s_nssai[]: S-NSSAIs this NF instance serves (from NFProfile.sNssais).
     *            Used to authorize the requester during NF discovery.
     *
     * allowed_nssai[]: S-NSSAIs for which this NF may be discovered
     *                  (from NFProfile.allowedNssais).
     *                  Used to filter target NFs during NF discovery.
     */
    int num_of_s_nssai;
    ogs_s_nssai_t s_nssai[OGS_MAX_NUM_OF_SLICE];

    int num_of_allowed_nssai;
    ogs_s_nssai_t allowed_nssai[OGS_MAX_NUM_OF_SLICE];

    /* the sdRanges and the wildcardSd of the ExtSnssai at the same index of s_nssai[] and of allowed_nssai[] */
    ogs_sbi_snssai_ext_t s_nssai_ext[OGS_MAX_NUM_OF_SLICE];
    ogs_sbi_snssai_ext_t allowed_nssai_ext[OGS_MAX_NUM_OF_SLICE];

    /*
     * The S-NSSAIs that the NF supports per PLMN (NFProfile.perPlmnSnssaiList, which overrides sNssais), the PLMNs and the NF
     * domains (patterns) that are allowed to access the NF instance (NFProfile.allowedPlmns and allowedNfDomains), and the
     * time of the planned shutdown of an NF instance that is UNDISCOVERABLE (NFProfile.shutdownTime).
     * Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.2.2.
     */
    int num_of_per_plmn_snssai;
    ogs_sbi_plmn_snssai_t per_plmn_snssai[OGS_MAX_NUM_OF_PLMN];

    int num_of_allowed_plmn;
    ogs_plmn_id_t allowed_plmn[OGS_MAX_NUM_OF_PLMN];

#define OGS_SBI_MAX_NUM_OF_NF_DOMAIN 8
    int num_of_allowed_nf_domain;
    char *allowed_nf_domain[OGS_SBI_MAX_NUM_OF_NF_DOMAIN];

    char *shutdown_time;

    /*
     * The vendor-specific features that the NF supports (supportedVendorSpecificFeatures of the NFProfile), kept as registered: the
     * JSON object of the map from the vendor ID to the array of VendorSpecificFeature; NULL when there are none.
     * Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.2.2 (NOTE 19).
     */
    cJSON *supported_vendor_specific_features;

    /*
     * The default notification subscriptions of the NFProfile (defaultNotificationSubscriptions, TS 29.510 V19.8.0
     * clause 6.1.6.2.2). Those of one notification type are alternative endpoints.
     */
    int num_of_default_notification_subscription;
    ogs_sbi_default_notification_subscription_t
        default_notification_subscription[OGS_SBI_MAX_NUM_OF_DEFAULT_NOTIFICATION_SUBSCRIPTION];

#define OGS_SBI_DEFAULT_PRIORITY 0
#define OGS_SBI_DEFAULT_CAPACITY 100
#define OGS_SBI_DEFAULT_LOAD 0
    int priority;
    int capacity;
    int load;

    ogs_list_t nf_service_list;
    ogs_list_t nf_info_list;
    ogs_list_t collocated_nf_list;

#define NF_INSTANCE_CLIENT(__nFInstance) \
    ((__nFInstance) ? ((__nFInstance)->client) : NULL)
    void *client;                       /* only used in CLIENT */
} ogs_sbi_nf_instance_t;

typedef enum {
    OGS_SBI_OBJ_BASE = 0,

    OGS_SBI_OBJ_UE_TYPE,
    OGS_SBI_OBJ_SESS_TYPE,
    /* AMF's own amf_mbs_multicast_gnb_context_t (TS 23.247 cl.7.2.1.4's per-(session, gNB)
     * shared-delivery tracking) -- only the AMF ever constructs an object of this type. */
    OGS_SBI_OBJ_MBS_MULTICAST_GNB_TYPE,
    /* An MBS session of the PCF, for the Nbsf_Management, or a request that waits for the Nudr_DataRepository */
    OGS_SBI_OBJ_MBS_POLICY_TYPE,
    /* A request of the UDM to the Nudr_DataRepository for the MBS data of a UE or of a group */
    OGS_SBI_OBJ_MBS_DATA_TYPE,

    OGS_SBI_OBJ_TOP,
} ogs_sbi_obj_type_e;

typedef struct ogs_sbi_object_s {
    ogs_lnode_t lnode;

    ogs_sbi_obj_type_e type;

    struct {
        char *nf_instance_id;

#if ENABLE_VALIDITY_TIMEOUT
        /*
         * Search.Result stored in nf_instance->time.validity_duration;
         *
         * validity_timeout = nf_instance->validity->timeout =
         *     ogs_get_monotonic_time() + nf_instance->time.validity_duration;
         *
         * if no validityPeriod in SearchResult, validity_timeout is 0.
         */
        ogs_time_t validity_timeout;
#endif
      } nf_type_array[OGS_SBI_MAX_NUM_OF_NF_TYPE],
        service_name_array[OGS_SBI_MAX_NUM_OF_SERVICE_NAME],
        home_nsmf_pdusession;

    ogs_list_t xact_list;

} ogs_sbi_object_t;

typedef ogs_sbi_request_t *(*ogs_sbi_build_f)(
        void *context, void *data);

#define OGS_SBI_XACT_LOG(xact) \
    do { \
        ogs_error("    requester-nf-type[%s:%d]", \
                OpenAPI_nf_type_ToString((xact)->requester_nf_type), \
                (xact)->requester_nf_type); \
        ogs_error("    service-name[%s:%d]", \
                OpenAPI_service_name_ToString((xact)->service_name), \
                (xact)->service_name); \
        if ((xact)->request) { \
            int i; \
            ogs_sbi_request_t *request = (xact)->request; \
            if (request->h.method) \
                ogs_error("    h.method[%s]", request->h.method); \
            if (request->h.uri) \
                ogs_error("    h.uri[%s]", request->h.uri); \
            if (request->h.service.name) \
                ogs_error("    h.service.name[%s]", request->h.service.name); \
            if (request->h.api.version) \
                ogs_error("    h.api.version[%s]", request->h.api.version); \
            for (i = 0; i < OGS_SBI_MAX_NUM_OF_RESOURCE_COMPONENT && \
                        request->h.resource.component[i]; i++)  \
                ogs_error("    h.resource.component[%s:%d]", \
                        request->h.resource.component[i], i); \
            ogs_error("    http.content_length[%d]", \
                    (int)request->http.content_length); \
            if (request->http.content) \
                ogs_error("    http.content[%s]", request->http.content); \
        } \
    } while(0)
typedef struct ogs_sbi_xact_s {
    ogs_lnode_t lnode;

    ogs_pool_id_t id;

    OpenAPI_service_name_e service_name;
    OpenAPI_nf_type_e requester_nf_type;
    ogs_sbi_discovery_option_t *discovery_option;

    ogs_sbi_request_t *request;
    ogs_timer_t *t_response;

    ogs_pool_id_t assoc_stream_id;

    /*
     * Linkage into the server-side stream that triggered this
     * outbound transaction.
     *
     * When the inbound HTTP/2 stream is closed by the peer (e.g.
     * RST_STREAM or connection close) before the response from the
     * upstream NF arrives, every transaction registered on the
     * stream's xact_list is cancelled. This releases the response
     * timer back to the pool immediately instead of holding a slot
     * until the SBI client wait timeout expires, which is the
     * accumulation that leads to timer-pool exhaustion when a peer
     * resets streams rapidly while the upstream NF is slow or
     * unresponsive (issues #4472 and #4473).
     *
     * The linkage is managed entirely by lib/sbi:
     *   - ogs_sbi_discover_and_send() attaches when assoc_stream_id
     *     is set;
     *   - ogs_sbi_xact_remove() detaches automatically;
     *   - stream/session close drains the list and removes every
     *     attached transaction.
     *
     * to_stream_list is both the attachment flag and the cached
     * list head:
     *   to_stream_list != NULL
     *      <=> to_stream_node is on *to_stream_list
     *      <=> assoc_stream_id refers to the owning stream
     *
     * Caching the list head address lets detach unlink in O(1)
     * without re-resolving the stream from assoc_stream_id.
     * Transactions with no associated inbound stream (e.g. NRF
     * discovery initiated by the NF itself, status notifications)
     * leave the whole linkage group zero-initialised.
     */
    ogs_lnode_t to_stream_node;
    ogs_list_t *to_stream_list;

    /*
     * Optional user context attached to this SBI transaction.
     *
     * This pointer allows NF-specific code to associate arbitrary
     * data with the transaction. The memory is owned by the
     * transaction and will be released automatically when the
     * transaction is removed via ogs_sbi_xact_remove().
     *
     * Typical usage:
     *   - Store a snapshot of context identifiers needed when the
     *     asynchronous SBI response arrives.
     *   - Example: AMF stores a snapshot of RAN-UE ID because the
     *     session's current RAN-UE may change before the response
     *     (e.g., NG context release / re-establishment).
     */
    void *user_data;
    void (*user_data_free)(void *user_data);

    int state;
    char *target_apiroot;

    /* The NF instance that was chosen for this request, which another one can
     * take; NULL if it was chosen before */
    char *selected_nf_instance_id;
    /* The NF instances that the request was sent to before that one, for another to take it when they were too busy for it */
    char **asked_nf_instance_id;
    int num_of_asked_nf_instance_id;

    ogs_sbi_object_t *sbi_object;
    ogs_pool_id_t sbi_object_id;

} ogs_sbi_xact_t;

typedef struct ogs_sbi_nf_service_s {
    ogs_lnode_t lnode;

    char *id;
    OpenAPI_service_name_e name;
    OpenAPI_uri_scheme_e scheme;

    OpenAPI_nf_service_status_e status;

#define OGS_SBI_MAX_NUM_OF_SERVICE_VERSION 8
    int num_of_version;
    struct {
        char *in_uri;
        char *full;
        char *expiry;
    } version[OGS_SBI_MAX_NUM_OF_SERVICE_VERSION];

    char *fqdn;
    int num_of_addr;
    struct {
        ogs_sockaddr_t *ipv4;
        ogs_sockaddr_t *ipv6;
        bool is_port;
        int port;
    } addr[OGS_SBI_MAX_NUM_OF_IP_ADDRESS];

    int num_of_allowed_nf_type;
    OpenAPI_nf_type_e allowed_nf_type[OGS_SBI_MAX_NUM_OF_NF_TYPE];

    /*
     * What the NFService has of its own as the NFProfile has it: the PLMNs, the NF domains (patterns) and the slices that may access
     * the service (allowedPlmns, allowedNfDomains, allowedNssais), the S-NSSAIs it supports (sNssais, and perPlmnSnssaiList, which
     * overrides sNssais; allocated for num_of_per_plmn_snssai entries when the service has the list) and the time of its planned
     * shutdown (shutdownTime). An attribute that the service has prevails over the one of the profile.
     * Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.2.3.
     */
    int num_of_allowed_plmn;
    ogs_plmn_id_t allowed_plmn[OGS_MAX_NUM_OF_PLMN];
    int num_of_allowed_nf_domain;
    char *allowed_nf_domain[OGS_SBI_MAX_NUM_OF_NF_DOMAIN];
    int num_of_allowed_nssai;
    ogs_s_nssai_t allowed_nssai[OGS_MAX_NUM_OF_SLICE];
    ogs_sbi_snssai_ext_t allowed_nssai_ext[OGS_MAX_NUM_OF_SLICE];
    int num_of_s_nssai;
    ogs_s_nssai_t s_nssai[OGS_MAX_NUM_OF_SLICE];
    ogs_sbi_snssai_ext_t s_nssai_ext[OGS_MAX_NUM_OF_SLICE];
    int num_of_per_plmn_snssai;
    ogs_sbi_plmn_snssai_t *per_plmn_snssai;
    char *shutdown_time;

    /*
     * The operations of the NF service that the NF types and the NF instances of the consumers are allowed to use (the scopes the NRF
     * may grant), and the vendor-specific features of the service, kept as registered: the JSON objects of the maps from the NF type
     * (allowedOperationsPerNfType), from the NF instance ID (allowedOperationsPerNfInstance) and from the vendor ID
     * (supportedVendorSpecificFeatures); NULL when the service has none.
     * Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.2.3 (NOTE 10 and NOTE 11).
     */
    cJSON *allowed_operations_per_nf_type;
    cJSON *allowed_operations_per_nf_instance;
    bool is_allowed_operations_per_nf_instance_overrides;
    bool allowed_operations_per_nf_instance_overrides;
    cJSON *supported_vendor_specific_features;

    /*
     * The default notification subscriptions of the NF service (defaultNotificationSubscriptions of the NFService): the endpoints
     * that an NF sends the notifications of a type to when the service has some, instead of those of the NF profile.
     * Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.2.2 (NOTE 10).
     */
    int num_of_default_notification_subscription;
    ogs_sbi_default_notification_subscription_t
        default_notification_subscription[OGS_SBI_MAX_NUM_OF_DEFAULT_NOTIFICATION_SUBSCRIPTION];

    /* the priority and the capacity were registered with the NF service (they have precedence over those of the NF profile) */
    bool is_priority;
    bool is_capacity;
    int priority;
    int capacity;
    int load;

    char *supported_features;

    /* Related Context */
    ogs_sbi_nf_instance_t *nf_instance;
    void *client;
} ogs_sbi_nf_service_t;

typedef struct ogs_sbi_subscription_spec_s {
    ogs_lnode_t lnode;

    struct {
        OpenAPI_nf_type_e nf_type;              /* nfType */
        OpenAPI_service_name_e service_name;    /* ServiceName */
    } subscr_cond;

} ogs_sbi_subscription_spec_t;

typedef struct ogs_sbi_subscription_data_s {
    ogs_lnode_t lnode;

    ogs_time_t validity_duration;           /* valditiyTime(unit: usec) */
    ogs_timer_t *t_validity;                /* check validation */
    ogs_timer_t *t_patch;                   /* for sending PATCH */

#define OGS_SBI_SUBSCRIPTION_DELETE_SENT  (1 << 0)
    uint32_t flags;                         /* Subscription lifecycle flags */

    char *id;                               /* SubscriptionId */
    char *req_nf_instance_id;               /* reqNfInstanceId */
    OpenAPI_nf_type_e req_nf_type;          /* reqNfType */
    OpenAPI_nf_status_e nf_status;
    char *notification_uri;
    char *resource_uri;

    struct {
        OpenAPI_nf_type_e nf_type;              /* nfType */
        OpenAPI_service_name_e service_name;    /* ServiceName */
        char *nf_instance_id;                   /* NF Instance Id */
    } subscr_cond;

    uint64_t requester_features;
    uint64_t nrf_supported_features;

    /*
     * What the subscriber says about itself (reqNfFqdn, reqSnssais, reqPerPlmnSnssais, reqPlmnList and reqNfInstanceId), as the
     * requester of a discovery: the NRF authorizes the subscription with it. NULL for a subscription that the NF itself keeps.
     */
    ogs_sbi_discovery_option_t *requester;

    void *client;
} ogs_sbi_subscription_data_t;

typedef struct ogs_sbi_smf_info_s {
    /* the FQDN of the PGW-C of a combined SMF/PGW-C (pgwFqdn); NULL for a standalone SMF */
    char *pgw_fqdn;

    int num_of_slice;
    struct {
        ogs_s_nssai_t s_nssai;
        /* the sdRanges and the wildcardSd of the ExtSnssai of the S-NSSAI */
        ogs_sbi_snssai_ext_t s_nssai_ext;

        int num_of_dnn;
        char *dnn[OGS_MAX_NUM_OF_DNN];
    } slice[OGS_MAX_NUM_OF_SLICE];

    int num_of_nr_tai;
    ogs_5gs_tai_t nr_tai[OGS_MAX_NUM_OF_TAI];

    int num_of_nr_tai_range;
    struct {
        ogs_plmn_id_t plmn_id;
        /*
         * TS29.510 6.1.6.2.28 Type: TacRange
         *
         * Either the start and end attributes, or
         * the pattern attribute, shall be present.
         */
        int num_of_tac_range;
        ogs_uint24_t start[OGS_MAX_NUM_OF_TAI], end[OGS_MAX_NUM_OF_TAI];
    } nr_tai_range[OGS_MAX_NUM_OF_TAI];
} ogs_sbi_smf_info_t;

/*
 * MbSmfInfo of an MB-SMF: the S-NSSAIs with their DNNs and the TAIs it can serve, which are those of an SmfInfo, and the
 * ranges of MBS Service IDs of the TMGIs it allocates. A TMGI range carries the PLMN the TMGIs belong to.
 * Basis: 3GPP TS 29.510 V19.8.0, clauses 6.1.6.2.85 and 6.1.6.2.86.
 */
#define OGS_SBI_MAX_NUM_OF_TMGI_RANGE   8
typedef struct ogs_sbi_mbs_session_entry_s {
    char *key;      /* the key of the entry of mbsSessionList */
    char *json;     /* the MbsSession (the MBS session ID with its area sessions), as the JSON text it was registered in */
} ogs_sbi_mbs_session_entry_t;

typedef struct ogs_sbi_mb_smf_info_s {
    ogs_sbi_smf_info_t served;

    /* the key this MbSmfInfo has in the mbSmfInfoList of the profile it was registered with; NULL for one built here, whose key
     * is its position in the list (see ogs_nnrf_mb_smf_info_key()) */
    char *key;

    /* the MBS sessions the MB-SMF serves currently (mbsSessionList): kept as they were registered */
    int num_of_mbs_session;
    ogs_sbi_mbs_session_entry_t *mbs_session;

    int num_of_tmgi_range;
    struct {
        ogs_uint24_t start, end;
        ogs_plmn_id_t plmn_id;
        char nid[12];       /* the Network Identity of an SNPN (11 hexadecimal digits); empty for a PLMN */
    } tmgi_range[OGS_SBI_MAX_NUM_OF_TMGI_RANGE];
} ogs_sbi_mb_smf_info_t;

/*
 * MbUpfInfo of an MB-UPF: the S-NSSAIs with their DNNs and the TAIs it can serve (as an SmfInfo has them, kept in the same
 * structure), the MB-SMF service areas it can serve and the PFCP features it supports.
 * Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.2.94.
 */
#define OGS_SBI_MAX_NUM_OF_MB_SMF_SERVING_AREA  8
typedef struct ogs_sbi_mb_upf_info_s {
    ogs_sbi_smf_info_t served;

    int num_of_mb_smf_serving_area;
    char *mb_smf_serving_area[OGS_SBI_MAX_NUM_OF_MB_SMF_SERVING_AREA];

    char *supported_pfcp_features;      /* hexadecimal, as in the model; NULL when the profile has none */
} ogs_sbi_mb_upf_info_t;

/*
 * UpfInfo of a UPF: the S-NSSAIs with their DNNs and the TAIs it serves (as an SmfInfo has them, kept in the same structure), whether
 * it supports interworking with EPS, and the UpfInfo as it was registered (the JSON text, which the profile returned has).
 * Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.2.13.
 */
typedef struct ogs_sbi_upf_info_s {
    ogs_sbi_smf_info_t served;

    bool is_iwk_eps_ind;
    bool iwk_eps_ind;

    char *json;
} ogs_sbi_upf_info_t;

typedef struct ogs_sbi_scp_info_s {
    ogs_port_t http, https;

    int num_of_domain;
    struct {
        char *name;
        char *fqdn;
        ogs_port_t http, https;
    } domain[OGS_MAX_NUM_OF_SCP_DOMAIN];

} ogs_sbi_scp_info_t;

typedef struct ogs_sbi_sepp_info_s {
    ogs_port_t http, https;
} ogs_sbi_sepp_info_t;

typedef struct ogs_sbi_amf_info_s {
    uint16_t amf_set_id;
    uint8_t amf_region_id;

    int num_of_guami;
    ogs_guami_t guami[OGS_MAX_NUM_OF_SERVED_GUAMI];

    /* The GUAMIs the AMF acts as a backup for, when the serving AMF has failed and when it is under planned removal
     * (backupInfoAmfFailure and backupInfoAmfRemoval of the AmfInfo, TS 29.510 clause 6.1.6.2.11) */
    int num_of_backup_info_amf_failure;
    ogs_guami_t backup_info_amf_failure[OGS_MAX_NUM_OF_SERVED_GUAMI];
    int num_of_backup_info_amf_removal;
    ogs_guami_t backup_info_amf_removal[OGS_MAX_NUM_OF_SERVED_GUAMI];

    int num_of_nr_tai;
    ogs_5gs_tai_t nr_tai[OGS_MAX_NUM_OF_TAI];

    int num_of_nr_tai_range;
    struct {
        ogs_plmn_id_t plmn_id;
        /*
         * TS29.510 6.1.6.2.28 Type: TacRange
         *
         * Either the start and end attributes, or
         * the pattern attribute, shall be present.
         */
        int num_of_tac_range;
        ogs_uint24_t start[OGS_MAX_NUM_OF_TAI], end[OGS_MAX_NUM_OF_TAI];
    } nr_tai_range[OGS_MAX_NUM_OF_TAI];
} ogs_sbi_amf_info_t;

/*
 * The TAIs that an NEF, an NWDAF, a DCCF or an MFAF serves (taiList and taiRangeList of its NefInfo, NwdafInfo, DccfInfo or MfafInfo),
 * which the tai-list of a discovery is held against.
 */
typedef struct ogs_sbi_tai_scope_info_s {
    /* the NEF ID of an NEF (nefId of its NefInfo), which a discovery with a nef-id looks for; NULL when it has none */
    char *nef_id;

    int num_of_nr_tai;
    ogs_5gs_tai_t nr_tai[OGS_MAX_NUM_OF_TAI];

    int num_of_nr_tai_range;
    struct {
        ogs_plmn_id_t plmn_id;
        int num_of_tac_range;
        ogs_uint24_t start[OGS_MAX_NUM_OF_TAI], end[OGS_MAX_NUM_OF_TAI];
    } nr_tai_range[OGS_MAX_NUM_OF_TAI];
} ogs_sbi_tai_scope_info_t;

typedef struct ogs_sbi_nf_info_s {
    ogs_lnode_t lnode;

    OpenAPI_nf_type_e nf_type;
    union {
        ogs_sbi_smf_info_t smf;
        ogs_sbi_mb_smf_info_t mb_smf;
        ogs_sbi_mb_upf_info_t mb_upf;
        ogs_sbi_upf_info_t upf;
        ogs_sbi_amf_info_t amf;
        ogs_sbi_tai_scope_info_t tai_scope;     /* NEF, NWDAF, DCCF and MFAF */
        ogs_sbi_scp_info_t scp;
        ogs_sbi_sepp_info_t sepp;
    };
} ogs_sbi_nf_info_t;

void ogs_sbi_context_init(OpenAPI_nf_type_e nf_type);
void ogs_sbi_context_final(void);
ogs_sbi_context_t *ogs_sbi_self(void);
int ogs_sbi_context_parse_config(
        const char *local, const char *nrf, const char *scp);
int ogs_sbi_context_parse_hnet_config(ogs_yaml_iter_t *root_iter);
int ogs_sbi_context_parse_server_config(
        ogs_yaml_iter_t *parent, const char *interface);
ogs_sbi_client_t *ogs_sbi_context_parse_client_config(
        ogs_yaml_iter_t *iter);

bool ogs_sbi_nf_service_is_available(const OpenAPI_service_name_e name);

ogs_collocated_nf_instance_t *ogs_collocated_nf_instance_create(
        const char *nf_instance_id, OpenAPI_collocated_nf_type_e nf_type);
void ogs_collocated_nf_instance_free(
        ogs_collocated_nf_instance_t *collocated_nf_instance);

OpenAPI_collocated_nf_type_e ogs_collocated_nf_type_from_nf_type(OpenAPI_nf_type_e);
OpenAPI_nf_type_e ogs_nf_type_from_collocated_nf_type(OpenAPI_collocated_nf_type_e);

ogs_sbi_nf_instance_t *ogs_sbi_nf_instance_add(void);
ogs_sbi_nf_instance_t *ogs_sbi_nrf_instance_add_for(
        ogs_sbi_nf_instance_t *registrant);
ogs_sbi_nf_instance_t *ogs_sbi_nf_instance_registrant(
        ogs_sbi_nf_instance_t *nrf_instance);
ogs_sbi_nf_instance_t *ogs_sbi_nrf_instance_find_for(
        ogs_sbi_nf_instance_t *registrant);
void ogs_sbi_nf_instance_set_id(ogs_sbi_nf_instance_t *nf_instance, char *id);
void ogs_sbi_nf_instance_set_type(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_nf_type_e nf_type);
void ogs_sbi_nf_instance_set_status(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_nf_status_e nf_status);
void ogs_sbi_nf_instance_add_allowed_nf_type(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_nf_type_e allowed_nf_type);
void ogs_sbi_nf_instance_add_collocated_nf_type(
        ogs_sbi_nf_instance_t *nf_instance,
        OpenAPI_collocated_nf_type_e collocated_nf_type);
bool ogs_sbi_nf_instance_is_allowed_nf_type(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_nf_type_e allowed_nf_type);
bool ogs_sbi_nf_instance_is_collocated_nf_type(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_collocated_nf_type_e collocated_nf_type);
void ogs_sbi_nf_instance_clear(ogs_sbi_nf_instance_t *nf_instance);

/* Adds a default notification subscription to the NFProfile of \p nf_instance (one with the same notification type, N1 message
 * class and callback URI is not added twice); false when the table is full. \p json is the DefaultNotificationSubscription with
 * all its attributes as it was registered, or NULL. */
bool ogs_sbi_nf_instance_add_default_notification_subscription(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_notification_type_e notification_type,
        const char *callback_uri, OpenAPI_n1_message_class_e n1_message_class);
bool ogs_sbi_nf_instance_add_default_notification_subscription_json(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_notification_type_e notification_type,
        const char *callback_uri, OpenAPI_n1_message_class_e n1_message_class, const char *json);
bool ogs_sbi_nf_service_add_default_notification_subscription_json(
        ogs_sbi_nf_service_t *nf_service, OpenAPI_notification_type_e notification_type,
        const char *callback_uri, OpenAPI_n1_message_class_e n1_message_class, const char *json);

/* The callback URI of a default notification subscription of \p nf_instance for the notification type and, for N1_MESSAGES, the
 * N1 message class: one of those of its NF services when they have some for it, otherwise one of those of the NF profile, one of
 * the alternatives at random; NULL when it has none (TS 29.510 V19.8.0 clause 6.1.6.2.2, NOTE 10) */
const char *ogs_sbi_nf_instance_default_notification_uri(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_notification_type_e notification_type,
        OpenAPI_n1_message_class_e n1_message_class);
void ogs_sbi_nf_instance_remove(ogs_sbi_nf_instance_t *nf_instance);
void ogs_sbi_nf_instance_remove_all(void);
ogs_sbi_nf_instance_t *ogs_sbi_nf_instance_find(char *id);
ogs_sbi_nf_instance_t *ogs_sbi_nf_instance_find_by_discovery_param(
        OpenAPI_nf_type_e nf_type,
        OpenAPI_nf_type_e requester_nf_type,
        ogs_sbi_discovery_option_t *discovery_option);
/*
 * The NF instance to select among the ones that match the query: the one with the lowest priority value, and among those the one a
 * weighted choice gives, as the priority and the weight of the servers of a DNS SRV record are used. The number given is what the choice is
 * made with.
 */
ogs_sbi_nf_instance_t *ogs_sbi_nf_instance_select(
        OpenAPI_nf_type_e target_nf_type,
        OpenAPI_nf_type_e requester_nf_type,
        ogs_sbi_discovery_option_t *discovery_option,
        uint32_t random);
/*
 * The NF instance for a request that the ones it was sent to were too busy for: chosen as above among those that match, are not in the
 * IDs \p asked and are not at a server that is overloaded; NULL for none.
 */
ogs_sbi_nf_instance_t *ogs_sbi_nf_instance_select_another(
        OpenAPI_nf_type_e target_nf_type,
        OpenAPI_nf_type_e requester_nf_type,
        ogs_sbi_discovery_option_t *discovery_option,
        uint32_t random, const char *const *asked, int num_of_asked);
ogs_sbi_nf_instance_t *ogs_sbi_nf_instance_find_by_service(
        OpenAPI_service_name_e service_name,
        OpenAPI_nf_type_e requester_nf_type);

ogs_sbi_nf_service_t *ogs_sbi_nf_service_add(
        ogs_sbi_nf_instance_t *nf_instance,
        char *id,
        const OpenAPI_service_name_e name,
        OpenAPI_uri_scheme_e scheme);
void ogs_sbi_nf_service_add_version(
        ogs_sbi_nf_service_t *nf_service,
        const char *in_uri, const char *full, const char *expiry);
void ogs_sbi_nf_service_add_allowed_nf_type(
        ogs_sbi_nf_service_t *nf_service, OpenAPI_nf_type_e allowed_nf_type);
bool ogs_sbi_nf_service_is_allowed_nf_type(
        ogs_sbi_nf_service_t *nf_service, OpenAPI_nf_type_e allowed_nf_type);
void ogs_sbi_nf_service_clear(ogs_sbi_nf_service_t *nf_service);
void ogs_sbi_nf_service_remove(ogs_sbi_nf_service_t *nf_service);
void ogs_sbi_nf_service_remove_all(ogs_sbi_nf_instance_t *nf_instance);
ogs_sbi_nf_service_t *ogs_sbi_nf_service_find_by_id(
        ogs_sbi_nf_instance_t *nf_instance, char *id);
ogs_sbi_nf_service_t *ogs_sbi_nf_service_find_by_name(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_service_name_e name);

ogs_sbi_nf_info_t *ogs_sbi_nf_info_add(
        ogs_list_t *list, OpenAPI_nf_type_e nf_type);
void ogs_sbi_nf_info_remove(ogs_list_t *list, ogs_sbi_nf_info_t *nf_info);
void ogs_sbi_nf_info_remove_all(ogs_list_t *list);
ogs_sbi_nf_info_t *ogs_sbi_nf_info_find(
        ogs_list_t *list, OpenAPI_nf_type_e nf_type);

bool ogs_sbi_check_amf_info_guami(
        ogs_sbi_amf_info_t *amf_info, ogs_guami_t *guami);
/* Whether the AMF acts as a backup for \p guami, when the AMF that serves it has failed (\p failure) or is under planned removal */
bool ogs_sbi_check_amf_info_backup_guami(
        ogs_sbi_amf_info_t *amf_info, ogs_guami_t *guami, bool failure);
bool ogs_sbi_check_amf_info_tai(
        ogs_sbi_amf_info_t *amf_info, ogs_5gs_tai_t *tai);
/* An NEF, NWDAF, DCCF or MFAF with no TAI in its info serves any TAI */
bool ogs_sbi_check_tai_scope_info_tai(
        ogs_sbi_tai_scope_info_t *tai_scope, ogs_5gs_tai_t *tai);
/* The nf_info of the types that have the TAIs they serve (NEF, NWDAF, DCCF, MFAF) */
bool ogs_sbi_nf_type_has_tai_scope_info(OpenAPI_nf_type_e nf_type);
/*
 * An S-NSSAI with its DNNs of the info (an SmfInfo, MbSmfInfo or MbUpfInfo) of the NF \p nf_instance serves the S-NSSAI \p s_nssai and
 * the DNN \p dnn of a query (either may be NULL for any; the ExtSnssai of the info may have sdRanges or wildcardSd).
 * Basis: 3GPP TS 29.510 V19.8.0, clauses 6.2.3.2.3.1 (NOTE 10, NOTE 11) and 6.1.6.2.2 (NOTE 26).
 */
bool ogs_sbi_check_smf_info_slice(
        ogs_sbi_nf_instance_t *nf_instance, ogs_sbi_smf_info_t *smf_info, ogs_s_nssai_t *s_nssai, char *dnn);
/*
 * The dnn query parameter \p query matches the DNN \p profile_dnn of the NF Profile of \p nf_instance when both have the same Network
 * Identifier and the same Operator Identifier or none of them has one, or only the DNN of the profile has one, or only the query has
 * one and it is the one of a PLMN of the plmnList of the profile.
 * Basis: 3GPP TS 29.510 V19.8.0, clause 6.2.3.2.3.1 (NOTE 11).
 */
bool ogs_sbi_dnn_is_matched(ogs_sbi_nf_instance_t *nf_instance, const char *query, const char *profile_dnn);
bool ogs_sbi_check_smf_info_tai(
        ogs_sbi_smf_info_t *smf_info, ogs_5gs_tai_t *tai);

void ogs_sbi_nf_instance_build_default(ogs_sbi_nf_instance_t *nf_instance);
ogs_sbi_nf_service_t *ogs_sbi_nf_service_build_default(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_service_name_e name);

ogs_sbi_client_t *ogs_sbi_client_find_by_service_name(
        ogs_sbi_nf_instance_t *nf_instance, char *name, char *version);
ogs_sbi_client_t *ogs_sbi_client_find_by_service(
        ogs_sbi_nf_instance_t *nf_instance,
        OpenAPI_service_name_e service_name);

void ogs_sbi_client_associate(ogs_sbi_nf_instance_t *nf_instance);
bool nf_instance_has_usable_client(ogs_sbi_nf_instance_t *nf_instance);

int ogs_sbi_default_client_port(OpenAPI_uri_scheme_e scheme);

#if ENABLE_VALIDITY_TIMEOUT
#define OGS_SBI_SETUP_NF_INSTANCE(__cTX, __nFInstance) \
    do { \
        ogs_assert(__nFInstance); \
        ogs_assert((__nFInstance)->id); \
        ogs_assert((__nFInstance)->nf_type); \
        ogs_assert((__nFInstance)->t_validity); \
        \
        if ((__cTX).nf_instance_id) { \
            ogs_warn("[%s] Unlink NF Instance " \
                    "[type:%s validity:%d timeout:%lds]", \
                    ((__cTX).nf_instance_id), \
                    OpenAPI_nf_type_ToString((__nFInstance)->nf_type), \
                    (__nFInstance)->time.validity_duration, \
                    (long)((__cTX).validity_timeout)); \
            ogs_free((__cTX).nf_instance_id); \
        } \
        \
        ((__cTX).nf_instance_id) = ogs_strdup((__nFInstance)->id); \
        if ((__nFInstance)->time.validity_duration) { \
            ((__cTX).validity_timeout) = (__nFInstance)->t_validity->timeout; \
        } else { \
            ((__cTX).validity_timeout) = 0; \
        } \
        ogs_info("[%s] Setup NF Instance [type:%s validity:%d timeout:%lds]", \
                ((__cTX).nf_instance_id), \
                OpenAPI_nf_type_ToString((__nFInstance)->nf_type), \
                (__nFInstance)->time.validity_duration, \
                (long)((__cTX).validity_timeout)); \
    } while(0)
#else
#define OGS_SBI_SETUP_NF_INSTANCE(__cTX, __nFInstance) \
    do { \
        ogs_assert(__nFInstance); \
        ogs_assert((__nFInstance)->id); \
        ogs_assert((__nFInstance)->nf_type); \
        \
        if ((__cTX).nf_instance_id) { \
            ogs_warn("[%s] Unlink NF Instance [type:%s]", \
                    ((__cTX).nf_instance_id), \
                    OpenAPI_nf_type_ToString((__nFInstance)->nf_type)); \
            ogs_free((__cTX).nf_instance_id); \
        } \
        \
        ((__cTX).nf_instance_id) = ogs_strdup((__nFInstance)->id); \
        ogs_info("[%s] Setup NF Instance [type:%s]", \
                ((__cTX).nf_instance_id), \
                OpenAPI_nf_type_ToString((__nFInstance)->nf_type)); \
    } while(0)
#endif

/*
 * Issue #3470
 *
 * Previously, nf_instance pointers were stored in nf_type_array and
 * service_type_array. This led to a dangling pointer problem when an
 * nf_instance was removed via ogs_sbi_nf_instance_remove().
 *
 * To resolve this, we now store nf_instance_id instead, and use
 * ogs_sbi_nf_instance_find(nf_instance_id) to verify the validity of an
 * nf_instance.
 */
#if ENABLE_VALIDITY_TIMEOUT
#define OGS_SBI_GET_NF_INSTANCE(__cTX) \
    ((__cTX).validity_timeout == 0 || \
     (__cTX).validity_timeout > ogs_get_monotonic_time() ? \
        (ogs_sbi_nf_instance_find((__cTX).nf_instance_id)) : NULL)
#else
#define OGS_SBI_GET_NF_INSTANCE(__cTX) \
        ogs_sbi_nf_instance_find((__cTX).nf_instance_id)
#endif

bool ogs_sbi_discovery_param_is_matched(
        ogs_sbi_nf_instance_t *nf_instance,
        OpenAPI_nf_type_e target_nf_type,
        OpenAPI_nf_type_e requester_nf_type,
        ogs_sbi_discovery_option_t *discovery_option);

bool ogs_sbi_discovery_param_serving_plmn_list_is_matched(
        ogs_sbi_nf_instance_t *nf_instance);

/*
 * The NRF keeps the GUAMIs of the AMFs it found failed (no heartbeat) until an AMF registers that serves them again, to
 * tell a failure from a planned removal (a de-registration) when it returns a backup AMF.
 */
void ogs_sbi_nf_instance_set_amf_failed(ogs_sbi_nf_instance_t *nf_instance);
void ogs_sbi_nf_instance_clear_amf_failed(ogs_sbi_nf_instance_t *nf_instance);
/* Whether \p nf_instance acts as a backup for the GUAMI of the discovery, for the failure or the planned removal of the AMF
 * that serves it, and complies with the other parameters of the discovery */
bool ogs_sbi_discovery_option_is_backup_amf_matched(
        ogs_sbi_nf_instance_t *nf_instance,
        OpenAPI_nf_type_e requester_nf_type,
        ogs_sbi_discovery_option_t *discovery_option);

/*
 * The preferences of a discovery query (preferred-nf-instances, preferred-tai, preferred-locality, preferred-pgw-ind, preferred-collocated-nf-types): the ones the
 * query has, and the ones an NF instance meets. The NRF returns the NFs that meet the preferences of the query that some matching NF
 * meets, and the others when none does.
 */
#define OGS_SBI_PREFERENCE_NF_INSTANCE  (1 << 0)
#define OGS_SBI_PREFERENCE_TAI          (1 << 1)
#define OGS_SBI_PREFERENCE_LOCALITY     (1 << 2)
#define OGS_SBI_PREFERENCE_PGW          (1 << 3)
#define OGS_SBI_PREFERENCE_COLLOCATED   (1 << 4)
uint32_t ogs_sbi_discovery_option_preferences(
        ogs_sbi_discovery_option_t *discovery_option);
uint32_t ogs_sbi_discovery_option_preferences_met(
        ogs_sbi_nf_instance_t *nf_instance,
        ogs_sbi_discovery_option_t *discovery_option);

/*
 * The preferences of the query that the NFs that are returned have to meet: those that some NF that matches the query meets, when
 * some NF meets all of them together; 0 otherwise, so that the NFs that match the query without the preferences are returned.
 */
uint32_t ogs_sbi_discovery_required_preferences(
        OpenAPI_nf_type_e target_nf_type,
        OpenAPI_nf_type_e requester_nf_type,
        ogs_sbi_discovery_option_t *discovery_option);

bool ogs_sbi_discovery_option_is_matched(
        ogs_sbi_nf_instance_t *nf_instance,
        OpenAPI_nf_type_e requester_nf_type,
        ogs_sbi_discovery_option_t *discovery_option);
bool ogs_sbi_discovery_option_service_names_is_matched(
        ogs_sbi_nf_instance_t *nf_instance,
        OpenAPI_nf_type_e requester_nf_type,
        ogs_sbi_discovery_option_t *discovery_option);
/*
 * The NF instance can be discovered: its nfStatus is not SUSPENDED and not UNDISCOVERABLE.
 * Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.3.7.
 */
bool ogs_sbi_nf_instance_is_discoverable(ogs_sbi_nf_instance_t *nf_instance);
/*
 * The S-NSSAI \p s_nssai is one that the NF of \p nf_instance supports in the PLMN \p plmn_id (any PLMN when it is NULL): in the
 * perPlmnSnssaiList of the profile when it has one, else in its sNssais; an NF that gave neither supports any S-NSSAI. An S-NSSAI
 * matches when the SST and the SD are both the same, an absent SD is not the same as an SD that is present.
 * Basis: 3GPP TS 29.510 V19.8.0, clauses 6.1.6.2.2 and 6.2.3.2.3.1.
 */
bool ogs_sbi_nf_instance_serves_s_nssai(
        ogs_sbi_nf_instance_t *nf_instance, const ogs_s_nssai_t *s_nssai, const ogs_plmn_id_t *plmn_id);
/* The same for an S-NSSAI that is an ExtSnssai with sdRanges or wildcardSd (\p s_nssai_ext, NULL for one without): any S-NSSAI of it */
bool ogs_sbi_nf_instance_serves_s_nssai_ext(
        ogs_sbi_nf_instance_t *nf_instance, const ogs_s_nssai_t *s_nssai, const ogs_sbi_snssai_ext_t *s_nssai_ext,
        const ogs_plmn_id_t *plmn_id);
/*
 * The S-NSSAIs that two ExtSnssai have in common: false when there is none; else, in \p out and \p out_ext (when they are not NULL),
 * the S-NSSAI of that SST with the SD, or the ranges of SD, that both have. An ExtSnssai stands for the SD it has, for the ranges of
 * sdRanges or, for wildcardSd, for every SD (and for the SST without an SD).
 * Basis: 3GPP TS 29.571 V19.8.0, clause 5.4.4.66.
 */
bool ogs_sbi_snssai_intersect(
        const ogs_s_nssai_t *a, const ogs_sbi_snssai_ext_t *a_ext,
        const ogs_s_nssai_t *b, const ogs_sbi_snssai_ext_t *b_ext,
        ogs_s_nssai_t *out, ogs_sbi_snssai_ext_t *out_ext);
bool ogs_sbi_snssai_ext_is_equal(const ogs_sbi_snssai_ext_t *a, const ogs_sbi_snssai_ext_t *b);
/* An ExtSnssai of the OpenAPI model as an S-NSSAI with its ranges (\p ext may be NULL), and back (the caller frees it) */
void ogs_sbi_snssai_ext_parse(
        ogs_s_nssai_t *s_nssai, ogs_sbi_snssai_ext_t *ext, const OpenAPI_ext_snssai_t *ExtSnssai);
OpenAPI_ext_snssai_t *ogs_sbi_snssai_ext_build(const ogs_s_nssai_t *s_nssai, const ogs_sbi_snssai_ext_t *ext);
/* At least one of the snssais of the query is served (in one of the target-plmn-list when it has one) */
bool ogs_sbi_discovery_option_snssais_is_matched(
        ogs_sbi_nf_instance_t *nf_instance, ogs_sbi_discovery_option_t *discovery_option);
/* At least one of the S-NSSAIs of plmn-specific-snssai-list is served in the PLMN it is given for */
bool ogs_sbi_discovery_option_plmn_specific_snssai_list_is_matched(
        ogs_sbi_nf_instance_t *nf_instance, ogs_sbi_discovery_option_t *discovery_option);
/*
 * The NF of \p nf_instance allows the requester of the query to discover it: the NF domain of the requester against allowedNfDomains,
 * the PLMN of the requester against allowedPlmns, the S-NSSAIs of the requester against allowedNssais. A requester that did not
 * give what a parameter of the profile needs gets only the NFs that do not have the parameter.
 * Basis: 3GPP TS 29.510 V19.8.0, clause 6.2.3.2.3.1, NOTE 12.
 */
bool ogs_sbi_discovery_option_requester_is_authorized(
        ogs_sbi_nf_instance_t *nf_instance, ogs_sbi_discovery_option_t *discovery_option);
/*
 * The same for one NF service of the NF instance, with the type of the requester: an attribute that the NF service has (allowedNfTypes,
 * allowedPlmns, allowedNfDomains, allowedNssais) prevails over the one of the profile, and the profile applies to a service that has none.
 */
bool ogs_sbi_nf_service_requester_is_authorized(
        ogs_sbi_nf_instance_t *nf_instance, ogs_sbi_nf_service_t *nf_service,
        OpenAPI_nf_type_e requester_nf_type, ogs_sbi_discovery_option_t *discovery_option);
/* The requester is allowed by at least one NF service that the query asks for (by the profile alone for an NF without NF services) */
bool ogs_sbi_nf_instance_allows_requester(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_nf_type_e requester_nf_type, ogs_sbi_discovery_option_t *discovery_option);
/* The S-NSSAI is one that the NF service supports: its own S-NSSAIs prevail over those of the NF instance */
bool ogs_sbi_nf_service_serves_s_nssai_ext(
        ogs_sbi_nf_instance_t *nf_instance, ogs_sbi_nf_service_t *nf_service,
        const ogs_s_nssai_t *s_nssai, const ogs_sbi_snssai_ext_t *s_nssai_ext, const ogs_plmn_id_t *plmn_id);

bool ogs_sbi_discovery_option_requester_plmn_list_is_matched(
        ogs_sbi_nf_instance_t *nf_instance,
        ogs_sbi_discovery_option_t *discovery_option);
bool ogs_sbi_discovery_option_target_plmn_list_is_matched(
        ogs_sbi_nf_instance_t *nf_instance,
        ogs_sbi_discovery_option_t *discovery_option);
bool ogs_sbi_discovery_option_hnrf_uri_is_matched(
        ogs_sbi_nf_instance_t *nf_instance,
        ogs_sbi_discovery_option_t *discovery_option);

void ogs_sbi_object_free(ogs_sbi_object_t *sbi_object);

ogs_sbi_xact_t *ogs_sbi_xact_add(
        ogs_pool_id_t sbi_object_id,
        ogs_sbi_object_t *sbi_object,
        OpenAPI_service_name_e service_name,
        ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_build_f build, void *context, void *data);
void ogs_sbi_xact_remove(ogs_sbi_xact_t *xact);
void ogs_sbi_xact_remove_all(ogs_sbi_object_t *sbi_object);
ogs_sbi_xact_t *ogs_sbi_xact_find_by_id(ogs_pool_id_t id);

ogs_sbi_subscription_spec_t *ogs_sbi_subscription_spec_add(
        OpenAPI_nf_type_e nf_type, const OpenAPI_service_name_e service_name);
void ogs_sbi_subscription_spec_remove(
        ogs_sbi_subscription_spec_t *subscription_spec);
void ogs_sbi_subscription_spec_remove_all(void);

ogs_sbi_subscription_data_t *ogs_sbi_subscription_data_add(void);
void ogs_sbi_subscription_data_set_resource_uri(
        ogs_sbi_subscription_data_t *subscription_data, char *resource_uri);
void ogs_sbi_subscription_data_set_id(
        ogs_sbi_subscription_data_t *subscription_data, char *id);
void ogs_sbi_subscription_data_remove(
        ogs_sbi_subscription_data_t *subscription_data);
void ogs_sbi_subscription_data_remove_all_by_nf_instance_id(
        char *nf_instance_id);
void ogs_sbi_subscription_data_delete_and_remove_all_by_nf_instance_id(
        const char *nf_instance_id);
void ogs_sbi_subscription_data_remove_all(void);
ogs_sbi_subscription_data_t *ogs_sbi_subscription_data_find(char *id);

bool ogs_sbi_supi_in_vplmn(char *supi);
bool ogs_sbi_plmn_id_in_vplmn(ogs_plmn_id_t *plmn_id);
bool ogs_sbi_fqdn_in_vplmn(char *fqdn);

void ogs_sbi_keylog_callback(const SSL *ssl, const char *line);

#ifdef __cplusplus
}
#endif

#endif /* OGS_SBI_CONTEXT_H */
