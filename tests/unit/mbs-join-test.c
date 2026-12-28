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

#include "core/abts.h"

#include "mbs-join.h"
#include "mbs-activity.h"
#include "mbs-subsc-copy.h"

/* src/smf/context.h redefines OGS_LOG_DOMAIN to __smf_log_domain (normally
 * defined and installed by smf_context_init(), src/smf/context.c), so every
 * ogs_warn()/ogs_error() call inside mbs-join.c resolves through it. This
 * test binary does not link context.c (see the comment above make_mbs_sess()
 * for why), so this is this binary's own instance of that storage --
 * installed by abts-main.c's own ogs_log_install_domain() call, alongside
 * every other module's log domain that file already installs the same way. */
int __smf_log_domain;

/* That of mbs-subsc-copy.c, which is not linked either: here no MBS session is the copy of one of another MB-SMF */
void smf_mbs_context_copy_joins_changed(smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess && !mbs_sess->context_copy_id);
}

/* That of mbs-activity.c, which is not linked either: no MB-UPF forwards the data of an MBS session here */
void smf_mbs_sess_smfs_changed(smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);
}

/*
 * These tests exercise the real smf_mbs_sess_add_joined_ue()/
 * smf_mbs_sess_remove_joined_ue()/smf_mbs_sess_num_joined_ues() (mbs-join.c)
 * against a real smf_mbs_sess_t struct -- but built with a bare ogs_calloc()
 * and a manual ogs_list_init() of just the one field these functions touch
 * (joined_sess_list), not via smf_mbs_sess_create() (src/smf/context.c).
 * smf_mbs_sess_create() requires a running smf_context_init() (SBI/PFCP/UDM
 * pools, ogs_app()/ogs_global_conf() config state) that this unit test
 * binary does not set up and that no existing test in this suite sets up
 * either -- pulling that in for this one field would be disproportionate
 * scaffolding for what these two functions actually need. The functions
 * under test never touch any other field of smf_mbs_sess_t, so this is a
 * faithful test of their real behaviour, not a stand-in.
 */

static smf_mbs_sess_t *make_mbs_sess(void)
{
    smf_mbs_sess_t *mbs_sess = ogs_calloc(1, sizeof(*mbs_sess));
    ogs_assert(mbs_sess);

    ogs_list_init(&mbs_sess->joined_sess_list);

    return mbs_sess;
}

static void free_mbs_sess(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_join_t *join = NULL, *next = NULL;

    ogs_list_for_each_safe(&mbs_sess->joined_sess_list, next, join)
        ogs_free(join);

    ogs_free(mbs_sess);
}

/* (a) adding one join is recorded, and counted. */
static void mbs_join_test1_add(abts_case *tc, void *data)
{
    smf_mbs_sess_t *mbs_sess = make_mbs_sess();

    ABTS_INT_EQUAL(tc, 0, smf_mbs_sess_num_joined_ues(mbs_sess));

    ABTS_TRUE(tc, smf_mbs_sess_add_joined_ue(mbs_sess, 1));
    ABTS_INT_EQUAL(tc, 1, smf_mbs_sess_num_joined_ues(mbs_sess));

    free_mbs_sess(mbs_sess);
}

/* (b) adding the identical join twice does not double-count. */
static void mbs_join_test2_add_duplicate(abts_case *tc, void *data)
{
    smf_mbs_sess_t *mbs_sess = make_mbs_sess();

    ABTS_TRUE(tc, smf_mbs_sess_add_joined_ue(mbs_sess, 7));
    ABTS_TRUE(tc, smf_mbs_sess_add_joined_ue(mbs_sess, 7));
    ABTS_INT_EQUAL(tc, 1, smf_mbs_sess_num_joined_ues(mbs_sess));

    free_mbs_sess(mbs_sess);
}

/* (c) two distinct joins are both recorded. */
static void mbs_join_test3_add_two_distinct(abts_case *tc, void *data)
{
    smf_mbs_sess_t *mbs_sess = make_mbs_sess();

    ABTS_TRUE(tc, smf_mbs_sess_add_joined_ue(mbs_sess, 1));
    ABTS_TRUE(tc, smf_mbs_sess_add_joined_ue(mbs_sess, 2));
    ABTS_INT_EQUAL(tc, 2, smf_mbs_sess_num_joined_ues(mbs_sess));

    free_mbs_sess(mbs_sess);
}

/* (d) removing a joined UE succeeds and decrements the count. */
static void mbs_join_test4_remove(abts_case *tc, void *data)
{
    smf_mbs_sess_t *mbs_sess = make_mbs_sess();

    ABTS_TRUE(tc, smf_mbs_sess_add_joined_ue(mbs_sess, 1));
    ABTS_TRUE(tc, smf_mbs_sess_add_joined_ue(mbs_sess, 2));

    ABTS_TRUE(tc, smf_mbs_sess_remove_joined_ue(mbs_sess, 1));
    ABTS_INT_EQUAL(tc, 1, smf_mbs_sess_num_joined_ues(mbs_sess));

    free_mbs_sess(mbs_sess);
}

/* (e) removing a UE that was never joined returns false, does not crash,
 * and leaves the existing join-state untouched (a spec-legal ordering, not
 * a bug -- see mbs-join.c's own comment). */
static void mbs_join_test5_remove_never_joined(abts_case *tc, void *data)
{
    smf_mbs_sess_t *mbs_sess = make_mbs_sess();

    ABTS_TRUE(tc, smf_mbs_sess_add_joined_ue(mbs_sess, 1));

    ABTS_TRUE(tc, !smf_mbs_sess_remove_joined_ue(mbs_sess, 99));
    ABTS_INT_EQUAL(tc, 1, smf_mbs_sess_num_joined_ues(mbs_sess));

    /* Also confirmed on a session with no joins recorded at all. */
    {
        smf_mbs_sess_t *empty_sess = make_mbs_sess();
        ABTS_TRUE(tc, !smf_mbs_sess_remove_joined_ue(empty_sess, 1));
        ABTS_INT_EQUAL(tc, 0, smf_mbs_sess_num_joined_ues(empty_sess));
        free_mbs_sess(empty_sess);
    }

    free_mbs_sess(mbs_sess);
}

/* (f) remove-then-re-add the same id is accepted again (not treated as a
 * stale duplicate once it has actually been removed). */
static void mbs_join_test6_remove_then_readd(abts_case *tc, void *data)
{
    smf_mbs_sess_t *mbs_sess = make_mbs_sess();

    ABTS_TRUE(tc, smf_mbs_sess_add_joined_ue(mbs_sess, 5));
    ABTS_TRUE(tc, smf_mbs_sess_remove_joined_ue(mbs_sess, 5));
    ABTS_INT_EQUAL(tc, 0, smf_mbs_sess_num_joined_ues(mbs_sess));

    ABTS_TRUE(tc, smf_mbs_sess_add_joined_ue(mbs_sess, 5));
    ABTS_INT_EQUAL(tc, 1, smf_mbs_sess_num_joined_ues(mbs_sess));

    free_mbs_sess(mbs_sess);
}

/*
 * smf_ue_mbs_join_authorized() tests (TS 23.247 V18.8.0 cl.7.2.1.3 step 4).
 *
 * smf_ue_t is built the same minimal way as make_mbs_sess() above (bare
 * ogs_calloc(), no smf_context_init()) -- the function under test only
 * reads smf_ue->mbs_subscription_data/mbs_subscription_data_valid, never
 * any other smf_ue_t field. The cached OpenAPI_mbs_subscription_data_t
 * itself is built via its own real generated constructors
 * (OpenAPI_*_create()/OpenAPI_list_*()), which allocate independently of
 * smf_context_init() too, then torn down via the real
 * OpenAPI_mbs_subscription_data_free() (a deep free, confirmed by reading
 * mbs_subscription_data.c: it frees every list entry and the list itself).
 */

static smf_ue_t *make_smf_ue(void)
{
    smf_ue_t *smf_ue = ogs_calloc(1, sizeof(*smf_ue));
    ogs_assert(smf_ue);
    return smf_ue;
}

static void free_smf_ue(smf_ue_t *smf_ue)
{
    if (smf_ue->mbs_subscription_data)
        OpenAPI_mbs_subscription_data_free(smf_ue->mbs_subscription_data);
    ogs_free(smf_ue);
}

/* mcc/mnc match this suite's own test PLMN convention (see
 * tests/unit/nas-message-test.c's own ogs_plmn_id_build() calls). */
static ogs_tmgi_t make_tmgi(const char *mbs_service_id)
{
    ogs_tmgi_t tmgi;

    memset(&tmgi, 0, sizeof(tmgi));
    tmgi.mbs_service_id = (char *)mbs_service_id;
    ogs_plmn_id_build(&tmgi.plmn_id, 310, 14, 2);

    return tmgi;
}

/* One TMGI-form entry added to a subscription data's own mbsSessionIdList,
 * matching the same PLMN make_tmgi() builds (a real MCC/MNC round-trip,
 * not a string this function invents to match -- session_id_list_has_session()
 * (mbs-join.c) reconverts the native ogs_tmgi_t's binary plmn_id back to
 * strings via ogs_plmn_id_mcc_string()/mnc_string() and compares against
 * these already-string OpenAPI fields). */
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

/* (a) mbsAllowed + TMGI in the allowed list -> authorized. */
static void mbs_join_test7_authorized_tmgi_in_list(abts_case *tc, void *data)
{
    smf_ue_t *smf_ue = make_smf_ue();
    ogs_tmgi_t tmgi = make_tmgi("000001");

    smf_ue->mbs_subscription_data = make_subscription_data(true, "000001");
    smf_ue->mbs_subscription_data_valid = true;

    ABTS_TRUE(tc, smf_ue_mbs_join_authorized(smf_ue, &tmgi, NULL, false));

    free_smf_ue(smf_ue);
}

/* TS 29.571 V19.8.0 clause 5.9.4.2: "Each character in the string shall take a value of "0" to "9", "a" to "f" or "A" to "F"":
 * the subscription data and the UE may write the same MBS Service ID with digits of different case */
static void mbs_join_test13_authorized_whatever_the_case(abts_case *tc, void *data)
{
    smf_ue_t *smf_ue = make_smf_ue();
    ogs_tmgi_t tmgi = make_tmgi("00ABCD");

    smf_ue->mbs_subscription_data = make_subscription_data(true, "00abcd");
    smf_ue->mbs_subscription_data_valid = true;

    ABTS_TRUE(tc, smf_ue_mbs_join_authorized(smf_ue, &tmgi, NULL, false));

    free_smf_ue(smf_ue);
}

/* (b) mbsAllowed + TMGI NOT in the allowed list + no Any UE indication ->
 * not authorized. */
static void mbs_join_test8_not_authorized_tmgi_not_in_list(
        abts_case *tc, void *data)
{
    smf_ue_t *smf_ue = make_smf_ue();
    ogs_tmgi_t tmgi = make_tmgi("000002");

    smf_ue->mbs_subscription_data = make_subscription_data(true, "000001");
    smf_ue->mbs_subscription_data_valid = true;

    ABTS_TRUE(tc, !smf_ue_mbs_join_authorized(smf_ue, &tmgi, NULL, false));

    free_smf_ue(smf_ue);
}

/* (c) mbsAllowed + TMGI NOT in the allowed list + Any UE indication ->
 * authorized (the Any UE indication path, TS 23.247 cl.7.2.1.3 step 4's own
 * "... or Any UE indication is received"). */
static void mbs_join_test9_authorized_any_ue_indication(
        abts_case *tc, void *data)
{
    smf_ue_t *smf_ue = make_smf_ue();
    ogs_tmgi_t tmgi = make_tmgi("000002");

    smf_ue->mbs_subscription_data = make_subscription_data(true, "000001");
    smf_ue->mbs_subscription_data_valid = true;

    ABTS_TRUE(tc, smf_ue_mbs_join_authorized(smf_ue, &tmgi, NULL, true));

    free_smf_ue(smf_ue);
}

/* (d) mbsAllowed false -> not authorized, regardless of the allowed list or
 * Any UE indication. */
static void mbs_join_test10_not_authorized_mbs_not_allowed(
        abts_case *tc, void *data)
{
    smf_ue_t *smf_ue = make_smf_ue();
    ogs_tmgi_t tmgi = make_tmgi("000001");

    smf_ue->mbs_subscription_data = make_subscription_data(false, "000001");
    smf_ue->mbs_subscription_data_valid = true;

    ABTS_TRUE(tc, !smf_ue_mbs_join_authorized(smf_ue, &tmgi, NULL, true));

    free_smf_ue(smf_ue);
}

/* (e) no cached subscription data at all (never fetched, or the fetch
 * failed) -> not authorized -- this slice's own recorded limitation
 * (mbs-join.h's own comment on smf_ue_mbs_join_authorized()): reject, do
 * not silently allow. */
static void mbs_join_test11_not_authorized_no_cached_data(
        abts_case *tc, void *data)
{
    smf_ue_t *smf_ue = make_smf_ue();
    ogs_tmgi_t tmgi = make_tmgi("000001");

    ABTS_TRUE(tc, !smf_ue->mbs_subscription_data_valid);
    ABTS_TRUE(tc, !smf_ue->mbs_subscription_data);

    ABTS_TRUE(tc, !smf_ue_mbs_join_authorized(smf_ue, &tmgi, NULL, true));

    free_smf_ue(smf_ue);
}

/* TS 23.247 V19.3.0 clause 6.5.1: “For multicast MBS sessions, a source specific IP multicast address can be assigned by external AFs.” */

static ogs_ssm_t make_ssm(uint32_t source, uint32_t destination)
{
    ogs_ssm_t ssm;

    memset(&ssm, 0, sizeof(ssm));
    ssm.src_ip_addr.ipv4 = 1;
    ssm.src_ip_addr.len = OGS_IPV4_LEN;
    ssm.src_ip_addr.addr = htobe32(source);
    ssm.dest_ip_addr.ipv4 = 1;
    ssm.dest_ip_addr.len = OGS_IPV4_LEN;
    ssm.dest_ip_addr.addr = htobe32(destination);
    return ssm;
}

/* (f) a subscription that names the session by its SSM authorizes a join of
 * that session, whatever its TMGI; another SSM, or a session without one,
 * is not authorized by it. */
static void mbs_join_test12_authorized_ssm_in_list(abts_case *tc, void *data)
{
    smf_ue_t *smf_ue = make_smf_ue();
    ogs_tmgi_t tmgi = make_tmgi("000001");
    ogs_ssm_t ssm = make_ssm(0x0a000009, 0xe8010203);
    ogs_ssm_t other = make_ssm(0x0a00000a, 0xe8010203);
    OpenAPI_list_t *list = OpenAPI_list_create();

    OpenAPI_list_add(list, OpenAPI_mbs_session_id_create(NULL,
                ogs_sbi_build_ssm(&ssm), NULL));
    smf_ue->mbs_subscription_data = OpenAPI_mbs_subscription_data_create(
            true, 1, list, NULL);
    smf_ue->mbs_subscription_data_valid = true;

    ABTS_TRUE(tc, smf_ue_mbs_join_authorized(smf_ue, &tmgi, &ssm, false));
    ABTS_TRUE(tc, !smf_ue_mbs_join_authorized(smf_ue, &tmgi, &other, false));
    ABTS_TRUE(tc, !smf_ue_mbs_join_authorized(smf_ue, &tmgi, NULL, false));

    free_smf_ue(smf_ue);
}

abts_suite *test_mbs_join(abts_suite *suite)
{
    suite = ADD_SUITE(suite)

    abts_run_test(suite, mbs_join_test1_add, NULL);
    abts_run_test(suite, mbs_join_test2_add_duplicate, NULL);
    abts_run_test(suite, mbs_join_test3_add_two_distinct, NULL);
    abts_run_test(suite, mbs_join_test4_remove, NULL);
    abts_run_test(suite, mbs_join_test5_remove_never_joined, NULL);
    abts_run_test(suite, mbs_join_test6_remove_then_readd, NULL);
    abts_run_test(suite, mbs_join_test7_authorized_tmgi_in_list, NULL);
    abts_run_test(suite, mbs_join_test8_not_authorized_tmgi_not_in_list, NULL);
    abts_run_test(suite, mbs_join_test9_authorized_any_ue_indication, NULL);
    abts_run_test(suite, mbs_join_test10_not_authorized_mbs_not_allowed, NULL);
    abts_run_test(suite, mbs_join_test11_not_authorized_no_cached_data, NULL);
    abts_run_test(suite, mbs_join_test12_authorized_ssm_in_list, NULL);
    abts_run_test(suite, mbs_join_test13_authorized_whatever_the_case, NULL);

    return suite;
}
