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

#include "test-app.h"

abts_suite *test_iptv(abts_suite *suite);

static ogs_thread_t *nef_thread;

static void terminate(void)
{
    ogs_msleep(50);

    test_child_terminate();
    ogs_thread_destroy(nef_thread);
    app_terminate();

    test_5gc_final();
    ogs_app_terminate();
}

static void initialize(const char *const argv[])
{
    int rv;

    rv = ogs_app_initialize(NULL, NULL, argv);
    ogs_assert(rv == OGS_OK);
    test_5gc_init();

    rv = app_initialize(argv);
    ogs_assert(rv == OGS_OK);
    /* The AF uses the NEF, that app_initialize() does not start */
    nef_thread = test_child_create("nef", 0, argv);
    ogs_msleep(1000);
}

int main(int argc, const char *const argv[])
{
    abts_suite *suite = NULL;

    atexit(terminate);
    test_app_run(argc, argv, "iptv.yaml", initialize);

    suite = test_iptv(suite);

    return abts_report(suite);
}
