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

#include "context.h"
#include "ngap-path.h"
#include "sbi-path.h"
#include "namf-build.h"
#include "mbs-join.h"
#include "mbs-aoi.h"
#include "mbs-subsc.h"
#include "mbs-legs.h"
#include "mbs-redirect.h"
#include "mbs-features.h"

/* The NF instance of the MB-SMF collocated with this SMF, NULL when the MBS services are not offered. */
static ogs_sbi_nf_instance_t *mbs_nf_instance = NULL;

/* The Nmbsmf services are offered unless a service_name list leaves both out. */
static bool mbs_services_available(void)
{
    return ogs_sbi_nf_service_is_available(OpenAPI_service_name_nmbsmf_tmgi) ||
           ogs_sbi_nf_service_is_available(OpenAPI_service_name_nmbsmf_mbssession);
}

/*
 * What the MB-SMF serves, as the MbSmfInfo of its profile: the S-NSSAIs with DNNs and the TAIs of the SMF it is
 * collocated with (smf.info), and the whole range of MBS Service IDs of the TMGIs it allocates, in its own PLMN
 * (smf_tmgi_allocate() picks any MBS Service ID of the PLMN that is free). The first MbSmfInfo carries the range.
 * Basis: 3GPP TS 29.510 V19.8.0, clauses 6.1.6.2.85 and 6.1.6.2.86.
 */
static void build_mbs_nf_info(ogs_sbi_nf_instance_t *smf, ogs_sbi_nf_instance_t *mbs)
{
    ogs_sbi_nf_info_t *smf_info = NULL, *nf_info = NULL;
    ogs_plmn_id_t plmn_id;
    bool tmgi_plmn = smf_tmgi_own_plmn(&plmn_id);
    int i, j;

    ogs_list_for_each(&smf->nf_info_list, smf_info) {
        if (smf_info->nf_type != OpenAPI_nf_type_SMF)
            continue;

        nf_info = ogs_sbi_nf_info_add(&mbs->nf_info_list, OpenAPI_nf_type_MB_SMF);
        ogs_assert(nf_info);

        nf_info->mb_smf.served.num_of_slice = smf_info->smf.num_of_slice;
        for (i = 0; i < smf_info->smf.num_of_slice; i++) {
            nf_info->mb_smf.served.slice[i].s_nssai = smf_info->smf.slice[i].s_nssai;
            nf_info->mb_smf.served.slice[i].num_of_dnn = smf_info->smf.slice[i].num_of_dnn;
            for (j = 0; j < smf_info->smf.slice[i].num_of_dnn; j++)
                nf_info->mb_smf.served.slice[i].dnn[j] = ogs_strdup(smf_info->smf.slice[i].dnn[j]);
        }
        nf_info->mb_smf.served.num_of_nr_tai = smf_info->smf.num_of_nr_tai;
        memcpy(nf_info->mb_smf.served.nr_tai, smf_info->smf.nr_tai, sizeof(nf_info->mb_smf.served.nr_tai));
        nf_info->mb_smf.served.num_of_nr_tai_range = smf_info->smf.num_of_nr_tai_range;
        memcpy(nf_info->mb_smf.served.nr_tai_range, smf_info->smf.nr_tai_range,
                sizeof(nf_info->mb_smf.served.nr_tai_range));
    }

    if (tmgi_plmn) {
        nf_info = ogs_sbi_nf_info_find(&mbs->nf_info_list, OpenAPI_nf_type_MB_SMF);
        if (!nf_info)
            nf_info = ogs_sbi_nf_info_add(&mbs->nf_info_list, OpenAPI_nf_type_MB_SMF);
        ogs_assert(nf_info);

        nf_info->mb_smf.num_of_tmgi_range = 1;
        nf_info->mb_smf.tmgi_range[0].start.v = 0;
        nf_info->mb_smf.tmgi_range[0].end.v = OGS_MAX_MBS_SERVICE_ID;
        nf_info->mb_smf.tmgi_range[0].plmn_id = plmn_id;
    }

    /*
     * The MB-SMF includes the TMGIs that the AFs are configured with in the NF profile it registers at the NRF: those of another PLMN
     * than its own, whose range is there already, have a range of their own.
     * Basis: 3GPP TS 23.247 V19.3.0, clause 6.18.
     */
    for (i = 0; i < SMF_MBS_MAX_ASSOCIATED_TMGI; i++) {
        ogs_plmn_id_t associated_plmn;
        uint32_t id;
        int n;

        if (!smf_mbs_associated_tmgi_at(i, &associated_plmn, &id))
            break;
        if (tmgi_plmn && memcmp(&associated_plmn, &plmn_id, OGS_PLMN_ID_LEN) == 0)
            continue;
        nf_info = ogs_sbi_nf_info_find(&mbs->nf_info_list, OpenAPI_nf_type_MB_SMF);
        if (!nf_info)
            nf_info = ogs_sbi_nf_info_add(&mbs->nf_info_list, OpenAPI_nf_type_MB_SMF);
        ogs_assert(nf_info);
        n = nf_info->mb_smf.num_of_tmgi_range;
        if (n >= OGS_SBI_MAX_NUM_OF_TMGI_RANGE)
            break;
        nf_info->mb_smf.tmgi_range[n].start.v = id;
        nf_info->mb_smf.tmgi_range[n].end.v = id;
        nf_info->mb_smf.tmgi_range[n].plmn_id = associated_plmn;
        nf_info->mb_smf.num_of_tmgi_range = n + 1;
    }
}

/*
 * The MB-SMF collocated with this SMF is an NF instance of its own: the profile of the SMF lists it in its
 * collocatedNfInstances, and a consumer finds it by a discovery with its NF type and its nfInstanceId.
 * Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.2.99.
 */
static ogs_sbi_nf_instance_t *build_mbs_nf_instance(ogs_sbi_nf_instance_t *smf)
{
    ogs_sbi_nf_instance_t *mbs = NULL;
    ogs_sbi_nf_service_t *service = NULL;
    ogs_uuid_t uuid;
    char id[OGS_UUID_FORMATTED_LENGTH + 1];

    mbs = ogs_sbi_nf_instance_add();
    ogs_assert(mbs);

    ogs_uuid_get(&uuid);
    ogs_uuid_format(id, &uuid);
    ogs_sbi_nf_instance_set_id(mbs, id);
    ogs_sbi_nf_instance_set_type(mbs, OpenAPI_nf_type_MB_SMF);
    ogs_sbi_nf_instance_build_default(mbs);

    build_mbs_nf_info(smf, mbs);

    /*
     * The consumers of the Nmbsmf services: NEF, MBSF and AF, and the AMF and the SMF for the ContextUpdate.
     * Basis: 3GPP TS 29.532 V19.3.0, clauses 5.2.2.2.1 and 5.3.2.5.1.
     */
    ogs_sbi_nf_instance_add_allowed_nf_type(mbs, OpenAPI_nf_type_SCP);
    ogs_sbi_nf_instance_add_allowed_nf_type(mbs, OpenAPI_nf_type_AMF);
    ogs_sbi_nf_instance_add_allowed_nf_type(mbs, OpenAPI_nf_type_SMF);
    ogs_sbi_nf_instance_add_allowed_nf_type(mbs, OpenAPI_nf_type_NEF);
    ogs_sbi_nf_instance_add_allowed_nf_type(mbs, OpenAPI_nf_type_MBSF);
    ogs_sbi_nf_instance_add_allowed_nf_type(mbs, OpenAPI_nf_type_AF);

    /* each lists the other, by the identity the other registers under */
    ogs_list_add(&smf->collocated_nf_list, ogs_collocated_nf_instance_create(mbs->id, OpenAPI_collocated_nf_type_MB_SMF));
    ogs_list_add(&mbs->collocated_nf_list, ogs_collocated_nf_instance_create(smf->id, OpenAPI_collocated_nf_type_SMF));

    if (ogs_sbi_nf_service_is_available(OpenAPI_service_name_nmbsmf_tmgi)) {
        service = ogs_sbi_nf_service_build_default(mbs, OpenAPI_service_name_nmbsmf_tmgi);
        ogs_assert(service);
        ogs_sbi_nf_service_add_version(service, OGS_SBI_API_V1, OGS_SBI_API_V1_0_0, NULL);
        ogs_sbi_nf_service_add_allowed_nf_type(service, OpenAPI_nf_type_NEF);
        ogs_sbi_nf_service_add_allowed_nf_type(service, OpenAPI_nf_type_MBSF);
        ogs_sbi_nf_service_add_allowed_nf_type(service, OpenAPI_nf_type_AF);
    }
    if (ogs_sbi_nf_service_is_available(OpenAPI_service_name_nmbsmf_mbssession)) {
        service = ogs_sbi_nf_service_build_default(mbs, OpenAPI_service_name_nmbsmf_mbssession);
        ogs_assert(service);
        ogs_sbi_nf_service_add_version(service, OGS_SBI_API_V1, OGS_SBI_API_V1_0_0, NULL);
        /*
         * The MB-SMF takes the associatedSessionId and the NrRedCapUeInfo of a broadcast session: the features MOCNS and REDCAP.
         * Basis: 3GPP TS 29.532 V19.3.0, clause 6.2.8.
         */
        service->supported_features = smf_mbs_features_to_string(SMF_MBS_FEATURES_SUPPORTED);
        ogs_assert(service->supported_features);
        ogs_sbi_nf_service_add_allowed_nf_type(service, OpenAPI_nf_type_NEF);
        ogs_sbi_nf_service_add_allowed_nf_type(service, OpenAPI_nf_type_MBSF);
        ogs_sbi_nf_service_add_allowed_nf_type(service, OpenAPI_nf_type_AF);
        /* The AMF and the SMF consume ContextUpdate: TS 29.532 V19.3.0 clause 5.3.2.5.1, "The NF Service Consumer
         * (e.g. AMF or SMF) shall update the MBS session context" */
        ogs_sbi_nf_service_add_allowed_nf_type(service, OpenAPI_nf_type_AMF);
        ogs_sbi_nf_service_add_allowed_nf_type(service, OpenAPI_nf_type_SMF);
    }

    return mbs;
}

/*
 * Build the NF instances this process registers at the NRF: the SMF and, when the Nmbsmf services are offered, the
 * MB-SMF collocated with it.
 */
void smf_sbi_build_nf_instances(void)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL;
    ogs_sbi_nf_service_t *service = NULL;

    mbs_nf_instance = NULL;

    nf_instance = ogs_sbi_self()->nf_instance;
    ogs_assert(nf_instance);

    /* Build NF instance information. It will be transmitted to NRF. */
    ogs_sbi_nf_instance_build_default(nf_instance);
    ogs_sbi_nf_instance_add_allowed_nf_type(nf_instance, OpenAPI_nf_type_SCP);
    ogs_sbi_nf_instance_add_allowed_nf_type(nf_instance, OpenAPI_nf_type_AMF);
    ogs_sbi_nf_instance_add_allowed_nf_type(nf_instance, OpenAPI_nf_type_SMF);

    /* Build NF service information. It will be transmitted to NRF. */
    if (ogs_sbi_nf_service_is_available(OpenAPI_service_name_nsmf_pdusession)) {
        service = ogs_sbi_nf_service_build_default(
                    nf_instance, OpenAPI_service_name_nsmf_pdusession);
        ogs_assert(service);
        ogs_sbi_nf_service_add_version(
                    service, OGS_SBI_API_V1, OGS_SBI_API_V1_0_0, NULL);
        ogs_sbi_nf_service_add_allowed_nf_type(service, OpenAPI_nf_type_AMF);
        ogs_sbi_nf_service_add_allowed_nf_type(service, OpenAPI_nf_type_SMF);
    }

    /* The Nmbsmf services are those of the MB-SMF instance, not of the SMF instance. */
    if (mbs_services_available())
        mbs_nf_instance = build_mbs_nf_instance(nf_instance);
}

ogs_sbi_nf_instance_t *smf_sbi_mbs_nf_instance(void)
{
    return mbs_nf_instance;
}

int smf_sbi_open(void)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL;

    /*
     * SMF can only run to support 4G EPC mode.
     *
     * If the SMF is only running in 4G EPC mode,
     * it should not send NFRegister/NFStatusSubscribe messages to the NRF.
     */
    if (ogs_sbi_server_first() == NULL)
        return OGS_OK;

    /* Initialize SELF NF instance */
    nf_instance = ogs_sbi_self()->nf_instance;
    ogs_assert(nf_instance);
    ogs_sbi_nf_fsm_init(nf_instance);

    smf_sbi_build_nf_instances();

    /* Initialize NRF NF Instance */
    nf_instance = ogs_sbi_self()->nrf_instance;
    if (nf_instance) {
        ogs_sbi_nf_fsm_init(nf_instance);

        /*
         * The MB-SMF registers, keeps alive and deregisters its own NF instance, like the SMF does.
         * Basis: 3GPP TS 29.510 V19.8.0, clause 5.2.2.2.2.
         */
        if (smf_sbi_mbs_nf_instance()) {
            nf_instance = ogs_sbi_nrf_instance_add_for(smf_sbi_mbs_nf_instance());
            ogs_assert(nf_instance);
            ogs_sbi_nf_fsm_init(nf_instance);
        }
    }

    /* Setup Subscription-Data */
    ogs_sbi_subscription_spec_add(
            OpenAPI_nf_type_SEPP, OpenAPI_service_name_NULL);
    ogs_sbi_subscription_spec_add(
            OpenAPI_nf_type_NULL, OpenAPI_service_name_namf_comm);
    ogs_sbi_subscription_spec_add(
            OpenAPI_nf_type_NULL, OpenAPI_service_name_npcf_smpolicycontrol);
    ogs_sbi_subscription_spec_add(
            OpenAPI_nf_type_NULL, OpenAPI_service_name_nudm_sdm);
    ogs_sbi_subscription_spec_add(
            OpenAPI_nf_type_NULL, OpenAPI_service_name_nudm_uecm);

    if (ogs_sbi_server_start_all(ogs_sbi_server_handler) != OGS_OK)
        return OGS_ERROR;

    return OGS_OK;
}

void smf_sbi_close(void)
{
    ogs_sbi_client_stop_all();
    ogs_sbi_server_stop_all();

    mbs_nf_instance = NULL;
}

bool smf_sbi_send_request(
        ogs_sbi_nf_instance_t *nf_instance, ogs_sbi_xact_t *xact)
{
    ogs_assert(nf_instance);
    ogs_assert(xact);
    return ogs_sbi_send_request_to_nf_instance(nf_instance, xact);
}

int smf_sbi_discover_and_send(
        OpenAPI_service_name_e service_name,
        ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(smf_sess_t *sess, void *data),
        smf_sess_t *sess, ogs_sbi_stream_t *stream, int state, void *data)
{
    int r;
    smf_ue_t *smf_ue = NULL;
    ogs_sbi_xact_t *xact = NULL;
    OpenAPI_nf_type_e target_nf_type = OpenAPI_nf_type_NULL;

    ogs_assert(service_name);
    target_nf_type = ogs_sbi_service_name_to_nf_type(service_name);
    ogs_assert(target_nf_type);
    ogs_assert(sess);
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);
    ogs_assert(build);

    /*
     * Use ogs_sbi_supi_in_vplmn() instead of ogs_sbi_plmn_id_in_vplmn().
     * This is because some vendors might not use the full DNN in LBO and
     * Open5GS cannot derive the home PLMN ID without the full DNN.
     *
     * TS29.502
     * 6.1 Nsmf_PDUSession Service API
     * Table 6.1.6.2.2-1: Definition of type SmContextCreateData
     *
     * NAME: dnn
     * Data type: Dnn
     * P: C
     * Cardinality: 0..1
     *
     * This IE shall be present, except during an EPS to 5GS Idle mode mobility
     * or handover using the N26 interface.
     *
     * When present, it shall contain the requested DNN; the DNN shall
     * be the full DNN (i.e. with both the Network Identifier and
     * Operator Identifier) for a HR PDU session, and it should be
     * the full DNN in LBO and non-roaming scenarios. If the Operator Identifier
     * is absent, the serving core network operator shall be assumed.
     *
     * TS29.512
     * 5 Npcf_SMPolicyControl Service API
     * 5.6 Data Model
     * 5.6.2 Structured data types
     * Table 5.6.2.3-1: Definition of type SmPolicyContextData
     *
     * NAME: dnn
     * Data type: Dnn
     * P: M
     * Cardinality: 1
     * The DNN of the PDU session, a full DNN with both the Network Identifier
     * and Operator Identifier, or a DNN with the Network Identifier only
     */
    if (target_nf_type == OpenAPI_nf_type_UDM &&
        ogs_sbi_supi_in_vplmn(smf_ue->supi) == true) {
        int i;

        /* TODO: PCF and UDM Selection
         *
         * FROM: Ultra Cloud Core 5G Session Management Function,
         * Release 2023.04 - Configuration and Administration Guide
         * https://www.cisco.com/c/en/us/td/docs/wireless/ucc/smf/2023-04/config-and-admin/b_ucc-5g-smf-config-and-admin-guide_2023-04/m_roaming-support.html#Cisco_Reference.dita_ed2a198e-b60d-4d77-b09c-932d82169c11https://www.cisco.com/c/en/us/td/docs/wireless/ucc/smf/2023-04/config-and-admin/b_ucc-5g-smf-config-and-admin-guide_2023-04/m_roaming-support.html#Cisco_Reference.dita_ed2a198e-b60d-4d77-b09c-932d82169c11
         *
         * During roaming, the AMF selects both vPCF and hPCF and sends
         * the vPCF ID and hPCF ID to the SMF and vPCF respectively
         * during policy association. The SMF selects the PCF
         * using the received vPCF ID.
         *
         * During AMF relocation, target AMF selects a new vPCF and hPCF.
         * The SMF receives a redirection indication with PCF ID
         * from the existing PCF for the PDU session. The SMF terminates
         * the current SM Policy Control association and reselects
         * a PCF based on the received PCF ID.
         *
         * The SMF then establishes an SM Policy Control association
         * with the reselected PCF.
         *
         * For selection of PCF and UDM based on local configuration,
         * the locally configured addresses map to the VPLMN and HPLMN
         * respectively since the PCF is in VPLMN and the UDM is in HPLMN
         * for roaming with LBO case.
         *
         * For NRF-based discovery of PCF and UDM, the query criteria includes
         * VPLMN for PCF discovery and HPLMN for UDM discovery. The AMF sends
         * the UDM group ID to enable the SMF to select UDM.
         *
         * The S-NSSAI used by SMF to select PCF should be the VPLMN S-NSSAI
         * received from AMF.
         */
        if (!discovery_option) {
            discovery_option = ogs_sbi_discovery_option_new();
            ogs_assert(discovery_option);
        }

        ogs_sbi_discovery_option_add_target_plmn_list(
                discovery_option, &sess->home_plmn_id);

        ogs_assert(ogs_local_conf()->num_of_serving_plmn_id);
        for (i = 0; i < ogs_local_conf()->num_of_serving_plmn_id; i++) {
            ogs_sbi_discovery_option_add_requester_plmn_list(
                    discovery_option, &ogs_local_conf()->serving_plmn_id[i]);
        }
    }

    xact = ogs_sbi_xact_add(
            sess->id, &sess->sbi, service_name, discovery_option,
            (ogs_sbi_build_f)build, sess, data);
    if (!xact) {
        ogs_error("smf_sbi_discover_and_send() failed");
        if (stream)
            ogs_assert(true ==
                ogs_sbi_server_send_error(stream,
                    OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT, NULL,
                    "Cannot discover", smf_ue->supi, NULL));
        return OGS_ERROR;
    }

    xact->state = state;

    if (stream) {
        xact->assoc_stream_id = ogs_sbi_id_from_stream(stream);
        ogs_assert(xact->assoc_stream_id >= OGS_MIN_POOL_ID &&
                xact->assoc_stream_id <= OGS_MAX_POOL_ID);
    }

    r = ogs_sbi_discover_and_send(xact);
    if (r != OGS_OK) {
        ogs_error("smf_sbi_discover_and_send() failed");
        ogs_sbi_xact_remove(xact);

        if (stream)
            ogs_assert(true ==
                ogs_sbi_server_send_error(stream,
                    OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT, NULL,
                    "Cannot discover", smf_ue->supi, NULL));
        return r;
    }

    return OGS_OK;
}

ogs_sbi_xact_t *smf_namf_comm_create_n1_n2_message_xact(
        smf_sess_t *sess, ogs_sbi_stream_t *stream,
        smf_n1_n2_message_transfer_param_t *param)
{
    smf_ue_t *smf_ue = NULL;
    ogs_sbi_xact_t *xact = NULL;
    ogs_sbi_discovery_option_t *discovery_option = NULL;

    ogs_assert(sess);
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);

    ogs_assert(param);
    ogs_assert(param->state);
    ogs_assert(param->n1smbuf || param->n2smbuf);

    discovery_option = ogs_sbi_discovery_option_new();
    ogs_assert(discovery_option);
    ogs_sbi_discovery_option_set_target_nf_instance_id(
            discovery_option, sess->amf_nf_id);

    xact = ogs_sbi_xact_add(
            sess->id, &sess->sbi, OpenAPI_service_name_namf_comm,
            discovery_option,
            (ogs_sbi_build_f)smf_namf_comm_build_n1_n2_message_transfer,
            sess, param);
    if (!xact) {
        ogs_error("ogs_sbi_xact_add() failed");
        return NULL;
    }

    xact->state = param->state;

    if (stream) {
        xact->assoc_stream_id = ogs_sbi_id_from_stream(stream);
        ogs_assert(xact->assoc_stream_id >= OGS_MIN_POOL_ID &&
                xact->assoc_stream_id <= OGS_MAX_POOL_ID);
    }

    return xact;
}

void smf_namf_comm_send_n1_n2_message_transfer(
        smf_sess_t *sess, ogs_sbi_stream_t *stream,
        smf_n1_n2_message_transfer_param_t *param)
{
    ogs_sbi_xact_t *xact = NULL;
    int r;

    ogs_assert(sess);
    ogs_assert(param);
    ogs_assert(param->state);
    ogs_assert(param->n1smbuf || param->n2smbuf);

    xact = smf_namf_comm_create_n1_n2_message_xact(sess, stream, param);
    if (!xact) {
        ogs_error("smf_namf_comm_create_n1_n2_message_xact() failed");
        return;
    }

    r = ogs_sbi_discover_and_send(xact);
    if (r != OGS_OK) {
        ogs_error("smf_namf_comm_send_n1_n2_message_transfer() failed");
        ogs_sbi_xact_remove(xact);
        ogs_assert(r != OGS_ERROR);
    }
}

void smf_namf_comm_send_n1_n2_pdu_establishment_reject(
        smf_sess_t *sess, ogs_sbi_stream_t *stream)
{
    smf_n1_n2_message_transfer_param_t param;

    memset(&param, 0, sizeof(param));
    param.state = SMF_UE_OR_NETWORK_REQUESTED_PDU_SESSION_RELEASE;
    param.n1smbuf = gsm_build_pdu_session_establishment_reject(sess,
        OGS_5GSM_CAUSE_NETWORK_FAILURE);
    ogs_assert(param.n1smbuf);

    smf_namf_comm_send_n1_n2_message_transfer(sess, stream, &param);
}

void smf_sbi_send_sm_context_created_data(
        smf_sess_t *sess, ogs_sbi_stream_t *stream)
{
    OpenAPI_sm_context_created_data_t SmContextCreatedData;

    ogs_sbi_server_t *server = NULL;
    ogs_sbi_header_t header;
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;

    memset(&SmContextCreatedData, 0, sizeof(SmContextCreatedData));

    memset(&sendmsg, 0, sizeof(sendmsg));

    memset(&header, 0, sizeof(header));
    header.service.name =
        OpenAPI_service_name_ToString(OpenAPI_service_name_nsmf_pdusession);
    header.api.version = (char *)OGS_SBI_API_V1;
    header.resource.component[0] =
        (char *)OGS_SBI_RESOURCE_NAME_SM_CONTEXTS;
    header.resource.component[1] = sess->sm_context_ref;

    server = ogs_sbi_server_from_stream(stream);
    ogs_assert(server);
    sendmsg.http.location = ogs_sbi_server_uri(server, &header);
    ogs_assert(sendmsg.http.location);

    sendmsg.SmContextCreatedData = &SmContextCreatedData;

    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_CREATED);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));

    smf_metrics_inst_by_slice_add(&sess->serving_plmn_id, &sess->s_nssai,
            SMF_METR_CTR_SM_PDUSESSIONCREATIONSUCC, 1);

    ogs_free(sendmsg.http.location);
}

void smf_sbi_send_sm_context_create_error(
        ogs_sbi_stream_t *stream,
        int status, ogs_sbi_app_errno_e err,
        const char *title, const char *detail,
        ogs_pkbuf_t *n1smbuf)
{
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;

    OpenAPI_sm_context_create_error_t SmContextCreateError;
    OpenAPI_ext_problem_details_t problem;
    OpenAPI_ref_to_binary_data_t n1SmMsg;

    ogs_assert(stream);

    memset(&problem, 0, sizeof(problem));
    if (status) {
        problem.is_status = true;
        problem.status = status;
    }
    problem.title = (char*)title;
    problem.detail = (char*)detail;
    if (err > OGS_SBI_APP_ERRNO_NULL && err < OGS_SBI_MAX_NUM_OF_APP_ERRNO)
        problem.cause = (char*)ogs_sbi_app_strerror(err);

    memset(&sendmsg, 0, sizeof(sendmsg));
    sendmsg.SmContextCreateError = &SmContextCreateError;

    memset(&SmContextCreateError, 0, sizeof(SmContextCreateError));
    SmContextCreateError.error = &problem;

    if (n1smbuf) {
        SmContextCreateError.n1_sm_msg = &n1SmMsg;
        n1SmMsg.content_id = (char *)OGS_SBI_CONTENT_5GNAS_SM_ID;
        sendmsg.part[0].content_id = (char *)OGS_SBI_CONTENT_5GNAS_SM_ID;
        sendmsg.part[0].content_type = (char *)OGS_SBI_CONTENT_5GNAS_TYPE;
        sendmsg.part[0].pkbuf = n1smbuf;
        sendmsg.num_of_part = 1;
    }

    response = ogs_sbi_build_response(&sendmsg, problem.status);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));

    smf_metrics_inst_by_cause_add(problem.status,
            SMF_METR_CTR_SM_PDUSESSIONCREATIONFAIL, 1);

    if (n1smbuf)
        ogs_pkbuf_free(n1smbuf);
}

void smf_sbi_send_pdu_session_created_data(
        smf_sess_t *sess, ogs_sbi_stream_t *stream)
{
    int rv;
    OpenAPI_pdu_session_created_data_t PduSessionCreatedData;

    OpenAPI_tunnel_info_t hcnTunnelInfo;
    char ssc_mode[2];
    OpenAPI_ambr_t sessionAmbr;
    OpenAPI_list_t *qosFlowsSetupList = NULL;
    OpenAPI_qos_flow_setup_item_t *qosFlowSetupItem = NULL;
    OpenAPI_qos_flow_profile_t *qosFlowProfile = NULL;
    OpenAPI_arp_t *Arp = NULL;

    ogs_nas_qos_rule_t qos_rule[OGS_NAS_MAX_NUM_OF_QOS_RULE];
    ogs_nas_qos_rules_t authorized_qos_rules;

    ogs_nas_qos_flow_description_t
        qos_flow_description[OGS_NAS_MAX_NUM_OF_QOS_FLOW_DESCRIPTION];
    ogs_nas_qos_flow_descriptions_t authorized_qos_flow_descriptions;

    /*
     * TS29.502
     * 6.1.6.2.10 Type: PduSessionCreatedData
     *
     * This IE shall be present if the H-SMF/SMF has assigned
     * IPv6 interface identifier to the UE during
     * the PDU session establishment for the Home-routed Roaming scenario
     * or for a PDU session with an I-SMF.
     *
     * When present, it shall encode the UE IPv6 Interface Identifier
     * to be used by the UE for its link-local address configuration
     * with 16 hexadecimal digits.
     *
     * Pattern: "^[A-Fa-f0-9]{16}$"
     */
    char ue_ipv6_interface_id[16+1]; /* 16 + 1(string-termiante:'\0') */

    int enc_len = 0;

    OpenAPI_ref_to_binary_data_t n1SmInfoToUe;
    ogs_pkbuf_t *n1SmBufToUe = NULL;

    ogs_sbi_server_t *server = NULL;
    ogs_sbi_header_t header;
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;

    smf_bearer_t *qos_flow = NULL;

    memset(&PduSessionCreatedData, 0, sizeof(PduSessionCreatedData));
    memset(ssc_mode, 0, sizeof(ssc_mode));
    memset(&hcnTunnelInfo, 0, sizeof(hcnTunnelInfo));
    memset(&sessionAmbr, 0, sizeof(sessionAmbr));

    ogs_assert(sess->session.session_type);
    PduSessionCreatedData.pdu_session_type = sess->session.session_type;

    ogs_assert(sess->session.ssc_mode);
    ssc_mode[0] = ogs_to_hex(sess->session.ssc_mode);
    PduSessionCreatedData.ssc_mode = ssc_mode;

    if (sess->local_ul_addr)
        hcnTunnelInfo.ipv4_addr = ogs_ipstrdup(sess->local_ul_addr);
    if (sess->local_ul_addr6)
        hcnTunnelInfo.ipv6_addr = ogs_ipstrdup(sess->local_ul_addr6);
    hcnTunnelInfo.gtp_teid = ogs_uint32_to_0string(sess->local_ul_teid);
    PduSessionCreatedData.hcn_tunnel_info = &hcnTunnelInfo;

    if (sess->session.ambr.uplink)
        sessionAmbr.uplink = ogs_sbi_bitrate_to_string(
            sess->session.ambr.uplink, OGS_SBI_BITRATE_KBPS);
    if (sess->session.ambr.downlink)
        sessionAmbr.downlink = ogs_sbi_bitrate_to_string(
            sess->session.ambr.downlink, OGS_SBI_BITRATE_KBPS);

    if (sessionAmbr.uplink || sessionAmbr.downlink)
        PduSessionCreatedData.session_ambr = &sessionAmbr;

    qos_flow = smf_default_bearer_in_sess(sess);
    ogs_assert(qos_flow);
    ogs_assert(ogs_list_next(qos_flow) == NULL);

    memset(qos_rule, 0, sizeof(qos_rule));
    gsm_encode_default_qos_rule(&qos_rule[0], qos_flow);

    memset(&authorized_qos_rules, 0, sizeof(authorized_qos_rules));
    rv = ogs_nas_build_qos_rules(&authorized_qos_rules, qos_rule, 1);
    ogs_assert(rv == OGS_OK);
    ogs_assert(authorized_qos_rules.length);

    /* QoS flow descriptions */
    memset(&qos_flow_description, 0, sizeof(qos_flow_description));
    gsm_encode_default_qos_flow_description(&qos_flow_description[0], qos_flow);

    memset(&authorized_qos_flow_descriptions, 0,
            sizeof(authorized_qos_flow_descriptions));
    rv = ogs_nas_build_qos_flow_descriptions(
            &authorized_qos_flow_descriptions, qos_flow_description, 1);
    ogs_assert(rv == OGS_OK);
    ogs_assert(authorized_qos_flow_descriptions.length);

    qosFlowsSetupList = OpenAPI_list_create();
    ogs_assert(qosFlowsSetupList);

    qosFlowSetupItem = ogs_calloc(1, sizeof(*qosFlowSetupItem));
    ogs_assert(qosFlowSetupItem);

    qosFlowSetupItem->qfi = qos_flow->qfi;
    if (qos_rule[0].DQR_bit) {
        qosFlowSetupItem->is_default_qos_rule_ind = true;
        qosFlowSetupItem->default_qos_rule_ind = true;
    }

    enc_len = ogs_base64_encoded_size(authorized_qos_rules.length);
    ogs_assert(enc_len > 0);
    qosFlowSetupItem->qos_rules = ogs_calloc(1, enc_len);
    ogs_assert(qosFlowSetupItem->qos_rules);
    ogs_assert(ogs_base64_encode_from_buffer(qosFlowSetupItem->qos_rules,
            enc_len, authorized_qos_rules.buffer,
            authorized_qos_rules.length) > 0);

    ogs_free(authorized_qos_rules.buffer);

    enc_len = ogs_base64_encoded_size(
            authorized_qos_flow_descriptions.length);
    ogs_assert(enc_len > 0);
    qosFlowSetupItem->qos_flow_description = ogs_calloc(1, enc_len);
    ogs_assert(qosFlowSetupItem->qos_flow_description);
    ogs_assert(ogs_base64_encode_from_buffer(
            qosFlowSetupItem->qos_flow_description, enc_len,
            authorized_qos_flow_descriptions.buffer,
            authorized_qos_flow_descriptions.length) > 0);

    ogs_free(authorized_qos_flow_descriptions.buffer);

    Arp = ogs_calloc(1, sizeof(*Arp));
    ogs_assert(Arp);
    if (qos_flow->qos.arp.pre_emption_capability ==
            OGS_5GC_PRE_EMPTION_ENABLED)
        Arp->preempt_cap = OpenAPI_preemption_capability_MAY_PREEMPT;
    else if (qos_flow->qos.arp.pre_emption_capability ==
            OGS_5GC_PRE_EMPTION_DISABLED)
        Arp->preempt_cap = OpenAPI_preemption_capability_NOT_PREEMPT;
    else {
        ogs_error("No Arp->preempt_cap");
        goto end;
    }

    if (qos_flow->qos.arp.pre_emption_vulnerability ==
            OGS_5GC_PRE_EMPTION_ENABLED)
        Arp->preempt_vuln = OpenAPI_preemption_vulnerability_PREEMPTABLE;
    else if (qos_flow->qos.arp.pre_emption_vulnerability ==
            OGS_5GC_PRE_EMPTION_DISABLED)
        Arp->preempt_vuln = OpenAPI_preemption_vulnerability_NOT_PREEMPTABLE;
    else {
        ogs_error("No Arp->preempt_vuln");
        goto end;
    }
    Arp->priority_level = qos_flow->qos.arp.priority_level;

    qosFlowProfile = ogs_calloc(1, sizeof(*qosFlowProfile));
    ogs_assert(qosFlowProfile);
    qosFlowProfile->arp = Arp;
    qosFlowProfile->_5qi = qos_flow->qos.index;

    qosFlowSetupItem->qos_flow_profile = qosFlowProfile;

    OpenAPI_list_add(qosFlowsSetupList, qosFlowSetupItem);

    if (qosFlowsSetupList->count)
        PduSessionCreatedData.qos_flows_setup_list = qosFlowsSetupList;
    else
        OpenAPI_list_free(qosFlowsSetupList);

    PduSessionCreatedData.h_smf_instance_id =
        NF_INSTANCE_ID(ogs_sbi_self()->nf_instance);
    ogs_assert(PduSessionCreatedData.h_smf_instance_id);

    memset(ue_ipv6_interface_id, 0, sizeof(ue_ipv6_interface_id));
    if (sess->paa.session_type == OGS_PDU_SESSION_TYPE_IPV4) {
        PduSessionCreatedData.ue_ipv4_address =
            ogs_ipv4_to_string(sess->paa.addr);
    } else if (sess->paa.session_type == OGS_PDU_SESSION_TYPE_IPV6) {
        PduSessionCreatedData.ue_ipv6_prefix =
            ogs_ipv6prefix_to_string(
                    sess->paa.addr6, OGS_IPV6_DEFAULT_PREFIX_LEN);
        ogs_hex_to_ascii(
                sess->paa.addr6+(OGS_IPV6_LEN>>1), OGS_IPV6_LEN>>1,
                ue_ipv6_interface_id, sizeof(ue_ipv6_interface_id));
        PduSessionCreatedData.ue_ipv6_interface_id = ue_ipv6_interface_id;
    } else if (sess->paa.session_type == OGS_PDU_SESSION_TYPE_IPV4V6) {
        PduSessionCreatedData.ue_ipv4_address =
            ogs_ipv4_to_string(sess->paa.both.addr);
        PduSessionCreatedData.ue_ipv6_prefix =
            ogs_ipv6prefix_to_string(
                    sess->paa.both.addr6, OGS_IPV6_DEFAULT_PREFIX_LEN);
        ogs_hex_to_ascii(
                sess->paa.addr6+(OGS_IPV6_LEN>>1), OGS_IPV6_LEN>>1,
                ue_ipv6_interface_id, sizeof(ue_ipv6_interface_id));
        PduSessionCreatedData.ue_ipv6_interface_id = ue_ipv6_interface_id;
    } else {
        ogs_error("Invalid sess->session.session_type[%d]",
                sess->paa.session_type);
        goto end;
    }

    memset(&sendmsg, 0, sizeof(sendmsg));

    n1SmBufToUe = gsmue_build_pdu_session_establishment_accept(sess);
    ogs_assert(n1SmBufToUe);

    n1SmInfoToUe.content_id = (char *)OGS_SBI_CONTENT_5GNAS_SM_ID;
    PduSessionCreatedData.n1_sm_info_to_ue = &n1SmInfoToUe;

    sendmsg.part[sendmsg.num_of_part].pkbuf = n1SmBufToUe;
    sendmsg.part[sendmsg.num_of_part].content_id =
        (char *)OGS_SBI_CONTENT_5GNAS_SM_ID;
    sendmsg.part[sendmsg.num_of_part].content_type =
        (char *)OGS_SBI_CONTENT_5GNAS_TYPE;
    sendmsg.num_of_part++;

    memset(&header, 0, sizeof(header));
    header.service.name =
        OpenAPI_service_name_ToString(OpenAPI_service_name_nsmf_pdusession);
    header.api.version = (char *)OGS_SBI_API_V1;
    header.resource.component[0] =
        (char *)OGS_SBI_RESOURCE_NAME_PDU_SESSIONS;
    ogs_assert(sess->pdu_session_ref);
    header.resource.component[1] = sess->pdu_session_ref;

    server = ogs_sbi_server_from_stream(stream);
    ogs_assert(server);
    sendmsg.http.location = ogs_sbi_server_uri(server, &header);
    ogs_assert(sendmsg.http.location);

    /* the answer to the request of the V-SMF for the authorization of the breakout for the HR session in the VPLMN */
    PduSessionCreatedData.hrsbo_info = smf_hrsbo_answer_info(sess);

    sendmsg.PduSessionCreatedData = &PduSessionCreatedData;

    response = ogs_sbi_build_response(&sendmsg,
            OGS_SBI_HTTP_STATUS_CREATED);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));

    ogs_free(sendmsg.http.location);

end:
    if (hcnTunnelInfo.ipv4_addr)
        ogs_free(hcnTunnelInfo.ipv4_addr);
    if (hcnTunnelInfo.ipv6_addr)
        ogs_free(hcnTunnelInfo.ipv6_addr);
    if (hcnTunnelInfo.gtp_teid)
        ogs_free(hcnTunnelInfo.gtp_teid);

    if (sessionAmbr.uplink)
        ogs_free(sessionAmbr.uplink);
    if (sessionAmbr.downlink)
        ogs_free(sessionAmbr.downlink);

    CLEAR_QOS_FLOWS_SETUP_LIST(PduSessionCreatedData.qos_flows_setup_list);

    if (PduSessionCreatedData.ue_ipv4_address)
        ogs_free(PduSessionCreatedData.ue_ipv4_address);
    if (PduSessionCreatedData.ue_ipv6_prefix)
        ogs_free(PduSessionCreatedData.ue_ipv6_prefix);
    if (PduSessionCreatedData.hrsbo_info)
        OpenAPI_hrsbo_info_from_hplmn_free(PduSessionCreatedData.hrsbo_info);
}

void smf_sbi_send_sm_context_updated_data(
        smf_sess_t *sess, ogs_sbi_stream_t *stream,
        OpenAPI_up_cnx_state_e up_cnx_state,
        OpenAPI_ho_state_e ho_state,
        ogs_pkbuf_t *n1smbuf,
        OpenAPI_n2_sm_info_type_e n2type, ogs_pkbuf_t *n2smbuf)
{
    int i;

    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;

    OpenAPI_sm_context_updated_data_t SmContextUpdatedData;
    OpenAPI_ref_to_binary_data_t n1SmMsg;
    OpenAPI_ref_to_binary_data_t n2SmInfo;

    ogs_assert(sess);
    ogs_assert(stream);

    ogs_assert(up_cnx_state != OpenAPI_up_cnx_state_NULL ||
                ho_state != OpenAPI_ho_state_NULL ||
                n1smbuf || n2smbuf);

    memset(&sendmsg, 0, sizeof(sendmsg));

    memset(&SmContextUpdatedData, 0, sizeof(SmContextUpdatedData));

    /* up_cnx_state */
    SmContextUpdatedData.up_cnx_state = up_cnx_state;

    /* ho_state */
    SmContextUpdatedData.ho_state = ho_state;

    /* n1smbuf */
    if (n1smbuf) {
        n1SmMsg.content_id = (char *)OGS_SBI_CONTENT_5GNAS_SM_ID;
        SmContextUpdatedData.n1_sm_msg = &n1SmMsg;

        sendmsg.part[sendmsg.num_of_part].content_id =
            (char *)OGS_SBI_CONTENT_5GNAS_SM_ID;
        sendmsg.part[sendmsg.num_of_part].content_type =
            (char *)OGS_SBI_CONTENT_5GNAS_TYPE;
        sendmsg.part[sendmsg.num_of_part].pkbuf = n1smbuf;
        sendmsg.num_of_part++;
    }

    /* n2smbuf */
    if (n2smbuf) {
        ogs_assert(n2type);
        SmContextUpdatedData.n2_sm_info_type = n2type;

        n2SmInfo.content_id = (char *)OGS_SBI_CONTENT_NGAP_SM_ID;
        SmContextUpdatedData.n2_sm_info = &n2SmInfo;

        sendmsg.part[sendmsg.num_of_part].content_id =
            (char *)OGS_SBI_CONTENT_NGAP_SM_ID;
        sendmsg.part[sendmsg.num_of_part].content_type =
            (char *)OGS_SBI_CONTENT_NGAP_TYPE;
        sendmsg.part[sendmsg.num_of_part].pkbuf = n2smbuf;
        sendmsg.num_of_part++;
    }

    sendmsg.SmContextUpdatedData = &SmContextUpdatedData;

    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_OK);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));

    for (i = 0; i < sendmsg.num_of_part; i++)
        ogs_pkbuf_free(sendmsg.part[i].pkbuf);
}

void smf_sbi_send_sm_context_update_error(
        ogs_sbi_stream_t *stream,
        int status, ogs_sbi_app_errno_e err,
        const char *title, const char *detail,
        ogs_pkbuf_t *n1smbuf, ogs_pkbuf_t *n2smbuf,
        OpenAPI_n2_sm_info_type_e n2_sm_info_type,
        OpenAPI_up_cnx_state_e up_cnx_state)
{
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;

    OpenAPI_sm_context_update_error_t SmContextUpdateError;
    OpenAPI_ext_problem_details_t problem;
    OpenAPI_ref_to_binary_data_t n1SmMsg;
    OpenAPI_ref_to_binary_data_t n2SmInfo;

    ogs_assert(stream);

    memset(&problem, 0, sizeof(problem));
    if (status) {
        problem.is_status = true;
        problem.status = status;
    }
    problem.title = (char*)title;
    problem.detail = (char*)detail;
    if (err > OGS_SBI_APP_ERRNO_NULL && err < OGS_SBI_MAX_NUM_OF_APP_ERRNO)
        problem.cause = (char*)ogs_sbi_app_strerror(err);

    memset(&sendmsg, 0, sizeof(sendmsg));
    sendmsg.SmContextUpdateError = &SmContextUpdateError;

    memset(&SmContextUpdateError, 0, sizeof(SmContextUpdateError));
    SmContextUpdateError.error = &problem;

    if (n1smbuf) {
        SmContextUpdateError.n1_sm_msg = &n1SmMsg;
        n1SmMsg.content_id = (char *)OGS_SBI_CONTENT_5GNAS_SM_ID;
        sendmsg.part[sendmsg.num_of_part].content_id =
            (char *)OGS_SBI_CONTENT_5GNAS_SM_ID;
        sendmsg.part[sendmsg.num_of_part].content_type =
            (char *)OGS_SBI_CONTENT_5GNAS_TYPE;
        sendmsg.part[sendmsg.num_of_part].pkbuf = n1smbuf;
        sendmsg.num_of_part++;
    }

    if (n2smbuf) {
        SmContextUpdateError.n2_sm_info = &n2SmInfo;
        n2SmInfo.content_id = (char *)OGS_SBI_CONTENT_NGAP_SM_ID;
        sendmsg.part[sendmsg.num_of_part].content_id =
            (char *)OGS_SBI_CONTENT_NGAP_SM_ID;
        sendmsg.part[sendmsg.num_of_part].content_type =
            (char *)OGS_SBI_CONTENT_NGAP_TYPE;
        sendmsg.part[sendmsg.num_of_part].pkbuf = n2smbuf;
        sendmsg.num_of_part++;
    }

    SmContextUpdateError.n2_sm_info_type = n2_sm_info_type;
    SmContextUpdateError.up_cnx_state = up_cnx_state;

    response = ogs_sbi_build_response(&sendmsg, problem.status);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));

    if (n1smbuf)
        ogs_pkbuf_free(n1smbuf);

    if (n2smbuf)
        ogs_pkbuf_free(n2smbuf);
}

void smf_sbi_refuse_sm_information(smf_event_t *e, int status, ogs_sbi_app_errno_e err)
{
    ogs_sbi_stream_t *stream = NULL;
    ogs_pool_id_t stream_id = OGS_INVALID_POOL_ID;

    ogs_assert(e);

    /* without a stream, the consumer was answered before */
    stream_id = OGS_POINTER_TO_UINT(e->h.sbi.data);
    if (stream_id >= OGS_MIN_POOL_ID && stream_id <= OGS_MAX_POOL_ID)
        stream = ogs_sbi_stream_find_by_id(stream_id);
    if (stream)
        smf_sbi_send_sm_context_update_error(stream, status, err, "The SM information is not handled", NULL,
                NULL, NULL, OpenAPI_n2_sm_info_type_NULL, OpenAPI_up_cnx_state_NULL);
}

static int client_notify_cb(
        int status, ogs_sbi_response_t *response, void *data)
{
    int rv;
    ogs_sbi_message_t message;

    if (status != OGS_OK) {
        ogs_log_message(
                status == OGS_DONE ? OGS_LOG_DEBUG : OGS_LOG_WARN, 0,
                "client_notify_cb() failed [%d]", status);
        return OGS_ERROR;
    }

    ogs_assert(response);

    rv = ogs_sbi_parse_response(&message, response);
    if (rv != OGS_OK) {
        ogs_error("cannot parse HTTP response");
        ogs_sbi_message_free(&message);
        ogs_sbi_response_free(response);
        return OGS_ERROR;
    }

    if (message.res_status != OGS_SBI_HTTP_STATUS_NO_CONTENT)
        ogs_error("SmContextStatusNotification failed [%d]",
                message.res_status);

    ogs_sbi_message_free(&message);
    ogs_sbi_response_free(response);
    return OGS_OK;
}

int smf_sbi_cleanup_session(
    smf_sess_t              *sess,
    ogs_sbi_stream_t        *stream,
    int                      state,
    smf_sbi_cleanup_mode_t   mode)
{
    smf_ue_t *smf_ue = NULL;
    int r = OGS_ERROR;

    ogs_assert(mode);

    ogs_assert(sess);
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);

    ogs_assert(state);

    switch (mode) {
    case SMF_SBI_CLEANUP_MODE_POLICY_FIRST:
        if (PCF_SM_POLICY_ASSOCIATED(sess)) {
            r = smf_sbi_discover_and_send(
                OpenAPI_service_name_npcf_smpolicycontrol,
                NULL,
                smf_npcf_smpolicycontrol_build_delete,
                sess, stream, state, NULL);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
        } else if (UDM_SDM_SUBSCRIBED(sess)) {
            ogs_error("[%s:%d] No PolicyAssociationId. Forcibly remove SESSION",
                    smf_ue->supi, sess->psi);
            r = smf_sbi_discover_and_send(
                OpenAPI_service_name_nudm_sdm,
                NULL,
                smf_nudm_sdm_build_subscription_delete,
                sess, stream, state, NULL);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
        } else {
            ogs_error("[%s:%d] No UDM Subscription. Forcibly remove SESSION",
                    smf_ue->supi, sess->psi);
            r = smf_sbi_discover_and_send(
                OpenAPI_service_name_nudm_uecm,
                NULL,
                smf_nudm_uecm_build_deregistration,
                sess, stream, state, NULL);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
        }
        break;

    case SMF_SBI_CLEANUP_MODE_SUBSCRIPTION_FIRST:
        if (UDM_SDM_SUBSCRIBED(sess)) {
            r = smf_sbi_discover_and_send(
                OpenAPI_service_name_nudm_sdm,
                NULL,
                smf_nudm_sdm_build_subscription_delete,
                sess, stream, state, NULL);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
        } else {
            ogs_error("[%s:%d] No UDM Subscription. Forcibly remove SESSION",
                    smf_ue->supi, sess->psi);
            r = smf_sbi_discover_and_send(
                OpenAPI_service_name_nudm_uecm,
                NULL,
                smf_nudm_uecm_build_deregistration,
                sess, stream, state, NULL);
            ogs_expect(r == OGS_OK);
            ogs_assert(r != OGS_ERROR);
        }
        break;

    case SMF_SBI_CLEANUP_MODE_CONTEXT_ONLY:
        r = smf_sbi_discover_and_send(
            OpenAPI_service_name_nudm_uecm,
            NULL,
            smf_nudm_uecm_build_deregistration,
            sess, stream, state, NULL);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        break;
    }

    return r;
}

/* The application error of a ProblemDetails, NULL when the answer has none; the answer of the subscriber is not parsed by
 * the SBI parser, whose path rules are those of 3GPP APIs */
static char *problem_cause(const ogs_sbi_response_t *response)
{
    cJSON *json;
    OpenAPI_problem_details_t *problem;
    char *cause = NULL;

    if (!response->http.content || !response->http.content_length)
        return NULL;
    json = cJSON_ParseWithLength(response->http.content, response->http.content_length);
    if (!json)
        return NULL;
    problem = OpenAPI_problem_details_parseFromJSON(json);
    if (problem) {
        if (problem->cause)
            cause = ogs_strdup(problem->cause);
        OpenAPI_problem_details_free(problem);
    }
    cJSON_Delete(json);
    return cause;
}

/* A StatusNotify that is on its way: the subscription it is for, and the request as it was sent last, so that a 307 or a 308
 * can be answered with the same request to the URI that the answer gives */
typedef struct mbs_notify_s {
    char *subscription_id;
    ogs_sbi_request_t *request;
    unsigned int hops;
} mbs_notify_t;

static void mbs_notify_free(mbs_notify_t *notify)
{
    if (!notify)
        return;
    if (notify->subscription_id)
        ogs_free(notify->subscription_id);
    if (notify->request)
        ogs_sbi_request_free(notify->request);
    ogs_free(notify);
}

static int mbs_status_notify_cb(int status, ogs_sbi_response_t *response, void *data);

/* The StatusNotify is sent again to the URI that a 307 or a 308 gives, at most SMF_MBS_REDIRECT_MAX_HOPS times; a 308 also
 * gives the subscriber's new notification URI to the subscription. Returns whether it was sent again; the notification is
 * then still on its way. */
static bool mbs_status_notify_redirect(mbs_notify_t *notify, ogs_sbi_response_t *response)
{
    bool permanent = false;
    char *target = NULL;
    const char *location = NULL;
    ogs_sbi_client_t *client = NULL;
    ogs_sbi_request_t *request = NULL;
    smf_mbs_subsc_t *subsc = NULL;

    if (response->status != OGS_SBI_HTTP_STATUS_TEMPORARY_REDIRECT &&
            response->status != OGS_SBI_HTTP_STATUS_PERMANENT_REDIRECT)
        return false;
    if (notify->hops >= SMF_MBS_REDIRECT_MAX_HOPS) {
        ogs_error("MBS Session StatusNotify: more than [%d] redirections, not followed", SMF_MBS_REDIRECT_MAX_HOPS);
        return false;
    }

    /* Why: the subscriber redirects the notification to another endpoint, which is sent the same notification.
     * Basis: 3GPP TS 29.532 V19.3.0, clause 6.2.5.2.3.1. */
    location = response->http.headers ? ogs_sbi_header_get(response->http.headers, OGS_SBI_LOCATION) : NULL;
    target = ogs_sbi_redirect_target(notify->request->h.uri, response->status, location, response->http.content,
            response->http.content_length, &permanent);
    if (!target) {
        ogs_error("MBS Session StatusNotify redirected [%d] without a usable Location", response->status);
        return false;
    }
    client = ogs_sbi_client_find_or_add_by_uri(target);
    request = client ? smf_mbs_redirect_clone_request(notify->request, target) : NULL;
    if (!request) {
        ogs_error("MBS Session StatusNotify cannot be sent to the redirection [%s]", target);
        ogs_free(target);
        return false;
    }

    /* the subscriber's permanent redirection is where its notifications go from now on */
    subsc = smf_mbs_subsc_find_by_id(notify->subscription_id);
    if (permanent && subsc && !smf_mbs_subsc_set_notify_uri(subsc, target))
        ogs_warn("MBS subscription [%s]: the permanent redirection [%s] is not kept", subsc->id, target);

    ogs_sbi_request_free(notify->request);
    notify->request = request;
    notify->hops++;
    ogs_free(target);

    if (!ogs_sbi_send_request_to_client(client, mbs_status_notify_cb, notify->request, notify)) {
        ogs_error("MBS Session StatusNotify could not be sent to the redirection [%s]", notify->request->h.uri);
        return false;
    }
    return true;
}

static int mbs_status_notify_cb(
        int status, ogs_sbi_response_t *response, void *data)
{
    mbs_notify_t *notify = data;
    char *cause;

    if (status != OGS_OK) {
        ogs_log_message(
                status == OGS_DONE ? OGS_LOG_DEBUG : OGS_LOG_WARN, 0,
                "mbs_status_notify_cb() failed [%d]", status);
        mbs_notify_free(notify);
        return OGS_ERROR;
    }

    ogs_assert(response);

    /* the notification of a context status subscription is not tracked: there is no subscription to tell of the answer */
    if (!notify) {
        if (response->status != OGS_SBI_HTTP_STATUS_NO_CONTENT)
            ogs_error("MBS Session context StatusNotify failed [%d]", response->status);
        ogs_sbi_response_free(response);
        return OGS_OK;
    }

    if (mbs_status_notify_redirect(notify, response)) {
        ogs_sbi_response_free(response);
        return OGS_OK;
    }

    /* TS 29.532 V18.6.0 cl. 5.3.2.8.1 step 2a: "On success, the MB-SMF shall return a "204 No Content" response."
     * The target is the subscriber's own URI, which does not follow the 3GPP path of the SBI parser: the status and
     * the ProblemDetails are all there is to read. */
    if (response->status != OGS_SBI_HTTP_STATUS_NO_CONTENT)
        ogs_error("MBS Session StatusNotify failed [%d]", response->status);

    /* Why: a subscriber that says the subscription is gone gets no more notifications.
     * Basis: 3GPP TS 29.500 V19.7.1, clause 6.2.3. */
    cause = problem_cause(response);
    smf_mbs_subsc_notify_answered(notify->subscription_id, response->status, cause);
    if (cause)
        ogs_free(cause);
    mbs_notify_free(notify);

    ogs_sbi_response_free(response);
    return OGS_OK;
}

static int mbs_data_unsubscribe_cb(
        int status, ogs_sbi_response_t *response, void *data)
{
    if (status != OGS_OK) {
        ogs_log_message(
                status == OGS_DONE ? OGS_LOG_DEBUG : OGS_LOG_WARN, 0,
                "mbs_data_unsubscribe_cb() failed [%d]", status);
        return OGS_ERROR;
    }

    ogs_assert(response);

    /* TS 29.503 V19.7.0 clause 5.2.2.4.2 step 2a: "On success, the UDM responds with "204 No Content"." The answer has no body
     * to parse; its header carries the URI of the request. */
    if (response->status != OGS_SBI_HTTP_STATUS_NO_CONTENT)
        ogs_warn("Nudm_SDM_Unsubscribe of the MBS subscription data [%s] failed [%d]",
                response->h.uri ? response->h.uri : "", response->status);
    else
        ogs_info("MBS subscription data subscription removed at the UDM [%s]",
                response->h.uri ? response->h.uri : "");

    ogs_sbi_response_free(response);
    return OGS_OK;
}

bool smf_sbi_send_mbs_data_unsubscribe(ogs_sbi_client_t *client, const char *resource_uri)
{
    bool rc;
    ogs_sbi_request_t *request = NULL;

    ogs_assert(client);
    ogs_assert(resource_uri);

    request = smf_nudm_sdm_build_mbs_data_unsubscription(resource_uri);
    if (!request) {
        ogs_error("smf_nudm_sdm_build_mbs_data_unsubscription() failed");
        return false;
    }

    rc = ogs_sbi_send_request_to_client(client, mbs_data_unsubscribe_cb, request, NULL);
    ogs_expect(rc == true);

    ogs_sbi_request_free(request);

    return rc;
}

bool smf_sbi_send_amf_event_subscribe(smf_sess_t *sess, smf_mbs_aoi_t *aoi)
{
    ogs_sbi_discovery_option_t *discovery_option = NULL;

    ogs_assert(sess);
    ogs_assert(aoi);

    /* the AMF that serves the UE holds the subscription */
    if (sess->amf_nf_id) {
        discovery_option = ogs_sbi_discovery_option_new();
        ogs_assert(discovery_option);
        ogs_sbi_discovery_option_set_target_nf_instance_id(discovery_option, sess->amf_nf_id);
    }

    return smf_sbi_discover_and_send(OpenAPI_service_name_namf_evts, discovery_option,
            smf_namf_evts_build_subscribe, sess, NULL, SMF_MBS_AOI_STATE_SUBSCRIBE(aoi), aoi) == OGS_OK;
}

static int amf_event_unsubscribe_cb(int status, ogs_sbi_response_t *response, void *data)
{
    if (status != OGS_OK) {
        ogs_log_message(status == OGS_DONE ? OGS_LOG_DEBUG : OGS_LOG_WARN, 0,
                "amf_event_unsubscribe_cb() failed [%d]", status);
        return OGS_ERROR;
    }

    ogs_assert(response);

    /* a successful unsubscribe is answered with 204.
     * Basis: 3GPP TS 29.518 V19.8.0, clause 5.3.2.3.1. */
    if (response->status != OGS_SBI_HTTP_STATUS_NO_CONTENT)
        ogs_warn("Namf_EventExposure_Unsubscribe [%s] failed [%d]", response->h.uri ? response->h.uri : "", response->status);
    else
        ogs_debug("Area Of Interest subscription removed at the AMF [%s]", response->h.uri ? response->h.uri : "");

    ogs_sbi_response_free(response);
    return OGS_OK;
}

bool smf_sbi_send_amf_event_unsubscribe(ogs_sbi_client_t *client, const char *resource_uri)
{
    bool rc;
    ogs_sbi_request_t *request = NULL;

    ogs_assert(client);
    ogs_assert(resource_uri);

    request = smf_namf_evts_build_unsubscribe(resource_uri);
    if (!request) {
        ogs_error("smf_namf_evts_build_unsubscribe() failed");
        return false;
    }

    rc = ogs_sbi_send_request_to_client(client, amf_event_unsubscribe_cb, request, NULL);
    ogs_expect(rc == true);

    ogs_sbi_request_free(request);

    return rc;
}

static int amf_event_update_cb(int status, ogs_sbi_response_t *response, void *data)
{
    uint64_t key = (uint64_t)(uintptr_t)data;
    ogs_sbi_message_t message;

    if (status != OGS_OK) {
        ogs_log_message(status == OGS_DONE ? OGS_LOG_DEBUG : OGS_LOG_WARN, 0,
                "amf_event_update_cb() failed [%d]", status);
        return OGS_ERROR;
    }

    ogs_assert(response);

    memset(&message, 0, sizeof(message));
    if (response->status == OGS_SBI_HTTP_STATUS_OK && ogs_sbi_parse_response(&message, response) != OGS_OK) {
        ogs_error("Namf_EventExposure_Subscribe: the answer to the update of the subscription cannot be read");
        ogs_sbi_message_free(&message);
        memset(&message, 0, sizeof(message));
    }
    message.res_status = response->status;
    smf_mbs_aoi_update_answered((ogs_pool_id_t)(key >> 32), (uint32_t)key, &message);

    ogs_sbi_message_free(&message);
    ogs_sbi_response_free(response);
    return OGS_OK;
}

bool smf_sbi_send_amf_event_update(smf_sess_t *sess, smf_mbs_aoi_t *aoi)
{
    bool rc;
    ogs_sbi_request_t *request = NULL;

    ogs_assert(sess);
    ogs_assert(aoi);

    if (!aoi->client || !aoi->resource_uri)
        return false;

    request = smf_namf_evts_build_update(aoi->resource_uri, aoi);
    if (!request) {
        ogs_error("smf_namf_evts_build_update() failed");
        return false;
    }

    rc = ogs_sbi_send_request_to_client(aoi->client, amf_event_update_cb, request,
            (void *)(uintptr_t)(((uint64_t)sess->id << 32) | aoi->serial));
    ogs_expect(rc == true);

    ogs_sbi_request_free(request);

    return rc;
}

bool smf_sbi_send_mbs_status_notify(smf_mbs_subsc_t *subsc, ogs_sbi_request_t *request)
{
    bool rc;
    mbs_notify_t *notify;

    ogs_assert(subsc);
    ogs_assert(request);

    if (!subsc->client) {
        ogs_error("The subscription [%s] has no client to notify", subsc->id);
        return false;
    }

    /* the answer names the subscription by its identifier: the subscription may be gone when the answer comes; the request is
     * kept for a redirection */
    notify = ogs_calloc(1, sizeof(*notify));
    ogs_assert(notify);
    notify->subscription_id = ogs_strdup(subsc->id);
    ogs_assert(notify->subscription_id);
    notify->request = smf_mbs_redirect_clone_request(request, request->h.uri ? request->h.uri : subsc->notify_uri);
    ogs_assert(notify->request);
    rc = ogs_sbi_send_request_to_client(subsc->client, mbs_status_notify_cb, request, notify);
    ogs_expect(rc == true);
    if (!rc)
        mbs_notify_free(notify);

    return rc;
}

bool smf_sbi_send_mbs_context_status_notify(smf_mbs_ctx_subsc_t *subsc, ogs_sbi_request_t *request)
{
    bool rc;

    ogs_assert(subsc);
    ogs_assert(request);

    if (!subsc->client) {
        ogs_error("The subscription [%s] has no client to notify", subsc->id);
        return false;
    }

    rc = ogs_sbi_send_request_to_client(subsc->client, mbs_status_notify_cb, request, NULL);
    ogs_expect(rc == true);

    return rc;
}

bool smf_sbi_send_sm_context_status_notify(smf_sess_t *sess)
{
    bool rc;
    ogs_sbi_request_t *request = NULL;
    ogs_sbi_client_t *client = NULL;

    ogs_assert(sess);
    client = sess->namf.client;
    ogs_assert(client);

    request = smf_namf_callback_build_sm_context_status(sess, NULL);
    if (!request) {
        ogs_error("smf_namf_callback_build_sm_context_status() failed");
        return false;
    }

    rc = ogs_sbi_send_request_to_client(
            client, client_notify_cb, request, NULL);
    ogs_expect(rc == true);

    ogs_sbi_request_free(request);

    return rc;
}

void smf_sbi_send_pdu_session_create_error(
        ogs_sbi_stream_t *stream,
        int status, ogs_sbi_app_errno_e err, int n1SmCause,
        const char *title, const char *detail,
        ogs_pkbuf_t *n1SmBufToUe)
{
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;

    OpenAPI_pdu_session_create_error_t PduSessionCreateError;
    OpenAPI_problem_details_t problem;
    OpenAPI_ref_to_binary_data_t n1SmMsgToUe;

    ogs_assert(stream);

    memset(&sendmsg, 0, sizeof(sendmsg));
    memset(&problem, 0, sizeof(problem));
    memset(&PduSessionCreateError, 0, sizeof(PduSessionCreateError));

    if (status) {
        problem.is_status = true;
        problem.status = status;
    }
    problem.title = (char*)title;
    problem.detail = (char*)detail;
    if (err > OGS_SBI_APP_ERRNO_NULL && err < OGS_SBI_MAX_NUM_OF_APP_ERRNO)
        problem.cause = (char*)ogs_sbi_app_strerror(err);

    sendmsg.PduSessionCreateError = &PduSessionCreateError;

    memset(&PduSessionCreateError, 0, sizeof(PduSessionCreateError));
    PduSessionCreateError.error = &problem;

    if (n1SmCause)
        PduSessionCreateError.n1sm_cause = ogs_msprintf("%02x", n1SmCause);

    if (n1SmBufToUe) {
        PduSessionCreateError.n1_sm_info_to_ue = &n1SmMsgToUe;
        n1SmMsgToUe.content_id = (char *)OGS_SBI_CONTENT_5GNAS_SM_ID;
        sendmsg.part[0].content_id = (char *)OGS_SBI_CONTENT_5GNAS_SM_ID;
        sendmsg.part[0].content_type = (char *)OGS_SBI_CONTENT_5GNAS_TYPE;
        sendmsg.part[0].pkbuf = n1SmBufToUe;
        sendmsg.num_of_part = 1;
    }

    response = ogs_sbi_build_response(&sendmsg, problem.status);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));

    smf_metrics_inst_by_cause_add(problem.status,
            SMF_METR_CTR_SM_PDUSESSIONCREATIONFAIL, 1);

    if (PduSessionCreateError.n1sm_cause)
        ogs_free(PduSessionCreateError.n1sm_cause);
    if (n1SmBufToUe)
        ogs_pkbuf_free(n1SmBufToUe);
}

void smf_sbi_send_hsmf_update_error(
        ogs_sbi_stream_t *stream,
        int status, ogs_sbi_app_errno_e err, int n1SmCause,
        const char *title, const char *detail,
        ogs_pkbuf_t *n1SmBufToUe)
{
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;

    OpenAPI_hsmf_update_error_t HsmfUpdateError;
    OpenAPI_problem_details_t problem;
    OpenAPI_ref_to_binary_data_t n1SmMsgToUe;

    ogs_assert(stream);

    memset(&sendmsg, 0, sizeof(sendmsg));
    memset(&problem, 0, sizeof(problem));
    memset(&HsmfUpdateError, 0, sizeof(HsmfUpdateError));

    if (status) {
        problem.is_status = true;
        problem.status = status;
    }
    problem.title = (char*)title;
    problem.detail = (char*)detail;
    if (err > OGS_SBI_APP_ERRNO_NULL && err < OGS_SBI_MAX_NUM_OF_APP_ERRNO)
        problem.cause = (char*)ogs_sbi_app_strerror(err);

    sendmsg.HsmfUpdateError = &HsmfUpdateError;

    memset(&HsmfUpdateError, 0, sizeof(HsmfUpdateError));
    HsmfUpdateError.error = &problem;

    if (n1SmCause)
        HsmfUpdateError.n1sm_cause = ogs_msprintf("%02x", n1SmCause);

    if (n1SmBufToUe) {
        HsmfUpdateError.n1_sm_info_to_ue = &n1SmMsgToUe;
        n1SmMsgToUe.content_id = (char *)OGS_SBI_CONTENT_5GNAS_SM_ID;
        sendmsg.part[0].content_id = (char *)OGS_SBI_CONTENT_5GNAS_SM_ID;
        sendmsg.part[0].content_type = (char *)OGS_SBI_CONTENT_5GNAS_TYPE;
        sendmsg.part[0].pkbuf = n1SmBufToUe;
        sendmsg.num_of_part = 1;
    }

    response = ogs_sbi_build_response(&sendmsg, problem.status);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));

    if (HsmfUpdateError.n1sm_cause)
        ogs_free(HsmfUpdateError.n1sm_cause);
    if (n1SmBufToUe)
        ogs_pkbuf_free(n1SmBufToUe);
}

void smf_sbi_send_vsmf_update_error(
        ogs_sbi_stream_t *stream,
        int status, ogs_sbi_app_errno_e err, int n1SmCause,
        const char *title, const char *detail,
        ogs_pkbuf_t *n1SmBufFromUe)
{
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;

    OpenAPI_vsmf_update_error_t VsmfUpdateError;
    OpenAPI_ext_problem_details_t problem;
    OpenAPI_ref_to_binary_data_t n1SmMsgFromUe;

    ogs_assert(stream);

    memset(&sendmsg, 0, sizeof(sendmsg));
    memset(&problem, 0, sizeof(problem));
    memset(&VsmfUpdateError, 0, sizeof(VsmfUpdateError));

    if (status) {
        problem.is_status = true;
        problem.status = status;
    }
    problem.title = (char*)title;
    problem.detail = (char*)detail;
    if (err > OGS_SBI_APP_ERRNO_NULL && err < OGS_SBI_MAX_NUM_OF_APP_ERRNO)
        problem.cause = (char*)ogs_sbi_app_strerror(err);

    sendmsg.VsmfUpdateError = &VsmfUpdateError;

    memset(&VsmfUpdateError, 0, sizeof(VsmfUpdateError));
    VsmfUpdateError.error = &problem;

    if (n1SmCause)
        VsmfUpdateError.n1sm_cause = ogs_msprintf("%02x", n1SmCause);

    if (n1SmBufFromUe) {
        VsmfUpdateError.n1_sm_info_from_ue = &n1SmMsgFromUe;
        n1SmMsgFromUe.content_id = (char *)OGS_SBI_CONTENT_5GNAS_SM_ID;
        sendmsg.part[0].content_id = (char *)OGS_SBI_CONTENT_5GNAS_SM_ID;
        sendmsg.part[0].content_type = (char *)OGS_SBI_CONTENT_5GNAS_TYPE;
        sendmsg.part[0].pkbuf = n1SmBufFromUe;
        sendmsg.num_of_part = 1;
    }

    response = ogs_sbi_build_response(&sendmsg, problem.status);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));

    if (VsmfUpdateError.n1sm_cause)
        ogs_free(VsmfUpdateError.n1sm_cause);
    if (n1SmBufFromUe)
        ogs_pkbuf_free(n1SmBufFromUe);
}

void smf_sbi_send_released_data(
        smf_sess_t *sess, ogs_sbi_stream_t *stream)
{
    OpenAPI_released_data_t ReleasedData;

    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;

    memset(&ReleasedData, 0, sizeof(ReleasedData));
    memset(&sendmsg, 0, sizeof(sendmsg));

    sendmsg.ReleasedData = &ReleasedData;

    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_OK);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));
}

bool smf_sbi_send_status_notify(smf_sess_t *sess)
{
    bool rc;
    ogs_sbi_request_t *request = NULL;
    ogs_sbi_client_t *client = NULL;

    ogs_assert(sess);
    client = sess->v_smf.client;
    ogs_assert(client);

    request = smf_nsmf_pdusession_build_status(sess, NULL);
    if (!request) {
        ogs_error("smf_nsmf_pdusession_build_status() failed");
        return false;
    }

    rc = ogs_sbi_send_request_to_client(
            client, client_notify_cb, request, NULL);
    ogs_expect(rc == true);

    ogs_sbi_request_free(request);

    return rc;
}

void smf_sbi_send_smpolicycontrol_usage_report(
        smf_sess_t *sess, const char *um_id,
        uint64_t total, uint64_t uplink, uint64_t downlink, uint32_t time)
{
    smf_npcf_smpolicycontrol_usage_report_t *report = NULL;
    int r;

    ogs_assert(sess);
    ogs_assert(um_id);

    if (!PCF_SM_POLICY_ASSOCIATED(sess))
        return;

    report = ogs_calloc(1, sizeof(*report));
    ogs_assert(report);
    report->um_id = ogs_strdup(um_id);
    ogs_assert(report->um_id);
    report->trigger = true;
    report->total = total;
    report->uplink = uplink;
    report->downlink = downlink;
    report->time = time;

    r = smf_sbi_discover_and_send(
            OpenAPI_service_name_npcf_smpolicycontrol, NULL,
            smf_npcf_smpolicycontrol_build_usage_update, sess, NULL, 0, report);
    ogs_expect(r == OGS_OK);
}

void smf_sbi_send_smpolicycontrol_qnc_report(
        smf_sess_t *sess, OpenAPI_qos_notif_type_e notif_type,
        smf_bearer_t **qos_flow, int num_of_qos_flow, const char *alt_qos_param_id)
{
    smf_npcf_smpolicycontrol_qnc_report_t *report = NULL;
    int i, r;

    ogs_assert(sess);

    if (!PCF_SM_POLICY_ASSOCIATED(sess))
        return;

    report = ogs_calloc(1, sizeof(*report));
    ogs_assert(report);
    report->notif_type = notif_type;
    if (alt_qos_param_id)
        report->alt_qos_param_id = ogs_strdup(alt_qos_param_id);
    for (i = 0; i < num_of_qos_flow && report->num_of_rule < OGS_MAX_NUM_OF_PCC_RULE; i++) {
        if (qos_flow[i] && qos_flow[i]->pcc_rule.id)
            report->rule_id[report->num_of_rule++] = ogs_strdup(qos_flow[i]->pcc_rule.id);
    }
    if (report->num_of_rule == 0) {
        if (report->alt_qos_param_id)
            ogs_free(report->alt_qos_param_id);
        ogs_free(report);
        return;
    }

    r = smf_sbi_discover_and_send(
            OpenAPI_service_name_npcf_smpolicycontrol, NULL,
            smf_npcf_smpolicycontrol_build_qnc_update, sess, NULL, 0, report);
    ogs_expect(r == OGS_OK);
}

void smf_sbi_send_smpolicycontrol_l4s_report(
        smf_sess_t *sess, bool available, smf_bearer_t **qos_flow, int num_of_qos_flow)
{
    smf_npcf_smpolicycontrol_l4s_report_t *report = NULL;
    int i, r;

    ogs_assert(sess);

    if (!PCF_SM_POLICY_ASSOCIATED(sess))
        return;

    report = ogs_calloc(1, sizeof(*report));
    ogs_assert(report);
    report->available = available;
    for (i = 0; i < num_of_qos_flow && report->num_of_rule < OGS_MAX_NUM_OF_PCC_RULE; i++) {
        if (qos_flow[i] && qos_flow[i]->pcc_rule.id)
            report->rule_id[report->num_of_rule++] = ogs_strdup(qos_flow[i]->pcc_rule.id);
    }
    if (report->num_of_rule == 0) {
        ogs_free(report);
        return;
    }

    r = smf_sbi_discover_and_send(
            OpenAPI_service_name_npcf_smpolicycontrol, NULL,
            smf_npcf_smpolicycontrol_build_l4s_update, sess, NULL, 0, report);
    ogs_expect(r == OGS_OK);
}

void smf_sbi_send_smpolicycontrol_umic_report(smf_sess_t *sess, const char *bridge_man_cont)
{
    int r;

    ogs_assert(sess);
    ogs_assert(bridge_man_cont);

    if (!PCF_SM_POLICY_ASSOCIATED(sess))
        return;

    r = smf_sbi_discover_and_send(
            OpenAPI_service_name_npcf_smpolicycontrol, NULL,
            smf_npcf_smpolicycontrol_build_umic_update, sess, NULL, 0, ogs_strdup(bridge_man_cont));
    ogs_expect(r == OGS_OK);
}

void smf_sbi_send_smpolicycontrol_qos_monitoring_report(
        smf_sess_t *sess, smf_bearer_t *qos_flow,
        const ogs_pfcp_qos_monitoring_measurement_t *measurement)
{
    smf_npcf_smpolicycontrol_qos_mon_report_t *report = NULL;
    int r;

    ogs_assert(sess);
    ogs_assert(qos_flow);
    ogs_assert(measurement);

    if (!PCF_SM_POLICY_ASSOCIATED(sess) || !qos_flow->pcc_rule.id)
        return;

    report = ogs_calloc(1, sizeof(*report));
    ogs_assert(report);
    report->rule_id = ogs_strdup(qos_flow->pcc_rule.id);
    memcpy(&report->measurement, measurement, sizeof(*measurement));

    r = smf_sbi_discover_and_send(
            OpenAPI_service_name_npcf_smpolicycontrol, NULL,
            smf_npcf_smpolicycontrol_build_qos_mon_update, sess, NULL, 0, report);
    ogs_expect(r == OGS_OK);
}

void smf_sbi_send_smpolicycontrol_ip_multicast_report(
        smf_sess_t *sess, bool join, OpenAPI_list_t *infos)
{
    smf_npcf_smpolicycontrol_ip_multicast_report_t *report = NULL;
    int r;

    ogs_assert(sess);

    if (!infos)
        return;
    if (!PCF_SM_POLICY_ASSOCIATED(sess)) {
        smf_iptv_mul_addr_infos_free(infos);
        return;
    }

    report = ogs_calloc(1, sizeof(*report));
    ogs_assert(report);
    report->join = join;
    report->infos = infos;

    r = smf_sbi_discover_and_send(
            OpenAPI_service_name_npcf_smpolicycontrol, NULL,
            smf_npcf_smpolicycontrol_build_ip_multicast_update, sess, NULL, 0, report);
    ogs_expect(r == OGS_OK);
}

static void rule_report_send(
        smf_sess_t *sess, bool success, smf_bearer_t **qos_flow, int num_of_qos_flow, const char *alt_qos_param_id)
{
    smf_npcf_smpolicycontrol_rule_report_t *report = NULL;
    int i, j, r;

    ogs_assert(sess);

    if (!PCF_SM_POLICY_ASSOCIATED(sess))
        return;

    report = ogs_calloc(1, sizeof(*report));
    ogs_assert(report);
    report->status = success ?
        OpenAPI_rule_status_ACTIVE : OpenAPI_rule_status_INACTIVE;
    report->failure_code = success ?
        OpenAPI_failure_code_NULL : OpenAPI_failure_code_RES_ALLO_FAIL;
    if (alt_qos_param_id)
        report->alt_qos_param_id = ogs_strdup(alt_qos_param_id);

    for (i = 0; i < num_of_qos_flow; i++) {
        if (!qos_flow[i] || !qos_flow[i]->pcc_rule.id)
            continue;
        if (report->num_of_rule >= OGS_MAX_NUM_OF_PCC_RULE)
            break;

        for (j = 0; j < sess->policy.num_of_succ_res_allo_rule; j++) {
            if (!strcmp(sess->policy.succ_res_allo_rule_id[j],
                        qos_flow[i]->pcc_rule.id))
                break;
        }
        /* a failure is reported for any rule (clause 4.2.4.15), a success only for the rules that the PCF asked for */
        if (success && j == sess->policy.num_of_succ_res_allo_rule)
            continue;

        report->rule_id[report->num_of_rule++] =
            ogs_strdup(qos_flow[i]->pcc_rule.id);

        /* the report is made once */
        if (j < sess->policy.num_of_succ_res_allo_rule) {
            ogs_free(sess->policy.succ_res_allo_rule_id[j]);
            for (; j < sess->policy.num_of_succ_res_allo_rule - 1; j++)
                sess->policy.succ_res_allo_rule_id[j] =
                    sess->policy.succ_res_allo_rule_id[j + 1];
            sess->policy.num_of_succ_res_allo_rule--;
        }
    }

    if (report->num_of_rule == 0) {
        if (report->alt_qos_param_id)
            ogs_free(report->alt_qos_param_id);
        ogs_free(report);
        return;
    }

    r = smf_sbi_discover_and_send(
            OpenAPI_service_name_npcf_smpolicycontrol, NULL,
            smf_npcf_smpolicycontrol_build_update, sess, NULL, 0, report);
    ogs_expect(r == OGS_OK);
}

/*
 * TS 29.512 V19.7.0 clause 4.2.4.14: the report of the resources of the rules. The rules of the flows that the NG-RAN set up with one of
 * the alternative QoS parameter sets are reported with that set (altQosParamId), each in a report of its own.
 */
void smf_sbi_send_smpolicycontrol_rule_report(
        smf_sess_t *sess, bool success, smf_bearer_t **qos_flow, int num_of_qos_flow)
{
    smf_bearer_t *plain[OGS_MAX_NUM_OF_PCC_RULE];
    int i, num_of_plain = 0;

    for (i = 0; i < num_of_qos_flow; i++) {
        long alt = qos_flow[i] ? qos_flow[i]->alt_current : 0;

        if (success && alt >= 1 && alt <= qos_flow[i]->alt_qos.num_of_set)
            rule_report_send(sess, true, &qos_flow[i], 1, qos_flow[i]->alt_qos.set[alt - 1].id);
        else if (num_of_plain < OGS_ARRAY_SIZE(plain))
            plain[num_of_plain++] = qos_flow[i];
    }
    if (num_of_plain)
        rule_report_send(sess, success, plain, num_of_plain, NULL);
}

// NOTE (borieher): Temporary workaround
int smf_sbi_old_discover_and_send(
        OpenAPI_service_name_e service_name,
        ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(smf_mbs_sess_t *mbs_sess, void *data),
        smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream, int state, void *data)
{
    int r;
    ogs_sbi_xact_t *xact = NULL;
    OpenAPI_nf_type_e target_nf_type = OpenAPI_nf_type_NULL;

    ogs_assert(service_name);
    target_nf_type = ogs_sbi_service_name_to_nf_type(service_name);
    ogs_assert(target_nf_type);
    ogs_assert(mbs_sess);
    ogs_assert(build);

    xact = ogs_sbi_xact_add(
            mbs_sess->id, &mbs_sess->sbi, service_name, discovery_option,
            (ogs_sbi_build_f)build, mbs_sess, data);
    if (!xact) {
        ogs_error("smf_sbi_old_discover_and_send() failed");
        if (stream)
            ogs_assert(true ==
                ogs_sbi_server_send_error(stream,
                    OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT, NULL,
                    "Cannot discover", NULL, NULL));
        return OGS_ERROR;
    }

    xact->state = state;

    if (stream) {
        xact->assoc_stream_id = ogs_sbi_id_from_stream(stream);
        ogs_assert(xact->assoc_stream_id >= OGS_MIN_POOL_ID &&
                xact->assoc_stream_id <= OGS_MAX_POOL_ID);
    }

    r = ogs_sbi_discover_and_send(xact);
    if (r != OGS_OK) {
        ogs_error("smf_sbi_old_discover_and_send() failed");
        ogs_sbi_xact_remove(xact);

        if (stream)
            ogs_assert(true ==
                ogs_sbi_server_send_error(stream,
                    OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT, NULL,
                    "Cannot discover", NULL, NULL));
        return r;
    }

    return OGS_OK;
}

/* The client of the NF at \p uri, made with the first request and kept in \p *client */
static int local_nf_client(const char *uri, ogs_sbi_client_t **client)
{
    if (!*client) {
        OpenAPI_uri_scheme_e scheme = OpenAPI_uri_scheme_NULL;
        char *fqdn = NULL;
        uint16_t fqdn_port = 0;
        ogs_sockaddr_t *addr = NULL, *addr6 = NULL;

        if (!ogs_sbi_getaddr_from_uri(&scheme, &fqdn, &fqdn_port, &addr, &addr6, (char *)uri) ||
                scheme == OpenAPI_uri_scheme_NULL) {
            ogs_error("The apiRoot of the NF [%s] is not a URI", uri);
            return OGS_ERROR;
        }
        *client = ogs_sbi_client_find(scheme, fqdn, fqdn_port, addr, addr6);
        if (!*client)
            *client = ogs_sbi_client_add(scheme, fqdn, fqdn_port, addr, addr6);
        ogs_free(fqdn);
        ogs_freeaddrinfo(addr);
        ogs_freeaddrinfo(addr6);
        if (!*client) {
            ogs_error("ogs_sbi_client_add() failed for the NF [%s]", uri);
            return OGS_ERROR;
        }
    }
    return OGS_OK;
}

int smf_sbi_send_to_local_nf(smf_mbs_sess_t *mbs_sess, OpenAPI_service_name_e service_name, const char *uri,
        ogs_sbi_client_t **client, ogs_sbi_request_t *(*build)(smf_mbs_sess_t *mbs_sess, void *data), int state,
        void *data)
{
    ogs_sbi_xact_t *xact = NULL;
    ogs_sbi_request_t *request = NULL;
    bool sent;

    ogs_assert(mbs_sess);
    ogs_assert(uri);
    ogs_assert(client);
    ogs_assert(build);

    if (local_nf_client(uri, client) != OGS_OK)
        return OGS_ERROR;

    xact = ogs_sbi_xact_add(mbs_sess->id, &mbs_sess->sbi, service_name, NULL,
            (ogs_sbi_build_f)build, mbs_sess, data);
    if (!xact) {
        ogs_error("ogs_sbi_xact_add() failed for the NF [%s]", uri);
        return OGS_ERROR;
    }
    xact->state = state;

    request = build(mbs_sess, data);
    if (!request) {
        ogs_sbi_xact_remove(xact);
        return OGS_ERROR;
    }
    /* the client keeps its own copy of the request */
    sent = ogs_sbi_send_request_to_client(*client, ogs_sbi_client_handler, request, OGS_UINT_TO_POINTER(xact->id));
    ogs_sbi_request_free(request);
    if (!sent) {
        ogs_error("ogs_sbi_send_request_to_client() failed for the NF [%s]", uri);
        ogs_sbi_xact_remove(xact);
        return OGS_ERROR;
    }
    return OGS_OK;
}

int smf_sbi_send_to_local_chf(smf_mbs_sess_t *mbs_sess, const char *uri, ogs_sbi_client_t **client,
        ogs_sbi_request_t *(*build)(smf_mbs_sess_t *mbs_sess, void *data), int state, void *data)
{
    return smf_sbi_send_to_local_nf(mbs_sess, OpenAPI_service_name_nchf_convergedcharging, uri, client, build, state,
            data);
}

int smf_sbi_send_to_local_chf_of_sess(smf_sess_t *sess, const char *uri, ogs_sbi_client_t **client,
        ogs_sbi_request_t *(*build)(smf_sess_t *sess, void *data), int state, void *data)
{
    ogs_sbi_xact_t *xact = NULL;
    ogs_sbi_request_t *request = NULL;
    bool sent;

    ogs_assert(sess);
    ogs_assert(uri);
    ogs_assert(client);
    ogs_assert(build);

    if (local_nf_client(uri, client) != OGS_OK)
        return OGS_ERROR;

    xact = ogs_sbi_xact_add(sess->id, &sess->sbi, OpenAPI_service_name_nchf_convergedcharging, NULL,
            (ogs_sbi_build_f)build, sess, data);
    if (!xact) {
        ogs_error("ogs_sbi_xact_add() failed for the CHF [%s]", uri);
        return OGS_ERROR;
    }
    xact->state = state;

    request = build(sess, data);
    if (!request) {
        ogs_sbi_xact_remove(xact);
        return OGS_ERROR;
    }
    /* the client keeps its own copy of the request */
    sent = ogs_sbi_send_request_to_client(*client, ogs_sbi_client_handler, request, OGS_UINT_TO_POINTER(xact->id));
    ogs_sbi_request_free(request);
    if (!sent) {
        ogs_error("ogs_sbi_send_request_to_client() failed for the CHF [%s]", uri);
        ogs_sbi_xact_remove(xact);
        return OGS_ERROR;
    }
    return OGS_OK;
}

static void mbs_bc_reset_cached_instance(smf_mbs_sess_t *mbs_sess);

bool smf_sbi_mbs_create_tai(const smf_mbs_sess_t *mbs_sess, ogs_5gs_tai_t *tai)
{
    ogs_assert(mbs_sess);
    ogs_assert(tai);

    if (mbs_sess->has_create_tai) {
        *tai = mbs_sess->create_tai;
        return true;
    }
    return smf_mbs_sess_first_area_tai(mbs_sess, tai);
}

int smf_sbi_send_mbs_broadcast_context_create(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_amf_t *amf = NULL;
    ogs_sbi_discovery_option_t *discovery_option = NULL;
    ogs_5gs_tai_t tai;
    bool has_tai;
    int r;

    ogs_assert(mbs_sess);

    /* A Create after the first one is for a session whose AMF is gone: the instance cached for the service is that
     * AMF, so the AMF of the new context is discovered again. The slot is empty for the first Create. */
    mbs_bc_reset_cached_instance(mbs_sess);

    /* The AMF is discovered from the MBS service area: it has to serve a TAI of the area, the first one for the first
     * Create and, for a Create that follows, a TAI that no AMF of the session serves.
     * Basis: 3GPP TS 23.247 V19.3.0, clause 7.3.1. */
    has_tai = smf_sbi_mbs_create_tai(mbs_sess, &tai);
    if (mbs_sess->create_instance_id) {
        /* the MB-SMF chose the AMF from the NF profile it holds: the Create goes to that instance (the header
         * 3gpp-Sbi-Discovery-target-nf-instance-id, TS 29.500 V18.10.0 cl. 6.10.3.2), and the Creates of the other AMFs of the
         * area go out beside it, in parallel
         * Basis: 3GPP TS 23.247 V19.3.0, clause 7.3.1. */
        discovery_option = ogs_sbi_discovery_option_new();
        ogs_assert(discovery_option);
        ogs_sbi_discovery_option_set_target_nf_instance_id(discovery_option, (char *)mbs_sess->create_instance_id);
    } else if (has_tai) {
        discovery_option = ogs_sbi_discovery_option_new();
        ogs_assert(discovery_option);
        ogs_sbi_discovery_option_add_tai_list(discovery_option, &tai);
    }

    amf = smf_mbs_sess_amf_add(mbs_sess);
    amf->has_tai = has_tai;
    if (has_tai)
        amf->tai = tai;
    if (mbs_sess->create_instance_id)
        amf->nf_instance_id = ogs_strdup(mbs_sess->create_instance_id);
    r = smf_sbi_old_discover_and_send(
            OpenAPI_service_name_namf_mbs_bc, discovery_option,
            smf_namf_build_mbs_broadcast_context_create_request,
            mbs_sess, NULL, amf->id, amf);
    if (r != OGS_OK) {
        ogs_error("Failed to send MBS Broadcast ContextCreate for mbsSessionRef[%s]", mbs_sess->mbs_session_ref);
        smf_mbs_sess_amf_remove(mbs_sess, amf);
    }

    return r;
}

/* The cached nf_instance of namf-mbs-bc is cleared before a call that follows the ContextCreate. mbs_sess->sbi
 * holds whatever instance the first namf-mbs-bc call for this session resolved and reuses it for every later call to
 * that service. By then that cached instance's nf_service_list has no "namf-mbs-bc" entry, so
 * ogs_sbi_client_find_by_service_name() falls back to the NF-instance-level default client, which carries no port:
 * the request goes out with a portless 3gpp-Sbi-Target-apiRoot, the SCP fails the downstream HTTP/2 connection and
 * answers 500, and the AMF never sees the request. ContextCreate starts from an empty slot and goes through the
 * SCP's own fresh discovery, which resolves the complete profile; clearing the slot puts the call on that path. */
/* The discovery option that addresses the AMF instance that holds the context of \p amf (the header
 * 3gpp-Sbi-Discovery-target-nf-instance-id, TS 29.500 V18.10.0 cl. 6.10.3.2), or NULL when the entry is not bound to an
 * instance. The transaction owns the option. */
static ogs_sbi_discovery_option_t *amf_discovery_option(const smf_mbs_amf_t *amf)
{
    ogs_sbi_discovery_option_t *discovery_option = NULL;

    if (!amf->nf_instance_id)
        return NULL;
    discovery_option = ogs_sbi_discovery_option_new();
    ogs_assert(discovery_option);
    ogs_sbi_discovery_option_set_target_nf_instance_id(discovery_option, amf->nf_instance_id);
    return discovery_option;
}

static void mbs_bc_reset_cached_instance(smf_mbs_sess_t *mbs_sess)
{
    if (mbs_sess->sbi.service_name_array[OpenAPI_service_name_namf_mbs_bc].nf_instance_id)
        ogs_free(mbs_sess->sbi.service_name_array[OpenAPI_service_name_namf_mbs_bc].nf_instance_id);
    mbs_sess->sbi.service_name_array[OpenAPI_service_name_namf_mbs_bc].nf_instance_id = NULL;
}

int smf_sbi_send_mbs_broadcast_context_delete(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf)
{
    ogs_assert(mbs_sess);
    ogs_assert(amf);

    mbs_bc_reset_cached_instance(mbs_sess);

    return smf_sbi_old_discover_and_send(
            OpenAPI_service_name_namf_mbs_bc, amf_discovery_option(amf),
            smf_namf_build_mbs_broadcast_context_delete_request,
            mbs_sess, NULL, amf->id, amf);
}

int smf_sbi_send_mbs_broadcast_context_delete_all(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_amf_t *amf = NULL;
    int failures = 0;

    ogs_assert(mbs_sess);

    ogs_list_for_each(&mbs_sess->amf_list, amf) {
        /* an AMF that is being released was sent its ContextRelease, and its answer drops the entry */
        if (!amf->mbs_context_ref || amf->releasing)
            continue;

        if (smf_sbi_send_mbs_broadcast_context_delete(mbs_sess, amf) != OGS_OK) {
            ogs_error("Failed to send MBS Broadcast ContextDelete for mbsContextRef[%s]", amf->mbs_context_ref);
            failures++;
        }
    }

    return failures;
}

int smf_sbi_send_mbs_broadcast_context_update(smf_mbs_sess_t *mbs_sess, smf_namf_context_update_param_t *param)
{
    ogs_assert(mbs_sess);
    ogs_assert(param);
    ogs_assert(param->amf);

    if (!param->amf->mbs_context_ref)
        return OGS_ERROR;

    mbs_bc_reset_cached_instance(mbs_sess);

    return smf_sbi_old_discover_and_send(
            OpenAPI_service_name_namf_mbs_bc, amf_discovery_option(param->amf),
            smf_namf_build_mbs_broadcast_context_update_request,
            mbs_sess, NULL, param->amf->id, param);
}

/* \p only_mb_upf: the number of the MB-UPF whose AMFs are updated (smf_mbs_sess_mb_upf_of_amf()), -1 for all of them */
static int context_update_amfs(smf_mbs_sess_t *mbs_sess, bool service_area, bool n2_info_changed, int only_mb_upf)
{
    smf_mbs_amf_t *amf = NULL;
    int failures = 0;

    ogs_assert(mbs_sess);

    /* The AMFs that serve none of the TAIs of the new area are released instead of updated.
     * Basis: 3GPP TS 23.247 V19.3.0, clause 7.3.3. */
    if (service_area)
        smf_mbs_sess_release_amfs_outside_area(mbs_sess);

    ogs_list_for_each(&mbs_sess->amf_list, amf) {
        smf_namf_context_update_param_t param;

        if (!amf->mbs_context_ref || amf->releasing)
            continue;
        if (only_mb_upf >= 0 && smf_mbs_sess_mb_upf_of_amf(mbs_sess, amf) != only_mb_upf)
            continue;

        memset(&param, 0, sizeof(param));
        param.amf = amf;
        param.service_area = service_area;
        param.n2_info_changed = n2_info_changed;

        mbs_bc_reset_cached_instance(mbs_sess);

        if (smf_sbi_old_discover_and_send(
                OpenAPI_service_name_namf_mbs_bc, amf_discovery_option(amf),
                smf_namf_build_mbs_broadcast_context_update_request,
                mbs_sess, NULL, amf->id, &param) != OGS_OK) {
            ogs_error("Failed to send MBS Broadcast ContextUpdate for mbsContextRef[%s]", amf->mbs_context_ref);
            failures++;
        }
    }

    /* The service area changed: the AMFs are discovered again from the new area, so the TAIs of it that no AMF of the
     * session serves get a context in the AMF that serves them.
     * Basis: 3GPP TS 23.247 V19.3.0, clause 7.3.3. */
    if (service_area)
        smf_mbs_sess_area_changed(mbs_sess);

    return failures;
}

int smf_sbi_send_mbs_broadcast_context_update_all(
        smf_mbs_sess_t *mbs_sess, bool service_area, bool n2_info_changed)
{
    return context_update_amfs(mbs_sess, service_area, n2_info_changed, -1);
}

int smf_sbi_send_mbs_broadcast_context_update_mb_upf(smf_mbs_sess_t *mbs_sess, int mb_upf)
{
    return context_update_amfs(mbs_sess, false, true, mb_upf);
}

/* Whether a PDU session joined to \p mbs_sess before \p join, whose user plane is deactivated, has the AMF \p amf_nf_id */
static bool reachability_amf_named_before(smf_mbs_sess_t *mbs_sess, smf_mbs_join_t *join, const char *amf_nf_id)
{
    smf_mbs_join_t *earlier = NULL;

    ogs_list_for_each(&mbs_sess->joined_sess_list, earlier) {
        smf_sess_t *sess = NULL;

        if (earlier == join)
            return false;
        sess = smf_sess_find_by_id(earlier->sess_id);
        if (sess && sess->up_cnx_state == OpenAPI_up_cnx_state_DEACTIVATED &&
                smf_namf_mt_same_amf(sess->amf_nf_id, amf_nf_id))
            return true;
    }
    return false;
}

int smf_sbi_send_enable_group_reachability(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_join_t *join = NULL;
    int failures = 0;

    ogs_assert(mbs_sess);

    /* TS 23.247 V19.3.0 clause 7.2.5.2: "If there are UEs involved in the multicast MBS Session and in CM-CONNECTED state,
     * the AMF indicates those UEs to the SMF, using Namf_MT_EnableGroupReachability Response (UE list)." Each AMF answers for
     * its own UEs: each gets the UEs it serves. */
    ogs_list_for_each(&mbs_sess->joined_sess_list, join) {
        smf_sess_t *sess = smf_sess_find_by_id(join->sess_id);
        ogs_sbi_discovery_option_t *discovery_option = NULL;

        if (!sess || sess->up_cnx_state != OpenAPI_up_cnx_state_DEACTIVATED)
            continue;
        if (reachability_amf_named_before(mbs_sess, join, sess->amf_nf_id))
            continue;

        /* the instance cached for the service is the AMF of an earlier request */
        if (mbs_sess->sbi.service_name_array[OpenAPI_service_name_namf_mt].nf_instance_id)
            ogs_free(mbs_sess->sbi.service_name_array[OpenAPI_service_name_namf_mt].nf_instance_id);
        mbs_sess->sbi.service_name_array[OpenAPI_service_name_namf_mt].nf_instance_id = NULL;

        if (sess->amf_nf_id) {
            discovery_option = ogs_sbi_discovery_option_new();
            ogs_assert(discovery_option);
            ogs_sbi_discovery_option_set_target_nf_instance_id(discovery_option, sess->amf_nf_id);
        }

        if (smf_sbi_old_discover_and_send(
                OpenAPI_service_name_namf_mt, discovery_option,
                smf_namf_mt_build_enable_group_reachability_request,
                mbs_sess, NULL, 0, sess->amf_nf_id) != OGS_OK) {
            ogs_error("Failed to send Namf_MT_EnableGroupReachability to the AMF instance [%s]",
                    sess->amf_nf_id ? sess->amf_nf_id : "any");
            failures++;
        }
    }

    return failures;
}

int smf_sbi_send_mbs_multicast_n2_message_transfer(smf_mbs_sess_t *mbs_sess, OpenAPI_mbs_ngap_ie_type_e ngap_ie_type,
        bool area, const smf_mbs_flow_change_t *flows)
{
    const char *amf_ids[SMF_MBS_MAX_SHARED_AMFS];
    int num_of_amf, i, failures = 0;

    ogs_assert(mbs_sess);

    num_of_amf = smf_mbs_sess_shared_amf_instances(mbs_sess, amf_ids, OGS_ARRAY_SIZE(amf_ids));
    if (num_of_amf > (int)OGS_ARRAY_SIZE(amf_ids)) {
        ogs_error("MBS session mbsSessionRef[%s]: %d AMF instances hold shared delivery of it, the first %d are sent the "
                "N2MessageTransfer", mbs_sess->mbs_session_ref, num_of_amf, (int)OGS_ARRAY_SIZE(amf_ids));
        num_of_amf = OGS_ARRAY_SIZE(amf_ids);
    }

    for (i = 0; i < num_of_amf; i++) {
        smf_namf_n2_transfer_param_t param;
        ogs_sbi_discovery_option_t *discovery_option = NULL;

        memset(&param, 0, sizeof(param));
        param.ngap_ie_type = ngap_ie_type;
        param.amf_instance_id = amf_ids[i];
        param.area = area;
        param.flows = flows;

        /* the instance cached for the service is the AMF of an earlier call: the AMF of this entry is addressed by its
         * instance ID (TS 29.500 V19.7.1 clause 6.10.3.2, 3gpp-Sbi-Discovery-target-nf-instance-id) */
        if (mbs_sess->sbi.service_name_array[OpenAPI_service_name_namf_mbs_comm].nf_instance_id)
            ogs_free(mbs_sess->sbi.service_name_array[OpenAPI_service_name_namf_mbs_comm].nf_instance_id);
        mbs_sess->sbi.service_name_array[OpenAPI_service_name_namf_mbs_comm].nf_instance_id = NULL;

        discovery_option = ogs_sbi_discovery_option_new();
        ogs_assert(discovery_option);
        ogs_sbi_discovery_option_set_target_nf_instance_id(discovery_option, (char *)amf_ids[i]);

        if (smf_sbi_old_discover_and_send(
                OpenAPI_service_name_namf_mbs_comm, discovery_option,
                smf_namf_mbs_comm_build_n2_message_transfer, mbs_sess, NULL, 0, &param) != OGS_OK) {
            ogs_error("Failed to send Namf_MBSCommunication N2MessageTransfer to the AMF instance [%s]", amf_ids[i]);
            failures++;
        }
    }

    return failures;
}
