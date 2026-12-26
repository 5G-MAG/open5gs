/*
 * Copyright (C) 2019-2023 by Sukchan Lee <acetcom@gmail.com>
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

/* TEST-ONLY: see test-only-mbs-join.h */

#include "test-only-mbs-join.h"
#include "mbs-join.h"
#include "ngap-build.h"
#include "gsm-build.h"
#include "sbi-path.h"

ogs_pkbuf_t *test_only_mbs_join_decide(
        smf_sess_t *sess, smf_ue_t *smf_ue,
        ogs_tmgi_t *tmgi, smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_nas_session_info_t info;
    ogs_list_t mbs_list;
    ogs_pkbuf_t *n2smbuf = NULL;
    char *mcc = NULL, *mnc = NULL;

    ogs_assert(sess);
    ogs_assert(smf_ue);
    ogs_assert(tmgi);

    if (!mbs_sess) {
        ogs_warn("[%s:%d] TEST-ONLY multicast join trigger: no MBS Session "
                "Context found for TMGI [MBS Service ID:%s], not firing",
                smf_ue->supi, sess->psi, tmgi->mbs_service_id);
        return NULL;
    }

    if (!smf_ue_mbs_join_authorized(smf_ue, tmgi, mbs_sess->ssm, mbs_sess->any_ue_ind)) {
        ogs_warn("[%s:%d] TEST-ONLY multicast join trigger: MBS Session[%d] "
                "join REJECTED, not authorized (TS 23.247 cl.7.2.1.3 step 4)",
                smf_ue->supi, sess->psi, mbs_sess->index);
        return NULL;
    }

    smf_mbs_sess_add_joined_ue(mbs_sess, sess->id);

    mcc = ogs_plmn_id_mcc_string(&tmgi->plmn_id);
    mnc = ogs_plmn_id_mnc_string(&tmgi->plmn_id);
    ogs_warn("[%s:%d] TEST-ONLY, NON-STANDARD TRIGGER: synthetic multicast "
            "join of TMGI [MBS Service ID:%s,MCC:%s,MNC:%s], MBS "
            "Session[%d], without a request of the UE",
            smf_ue->supi, sess->psi, tmgi->mbs_service_id, mcc, mnc,
            mbs_sess->index);
    ogs_free(mcc);
    ogs_free(mnc);

    /* What a join request that names this TMGI gives once it is parsed and correlated with the MBS session, which the
     * code above has done here */
    memset(&info, 0, sizeof(info));
    info.recognized = true;
    info.operation = SMF_MBS_NAS_OPERATION_JOIN;
    info.mbs_sess_found = true;
    info.accepted = true;
    info.tmgi = *tmgi;

    ogs_list_init(&mbs_list);
    ogs_list_add(&mbs_list, &info.lnode);

    n2smbuf = ngap_build_pdu_session_resource_modify_request_transfer_mbs(sess, &mbs_list);
    ogs_assert(n2smbuf);

    return n2smbuf;
}

void test_only_mbs_join_trigger(smf_sess_t *sess)
{
    smf_ue_t *smf_ue = NULL;
    smf_mbs_sess_t *mbs_sess = NULL;
    ogs_pkbuf_t *n1smbuf = NULL, *n2smbuf = NULL;
    smf_n1_n2_message_transfer_param_t param;

    ogs_assert(sess);

    if (!smf_self()->test_only_mbs_join_tmgi)
        return;

    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);

    mbs_sess = smf_mbs_sess_find_by_tmgi(smf_self()->test_only_mbs_join_tmgi);

    n2smbuf = test_only_mbs_join_decide(
            sess, smf_ue, smf_self()->test_only_mbs_join_tmgi, mbs_sess);
    if (!n2smbuf)
        return;

    /* The PDU Session Modification Command of a join has no QoS rules or QoS flow descriptions, and here no Received
     * MBS container either: the UE has not asked for a join. It gets a command that changes nothing, which it can
     * acknowledge. */
    n1smbuf = gsm_build_pdu_session_modification_command(sess, 0, 0);
    ogs_assert(n1smbuf);

    memset(&param, 0, sizeof(param));
    param.state = SMF_TEST_ONLY_MBS_JOIN_TRIGGER;
    param.n1smbuf = n1smbuf;
    param.n2smbuf = n2smbuf;

    smf_namf_comm_send_n1_n2_message_transfer(sess, NULL, &param);
}
