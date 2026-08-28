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

/* src/smf/context.h redefines OGS_LOG_DOMAIN to __smf_log_domain (normally
 * defined and installed by smf_context_init(), src/smf/context.c), so every
 * ogs_warn()/ogs_error() call inside mbs-join.c resolves through it. This
 * test binary does not link context.c (see the comment above make_mbs_sess()
 * for why), so this is this binary's own instance of that storage --
 * installed by abts-main.c's own ogs_log_install_domain() call, alongside
 * every other module's log domain that file already installs the same way. */
int __smf_log_domain;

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

abts_suite *test_mbs_join(abts_suite *suite)
{
    suite = ADD_SUITE(suite)

    abts_run_test(suite, mbs_join_test1_add, NULL);
    abts_run_test(suite, mbs_join_test2_add_duplicate, NULL);
    abts_run_test(suite, mbs_join_test3_add_two_distinct, NULL);
    abts_run_test(suite, mbs_join_test4_remove, NULL);
    abts_run_test(suite, mbs_join_test5_remove_never_joined, NULL);
    abts_run_test(suite, mbs_join_test6_remove_then_readd, NULL);

    return suite;
}
