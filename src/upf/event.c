/*
 * Copyright (C) 2019 by Sukchan Lee <acetcom@gmail.com>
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

#include "event.h"
#include "context.h"

#if defined(HAVE_KQUEUE)
/*
 * kqueue does not support TUN/TAP character device
 * So, PGW should use select action in I/O multiplexing
 */
extern const ogs_pollset_actions_t ogs_select_actions;

extern ogs_pollset_actions_t ogs_pollset_actions;
extern bool ogs_pollset_actions_initialized;

static void pollset_action_setup(void)
{
    ogs_pollset_actions = ogs_select_actions;
    ogs_pollset_actions_initialized = true;
}
#endif

static OGS_POOL(pool, upf_event_t);

void upf_event_init(void)
{
    ogs_pool_init(&pool, ogs_app()->pool.event);

#if defined(HAVE_KQUEUE)
    ogs_assert(ogs_app()->pollset);
    ogs_pollset_destroy(ogs_app()->pollset);

    pollset_action_setup();

    ogs_app()->pollset = ogs_pollset_create(ogs_app()->pool.socket);
    ogs_assert(ogs_app()->pollset);
#endif
}

void upf_event_term(void)
{
    ogs_queue_term(ogs_app()->queue);
    ogs_pollset_notify(ogs_app()->pollset);
}

void upf_event_final(void)
{
    ogs_pool_final(&pool);
}

upf_event_t *upf_event_new(upf_event_e id)
{
    upf_event_t *e = NULL;

    ogs_pool_alloc(&pool, &e);
    ogs_assert(e);
    memset(e, 0, sizeof(*e));

    e->id = id;

    return e;
}

void upf_event_free(upf_event_t *e)
{
    ogs_assert(e);

    /*
     * The events of the SBI library (the response of the NRF, the timers of an NF instance) are allocated by
     * ogs_event_new(), with the id and timer_id this event starts with, and are not from this pool.
     */
    if (e->id >= OGS_EVENT_SBI_SERVER && e->id <= OGS_EVENT_SBI_TIMER) {
        ogs_event_free(e);
        return;
    }

    ogs_pool_free(&pool, e);
}

const char *upf_event_get_name(upf_event_t *e)
{
    if (e == NULL)
        return OGS_FSM_NAME_INIT_SIG;

    switch (e->id) {
    case OGS_FSM_ENTRY_SIG: 
        return OGS_FSM_NAME_ENTRY_SIG;
    case OGS_FSM_EXIT_SIG: 
        return OGS_FSM_NAME_EXIT_SIG;

    case OGS_EVENT_SBI_SERVER:
        return OGS_EVENT_NAME_SBI_SERVER;
    case OGS_EVENT_SBI_CLIENT:
        return OGS_EVENT_NAME_SBI_CLIENT;
    case OGS_EVENT_SBI_TIMER:
        return OGS_EVENT_NAME_SBI_TIMER;

    case UPF_EVT_N4_MESSAGE:
        return "UPF_EVT_N4_MESSAGE";
    case UPF_EVT_N4_TIMER:
        return "UPF_EVT_N4_TIMER";
    case UPF_EVT_N4_NO_HEARTBEAT:
        return "UPF_EVT_N4_NO_HEARTBEAT";
    case UPF_EVT_N4_ASSOCIATE:
        return "UPF_EVT_N4_ASSOCIATE";
    case UPF_EVT_N4_DISASSOCIATE:
        return "UPF_EVT_N4_DISASSOCIATE";
    case UPF_EVT_GTPU_PATH_TIMER:
        return "UPF_EVT_GTPU_PATH_TIMER";
    case UPF_EVT_GTPU_ECHO_RESPONSE:
        return "UPF_EVT_GTPU_ECHO_RESPONSE";
    case UPF_EVT_MBS_TIMER:
        return "UPF_EVT_MBS_TIMER";
    case UPF_EVT_MBS_DL_DATA:
        return "UPF_EVT_MBS_DL_DATA";
    case UPF_EVT_MBS_URR_CHECK:
        return "UPF_EVT_MBS_URR_CHECK";

    default: 
       break;
    }

    return "UNKNOWN_EVENT";
}
