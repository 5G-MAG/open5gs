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

#include "sbi-path.h"

#include "nudr-handler.h"

bool pcf_nudr_dr_handle_query_am_data(
    pcf_ue_am_t *pcf_ue_am,
    ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    int rv, status = 0;
    char *strerror = NULL;
    ogs_sbi_server_t *server = NULL;

    ogs_sbi_message_t sendmsg;
    ogs_sbi_header_t header;
    ogs_sbi_response_t *response = NULL;

    ogs_subscription_data_t subscription_data;

    ogs_assert(pcf_ue_am);
    ogs_assert(stream);
    server = ogs_sbi_server_from_stream(stream);
    ogs_assert(server);

    ogs_assert(recvmsg);

    memset(&subscription_data, 0, sizeof(ogs_subscription_data_t));

    SWITCH(recvmsg->h.resource.component[3])
    CASE(OGS_SBI_RESOURCE_NAME_AM_DATA)
        OpenAPI_policy_association_t PolicyAssociation;
        OpenAPI_ambr_t UeAmbr;
        OpenAPI_list_t *TriggerList = NULL;
        OpenAPI_lnode_t *node = NULL;

        if (!recvmsg->AmPolicyData) {
            strerror = ogs_msprintf("[%s] No AmPolicyData", pcf_ue_am->supi);
            status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
            goto cleanup;
        }

        if (!pcf_ue_am->policy_association_request) {
            strerror = ogs_msprintf("[%s] No PolicyAssociationRequest",
                    pcf_ue_am->supi);
            status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
            goto cleanup;
        }

        rv = ogs_dbi_subscription_data(pcf_ue_am->supi, &subscription_data);
        if (rv != OGS_OK) {
            strerror = ogs_msprintf("[%s] Cannot find SUPI in DB",
                    pcf_ue_am->supi);
            status = OGS_SBI_HTTP_STATUS_NOT_FOUND;
            goto cleanup;
        }

        if (!subscription_data.ambr.uplink &&
                !subscription_data.ambr.downlink) {
            strerror = ogs_msprintf("[%s] No UE-AMBR", pcf_ue_am->supi);
            status = OGS_SBI_HTTP_STATUS_NOT_FOUND;
            goto cleanup;
        }

        memset(&PolicyAssociation, 0, sizeof(PolicyAssociation));
        PolicyAssociation.request = pcf_ue_am->policy_association_request;
        PolicyAssociation.supp_feat =
            ogs_uint64_to_string(pcf_ue_am->am_policy_control_features);
        ogs_assert(PolicyAssociation.supp_feat);

        TriggerList = OpenAPI_list_create();
        ogs_assert(TriggerList);

        memset(&UeAmbr, 0, sizeof(UeAmbr));
        if (OGS_SBI_FEATURES_IS_SET(pcf_ue_am->am_policy_control_features,
                    OGS_SBI_NPCF_AM_POLICY_CONTROL_UE_AMBR_AUTHORIZATION)) {
            if (pcf_ue_am->subscribed_ue_ambr) {
                ogs_bitrate_t subscribed_ue_ambr;

                subscribed_ue_ambr.uplink = ogs_sbi_bitrate_from_string(
                        pcf_ue_am->subscribed_ue_ambr->uplink);
                subscribed_ue_ambr.downlink = ogs_sbi_bitrate_from_string(
                        pcf_ue_am->subscribed_ue_ambr->downlink);

                if (((subscribed_ue_ambr.uplink / 1000) !=
                     (subscription_data.ambr.uplink / 1000)) ||
                    ((subscribed_ue_ambr.downlink / 1000) !=
                     (subscription_data.ambr.downlink / 1000))) {

                    OpenAPI_list_add(TriggerList,
                            (void *)OpenAPI_request_trigger_UE_AMBR_CH);
                }

                UeAmbr.uplink = ogs_sbi_bitrate_to_string(
                        subscription_data.ambr.uplink, OGS_SBI_BITRATE_KBPS);
                UeAmbr.downlink = ogs_sbi_bitrate_to_string(
                        subscription_data.ambr.downlink, OGS_SBI_BITRATE_KBPS);
                PolicyAssociation.ue_ambr = &UeAmbr;
            }
        }

        if (TriggerList->count)
            PolicyAssociation.triggers = TriggerList;

        memset(&header, 0, sizeof(header));
        header.service.name =
            OpenAPI_service_name_ToString(
                    OpenAPI_service_name_npcf_am_policy_control);
        header.api.version = (char *)OGS_SBI_API_V1;
        header.resource.component[0] =
            (char *)OGS_SBI_RESOURCE_NAME_POLICIES;
        header.resource.component[1] = pcf_ue_am->association_id;

        memset(&sendmsg, 0, sizeof(sendmsg));
        sendmsg.PolicyAssociation = &PolicyAssociation;
        sendmsg.http.location = ogs_sbi_server_uri(server, &header);

        response = ogs_sbi_build_response(
                &sendmsg, OGS_SBI_HTTP_STATUS_CREATED);
        ogs_assert(response);
        ogs_assert(true == ogs_sbi_server_send_response(stream, response));

        ogs_free(sendmsg.http.location);

        ogs_free(PolicyAssociation.supp_feat);

        OpenAPI_list_free(TriggerList);

        if (UeAmbr.uplink)
            ogs_free(UeAmbr.uplink);
        if (UeAmbr.downlink)
            ogs_free(UeAmbr.downlink);

        ogs_subscription_data_free(&subscription_data);

        OpenAPI_list_for_each(
                PolicyAssociation.request->allowed_snssais, node) {
            struct OpenAPI_snssai_s *Snssai = node->data;
            if (Snssai) {
                ogs_s_nssai_t s_nssai;
                s_nssai.sst = Snssai->sst;
                s_nssai.sd = ogs_s_nssai_sd_from_string(Snssai->sd);

                pcf_metrics_inst_by_slice_add(&pcf_ue_am->guami.plmn_id,
                        &s_nssai, PCF_METR_CTR_PA_POLICYAMASSOSUCC, 1);
            } else {
                ogs_error("[%s] No Snssai", pcf_ue_am->supi);
            }
        }

        return true;

    DEFAULT
        strerror = ogs_msprintf("[%s] Invalid resource name [%s]", 
                        pcf_ue_am->supi, recvmsg->h.resource.component[3]);
    END

cleanup:
    ogs_assert(strerror);
    ogs_assert(status);
    ogs_error("%s", strerror);
    ogs_assert(true ==
        ogs_sbi_server_send_error(stream, status, recvmsg, strerror,
                NULL, NULL));
    ogs_free(strerror);

    ogs_subscription_data_free(&subscription_data);

    return false;
}

/*
 * The SM policy association is established with what the UDR holds for the PDU session: the Multicast Access Control information of the
 * IPTV service, when the WWC feature is negotiated, comes before the registration at the BSF.
 * Basis: 3GPP TS 29.512 V19.7.0, clause C.3.2.2.
 */
static int next_step_of_the_establishment(pcf_sess_t *sess, ogs_sbi_stream_t *stream)
{
    pcf_iptv_query_e query;

    /*
     * the subscription to the changes comes before the first query, so that no change is missed; an association asks once, and when
     * the UDR refuses it the association goes on with the query (the PCF itself asks again later), and not with a new request that
     * the UDR would refuse again
     */
    if (!sess->iptv.subs_asked && pcf_iptv_subs_needed(sess)) {
        sess->iptv.subs_asked = true;
        return pcf_sess_sbi_discover_and_send(
                OpenAPI_service_name_nudr_dr, NULL,
                pcf_nudr_dr_build_subscribe_iptv_config,
                sess, stream, NULL);
    }

    query = pcf_iptv_sess_next_query(sess);

    if (query != PCF_IPTV_QUERY_NONE)
        return pcf_sess_sbi_discover_and_send(
                OpenAPI_service_name_nudr_dr, NULL,
                pcf_nudr_dr_build_query_iptv_config,
                sess, stream, (void *)(intptr_t)query);

    pcf_iptv_sess_make_rules(sess);
    return pcf_sess_sbi_discover_and_send(
            OpenAPI_service_name_nbsf_management, NULL,
            pcf_nbsf_management_build_register,
            sess, stream, NULL);
}

bool pcf_nudr_dr_handle_query_iptv_config(
    pcf_sess_t *sess, ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    pcf_ue_sm_t *pcf_ue_sm = NULL;
    int r;

    ogs_assert(sess);
    pcf_ue_sm = pcf_ue_sm_find_by_id(sess->pcf_ue_sm_id);
    ogs_assert(pcf_ue_sm);
    ogs_assert(stream);
    ogs_assert(recvmsg);

    if (recvmsg->res_status == OGS_SBI_HTTP_STATUS_OK && recvmsg->IptvConfigDataList)
        pcf_iptv_sess_add_configs(sess, recvmsg->IptvConfigDataList);
    else
        /* the policy goes on without the information: the channels are not allowed, as the default of mulAccCtrl is */
        ogs_warn("[%s:%d] No IPTV configuration from the UDR [%d]", pcf_ue_sm->supi, sess->psi, recvmsg->res_status);

    r = next_step_of_the_establishment(sess, stream);
    ogs_expect(r == OGS_OK);
    ogs_assert(r != OGS_ERROR);

    return r == OGS_OK;
}

bool pcf_nudr_dr_handle_subscribe_iptv_config(
    pcf_sess_t *sess, ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    pcf_ue_sm_t *pcf_ue_sm = NULL;
    int r;

    ogs_assert(sess);
    pcf_ue_sm = pcf_ue_sm_find_by_id(sess->pcf_ue_sm_id);
    ogs_assert(pcf_ue_sm);
    ogs_assert(stream);
    ogs_assert(recvmsg);

    if (recvmsg->res_status == OGS_SBI_HTTP_STATUS_CREATED && recvmsg->http.location) {
        pcf_iptv_subs_done(recvmsg->http.location);
        /* the sessions that were fetched while there was no subscription are fetched again */
        pcf_iptv_sbi_subs_done();
    } else {
        /* the association goes on: it has the information of the UDR as it is now, and not its changes; the PCF asks again after a wait */
        ogs_warn("[%s:%d] The UDR did not create the subscription to the IPTV configurations [%d]",
                pcf_ue_sm->supi, sess->psi, recvmsg->res_status);
        pcf_iptv_subs_failed();
        pcf_iptv_sbi_subs_failed();
    }

    r = next_step_of_the_establishment(sess, stream);
    ogs_expect(r == OGS_OK);
    ogs_assert(r != OGS_ERROR);

    return r == OGS_OK;
}

/* The decision that tells the SMF of the rules of a session after a change: those that are new or changed, and the removal of those that went */
void pcf_nudr_dr_send_iptv_change(pcf_sess_t *sess, const pcf_iptv_rules_t *old)
{
    OpenAPI_sm_policy_decision_t SmPolicyDecision;
    OpenAPI_list_t *PccRuleList = OpenAPI_list_create();
    OpenAPI_list_t *Triggers = OpenAPI_list_create();
    OpenAPI_lnode_t *node = NULL;

    ogs_assert(PccRuleList);
    ogs_assert(Triggers);
    memset(&SmPolicyDecision, 0, sizeof(SmPolicyDecision));

    pcf_iptv_rules_to_decision(&sess->iptv.rules, old, PccRuleList, &SmPolicyDecision);
    pcf_iptv_sess_change_triggers(sess, Triggers);
    if (PccRuleList->count)
        SmPolicyDecision.pcc_rules = PccRuleList;
    if (Triggers->count)
        SmPolicyDecision.policy_ctrl_req_triggers = Triggers;

    if (!pcf_sbi_send_smpolicycontrol_update_notify(sess, &SmPolicyDecision))
        ogs_error("The change of the IPTV rules was not sent to the SMF [%s]", sess->sm_policy_id);

    ogs_sbi_decision_free_traffic_control(&SmPolicyDecision);
    OpenAPI_list_free(Triggers);
    OpenAPI_list_for_each(PccRuleList, node) {
        OpenAPI_map_t *map = node->data;

        if (map) {
            if (map->value)
                ogs_sbi_free_pcc_rule(map->value);
            ogs_free(map);
        }
    }
    OpenAPI_list_free(PccRuleList);
}

/*
 * Why: the information that the UDR notifies is authorized for each impacted PDU session, and the PCC rules that result go to the SMF
 * in the notification of the update of the SM policy association.
 * Basis: 3GPP TS 29.512 V19.7.0, clause C.3.3.2.
 */
bool pcf_nudr_dr_handle_application_data_notify(
    ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;
    OpenAPI_lnode_t *node = NULL;
    pcf_ue_sm_t *pcf_ue_sm = NULL;
    pcf_sess_t *sess = NULL;

    ogs_assert(stream);
    ogs_assert(recvmsg);

    if (!recvmsg->ApplicationDataChangeNotifList || !recvmsg->ApplicationDataChangeNotifList->count) {
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg,
                "No ApplicationDataChangeNotif", recvmsg->h.uri, "MANDATORY_IE_MISSING"));
        return false;
    }

    OpenAPI_list_for_each(recvmsg->ApplicationDataChangeNotifList, node) {
        OpenAPI_application_data_change_notif_t *notif = node->data;

        /* only the data of the IPTV service is of the PCF: a deletion has the resUri alone, and the sessions that have that resource know it */
        if (!notif)
            continue;
        ogs_list_for_each(&pcf_self()->pcf_ue_sm_list, pcf_ue_sm) {
            ogs_list_for_each(&pcf_ue_sm->sess_list, sess) {
                pcf_iptv_rules_t old;

                if (pcf_iptv_sess_change(sess, notif, &old)) {
                    pcf_nudr_dr_send_iptv_change(sess, &old);
                    pcf_iptv_rules_clear(&old);
                }
            }
        }
    }

    memset(&sendmsg, 0, sizeof(sendmsg));
    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_NO_CONTENT);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));

    return true;
}

bool pcf_nudr_dr_handle_query_sm_data(
    pcf_sess_t *sess, ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    int status = 0;
    char *strerror = NULL;
    pcf_ue_sm_t *pcf_ue_sm = NULL;
    ogs_sbi_server_t *server = NULL;
    int r;

    ogs_assert(sess);
    pcf_ue_sm = pcf_ue_sm_find_by_id(sess->pcf_ue_sm_id);
    ogs_assert(pcf_ue_sm);
    ogs_assert(stream);
    server = ogs_sbi_server_from_stream(stream);
    ogs_assert(server);

    ogs_assert(recvmsg);

    SWITCH(recvmsg->h.resource.component[3])
    CASE(OGS_SBI_RESOURCE_NAME_SM_DATA)
        if (!recvmsg->SmPolicyData) {
            strerror = ogs_msprintf("[%s:%d] No SmPolicyData",
                    pcf_ue_sm->supi, sess->psi);
            status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
            goto cleanup;
        }

        r = next_step_of_the_establishment(sess, stream);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);

        return true;

    DEFAULT
        strerror = ogs_msprintf("[%s:%d] Invalid resource name [%s]", 
                    pcf_ue_sm->supi, sess->psi,
                    recvmsg->h.resource.component[3]);
    END

cleanup:
    ogs_assert(strerror);
    status = OGS_SBI_HTTP_STATUS_FORBIDDEN;
    ogs_error("%s", strerror);
    /*
     * TS29.512
     * 4.2.2.2 SM Policy Association establishment 
     *
     * If the PCF, based on local configuration and/or operator
     * policies, denies the creation of the Individual SM Policy
     * resource, the PCF may reject the request and include in
     * an HTTP "403 Forbidden" response message the "cause"
     * attribute of the ProblemDetails data structure set to
     * "POLICY_CONTEXT_DENIED".
     */
    ogs_assert(true ==
        ogs_sbi_server_send_error(stream, status, recvmsg, strerror,
                NULL, "POLICY_CONTEXT_DENIED"));
    ogs_free(strerror);

    return false;
}
