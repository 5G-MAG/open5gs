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

/* See this file's own header (test-only-mbs-join.h) for what this is, why it
 * exists, and why it MUST NOT be used outside test/development. */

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
        /* TS 23.247 cl.7.2.1.3 step 2's own MB-SMF-discovery path is not
         * implemented by this SMF (matching gsm-handler.c's own identical
         * "no MBS Session Context found" outcome for a real join) -- a
         * real, expected outcome if the configured test-only TMGI does not
         * match any MBS Session Context this SMF currently holds, not a
         * fault. */
        ogs_warn("[%s:%d] TEST-ONLY multicast join trigger: no MBS Session "
                "Context found for TMGI [MBS Service ID:%s], not firing",
                smf_ue->supi, sess->psi, tmgi->mbs_service_id);
        return NULL;
    }

    /* TS 23.247 V18.8.0 cl.7.2.1.3 step 4's own authorization check, run for
     * real -- never bypassed. See smf_ue_mbs_join_authorized()'s own comment
     * (mbs-join.h) for the verbatim citation and this authorization path's
     * own recorded scope (proactive UDM fetch only). A rejection here is a
     * real, expected outcome (e.g. no UDM subscription data was ever cached
     * for this UE), not a fault -- there is no real join request to reject a
     * response to, so nothing is sent back, matching this file's own header
     * comment. */
    if (!smf_ue_mbs_join_authorized(smf_ue, tmgi, mbs_sess->ssm, mbs_sess->any_ue_ind)) {
        ogs_warn("[%s:%d] TEST-ONLY multicast join trigger: MBS Session[%d] "
                "join REJECTED, not authorized (TS 23.247 cl.7.2.1.3 step 4)",
                smf_ue->supi, sess->psi, mbs_sess->index);
        return NULL;
    }

    smf_mbs_sess_add_joined_ue(mbs_sess, sess->id);

    mcc = ogs_plmn_id_mcc_string(&tmgi->plmn_id);
    mnc = ogs_plmn_id_mnc_string(&tmgi->plmn_id);
    /* ogs_warn, matching srsRAN_Project_mbs's own test_only_multicast_g_rnti
     * bridge posture (test_only_multicast_g_rnti_bridge.cpp,
     * test_only_multicast_g_rnti_join_reconfig.cpp): warn loudly whenever
     * the non-standard path actually activates, not merely at config-parse
     * time. */
    ogs_warn("[%s:%d] TEST-ONLY, NON-STANDARD TRIGGER: synthetic multicast "
            "join fired for TMGI [MBS Service ID:%s,MCC:%s,MNC:%s], MBS "
            "Session[%d] -- substitutes for a real UE-originated NAS join "
            "request (TS 23.247 cl.7.2.1.3 step 1) this project cannot yet "
            "send; see this file's own header for what this is",
            smf_ue->supi, sess->psi, tmgi->mbs_service_id, mcc, mnc,
            mbs_sess->index);
    ogs_free(mcc);
    ogs_free(mnc);

    /* One synthetic "multicast MBS session information" entry
     * (smf_mbs_nas_session_info_t, mbs-nas.h -- the real struct a parsed NAS
     * message would also produce, reused here rather than inventing a
     * parallel one), fed to the same real NGAP transfer builder slices 3/5
     * of this item already built and already exercise via
     * mbs-join-relay-test.c. recognized/mbs_sess_found are both set true
     * directly (not via smf_mbs_nas_parse_requested_mbs_container()'s own
     * parsing, and not via gsm-handler.c's own correlation loop) because
     * this function has already done, above, exactly what those two steps
     * establish for a real message: a syntactically-valid TMGI+JOIN
     * (recognized) naming a TMGI this SMF holds a live MBS Session Context
     * for (mbs_sess_found). */
    memset(&info, 0, sizeof(info));
    info.recognized = true;
    info.operation = SMF_MBS_NAS_OPERATION_JOIN;
    info.mbs_sess_found = true;
    info.accepted = true;
    info.tmgi = *tmgi;

    ogs_list_init(&mbs_list);
    ogs_list_add(&mbs_list, &info.lnode);

    n2smbuf = ngap_build_pdu_session_resource_modify_request_transfer(
            sess, false, &mbs_list);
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
        return; /* Unconfigured (the default): no-op, behaviour unchanged
                  * from before this bridge existed. */

    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);

    /* TS 23.247 cl.7.2.1.3 step 2's own real correlation
     * (smf_mbs_sess_find_by_tmgi(), src/smf/context.c) -- identical lookup
     * gsm-handler.c's own correlation loop already uses for a real parsed
     * join, run here against the configured test-only TMGI instead. */
    mbs_sess = smf_mbs_sess_find_by_tmgi(smf_self()->test_only_mbs_join_tmgi);

    n2smbuf = test_only_mbs_join_decide(
            sess, smf_ue, smf_self()->test_only_mbs_join_tmgi, mbs_sess);
    if (!n2smbuf)
        return; /* Already logged inside test_only_mbs_join_decide() why. */

    /* Same minimal N1 content slice 3 already chose for the real MBS-only
     * join relay (gsm-handler.c's own MBS-only response branch): a PDU
     * Session Modification Command with no QoS rule/flow description
     * changes at all. Reasoning on whether this is appropriate to send to
     * whatever real UE this PDU session belongs to (this file's own header
     * requires this be stated explicitly, not silently assumed): yes --
     * this content carries zero MBS-specific NAS IEs (all MBS content for
     * this item lives in the N2/NGAP layer, not N1/NAS), so it is
     * byte-for-byte the same content the real, standards-compliant MBS-only
     * join-relay path already sends for a genuine join. A UE with no
     * multicast join support at all (every UE in this project, today) sees
     * an ordinary, content-free PDU Session Modification Command it already
     * knows how to ACK -- unlike srsRAN_Project_mbs's own
     * test_only_multicast_g_rnti bridge, which does deliver a non-standard
     * value inside otherwise-real RRC signalling (relying on the UE simply
     * not acting on RRC fields it does not recognise), this trigger sends
     * nothing to the UE beyond what production code already sends for a
     * real join. */
    n1smbuf = gsm_build_pdu_session_modification_command(sess, 0, 0);
    ogs_assert(n1smbuf);

    memset(&param, 0, sizeof(param));
    param.state = SMF_TEST_ONLY_MBS_JOIN_TRIGGER;
    param.n1smbuf = n1smbuf;
    param.n2smbuf = n2smbuf;

    smf_namf_comm_send_n1_n2_message_transfer(sess, NULL, &param);
}
