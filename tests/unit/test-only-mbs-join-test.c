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

#include "ogs-ngap.h"
#include "core/abts.h"

#include "test-only-mbs-join.h"
#include "mbs-join.h"
#include "mbs-ctxcons.h"
#include "namf-build.h"

/*
 * This suite exercises the real test_only_mbs_join_decide() -- the
 * decision-and-build half of the test-only trigger (src/smf/
 * test-only-mbs-join.c), factored out specifically so it is testable without
 * a live SBI/PFCP stack. It does NOT exercise test_only_mbs_join_trigger()
 * itself: that function additionally calls smf_ue_find_by_id()/
 * smf_mbs_sess_find_by_tmgi() (src/smf/context.c) and gsm_build_pdu_session_
 * modification_command() (src/smf/gsm-build.c) to build the N1 content, and
 * smf_namf_comm_send_n1_n2_message_transfer() (src/smf/sbi-path.c) to
 * actually send -- none of which this test binary links (see mbs-join-
 * relay-test.c's own comment on why: pulling in context.c's/gsm-build.c's/
 * sbi-path.c's full config/pool/SBI machinery would be disproportionate
 * scaffolding for what this suite needs). test-only-mbs-join.c is still
 * linked whole (an object file is pulled in whole, not function-by-function,
 * same constraint mbs-join-relay-test.c's own comment already documents for
 * ngap-build.c), so the four link-only stubs below exist purely to satisfy
 * the linker for test_only_mbs_join_trigger()'s own body -- never exercised
 * by any test in this file.
 */
smf_ue_t *smf_ue_find_by_id(ogs_pool_id_t id)
{
    return NULL;
}
smf_mbs_sess_t *smf_mbs_sess_find_by_tmgi(ogs_tmgi_t *tmgi_to_find)
{
    return NULL;
}
smf_mbs_sess_t *smf_mbs_sess_find_by_tmgi_and_area(ogs_tmgi_t *tmgi_to_find, bool has_area_session_id, int area_session_id)
{
    return NULL;
}
smf_mbs_sess_t *smf_mbs_sess_next_part(const smf_mbs_sess_t *mbs_sess, smf_mbs_sess_t *part)
{
    return NULL;
}
/* ngap-build.c and mbs-assistance.c, linked whole too, look up the sessions that the SMF holds (by SSM) and the contexts of the sessions of
 * another MB-SMF that it consumes: none here */
smf_mbs_sess_t *smf_mbs_sess_find_by_ssm(const ogs_ssm_t *ssm)
{
    return NULL;
}
smf_mbs_ctx_cons_t *smf_mbs_ctx_cons_first(void)
{
    return NULL;
}
smf_mbs_ctx_cons_t *smf_mbs_ctx_cons_find_by_tmgi(const ogs_tmgi_t *tmgi)
{
    return NULL;
}
/* mbs-join.c tells the charging of the PDU session, if there is one, of the joins and the leaves: it looks the PDU session up */
smf_sess_t *smf_sess_find_by_id(ogs_pool_id_t id)
{
    return NULL;
}
smf_mbs_ctx_cons_t *smf_mbs_ctx_cons_next(const smf_mbs_ctx_cons_t *cons)
{
    return NULL;
}
bool smf_mbs_ctx_cons_joined_area(const ogs_tmgi_t *tmgi, ogs_pool_id_t sess_id, uint16_t *area_session_id)
{
    return false;
}
bool smf_mbs_ctx_cons_is_ready(const smf_mbs_ctx_cons_t *cons)
{
    return false;
}
bool smf_mbs_ctx_cons_has_joined_ue(const smf_mbs_ctx_cons_t *cons, ogs_pool_id_t sess_id)
{
    return false;
}
ogs_pkbuf_t *gsm_build_pdu_session_modification_command(
        smf_sess_t *sess,
        uint8_t qos_rule_code, uint8_t qos_flow_description_code)
{
    return NULL;
}
void smf_namf_comm_send_n1_n2_message_transfer(
        smf_sess_t *sess, smf_n1_n2_message_transfer_param_t *param)
{
}

/* Decode `pkbuf` and hand back the one IE matching `id`, or NULL if absent --
 * identical shape to mbs-join-relay-test.c's own find_ie(), duplicated here
 * rather than shared (that file's own copy is static). */
static NGAP_PDUSessionResourceModifyRequestTransferIEs_t *find_ie(
        abts_case *tc, NGAP_PDUSessionResourceModifyRequestTransfer_t *message,
        NGAP_ProtocolIE_ID_t id)
{
    int i;
    NGAP_PDUSessionResourceModifyRequestTransferIEs_t *found = NULL;

    for (i = 0; i < OGS_ASN_LIST_COUNT(message->protocolIEs); i++) {
        NGAP_PDUSessionResourceModifyRequestTransferIEs_t *ie =
            OGS_ASN_LIST_GET(message->protocolIEs, i);

        if (ie->id == id) {
            ABTS_PTR_EQUAL(tc, NULL, found); /* at most one per id */
            found = ie;
        }
    }

    return found;
}

static smf_sess_t *make_sess(ogs_pool_id_t id)
{
    smf_sess_t *sess = ogs_calloc(1, sizeof(*sess));
    ogs_assert(sess);
    ogs_list_init(&sess->qos_flow_to_modify_list);
    sess->id = id;
    sess->psi = 5;
    return sess;
}

static void free_sess(smf_sess_t *sess)
{
    ogs_free(sess);
}

static smf_ue_t *make_smf_ue(void)
{
    smf_ue_t *smf_ue = ogs_calloc(1, sizeof(*smf_ue));
    ogs_assert(smf_ue);
    smf_ue->supi = (char *)"imsi-999700000000001";
    return smf_ue;
}

static void free_smf_ue(smf_ue_t *smf_ue)
{
    if (smf_ue->mbs_subscription_data)
        OpenAPI_mbs_subscription_data_free(smf_ue->mbs_subscription_data);
    ogs_free(smf_ue);
}

static smf_mbs_sess_t *make_mbs_sess(uint32_t index, bool any_ue_ind)
{
    smf_mbs_sess_t *mbs_sess = ogs_calloc(1, sizeof(*mbs_sess));
    ogs_assert(mbs_sess);
    ogs_list_init(&mbs_sess->joined_sess_list);
    mbs_sess->index = index;
    mbs_sess->any_ue_ind = any_ue_ind;
    return mbs_sess;
}

static void free_mbs_sess(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_join_t *join = NULL, *next = NULL;
    ogs_list_for_each_safe(&mbs_sess->joined_sess_list, next, join)
        ogs_free(join);
    ogs_free(mbs_sess);
}

/* mcc/mnc match this suite's own test PLMN convention (mbs-join-test.c's own
 * make_tmgi()). */
static ogs_tmgi_t make_tmgi(const char *mbs_service_id)
{
    ogs_tmgi_t tmgi;

    memset(&tmgi, 0, sizeof(tmgi));
    tmgi.mbs_service_id = (char *)mbs_service_id;
    ogs_plmn_id_build(&tmgi.plmn_id, 310, 14, 2);

    return tmgi;
}

static void add_session_id(
        OpenAPI_list_t *list, const char *mbs_service_id)
{
    OpenAPI_plmn_id_t *plmn_id = OpenAPI_plmn_id_create(
            ogs_strdup("310"), ogs_strdup("14"));
    OpenAPI_tmgi_t *tmgi = OpenAPI_tmgi_create(
            ogs_strdup(mbs_service_id), plmn_id);
    OpenAPI_mbs_session_id_t *session_id =
        OpenAPI_mbs_session_id_create(tmgi, NULL, NULL);

    OpenAPI_list_add(list, session_id);
}

static OpenAPI_mbs_subscription_data_t *make_subscription_data(
        bool mbs_allowed, const char *allowed_mbs_service_id)
{
    OpenAPI_list_t *mbs_session_id_list = OpenAPI_list_create();

    if (allowed_mbs_service_id)
        add_session_id(mbs_session_id_list, allowed_mbs_service_id);

    return OpenAPI_mbs_subscription_data_create(
            true /* is_mbs_allowed */, mbs_allowed ? 1 : 0,
            mbs_session_id_list, NULL /* ue_mbs_assistance_info, not read by the join authorization */);
}

/* (a) TMGI found (mbs_sess non-NULL) + authorized (cached, allowed,
 * TMGI in the allowed list) -> joined for real, and the returned N2 content
 * decodes to exactly one MBS Session Setup or Modify Request List entry
 * carrying the same TMGI. */
static void test_only_mbs_join_test1_found_and_authorized(
        abts_case *tc, void *data)
{
    smf_sess_t *sess = make_sess(42);
    smf_ue_t *smf_ue = make_smf_ue();
    smf_mbs_sess_t *mbs_sess = make_mbs_sess(7, false);
    ogs_tmgi_t tmgi = make_tmgi("0A1B2C");
    ogs_pkbuf_t *n2smbuf = NULL;
    NGAP_PDUSessionResourceModifyRequestTransfer_t message;
    NGAP_PDUSessionResourceModifyRequestTransferIEs_t *ie = NULL;
    NGAP_MBSSessionSetuporModifyRequestItem_t *item = NULL;
    ogs_tmgi_t decoded;
    int rv;

    smf_ue->mbs_subscription_data = make_subscription_data(true, "0A1B2C");
    smf_ue->mbs_subscription_data_valid = true;

    ABTS_INT_EQUAL(tc, 0, smf_mbs_sess_num_joined_ues(mbs_sess));

    n2smbuf = test_only_mbs_join_decide(sess, smf_ue, &tmgi, mbs_sess);
    ABTS_PTR_NOTNULL(tc, n2smbuf);

    ABTS_INT_EQUAL(tc, 1, smf_mbs_sess_num_joined_ues(mbs_sess));

    memset(&message, 0, sizeof(message));
    rv = ogs_asn_decode(&asn_DEF_NGAP_PDUSessionResourceModifyRequestTransfer,
            &message, sizeof(message), n2smbuf);
    ABTS_INT_EQUAL(tc, OGS_OK, rv);

    ie = find_ie(tc, &message,
            NGAP_ProtocolIE_ID_id_MBSSessionSetuporModifyRequestList);
    ABTS_PTR_NOTNULL(tc, ie);
    ABTS_INT_EQUAL(tc, 1,
            ie->value.choice.MBSSessionSetuporModifyRequestList->list.count);

    item = ie->value.choice.MBSSessionSetuporModifyRequestList->list.array[0];
    ABTS_PTR_NOTNULL(tc, item);

    memset(&decoded, 0, sizeof(decoded));
    ogs_ngap_ASN_to_5gs_tmgi(&item->mBS_SessionID->tMGI, &decoded);
    ABTS_STR_EQUAL(tc, "0A1B2C", decoded.mbs_service_id);
    ogs_free(decoded.mbs_service_id);

    ogs_asn_free(&asn_DEF_NGAP_PDUSessionResourceModifyRequestTransfer,
            &message);
    ogs_pkbuf_free(n2smbuf);

    free_mbs_sess(mbs_sess);
    free_smf_ue(smf_ue);
    free_sess(sess);
}

/* (b) TMGI not found (mbs_sess NULL, matching smf_mbs_sess_find_by_tmgi()
 * finding no live MBS Session Context) -> nothing happens: no content
 * built, nothing to join. */
static void test_only_mbs_join_test2_not_found(abts_case *tc, void *data)
{
    smf_sess_t *sess = make_sess(1);
    smf_ue_t *smf_ue = make_smf_ue();
    ogs_tmgi_t tmgi = make_tmgi("999999");
    ogs_pkbuf_t *n2smbuf = NULL;

    smf_ue->mbs_subscription_data = make_subscription_data(true, "999999");
    smf_ue->mbs_subscription_data_valid = true;

    n2smbuf = test_only_mbs_join_decide(sess, smf_ue, &tmgi, NULL);
    ABTS_PTR_EQUAL(tc, NULL, n2smbuf);

    free_smf_ue(smf_ue);
    free_sess(sess);
}

/* (c) TMGI found but not authorized (no cached UDM subscription data at
 * all -- TS 23.247 cl.7.2.1.3 step 4's own reject case,
 * smf_ue_mbs_join_authorized() run for real, never bypassed) -> nothing
 * happens: no content built, and the join is not added. */
static void test_only_mbs_join_test3_not_authorized(
        abts_case *tc, void *data)
{
    smf_sess_t *sess = make_sess(2);
    smf_ue_t *smf_ue = make_smf_ue();
    smf_mbs_sess_t *mbs_sess = make_mbs_sess(9, false);
    ogs_tmgi_t tmgi = make_tmgi("111111");
    ogs_pkbuf_t *n2smbuf = NULL;

    ABTS_TRUE(tc, !smf_ue->mbs_subscription_data_valid);

    n2smbuf = test_only_mbs_join_decide(sess, smf_ue, &tmgi, mbs_sess);
    ABTS_PTR_EQUAL(tc, NULL, n2smbuf);

    ABTS_INT_EQUAL(tc, 0, smf_mbs_sess_num_joined_ues(mbs_sess));

    free_mbs_sess(mbs_sess);
    free_smf_ue(smf_ue);
    free_sess(sess);
}

abts_suite *test_test_only_mbs_join(abts_suite *suite)
{
    suite = ADD_SUITE(suite)

    abts_run_test(suite, test_only_mbs_join_test1_found_and_authorized, NULL);
    abts_run_test(suite, test_only_mbs_join_test2_not_found, NULL);
    abts_run_test(suite, test_only_mbs_join_test3_not_authorized, NULL);

    return suite;
}
