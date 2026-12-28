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

#include "ogs-pfcp.h"
#include "nrf-path.h"

#define MB_UPF_INFO_KEY "1"

static bool enabled;
static OpenAPI_mb_upf_info_t *mb_upf_info;
static ogs_timer_t *t_termination_holding;

/* === Configuration === */

static int parse_config(bool *has_sbi);
static bool parse_mb_upf_info(ogs_yaml_iter_t *iter);

int upf_nrf_init(void)
{
    bool has_sbi = false;

    if (parse_config(&has_sbi) != OGS_OK)
        return OGS_ERROR;
    if (!has_sbi) {
        if (mb_upf_info) {
            ogs_error("`upf.mbUpfInfo` is what the MB-UPF registers in the NRF: it needs `upf.sbi.client.nrf`");
            return OGS_ERROR;
        }
        return OGS_OK;
    }

    ogs_sbi_context_init(OpenAPI_nf_type_UPF);
    enabled = true;
    if (ogs_sbi_context_parse_config("upf", "nrf", "scp") != OGS_OK)
        return OGS_ERROR;
    if (!NF_INSTANCE_CLIENT(ogs_sbi_self()->nrf_instance)) {
        ogs_error("`upf.sbi.client.nrf` is needed for the registration of the UPF");
        return OGS_ERROR;
    }
    return OGS_OK;
}

static int parse_config(bool *has_sbi)
{
    ogs_yaml_iter_t root_iter;
    int idx = 0;

    ogs_yaml_iter_init(&root_iter, ogs_app()->document);
    while (ogs_yaml_iter_next(&root_iter)) {
        const char *root_key = ogs_yaml_iter_key(&root_iter);
        ogs_yaml_iter_t upf_iter;

        ogs_assert(root_key);
        if (strcmp(root_key, "upf") != 0 || idx++ != ogs_app()->config_section_id)
            continue;
        ogs_yaml_iter_recurse(&root_iter, &upf_iter);
        while (ogs_yaml_iter_next(&upf_iter)) {
            const char *upf_key = ogs_yaml_iter_key(&upf_iter);

            ogs_assert(upf_key);
            if (!strcmp(upf_key, "sbi")) {
                *has_sbi = true;
            } else if (!strcmp(upf_key, "mbUpfInfo")) {
                ogs_yaml_iter_t info_iter;

                ogs_yaml_iter_recurse(&upf_iter, &info_iter);
                if (mb_upf_info || ogs_yaml_iter_type(&info_iter) != YAML_MAPPING_NODE ||
                        !parse_mb_upf_info(&info_iter)) {
                    ogs_error("`upf.mbUpfInfo` is not valid");
                    return OGS_ERROR;
                }
            }
        }
    }
    return OGS_OK;
}

static OpenAPI_snssai_upf_info_item_t *parse_s_nssai(ogs_yaml_iter_t *iter);
static OpenAPI_tai_t *parse_tai(ogs_yaml_iter_t *iter);
static OpenAPI_list_t *parse_strings(ogs_yaml_iter_t *iter);

static bool parse_mb_upf_info(ogs_yaml_iter_t *iter)
{
    mb_upf_info = ogs_calloc(1, sizeof(*mb_upf_info));
    ogs_assert(mb_upf_info);
    while (ogs_yaml_iter_next(iter)) {
        const char *key = ogs_yaml_iter_key(iter), *v = NULL;
        ogs_yaml_iter_t list, item;

        ogs_assert(key);
        ogs_yaml_iter_recurse(iter, &list);
        if (!strcmp(key, "priority")) {
            v = ogs_yaml_iter_value(iter);
            if (!v || !*v || strspn(v, "0123456789") != strlen(v) || atoi(v) > 65535) {
                ogs_error("`upf.mbUpfInfo.priority` [%s] is not a number of 0 to 65535", v ? v : "");
                return false;
            }
            mb_upf_info->is_priority = true;
            mb_upf_info->priority = atoi(v);
        } else if (!strcmp(key, "mbSmfServingArea") && !mb_upf_info->mb_smf_serving_area) {
            mb_upf_info->mb_smf_serving_area = parse_strings(&list);
            if (!mb_upf_info->mb_smf_serving_area) {
                ogs_error("`upf.mbUpfInfo.mbSmfServingArea` is empty");
                return false;
            }
        } else if (!strcmp(key, "s_nssai") && !mb_upf_info->s_nssai_mb_upf_info_list) {
            mb_upf_info->s_nssai_mb_upf_info_list = OpenAPI_list_create();
            while (ogs_yaml_iter_type(&list) == YAML_SEQUENCE_NODE && ogs_yaml_iter_next(&list)) {
                OpenAPI_snssai_upf_info_item_t *s_nssai = NULL;

                ogs_yaml_iter_recurse(&list, &item);
                s_nssai = parse_s_nssai(&item);
                if (!s_nssai) {
                    ogs_error("`upf.mbUpfInfo.s_nssai` needs an sst of 0 to 255, an sd (if any) of 6 hexadecimal digits "
                            "and the dnn");
                    return false;
                }
                OpenAPI_list_add(mb_upf_info->s_nssai_mb_upf_info_list, s_nssai);
            }
        } else if (!strcmp(key, "taiList") && !mb_upf_info->tai_list) {
            mb_upf_info->tai_list = OpenAPI_list_create();
            while (ogs_yaml_iter_type(&list) == YAML_SEQUENCE_NODE && ogs_yaml_iter_next(&list)) {
                OpenAPI_tai_t *tai = NULL;

                ogs_yaml_iter_recurse(&list, &item);
                tai = parse_tai(&item);
                if (!tai) {
                    ogs_error("`upf.mbUpfInfo.taiList` needs a plmn_id and a tac of 4 or 6 hexadecimal digits");
                    return false;
                }
                OpenAPI_list_add(mb_upf_info->tai_list, tai);
            }
            if (!mb_upf_info->tai_list->count) {
                ogs_error("`upf.mbUpfInfo.taiList` is not a list of TAIs");
                return false;
            }
        } else {
            ogs_error("unknown or repeated key `upf.mbUpfInfo.%s`", key);
            return false;
        }
    }
    /* sNssaiMbUpfInfoList is mandatory, with one entry at least (TS 29.510 V19.8.0 table 6.1.6.2.94-1) */
    if (!mb_upf_info->s_nssai_mb_upf_info_list || !mb_upf_info->s_nssai_mb_upf_info_list->count) {
        ogs_error("`upf.mbUpfInfo.s_nssai` is needed, a list with one S-NSSAI at least");
        return false;
    }
    return true;
}

static OpenAPI_snssai_upf_info_item_t *parse_s_nssai(ogs_yaml_iter_t *iter)
{
    const char *sst = NULL, *sd = NULL;
    OpenAPI_snssai_upf_info_item_t *item = NULL;
    OpenAPI_list_t *dnns = NULL;
    OpenAPI_lnode_t *node = NULL;

    while (ogs_yaml_iter_next(iter)) {
        const char *key = ogs_yaml_iter_key(iter);
        ogs_yaml_iter_t dnn_iter;

        ogs_assert(key);
        ogs_yaml_iter_recurse(iter, &dnn_iter);
        if (!strcmp(key, "sst"))
            sst = ogs_yaml_iter_value(iter);
        else if (!strcmp(key, "sd"))
            sd = ogs_yaml_iter_value(iter);
        else if (!strcmp(key, "dnn") && !dnns)
            dnns = parse_strings(&dnn_iter);
    }
    if (sst && *sst && strspn(sst, "0123456789") == strlen(sst) && atoi(sst) <= 255 && dnns &&
            (!sd || (strlen(sd) == 6 && strspn(sd, "0123456789abcdefABCDEF") == 6))) {
        item = ogs_calloc(1, sizeof(*item));
        ogs_assert(item);
        item->s_nssai = ogs_calloc(1, sizeof(*item->s_nssai));
        ogs_assert(item->s_nssai);
        item->s_nssai->sst = atoi(sst);
        item->s_nssai->sd = sd ? ogs_strdup(sd) : NULL;
        item->dnn_upf_info_list = OpenAPI_list_create();
        OpenAPI_list_for_each(dnns, node) {
            OpenAPI_dnn_upf_info_item_t *dnn = ogs_calloc(1, sizeof(*dnn));

            ogs_assert(dnn);
            dnn->dnn = ogs_strdup(node->data);
            OpenAPI_list_add(item->dnn_upf_info_list, dnn);
        }
    }
    OpenAPI_list_for_each(dnns, node)
        ogs_free(node->data);
    OpenAPI_list_free(dnns);
    return item;
}

static OpenAPI_tai_t *parse_tai(ogs_yaml_iter_t *iter)
{
    const char *mcc = NULL, *mnc = NULL, *tac = NULL;
    OpenAPI_tai_t *tai = NULL;

    while (ogs_yaml_iter_next(iter)) {
        const char *key = ogs_yaml_iter_key(iter);
        ogs_yaml_iter_t plmn_id_iter;

        ogs_assert(key);
        if (!strcmp(key, "tac")) {
            tac = ogs_yaml_iter_value(iter);
        } else if (!strcmp(key, "plmn_id")) {
            ogs_yaml_iter_recurse(iter, &plmn_id_iter);
            while (ogs_yaml_iter_next(&plmn_id_iter)) {
                const char *plmn_id_key = ogs_yaml_iter_key(&plmn_id_iter);

                ogs_assert(plmn_id_key);
                if (!strcmp(plmn_id_key, "mcc"))
                    mcc = ogs_yaml_iter_value(&plmn_id_iter);
                else if (!strcmp(plmn_id_key, "mnc"))
                    mnc = ogs_yaml_iter_value(&plmn_id_iter);
            }
        }
    }
    if (!mcc || strlen(mcc) != 3 || strspn(mcc, "0123456789") != 3 ||
            !mnc || (strlen(mnc) != 2 && strlen(mnc) != 3) || strspn(mnc, "0123456789") != strlen(mnc) ||
            !tac || (strlen(tac) != 4 && strlen(tac) != 6) || strspn(tac, "0123456789abcdefABCDEF") != strlen(tac))
        return NULL;
    tai = ogs_calloc(1, sizeof(*tai));
    ogs_assert(tai);
    tai->plmn_id = OpenAPI_plmn_id_create(ogs_strdup(mcc), ogs_strdup(mnc));
    tai->tac = ogs_strdup(tac);
    return tai;
}

/* A string or a list of them; NULL when there is none */
static OpenAPI_list_t *parse_strings(ogs_yaml_iter_t *iter)
{
    OpenAPI_list_t *list = OpenAPI_list_create();

    ogs_assert(list);
    do {
        const char *v = NULL;

        if (ogs_yaml_iter_type(iter) == YAML_SEQUENCE_NODE && !ogs_yaml_iter_next(iter))
            break;
        v = ogs_yaml_iter_value(iter);
        if (v && *v)
            OpenAPI_list_add(list, ogs_strdup(v));
    } while (ogs_yaml_iter_type(iter) == YAML_SEQUENCE_NODE);
    if (!list->count) {
        OpenAPI_list_free(list);
        return NULL;
    }
    return list;
}

/* === Registration === */

static void set_n4_addresses(ogs_sbi_nf_instance_t *nf_instance);
static char *supported_pfcp_features(void);

void upf_nrf_open(void)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL;

    if (!enabled)
        return;

    nf_instance = ogs_sbi_self()->nf_instance;
    ogs_assert(nf_instance);
    ogs_sbi_nf_fsm_init(nf_instance);
    ogs_sbi_nf_instance_build_default(nf_instance);
    set_n4_addresses(nf_instance);
    ogs_sbi_nf_instance_add_allowed_nf_type(nf_instance, OpenAPI_nf_type_SCP);
    ogs_sbi_nf_instance_add_allowed_nf_type(nf_instance, OpenAPI_nf_type_SMF);

    if (mb_upf_info) {
        nf_instance = ogs_sbi_collocated_nf_add(OpenAPI_nf_type_MB_UPF);
        ogs_assert(nf_instance);
        ogs_sbi_nf_fsm_init(nf_instance);
        set_n4_addresses(nf_instance);
        ogs_sbi_nf_instance_add_allowed_nf_type(nf_instance, OpenAPI_nf_type_SCP);
        ogs_sbi_nf_instance_add_allowed_nf_type(nf_instance, OpenAPI_nf_type_SMF);
        ogs_sbi_nf_instance_add_allowed_nf_type(nf_instance, OpenAPI_nf_type_MB_SMF);
        if (!mb_upf_info->supported_pfcp_features)
            mb_upf_info->supported_pfcp_features = supported_pfcp_features();
        ogs_assert(ogs_sbi_mb_upf_info_add(nf_instance, MB_UPF_INFO_KEY, mb_upf_info));
    }

    ogs_sbi_nf_fsm_init(ogs_sbi_self()->nrf_instance);
}

/* TS 29.510 V19.8.0 clause 6.1.6.2.2: “If the type of Network Function is MB-UPF, the addressing information is for the MB-UPF N4mb
 * interface.” (NOTE 2), and that of a UPF for N4 */
static void set_n4_addresses(ogs_sbi_nf_instance_t *nf_instance)
{
    ogs_sockaddr_t *addr = ogs_pfcp_self()->pfcp_advertise ? ogs_pfcp_self()->pfcp_advertise : ogs_pfcp_self()->pfcp_addr;
    ogs_sockaddr_t *addr6 = ogs_pfcp_self()->pfcp_advertise6 ? ogs_pfcp_self()->pfcp_advertise6 : ogs_pfcp_self()->pfcp_addr6;

    while (nf_instance->num_of_ipv4)
        ogs_freeaddrinfo(nf_instance->ipv4[--nf_instance->num_of_ipv4]);
    while (nf_instance->num_of_ipv6)
        ogs_freeaddrinfo(nf_instance->ipv6[--nf_instance->num_of_ipv6]);
    if (nf_instance->fqdn)
        ogs_free(nf_instance->fqdn);
    nf_instance->fqdn = NULL;

    if (addr)
        ogs_assert(OGS_OK == ogs_copyaddrinfo(&nf_instance->ipv4[nf_instance->num_of_ipv4++], addr));
    if (addr6)
        ogs_assert(OGS_OK == ogs_copyaddrinfo(&nf_instance->ipv6[nf_instance->num_of_ipv6++], addr6));
}

/* The octets of the UP Function Features IE, in hexadecimal (TS 29.510 V19.8.0 table 6.1.6.2.94-1) */
static char *supported_pfcp_features(void)
{
    const uint8_t *octets = (const uint8_t *)&ogs_pfcp_self()->up_function_features;
    int i, len = ogs_pfcp_self()->up_function_features_len;
    char *string = ogs_calloc(1, 2 * len + 1);

    ogs_assert(string);
    for (i = 0; i < len; i++)
        ogs_snprintf(string + 2 * i, 3, "%02x", octets[i]);
    return string;
}

/* === Events === */

static void handle_response(ogs_event_t *e);

void upf_nrf_handle_event(ogs_event_t *e)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL;

    ogs_assert(e);

    switch (e->id) {
    case OGS_EVENT_SBI_CLIENT:
        handle_response(e);
        break;
    case OGS_EVENT_SBI_TIMER:
        /* no subscription and no transaction: only the timers of the NRF */
        nf_instance = e->sbi.data;
        if (e->timer_id != OGS_TIMER_NF_INSTANCE_REGISTRATION_INTERVAL &&
                e->timer_id != OGS_TIMER_NF_INSTANCE_HEARTBEAT_INTERVAL &&
                e->timer_id != OGS_TIMER_NF_INSTANCE_NO_HEARTBEAT) {
            ogs_error("Unexpected timer[%s:%d]", ogs_timer_get_name(e->timer_id), e->timer_id);
            break;
        }
        ogs_assert(nf_instance);
        if (OGS_FSM_STATE(&nf_instance->sm))
            ogs_fsm_dispatch(&nf_instance->sm, e);
        break;
    default:
        ogs_error("Unexpected event %s", ogs_event_get_name(e));
        break;
    }
}

static void handle_response(ogs_event_t *e)
{
    ogs_sbi_response_t *response = e->sbi.response;
    ogs_sbi_nf_instance_t *nf_instance = e->sbi.data;
    ogs_sbi_message_t message;

    ogs_assert(response);
    memset(&message, 0, sizeof(message));
    if (ogs_sbi_parse_response(&message, response) != OGS_OK) {
        ogs_error("cannot parse HTTP response");
    } else if (!message.h.api.version || strcmp(message.h.api.version, OGS_SBI_API_V1) != 0 ||
            ogs_sbi_service_name_id_from_string(message.h.service.name) != OpenAPI_service_name_nnrf_nfm ||
            !message.h.resource.component[0] ||
            strcmp(message.h.resource.component[0], OGS_SBI_RESOURCE_NAME_NF_INSTANCES) != 0) {
        ogs_error("Unexpected response of [%s]", message.h.service.name ? message.h.service.name : "");
    } else if (nf_instance && OGS_FSM_STATE(&nf_instance->sm)) {
        /* after the deregistration the state machine has ended */
        e->sbi.message = &message;
        ogs_fsm_dispatch(&nf_instance->sm, e);
    }
    ogs_sbi_message_free(&message);
    ogs_sbi_response_free(response);
}

/* === End === */

void upf_nrf_deregister(void)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL;

    if (!enabled)
        return;

    ogs_list_for_each(&ogs_sbi_self()->nf_instance_list, nf_instance)
        if (OGS_FSM_STATE(&nf_instance->sm))
            ogs_sbi_nf_fsm_fini(nf_instance);

    /* the main loop has this time to send it */
    t_termination_holding = ogs_timer_add(ogs_app()->timer_mgr, NULL, NULL);
    ogs_assert(t_termination_holding);
    ogs_timer_start(t_termination_holding, ogs_time_from_msec(300));
}

void upf_nrf_final(void)
{
    if (enabled) {
        if (t_termination_holding)
            ogs_timer_delete(t_termination_holding);
        t_termination_holding = NULL;
        ogs_sbi_client_stop_all();
        ogs_sbi_context_final();
        enabled = false;
    }
    if (mb_upf_info)
        OpenAPI_mb_upf_info_free(mb_upf_info);
    mb_upf_info = NULL;
}
