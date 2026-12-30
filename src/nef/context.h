/*
 * Copyright (C) 2026 by 5G-MAG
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

#ifndef NEF_CONTEXT_H
#define NEF_CONTEXT_H

#include "ogs-sbi.h"
#include "ogs-app.h"

#include "nef-sm.h"

#ifdef __cplusplus
extern "C" {
#endif

extern int __nef_log_domain;

#undef OGS_LOG_DOMAIN
#define OGS_LOG_DOMAIN __nef_log_domain

/*
 * The API names of the NEF northbound APIs of the MBS are the first segment of the URI an AF calls; two of them are spelled
 * differently from the ServiceName enumeration of TS 29.510.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 5.26.1.
 */
#define NEF_API_NAME_MBS_US "3gpp-mbs-us"
#define NEF_API_NAME_MBS_UD_INGEST "3gpp-mbs-ud-ingest"
#define NEF_API_NAME_MBS_TMGI "3gpp-mbs-tmgi"
#define NEF_API_NAME_MBS_SESSION "3gpp-mbs-session"
#define NEF_API_NAME_MBS_GROUP_MSG "3gpp-mbs-group-msg"
#define NEF_API_NAME_IPTV "3gpp-iptvconfiguration"
#define NEF_RESOURCE_NAME_IPTV_CONFIGURATIONS "configurations"

#define NEF_RESOURCE_NAME_MBS_USER_SERVICES "mbs-user-services"
#define NEF_RESOURCE_NAME_SESSIONS "sessions"
#define NEF_RESOURCE_NAME_STATUS_SUBSCRIPTIONS "status-subscriptions"
#define NEF_RESOURCE_NAME_MBS_SESSIONS "mbs-sessions"
#define NEF_RESOURCE_NAME_MBS_SESSION_SUBSCS "subscriptions"
#define NEF_RESOURCE_NAME_MBS_PP "mbs-pp"
#define NEF_RESOURCE_NAME_DELIVERIES "deliveries"

/* The callback URIs the NEF hands to a producer: {apiRoot}/nnef-callback/v1/<resource>/<id of the resource of the NEF> */
#define NEF_CALLBACK_API_NAME "nnef-callback"
#define NEF_CALLBACK_RESOURCE_INGEST_STATUS "mbs-ud-ingest-status-notify"
#define NEF_CALLBACK_RESOURCE_SESSION_STATUS "mbs-session-status-notify"
#define NEF_CALLBACK_RESOURCE_GROUP_STATUS "mbs-group-msg-status-notify"

/*
 * The objects of the MBS group messages the MBSTF pulls are served below {object base}/nnef-object/v1/<id of the delivery>, by an
 * HTTP/1.1 server of the NEF of its own (the SBI servers speak HTTP/2 only).
 */
#define NEF_OBJECT_API_NAME "nnef-object"

/* The kinds of resource the NEF manages for an AF */
typedef enum {
    NEF_RES_NONE = 0,
    NEF_RES_MBS_USER_SERVICE,
    NEF_RES_MBS_INGEST_SESSION,
    NEF_RES_MBS_INGEST_SUBSC,
    NEF_RES_MBS_SESSION,        /* an MBS session the AF created through the MBSSession API, held by the MB-SMF */
    NEF_RES_MBS_SESSION_SUBSC,  /* a status subscription of the MBSSession API, held by the MB-SMF */
    NEF_RES_BG,                 /* a request to the PCF or the MB-SMF that no AF waits for (a rollback or a clean-up) */
    NEF_RES_TMGI_ALLOC,         /* the TMGIs of an allocation whose expiry the NEF reports to the AF */
    NEF_RES_TMGI_OP,            /* a TMGI allocation or deallocation of an AF while the MB-SMF has not answered */
    NEF_RES_GROUP_MSG,          /* an MBS group message delivery of the AF, provisioned at the MBSF */
    NEF_RES_MBS_PP,             /* an MBS Parameters Provisioning of the AF, provisioned at the UDM */
    NEF_RES_IPTV_CONFIG,        /* an IPTV configuration of the AF, stored at the UDR with the identifiers the UDM maps */
    NEF_RES_MAX,
} nef_res_kind_e;

#define NEF_GROUP_MSG_MAX_ANN_MODES 8

/* How long the AF of a group message delivery that starts now waits for the MBSF to establish it, unless nef.group_msg_delivery says otherwise */
#define NEF_GROUP_MSG_ANN_WAIT_MS 5000

/*
 * What the NEF cannot derive from a group message delivery request and the MBSF needs to provision (nef.group_msg_delivery):
 * the attributes of the MBS User Service that the request does not carry, the bit rate of the distribution session, and the
 * HTTP/1.1 server the MBSTF pulls the file from.
 */
typedef struct nef_group_msg_conf_s {
    char *service_id_prefix;    /* the external service identifier of the MBS User Service is this prefix and the external group identifier */
    char *service_class;
    char *service_name;
    char *service_language;
    char *ann_modes[NEF_GROUP_MSG_MAX_ANN_MODES];
    int num_ann_modes;
    char *max_bit_rate;
    char *object_address;       /* the address the object server listens on */
    int object_port;
    char *object_advertise;     /* host[:port] of the object base URL the MBSTF is given, default the listening address */
    bool push_objects;          /* the NEF pushes the object to the MBSTF (objAcqMethod PUSH) instead of the MBSTF pulling it */
    int ann_wait_ms;            /* how long a delivery that starts now waits for its distribution sessions to be established, 0: not at all */
} nef_group_msg_conf_t;

typedef struct nef_context_s {
    ogs_hash_t *res_hash;       /* NEF-assigned resource id -> nef_res_t */
    ogs_list_t res_list[NEF_RES_MAX];
    ogs_list_t af_list;         /* the AF identifiers that are authorised, empty: every AF is */
    bool mbs_policy_authorization;  /* the MBS service information of the MBSSession API is authorized by the PCF */
    bool mbs_pcf_binding_lookup;    /* the BSF is asked for the PCF that serves the sessions of a location dependent MBS */
    nef_group_msg_conf_t group_msg; /* the MBSGroupMsgDelivery API provisions the MBSF only when this is complete */
} nef_context_t;

typedef struct nef_af_s {
    ogs_lnode_t lnode;
    char *id;
} nef_af_t;

/*
 * A resource managed by the NEF on behalf of an AF. The id is the one the NEF assigns in the AF-facing URI; producer_uri is
 * the URI of the resource at the producer (MBSF or MB-SMF) as that returned in its Location header.
 */
typedef struct nef_res_s {
    ogs_sbi_object_t sbi;
    ogs_pool_id_t id;

    ogs_lnode_t lnode;
    nef_res_kind_e kind;

    char *res_id;
    char *producer_uri;
    char *body;                 /* the last representation the producer returned, as JSON text */
    char *pending_body;         /* the body of the PUT or PATCH sent to the producer and not answered yet */
    char *af_id;                /* the AF that created the resource, which is checked again by later requests of the MBSSession API */
    char *af_notif_uri;         /* the notification URI of the AF, for a subscription; the producer holds the NEF's own */
    char *pending_notif_uri;    /* the one of the PUT or PATCH not answered yet */
    ogs_timer_t *timer;         /* the expiry of the TMGIs of a NEF_RES_TMGI_ALLOC */
    unsigned supp_feat;         /* the features negotiated with the AF for a NEF_RES_MBS_SESSION */
    unsigned phase;             /* the step of an MBSSession operation that involves the PCF */
    char *pcf_uri;              /* the MBS Application Session Context at the PCF of an MBS session */
    char *pcf_nf_id;            /* the instance of the PCF the BSF named for the session, which the requests for its context go to */
    char *pcf_binding;          /* the Routing Binding Indication to the PCF the BSF binding gives (3gpp-Sbi-Routing-Binding), or NULL */
    char *alloc_text;           /* the TMGI the NEF allocated for the AF and its expiry, as JSON text */
    char *pcf_text;             /* what the PCF answered to the creation of the context, as JSON text */
    char *serv_info;            /* the MBS service information of the session as the PCF holds it, as JSON text */
    char *pending_serv_info;    /* what it becomes when the PCF accepts the modification not answered yet */
    char *ext_area;             /* the extMbsServiceArea of the session as the AF has it, as JSON text, or NULL for none */
    char *pending_ext_area;     /* what it becomes when the MB-SMF accepts the modification not answered yet ("null" for none) */
    bool supp_feat_given;       /* the AF named features in its creation request */
    unsigned pending_features;  /* the features of the AF a POST or PUT to the MBSF not answered yet names, and whether it names any */
    bool pending_features_given;
    ogs_pool_id_t link_id;      /* the subscription created with an MBS session, and the session of that subscription */
    char *us_uri;               /* the MBS User Service of a group message delivery at the MBSF */
    char *subsc_uri;            /* the status subscription of its MBS User Data Ingest Session at the MBSF */
    char *ing_text;             /* what the MBSF answered to the creation of the ingest session, as JSON text */
    char *dist_key;             /* the key of its MBS Distribution Session in the ingest session */
    int del_status;             /* what the AF was told of the delivery: -1 nothing, 0 failed, 1 successful */
    char *area_text;            /* the MBS service area of a TMGI allocation the NRF discovery of the MB-SMF is judged by, as JSON text */
    char *iptv_patch;           /* the IptvConfigDataPatch of the UDR for the PATCH of an IPTV configuration not answered yet, as JSON text */
    char *iptv_ids;             /* the SUPI or the internal group identifier the UDM gave for an IPTV configuration, as JSON text */
    char *push_uri;             /* the URL at the MBSTF that the NEF pushed the object of a group message delivery to */
    ogs_pool_id_t wait_stream_id;   /* the AF request of a group message delivery whose creation waits for the MBSF to establish it */
} nef_res_t;

void nef_context_init(void);
void nef_context_final(void);
nef_context_t *nef_self(void);

int nef_context_parse_config(void);

nef_res_t *nef_res_add(nef_res_kind_e kind, const char *producer_uri, const char *body);
void nef_res_remove(nef_res_t *res);
void nef_res_remove_all(void);
nef_res_t *nef_res_find_by_id(ogs_pool_id_t id);
nef_res_t *nef_res_find(nef_res_kind_e kind, const char *res_id);
void nef_res_set_body(nef_res_t *res, const char *body);
int nef_res_count(nef_res_kind_e kind);

/*
 * The AF check of the procedures: "The NEF shall then check whether the AF is authorized to perform this operation or not."
 * An empty list of authorised AF identifiers authorises every AF; a request without an AF identifier is authorised only then.
 */
bool nef_af_is_authorized(const char *af_id);
bool nef_af_add(const char *af_id);

/* Whether the NEF asks the PCF to authorize the MBS service information of an MBS session (nef.mbs_policy_authorization) */
bool nef_policy_authorization_enabled(void);
/* Whether the NEF asks the BSF for the PCF of the MBS sessions of a location dependent MBS (nef.mbs_pcf_binding_lookup) */
bool nef_pcf_binding_lookup_enabled(void);
/* Whether nef.group_msg_delivery has all that the provisioning of the MBSF for a group message delivery needs */
bool nef_group_msg_configured(void);
/* The announcement modes of \p c have PASSED_BACK, added if they had not; false when they have no room for it */
bool nef_group_msg_conf_add_passed_back(nef_group_msg_conf_t *c);

int get_sess_load(void);

#ifdef __cplusplus
}
#endif

#endif /* NEF_CONTEXT_H */
