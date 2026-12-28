/*
 * Copyright (C) 2019-2022 by Sukchan Lee <acetcom@gmail.com>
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

#ifndef SMF_SBI_PATH_H
#define SMF_SBI_PATH_H

#include "nudm-build.h"
#include "namf-build.h"
#include "nsmf-build.h"
#include "gsm-build.h"
#include "nnrf-build.h"
#include "npcf-build.h"

#ifdef __cplusplus
extern "C" {
#endif

int smf_sbi_open(void);
void smf_sbi_close(void);

/* Fill the NF instance(s) this process registers at the NRF; the NF instance of the MB-SMF is NULL when not offered. */
void smf_sbi_build_nf_instances(void);
ogs_sbi_nf_instance_t *smf_sbi_mbs_nf_instance(void);

bool smf_sbi_send_request(
        ogs_sbi_nf_instance_t *nf_instance, ogs_sbi_xact_t *xact);

/*
 * PFCP delete triggers are defined in lib/pfcp/xact.h (values 1–7).
 * To avoid overlap with OGS_PFCP_DELETE_TRIGGER_*, SMF states use:
 *   - UPDATE_STATE_BASE at 0x10–0x14
 *   - UECM_STATE_BASE   at 0x20–0x23
 * HR flag is bit 7 (0x80).
 */

/* Common HR flag (bit 7) */
#define SMF_STATE_HR             (1U << 7)          /* 0x80 */

/* Base offset for SMF_CREATE states */
#define SMF_CREATE_STATE_BASE       0x10U           /* CREATE at 0x10 */

#define SMF_CREATE_STATE_NONE                       \
    (SMF_CREATE_STATE_BASE + 0x00U)  /* 0x00 */

/* Base offset for SMF_UPDATE states */
#define SMF_UPDATE_STATE_BASE       0x20U           /* UPDATE at 0x20–0x24 */

/* SMF_UPDATE base states */
#define SMF_UPDATE_STATE_NONE                       \
    (SMF_UPDATE_STATE_BASE + 0x00U)  /* 0x00 */
#define SMF_UPDATE_STATE_ACTIVATING                 \
    (SMF_UPDATE_STATE_BASE + 0x01U)  /* 0x01 */
#define SMF_UPDATE_STATE_ACTIVATED_FROM_ACTIVATING  \
    (SMF_UPDATE_STATE_BASE + 0x02U)  /* 0x02 */
#define SMF_UPDATE_STATE_ACTIVATED_FROM_NON_ACTIVATING  \
    (SMF_UPDATE_STATE_BASE + 0x03U)  /* 0x03 */
#define SMF_UPDATE_STATE_ACTIVATED_FROM_XN_HANDOVER \
    (SMF_UPDATE_STATE_BASE + 0x04U)  /* 0x04 */
#define SMF_UPDATE_STATE_ACTIVATED_FROM_N2_HANDOVER \
    (SMF_UPDATE_STATE_BASE + 0x05U)  /* 0x05 */
#define SMF_UPDATE_STATE_DEACTIVATED                \
    (SMF_UPDATE_STATE_BASE + 0x06U)  /* 0x06 */
#define SMF_UPDATE_STATE_UE_REQ_MOD                 \
    (SMF_UPDATE_STATE_BASE + 0x07U)  /* 0x07 */

/* Base offset for SMF_REMOVE states */
#define SMF_REMOVE_STATE_BASE       0x30U           /* REMOVE at 0x30 */

#define SMF_REMOVE_STATE_NONE                       \
    (SMF_REMOVE_STATE_BASE + 0x00U)  /* 0x00 */

/* Base offset for SMF_UECM states */
#define SMF_UECM_STATE_BASE         0x40U           /* UECM at 0x40–0x43 */

/* SMF_UECM base states */
#define SMF_UECM_STATE_NONE                 \
    (SMF_UECM_STATE_BASE + 0x00U)  /* 0x20 */
#define SMF_UECM_STATE_REGISTERED           \
    (SMF_UECM_STATE_BASE + 0x01U)  /* 0x21 */
#define SMF_UECM_STATE_DEREG_BY_AMF         \
    (SMF_UECM_STATE_BASE + 0x02U)  /* 0x22 */
#define SMF_UECM_STATE_DEREG_BY_N1N2        \
    (SMF_UECM_STATE_BASE + 0x03U)  /* 0x23 */

/* Base offset for SMF_SDM states */
#define SMF_SDM_STATE_BASE          0x50U           /* SDM at 0x50 */

/* The Nudm_SDM_Subscribe of the MBS subscription data of a UE (TS 23.247 V18.8.0 clause 7.2.1.2 step 4): the answer belongs to
 * the UE, not to the PDU session whose transaction carried the request */
#define SMF_SDM_STATE_MBS_SUBSCRIBE                 \
    (SMF_SDM_STATE_BASE + 0x00U)     /* 0x50 */

/* HR variants for SMF_UECM */
#define SMF_UECM_STATE_REGISTERED_HR                \
    (SMF_UECM_STATE_REGISTERED | SMF_STATE_HR)      /* 0xC1 */
#define SMF_UECM_STATE_DEREG_BY_AMF_HR              \
    (SMF_UECM_STATE_DEREG_BY_AMF | SMF_STATE_HR)    /* 0xC2 */
#define SMF_UECM_STATE_DEREG_BY_N1N2_HR             \
    (SMF_UECM_STATE_DEREG_BY_N1N2 | SMF_STATE_HR)   /* 0xC3 */

int smf_sbi_discover_and_send(
        OpenAPI_service_name_e service_name,
        ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(smf_sess_t *sess, void *data),
        smf_sess_t *sess, ogs_sbi_stream_t *stream, int state, void *data);

/**
 * Return true if the PDU session anchor SMF is in the HPLMN
 * (Home-Routed Roaming, HR)
 */
static inline bool smf_uecm_anchor_in_hplmn(int state)
{
    return !!(state & SMF_STATE_HR);
}

/**
 * Return true if the PDU session anchor SMF is in the VPLMN
 * (Non-Roaming or Local Break-Out Roaming, LBO)
 */
static inline bool smf_uecm_anchor_in_vplmn(int state)
{
    return !(state & SMF_STATE_HR);
}

ogs_sbi_xact_t *smf_namf_comm_create_n1_n2_message_xact(
        smf_sess_t *sess, ogs_sbi_stream_t *stream,
        smf_n1_n2_message_transfer_param_t *param);
void smf_namf_comm_send_n1_n2_message_transfer(
        smf_sess_t *sess, ogs_sbi_stream_t *stream,
        smf_n1_n2_message_transfer_param_t *param);
void smf_namf_comm_send_n1_n2_pdu_establishment_reject(
        smf_sess_t *sess, ogs_sbi_stream_t *stream);

void smf_sbi_send_sm_context_created_data(
        smf_sess_t *sess, ogs_sbi_stream_t *stream);
void smf_sbi_send_sm_context_create_error(
        ogs_sbi_stream_t *stream,
        int status, ogs_sbi_app_errno_e err,
        const char *title, const char *detail,
        ogs_pkbuf_t *n1smbuf);

#define smf_sbi_send_sm_context_updated_data_up_cnx_state( \
            __sESS, __sTREAM, __uPCnxState) \
        smf_sbi_send_sm_context_updated_data(\
            __sESS, __sTREAM, __uPCnxState, 0, NULL, 0, NULL)
#define smf_sbi_send_sm_context_updated_data_n2smbuf( \
            __sESS, __sTREAM, __n2Type, __n2SmBuf) \
        smf_sbi_send_sm_context_updated_data(\
            __sESS, __sTREAM, 0, 0, NULL, __n2Type, __n2SmBuf)
#define smf_sbi_send_sm_context_updated_data_ho_state( \
            __sESS, __sTREAM, __hoState) \
        smf_sbi_send_sm_context_updated_data(\
            __sESS, __sTREAM, 0, __hoState, NULL, 0, NULL)
#define smf_sbi_send_sm_context_updated_data_n1_n2_message( \
            __sESS, __sTREAM, __n1SmBuf, __n2Type, __n2SmBuf) \
        smf_sbi_send_sm_context_updated_data(\
            __sESS, __sTREAM, 0, 0, __n1SmBuf, __n2Type, __n2SmBuf)
void smf_sbi_send_sm_context_updated_data(
        smf_sess_t *sess, ogs_sbi_stream_t *stream,
        OpenAPI_up_cnx_state_e up_cnx_state,
        OpenAPI_ho_state_e ho_state,
        ogs_pkbuf_t *n1smbuf,
        OpenAPI_n2_sm_info_type_e n2type, ogs_pkbuf_t *n2smbuf);

#define smf_sbi_send_sm_context_update_error_log( \
        __sTREAM,  __sTATUS, __tITLE, __dETAIL) \
        smf_sbi_send_sm_context_update_error( \
                __sTREAM, __sTATUS, OGS_SBI_APP_ERRNO_NULL, \
                __tITLE, __dETAIL, NULL, NULL, \
                OpenAPI_n2_sm_info_type_NULL, OpenAPI_up_cnx_state_NULL)
#define smf_sbi_send_sm_context_update_error_n1_n2_message( \
        __sTREAM,  __sTATUS, __n1SmBuf, __n2Type, __n2SmBuf) \
        smf_sbi_send_sm_context_update_error( \
                __sTREAM, __sTATUS, OGS_SBI_APP_ERRNO_NULL, \
                NULL, NULL, __n1SmBuf, __n2SmBuf, __n2Type, \
                OpenAPI_up_cnx_state_NULL)
#define smf_sbi_send_sm_context_update_app_error( \
        __sTREAM,  __sTATUS, __aPPError, __uPCnxState) \
        smf_sbi_send_sm_context_update_error( \
                __sTREAM, __sTATUS, __aPPError, \
                NULL, NULL, NULL, NULL, \
                OpenAPI_n2_sm_info_type_NULL, __uPCnxState);
void smf_sbi_send_sm_context_update_error(
        ogs_sbi_stream_t *stream,
        int status, ogs_sbi_app_errno_e err,
        const char *title, const char *detail,
        ogs_pkbuf_t *n1smbuf, ogs_pkbuf_t *n2smbuf,
        OpenAPI_n2_sm_info_type_e n2_sm_info_type,
        OpenAPI_up_cnx_state_e up_cnx_state);
/* Refuses the update of the SM context that \p e, an SMF_EVT_5GSM_MESSAGE or SMF_EVT_NGAP_MESSAGE, comes from */
void smf_sbi_refuse_sm_information(smf_event_t *e, int status, ogs_sbi_app_errno_e err);

/* Cleanup modes for session resources via SBI */
typedef enum {
    SMF_SBI_CLEANUP_MODE_POLICY_FIRST = 1,   /* Policy→Subscr→Context */
    SMF_SBI_CLEANUP_MODE_SUBSCRIPTION_FIRST, /* Subscr→Context */
    SMF_SBI_CLEANUP_MODE_CONTEXT_ONLY        /* Context only */
} smf_sbi_cleanup_mode_t;

/**
 * Send SBI request to clean up session resources.
 *
 * @param sess   Session object pointer.
 * @param stream SBI stream object pointer.
 * @param state  State code for the cleanup action.
 * @param mode   Cleanup mode to select the workflow.
 * @return OGS_OK on success, else OGS_ERROR.
 */
int smf_sbi_cleanup_session(
    smf_sess_t              *sess,
    ogs_sbi_stream_t        *stream,
    int                      state,
    smf_sbi_cleanup_mode_t   mode);

bool smf_sbi_send_sm_context_status_notify(smf_sess_t *sess);

void smf_sbi_send_pdu_session_created_data(
        smf_sess_t *sess, ogs_sbi_stream_t *stream);
void smf_sbi_send_pdu_session_create_error(
        ogs_sbi_stream_t *stream,
        int status, ogs_sbi_app_errno_e err, int n1SmCause,
        const char *title, const char *detail,
        ogs_pkbuf_t *n1SmBufToUe);

void smf_sbi_send_hsmf_update_error(
        ogs_sbi_stream_t *stream,
        int status, ogs_sbi_app_errno_e err, int n1SmCause,
        const char *title, const char *detail,
        ogs_pkbuf_t *n1SmBufToUe);
void smf_sbi_send_vsmf_update_error(
        ogs_sbi_stream_t *stream,
        int status, ogs_sbi_app_errno_e err, int n1SmCause,
        const char *title, const char *detail,
        ogs_pkbuf_t *n1SmBufFromUe);

void smf_sbi_send_released_data(
        smf_sess_t *sess, ogs_sbi_stream_t *stream);

bool smf_sbi_send_status_notify(smf_sess_t *sess);

/*
 * Tell the PCF how the resource allocation of PCC rules ended (TS 29.512 V19.7.0 clauses 4.2.4.14 and 4.2.4.15) for the rules
 * of the PDU session whose QoS flows are in the list; the rules of the list that the PCF did not ask a report for are left out
 * of a success report.
 */
void smf_sbi_send_smpolicycontrol_usage_report(
        smf_sess_t *sess, const char *um_id,
        uint64_t total, uint64_t uplink, uint64_t downlink, uint32_t time);
/* The NG-RAN notified that the GBR QoS targets of the QoS flows cannot be guaranteed, or can be again (TS 29.512 V19.7.0 clause 4.2.4.20) */
void smf_sbi_send_smpolicycontrol_l4s_report(
        smf_sess_t *sess, bool available, smf_bearer_t **qos_flow, int num_of_qos_flow);
void smf_sbi_send_smpolicycontrol_qnc_report(
        smf_sess_t *sess, OpenAPI_qos_notif_type_e notif_type,
        smf_bearer_t **qos_flow, int num_of_qos_flow, const char *alt_qos_param_id);
/* The UPF measured the packet delay of the QoS flow (TS 29.512 V19.7.0 clause 4.2.4.24) */
/* The UMIC of the UPF (base64) goes to the PCF */
void smf_sbi_send_smpolicycontrol_umic_report(smf_sess_t *sess, const char *bridge_man_cont);
void smf_sbi_send_smpolicycontrol_qos_monitoring_report(
        smf_sess_t *sess, smf_bearer_t *qos_flow,
        const ogs_pfcp_qos_monitoring_measurement_t *measurement);
/* A 5G-RG has joined or left IP multicast groups (TS 29.512 V19.7.0 clause C.3.4.2); takes the list of OpenAPI_ip_multicast_address_info_t */
void smf_sbi_send_smpolicycontrol_ip_multicast_report(
        smf_sess_t *sess, bool join, OpenAPI_list_t *infos);
void smf_sbi_send_smpolicycontrol_rule_report(
        smf_sess_t *sess, bool success, smf_bearer_t **qos_flow, int num_of_qos_flow);
// NOTE (borieher): Temporary workaround
int smf_sbi_old_discover_and_send(
        OpenAPI_service_name_e service_name,
        ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(smf_mbs_sess_t *mbs_sess, void *data),
        smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream, int state, void *data);

/* Sends the request that \p build makes for \p mbs_sess to the CHF whose apiRoot is \p uri (TS 32.279 clause 5.1.5, "MB-SMF
 * locally provisioned charging characteristics"), without a discovery. \p *client is the SBI client of the CHF, made with
 * the first request. The answer comes as the SBI response event of the transaction, with \p state. */
int smf_sbi_send_to_local_chf(smf_mbs_sess_t *mbs_sess, const char *uri, ogs_sbi_client_t **client,
        ogs_sbi_request_t *(*build)(smf_mbs_sess_t *mbs_sess, void *data), int state, void *data);

/* The same for the PDU session \p sess: the Nchf_ConvergedCharging request that \p build makes for it goes to the CHF whose
 * apiRoot is \p uri (src/smf/pdu-chf.c); the answer comes as the SBI response event of the transaction, with \p state. */
int smf_sbi_send_to_local_chf_of_sess(smf_sess_t *sess, const char *uri, ogs_sbi_client_t **client,
        ogs_sbi_request_t *(*build)(smf_sess_t *sess, void *data), int state, void *data);

/* The same for the service \p service_name of any NF whose apiRoot is \p uri (the PCF of TS 29.513 clause 8.6.1 that is locally
 * configured in the MB-SMF): the transaction is of that service, so its answer is handled with those of the service. */
int smf_sbi_send_to_local_nf(smf_mbs_sess_t *mbs_sess, OpenAPI_service_name_e service_name, const char *uri,
        ogs_sbi_client_t **client, ogs_sbi_request_t *(*build)(smf_mbs_sess_t *mbs_sess, void *data), int state,
        void *data);

/* Namf_MBSBroadcast ContextCreate towards an AMF of the MBS session: a new entry of amf_list (kept only while the
 * request is outstanding or answered with "201 Created"). */
int smf_sbi_send_mbs_broadcast_context_create(smf_mbs_sess_t *mbs_sess);

/* The TAI of the MBS service area that the AMF of a ContextCreate is discovered for: mbs_sess->create_tai while the Create is
 * for one that no AMF of the session serves, the first TAI of the area otherwise. False when the area has none. */
bool smf_sbi_mbs_create_tai(const smf_mbs_sess_t *mbs_sess, ogs_5gs_tai_t *tai);

/* Namf_MBSBroadcast ContextRelease towards every AMF that has a context of the MBS session. Returns the number of
 * requests that could not be sent. */
int smf_sbi_send_mbs_broadcast_context_delete_all(smf_mbs_sess_t *mbs_sess);
int smf_sbi_send_mbs_broadcast_context_delete(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf);

/* The Nudm_SDM_Unsubscribe of the MBS subscription data of a UE: a DELETE of \p resource_uri through \p client, which no
 * transaction and no PDU session is waiting for. Returns false if the request could not be sent. */
bool smf_sbi_send_mbs_data_unsubscribe(ogs_sbi_client_t *client, const char *resource_uri);

/* A StatusNotify request to the notification URI of a status subscription */
bool smf_sbi_send_mbs_status_notify(smf_mbs_subsc_t *subsc, ogs_sbi_request_t *request);
bool smf_sbi_send_mbs_context_status_notify(smf_mbs_ctx_subsc_t *subsc, ogs_sbi_request_t *request);

/* The Create of the Namf_EventExposure subscription of the Area Of Interest \p aoi of \p sess (a smf_mbs_aoi_t, mbs-aoi.h), at the AMF
 * that serves the UE; the answer comes as the SBI response event of the transaction. */
bool smf_sbi_send_amf_event_subscribe(smf_sess_t *sess, smf_mbs_aoi_t *aoi);
/* The Namf_EventExposure_Unsubscribe of the subscription at \p resource_uri, sent to the AMF through \p client */
bool smf_sbi_send_amf_event_unsubscribe(ogs_sbi_client_t *client, const char *resource_uri);
/* The PATCH of the subscription of the Area Of Interest \p aoi of the PDU session \p sess (the AMF created it: it has its URI and client) with
 * the areas it has now; the answer goes to smf_mbs_aoi_update_answered(). Basis: 3GPP TS 29.518 V19.8.0, clause 5.3.2.2.3. */
bool smf_sbi_send_amf_event_update(smf_sess_t *sess, smf_mbs_aoi_t *aoi);

/* Namf_MBSBroadcast ContextUpdate towards every AMF that has a context of the MBS session: with the updated MBS
 * service area if service_area, and telling whether the N2 information changed. Returns the number of requests that
 * could not be sent. */
int smf_sbi_send_mbs_broadcast_context_update_all(
        smf_mbs_sess_t *mbs_sess, bool service_area, bool n2_info_changed);

/* The AMFs that the MB-UPF number \p mb_upf serves (smf_mbs_sess_mb_upf_of_amf()) are told that the N2 MBS Session Management information
 * changed: the MB-UPF of a leg was replaced, and the others' AMFs have nothing to be told. Returns how many sends failed. */
int smf_sbi_send_mbs_broadcast_context_update_mb_upf(smf_mbs_sess_t *mbs_sess, int mb_upf);

/*
 * TS 23.247 V19.3.0 clauses 7.2.5.2 step 11 and 7.2.5.3 step 5: the Namf_MBSCommunication_N2MessageTransfer of a multicast MBS
 * session (\p ngap_ie_type MBS_SES_ACT_REQ or MBS_SES_DEACT_REQ) goes to each AMF that has the shared delivery of the session
 * stored in the context (smf_mbs_sess_t.shared_node_list), once for each AMF. Returns the number of requests that could not be
 * handed to the SBI, and sends nothing when no AMF is stored.
 */
int smf_sbi_send_mbs_multicast_n2_message_transfer(smf_mbs_sess_t *mbs_sess, OpenAPI_mbs_ngap_ie_type_e ngap_ie_type,
        bool area, const smf_mbs_flow_change_t *flows);

/* TS 23.247 V19.3.0 clause 7.2.5.2 step 3: one Namf_MT_EnableGroupReachability to each AMF that serves a UE joined to
 * \p mbs_sess by a PDU session whose user plane is deactivated, naming those UEs. Returns the number of requests that
 * could not be handed to the SBI. */
int smf_sbi_send_enable_group_reachability(smf_mbs_sess_t *mbs_sess);

/* Namf_MBSBroadcast ContextUpdate towards the one AMF param->amf, built from \p param (which has to stay valid until
 * the request is built). Returns OGS_OK when the request was handed to the SBI. */
int smf_sbi_send_mbs_broadcast_context_update(smf_mbs_sess_t *mbs_sess, smf_namf_context_update_param_t *param);

#ifdef __cplusplus
}
#endif

#endif /* SMF_SBI_PATH_H */
