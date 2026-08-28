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

#ifndef SMF_TEST_ONLY_MBS_JOIN_H
#define SMF_TEST_ONLY_MBS_JOIN_H

/* TEST-ONLY, NON-STANDARD BRIDGE. NOT part of any 3GPP-defined mechanism. NOT
 * an implementation of TS 23.247 cl.7.2.1.3 step 1's UE-originated multicast
 * join NAS message. MUST NOT be used outside test/development.
 *
 * Raised by: Standards2Deployments/projects/rt-mbs/
 * MULTICAST-IMPLEMENTATION-PLAN-2026-08-24.md, "4. Item 10 scope and
 * non-goals", item (e): "a test-only, honestly-labelled synthetic trigger,
 * since no UE in this project can send the real NAS message this item's own
 * step 1 needs". Mirrors, not duplicates, srsRAN_Project_mbs's own
 * test_only_multicast_g_rnti bridge (lib/cu_cp/routines/
 * test_only_multicast_g_rnti_bridge.{h,cpp},
 * test_only_multicast_g_rnti_join_reconfig.{h,cpp}): a config-driven,
 * clearly test_only_-prefixed, default-off substitute for the one input a
 * real chain cannot currently produce (there: an F1AP RNTI-delivery gap;
 * here: a real UE-originated NAS join), with every step downstream of the
 * substitution left as real, standards-compliant code.
 *
 * This file exists purely to let an operator-configured TMGI
 * (smf.test_only_mbs_join.tmgi, smf_context_t.test_only_mbs_join_tmgi,
 * src/smf/context.h) drive the already-real, already-built pipeline slices
 * 1-5 of this item constructed (smf_mbs_sess_find_by_tmgi() correlation,
 * smf_ue_mbs_join_authorized() UDM-based authorization,
 * smf_mbs_sess_add_joined_ue() join-state tracking,
 * ngap_build_pdu_session_resource_modify_request_transfer() N2 content), so
 * a live test run (real gNB + AMF/SMF, no UE-side multicast support needed)
 * can exercise that pipeline end to end without the real NAS trigger this
 * project's own UE fork (srsRAN_4G_mbs) cannot yet send.
 */

#include "context.h"
#include "mbs-nas.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Decide whether the test-only synthetic join trigger would fire for
 * `tmgi`, and if so, build the real N2 SM info content
 * (ngap_build_pdu_session_resource_modify_request_transfer()) it would
 * carry -- correlate, authorize (for real, via smf_ue_mbs_join_authorized(),
 * never bypassed), and track the join (smf_mbs_sess_add_joined_ue()).
 *
 * Factored out of test_only_mbs_join_trigger() so this decision-and-build
 * logic is unit-testable without a live SBI/PFCP stack
 * (tests/unit/test-only-mbs-join-test.c): unlike test_only_mbs_join_trigger(),
 * this function does not resolve `mbs_sess` itself (the caller has already
 * called smf_mbs_sess_find_by_tmgi(), or passed NULL for "not found") and
 * does not send anything -- only test_only_mbs_join_trigger() does.
 *
 * `mbs_sess`: the live MBS Session Context matching `tmgi`, or NULL if none
 * was found -- a real, expected outcome (this SMF may not hold an MBS
 * Session Context for the configured TMGI), not a fault.
 *
 * Returns NULL, having done nothing else, if `mbs_sess` is NULL or if
 * smf_ue_mbs_join_authorized() rejects the join (both cases logged at
 * ogs_warn). On success: adds the join for real, logs the TEST-ONLY
 * activation at ogs_warn (matching srsRAN_Project_mbs's own
 * test_only_multicast_g_rnti bridge posture of warning loudly whenever the
 * non-standard path actually activates), and returns a real N2 SM info
 * transfer the caller owns (ogs_pkbuf_free(), or hand it to
 * smf_namf_comm_send_n1_n2_message_transfer(), which takes ownership). */
ogs_pkbuf_t *test_only_mbs_join_decide(
        smf_sess_t *sess, smf_ue_t *smf_ue,
        ogs_tmgi_t *tmgi, smf_mbs_sess_t *mbs_sess);

/* TEST-ONLY, NON-STANDARD BRIDGE (see this file's own top-of-file comment):
 * substitutes for the real UE-originated NAS join request no UE in this
 * project can currently send (TS 23.247 cl.7.2.1.3 step 1), driving the real
 * pipeline (see test_only_mbs_join_decide()) from smf_self()->
 * test_only_mbs_join_tmgi instead of a parsed NAS message. No-ops if that
 * config key is unset (the default, smf_context_t.test_only_mbs_join_tmgi
 * NULL) -- behaviour unchanged from before this bridge existed.
 *
 * MUST be called at most once per PDU session -- see
 * smf_sess_t.test_only_mbs_join_fired and its one call site,
 * smf_gsm_state_wait_pfcp_establishment() (src/smf/gsm-sm.c), for why and
 * where the once-per-session guard lives. */
void test_only_mbs_join_trigger(smf_sess_t *sess);

#ifdef __cplusplus
}
#endif

#endif /* SMF_TEST_ONLY_MBS_JOIN_H */
