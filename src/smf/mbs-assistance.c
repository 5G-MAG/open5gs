/*
 * 5G-MAG Reference Tools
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
#include "mbs-assistance.h"

/* Whether the list of MBS Session IDs names the multicast MBS session by its TMGI: the MBS Service ID, then the MCC and the MNC as strings
 * (the entries of the OpenAPI list have them so); or by its SSM, when the session has one: an entry names a session by either.
 * Basis: 3GPP TS 29.571 V19.8.0, clause 5.9.4.1. */
static bool list_has_session(OpenAPI_list_t *mbs_session_id_list, const ogs_tmgi_t *tmgi)
{
    OpenAPI_lnode_t *node = NULL;
    char *mcc = NULL, *mnc = NULL;
    bool found = false;

    if (!mbs_session_id_list)
        return false;

    mcc = ogs_plmn_id_mcc_string(&tmgi->plmn_id);
    mnc = ogs_plmn_id_mnc_string(&tmgi->plmn_id);

    OpenAPI_list_for_each(mbs_session_id_list, node) {
        OpenAPI_mbs_session_id_t *session_id = node->data;

        if (!session_id)
            continue;

        if (session_id->tmgi && session_id->tmgi->mbs_service_id && session_id->tmgi->plmn_id &&
                strcmp(session_id->tmgi->mbs_service_id, tmgi->mbs_service_id) == 0 &&
                strcmp(session_id->tmgi->plmn_id->mcc, mcc) == 0 && strcmp(session_id->tmgi->plmn_id->mnc, mnc) == 0) {
            found = true;
            break;
        }

        /* the entry that names the session by its SSM: the session of that SSM is the one of the TMGI */
        if (session_id->ssm && session_id->ssm->source_ip_addr && session_id->ssm->dest_ip_addr) {
            ogs_ssm_t ssm;
            smf_mbs_sess_t *mbs_sess = NULL;

            memset(&ssm, 0, sizeof(ssm));
            if (!ogs_sbi_parse_ssm(&ssm, session_id->ssm))
                continue;
            mbs_sess = smf_mbs_sess_find_by_ssm(&ssm);
            if (mbs_sess && mbs_sess->tmgi && mbs_sess->tmgi->mbs_service_id &&
                    strcmp(mbs_sess->tmgi->mbs_service_id, tmgi->mbs_service_id) == 0 &&
                    memcmp(&mbs_sess->tmgi->plmn_id, &tmgi->plmn_id, sizeof(tmgi->plmn_id)) == 0) {
                found = true;
                break;
            }
        }
    }

    ogs_free(mcc);
    ogs_free(mnc);

    return found;
}

bool smf_ue_mbs_assistance_info(smf_ue_t *smf_ue, const ogs_tmgi_t *tmgi)
{
    ogs_assert(smf_ue);
    ogs_assert(tmgi);

    if (!smf_ue->mbs_subscription_data_valid || !smf_ue->mbs_subscription_data)
        return false;

    return list_has_session(smf_ue->mbs_subscription_data->ue_mbs_assistance_info, tmgi);
}

/* Whether the UE of the PDU session has MBS assistance information for the multicast MBS session */
static bool wanted_for(smf_sess_t *sess, const ogs_tmgi_t *tmgi)
{
    smf_ue_t *smf_ue = NULL;

    ogs_assert(sess);
    ogs_assert(tmgi);

    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    return smf_ue && smf_ue_mbs_assistance_info(smf_ue, tmgi);
}

/* The extension IE of the item is the MBS Assistance Information, ENUMERATED (true, ...), criticality ignore
 * (TS 38.413 V19.4.0, clauses 9.3.1.211, 9.3.1.212 and 9.3.1.263) */
void smf_mbs_assistance_to_setup_item(NGAP_MBSSessionSetupRequestItem_t *item, smf_sess_t *sess, const ogs_tmgi_t *tmgi)
{
    NGAP_ProtocolExtensionContainer_14713P217_t *container = NULL;
    NGAP_MBSSessionSetupRequestItem_ExtIEs_t *ext = NULL;

    ogs_assert(item);

    if (!wanted_for(sess, tmgi))
        return;

    container = CALLOC(1, sizeof(*container));
    ogs_assert(container);
    ext = CALLOC(1, sizeof(*ext));
    ogs_assert(ext);
    ASN_SEQUENCE_ADD(&container->list, ext);

    ext->id = NGAP_ProtocolIE_ID_id_MBS_AssistanceInformation;
    ext->criticality = NGAP_Criticality_ignore;
    ext->extensionValue.present = NGAP_MBSSessionSetupRequestItem_ExtIEs__extensionValue_PR_MBS_AssistanceInformation;
    ext->extensionValue.choice.MBS_AssistanceInformation = CALLOC(1, sizeof(NGAP_MBS_AssistanceInformation_t));
    ogs_assert(ext->extensionValue.choice.MBS_AssistanceInformation);
    *ext->extensionValue.choice.MBS_AssistanceInformation = NGAP_MBS_AssistanceInformation_true;

    item->iE_Extensions = (struct NGAP_ProtocolExtensionContainer *)container;
}

void smf_mbs_assistance_to_setup_or_modify_item(NGAP_MBSSessionSetuporModifyRequestItem_t *item, smf_sess_t *sess, const ogs_tmgi_t *tmgi)
{
    NGAP_ProtocolExtensionContainer_14713P218_t *container = NULL;
    NGAP_MBSSessionSetuporModifyRequestItem_ExtIEs_t *ext = NULL;

    ogs_assert(item);

    if (!wanted_for(sess, tmgi))
        return;

    container = CALLOC(1, sizeof(*container));
    ogs_assert(container);
    ext = CALLOC(1, sizeof(*ext));
    ogs_assert(ext);
    ASN_SEQUENCE_ADD(&container->list, ext);

    ext->id = NGAP_ProtocolIE_ID_id_MBS_AssistanceInformation;
    ext->criticality = NGAP_Criticality_ignore;
    ext->extensionValue.present = NGAP_MBSSessionSetuporModifyRequestItem_ExtIEs__extensionValue_PR_MBS_AssistanceInformation;
    ext->extensionValue.choice.MBS_AssistanceInformation = CALLOC(1, sizeof(NGAP_MBS_AssistanceInformation_t));
    ogs_assert(ext->extensionValue.choice.MBS_AssistanceInformation);
    *ext->extensionValue.choice.MBS_AssistanceInformation = NGAP_MBS_AssistanceInformation_true;

    item->iE_Extensions = (struct NGAP_ProtocolExtensionContainer *)container;
}
