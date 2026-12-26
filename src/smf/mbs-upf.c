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

#include "mbs-upf.h"
#include "mbs-charging.h"
#include "smf-sm.h"

/* An MB-UPF of `smf.mbUpf`. What it does not say is not restricted. */
typedef struct mb_upf_s {
    ogs_lnode_t lnode;
    ogs_sockaddr_t *addr;
    ogs_s_nssai_t s_nssai[OGS_MAX_NUM_OF_SLICE];
    int num_of_s_nssai;
    char *dnn[OGS_MAX_NUM_OF_DNN];
    int num_of_dnn;
    ogs_mbs_service_area_t *area;
} mb_upf_t;

static OGS_LIST(mb_upf_list);

/* === Configuration === */

static bool parse_mb_upf(ogs_yaml_iter_t *iter);
static bool parse_s_nssai_list(ogs_yaml_iter_t *iter, mb_upf_t *mb_upf);
static bool parse_dnn_list(ogs_yaml_iter_t *iter, mb_upf_t *mb_upf);

bool smf_mbs_upf_parse_config(ogs_yaml_iter_t *iter)
{
    ogs_assert(iter);

    if (ogs_yaml_iter_type(iter) != YAML_SEQUENCE_NODE) {
        ogs_error("`smf.mbUpf` is not a list");
        return false;
    }
    while (ogs_yaml_iter_next(iter)) {
        ogs_yaml_iter_t item;

        ogs_yaml_iter_recurse(iter, &item);
        if (ogs_yaml_iter_type(&item) != YAML_MAPPING_NODE || !parse_mb_upf(&item)) {
            ogs_error("`smf.mbUpf` has an entry that is not valid");
            return false;
        }
    }
    return true;
}

static bool parse_mb_upf(ogs_yaml_iter_t *iter)
{
    mb_upf_t *mb_upf = ogs_calloc(1, sizeof(*mb_upf));

    ogs_assert(mb_upf);
    ogs_list_add(&mb_upf_list, mb_upf);
    while (ogs_yaml_iter_next(iter)) {
        const char *key = ogs_yaml_iter_key(iter);
        ogs_yaml_iter_t value;

        ogs_assert(key);
        ogs_yaml_iter_recurse(iter, &value);
        if (!strcmp(key, "address")) {
            const char *address = ogs_yaml_iter_value(iter);

            if (!address || mb_upf->addr ||
                    ogs_addaddrinfo(&mb_upf->addr, AF_UNSPEC, address, ogs_pfcp_self()->pfcp_port, 0) != OGS_OK) {
                ogs_error("`smf.mbUpf.address` [%s] is not an address", address ? address : "");
                return false;
            }
        } else if (!strcmp(key, "s_nssai")) {
            if (!parse_s_nssai_list(&value, mb_upf))
                return false;
        } else if (!strcmp(key, "dnn")) {
            if (!parse_dnn_list(&value, mb_upf))
                return false;
        } else if (!strcmp(key, "taiList")) {
            if (!smf_mbs_parse_tai_list(&value, "smf.mbUpf.taiList", &mb_upf->area))
                return false;
        } else {
            ogs_error("unknown key `smf.mbUpf.%s`", key);
            return false;
        }
    }
    if (!mb_upf->addr) {
        ogs_error("`smf.mbUpf` needs the address of each MB-UPF");
        return false;
    }
    return true;
}

static bool parse_s_nssai_list(ogs_yaml_iter_t *iter, mb_upf_t *mb_upf)
{
    if (ogs_yaml_iter_type(iter) != YAML_SEQUENCE_NODE) {
        ogs_error("`smf.mbUpf.s_nssai` is not a list");
        return false;
    }
    while (ogs_yaml_iter_next(iter)) {
        const char *sst = NULL, *sd = NULL;
        ogs_yaml_iter_t slice;

        ogs_yaml_iter_recurse(iter, &slice);
        while (ogs_yaml_iter_next(&slice)) {
            const char *key = ogs_yaml_iter_key(&slice);

            ogs_assert(key);
            if (!strcmp(key, "sst"))
                sst = ogs_yaml_iter_value(&slice);
            else if (!strcmp(key, "sd"))
                sd = ogs_yaml_iter_value(&slice);
        }
        if (!sst || !*sst || strspn(sst, "0123456789") != strlen(sst) || atoi(sst) > 255 ||
                (sd && (strlen(sd) != 6 || strspn(sd, "0123456789abcdefABCDEF") != 6)) ||
                mb_upf->num_of_s_nssai == OGS_ARRAY_SIZE(mb_upf->s_nssai)) {
            ogs_error("`smf.mbUpf.s_nssai` needs at most %d entries with an sst of 0 to 255 and an sd (if any) of 6 "
                    "hexadecimal digits", (int)OGS_ARRAY_SIZE(mb_upf->s_nssai));
            return false;
        }
        mb_upf->s_nssai[mb_upf->num_of_s_nssai].sst = atoi(sst);
        mb_upf->s_nssai[mb_upf->num_of_s_nssai++].sd = ogs_s_nssai_sd_from_string(sd);
    }
    return true;
}

static bool parse_dnn_list(ogs_yaml_iter_t *iter, mb_upf_t *mb_upf)
{
    do {
        const char *dnn = NULL;

        if (ogs_yaml_iter_type(iter) == YAML_SEQUENCE_NODE && !ogs_yaml_iter_next(iter))
            break;
        dnn = ogs_yaml_iter_value(iter);
        if (!dnn || mb_upf->num_of_dnn == OGS_ARRAY_SIZE(mb_upf->dnn)) {
            ogs_error("`smf.mbUpf.dnn` needs at most %d DNNs", (int)OGS_ARRAY_SIZE(mb_upf->dnn));
            return false;
        }
        mb_upf->dnn[mb_upf->num_of_dnn] = ogs_strdup(dnn);
        ogs_assert(mb_upf->dnn[mb_upf->num_of_dnn++]);
    } while (ogs_yaml_iter_type(iter) == YAML_SEQUENCE_NODE);
    return true;
}

void smf_mbs_upf_final(void)
{
    mb_upf_t *mb_upf = NULL, *next = NULL;
    int i;

    ogs_list_for_each_safe(&mb_upf_list, next, mb_upf) {
        ogs_list_remove(&mb_upf_list, mb_upf);
        if (mb_upf->addr)
            ogs_freeaddrinfo(mb_upf->addr);
        for (i = 0; i < mb_upf->num_of_dnn; i++)
            ogs_free(mb_upf->dnn[i]);
        if (mb_upf->area)
            ogs_mbs_service_area_free(mb_upf->area);
        ogs_free(mb_upf);
    }
}

/* One TAI: plmn_id with mcc and mnc, and tac */
static ogs_tai_t *parse_tai(ogs_yaml_iter_t *iter)
{
    const char *mcc = NULL, *mnc = NULL, *tac = NULL;
    ogs_tai_t *tai = NULL;

    while (ogs_yaml_iter_next(iter)) {
        const char *key = ogs_yaml_iter_key(iter);

        ogs_assert(key);
        if (!strcmp(key, "tac")) {
            tac = ogs_yaml_iter_value(iter);
        } else if (!strcmp(key, "plmn_id")) {
            ogs_yaml_iter_t plmn_id;

            ogs_yaml_iter_recurse(iter, &plmn_id);
            while (ogs_yaml_iter_next(&plmn_id)) {
                const char *plmn_id_key = ogs_yaml_iter_key(&plmn_id);

                ogs_assert(plmn_id_key);
                if (!strcmp(plmn_id_key, "mcc"))
                    mcc = ogs_yaml_iter_value(&plmn_id);
                else if (!strcmp(plmn_id_key, "mnc"))
                    mnc = ogs_yaml_iter_value(&plmn_id);
            }
        }
    }
    if (!mcc || !mnc || !tac)
        return NULL;
    tai = ogs_calloc(1, sizeof(*tai));
    ogs_assert(tai);
    ogs_plmn_id_build(&tai->plmn_id, atoi(mcc), atoi(mnc), strlen(mnc));
    tai->tac = ogs_strdup(tac);
    return tai;
}

bool smf_mbs_parse_tai_list(ogs_yaml_iter_t *iter, const char *name, ogs_mbs_service_area_t **area)
{
    ogs_assert(iter);
    ogs_assert(name);
    ogs_assert(area);

    if (ogs_yaml_iter_type(iter) == YAML_SCALAR_NODE) {
        ogs_error("`%s` is not a list of TAIs", name);
        return false;
    }
    do {
        ogs_yaml_iter_t entry;
        ogs_tai_t *tai = NULL;

        if (ogs_yaml_iter_type(iter) == YAML_SEQUENCE_NODE) {
            if (!ogs_yaml_iter_next(iter))
                break;
            ogs_yaml_iter_recurse(iter, &entry);
        } else {
            memcpy(&entry, iter, sizeof(entry));
        }
        tai = parse_tai(&entry);
        if (!tai) {
            ogs_warn("`%s`: entry missing plmn_id or tac, ignored", name);
            continue;
        }
        if (!*area)
            *area = ogs_calloc(1, sizeof(**area));
        ogs_assert(*area);
        if (!(*area)->tai_list)
            (*area)->tai_list = ogs_calloc(1, sizeof(*(*area)->tai_list));
        ogs_assert((*area)->tai_list);
        ogs_list_add((*area)->tai_list, tai);
    } while (ogs_yaml_iter_type(iter) == YAML_SEQUENCE_NODE);
    return true;
}

/* === Selection === */

static const mb_upf_t *configured(const ogs_pfcp_node_t *node)
{
    mb_upf_t *mb_upf = NULL;

    ogs_list_for_each(&mb_upf_list, mb_upf) {
        const ogs_sockaddr_t *a = NULL, *b = NULL;

        for (a = mb_upf->addr; a; a = a->next)
            for (b = node->addr_list ? node->addr_list : node->config_addr; b; b = b->next)
                if (ogs_sockaddr_is_equal_addr(a, b))
                    return mb_upf;
    }
    return NULL;
}

static bool has_tai(const ogs_mbs_service_area_t *area, const ogs_tai_t *tai)
{
    ogs_tai_t *own = NULL;

    ogs_list_for_each(area->tai_list, own)
        if (memcmp(&tai->plmn_id, &own->plmn_id, OGS_PLMN_ID_LEN) == 0 && tai->tac && own->tac &&
                ogs_uint24_from_string_hexadecimal(tai->tac).v == ogs_uint24_from_string_hexadecimal(own->tac).v)
            return true;
    return false;
}

/* Whether the MB-UPF serves every TAI and the TAI of every cell of the MBS service area */
static bool serves_area(const mb_upf_t *mb_upf, const ogs_mbs_service_area_t *area)
{
    ogs_tai_t *tai = NULL;
    ogs_ncgi_tai_t *ncgi_tai = NULL;

    if (!mb_upf->area || !area)
        return true;
    if (area->tai_list)
        ogs_list_for_each(area->tai_list, tai)
            if (!has_tai(mb_upf->area, tai))
                return false;
    if (area->ncgi_tai_list)
        ogs_list_for_each(area->ncgi_tai_list, ncgi_tai)
            if (!has_tai(mb_upf->area, &ncgi_tai->tai))
                return false;
    return true;
}

static bool serves_s_nssai(const mb_upf_t *mb_upf, const smf_mbs_sess_t *mbs_sess)
{
    const ogs_s_nssai_t *s_nssai = mbs_sess->has_s_nssai ? &mbs_sess->s_nssai : smf_mbs_default_s_nssai();
    int i;

    if (!mb_upf->num_of_s_nssai || !s_nssai)
        return true;
    for (i = 0; i < mb_upf->num_of_s_nssai; i++)
        if (mb_upf->s_nssai[i].sst == s_nssai->sst && mb_upf->s_nssai[i].sd.v == s_nssai->sd.v)
            return true;
    return false;
}

static bool serves_dnn(const mb_upf_t *mb_upf, const smf_mbs_sess_t *mbs_sess)
{
    int i;

    if (!mb_upf->num_of_dnn || !mbs_sess->dnn)
        return true;
    for (i = 0; i < mb_upf->num_of_dnn; i++)
        if (ogs_strcasecmp(mb_upf->dnn[i], mbs_sess->dnn) == 0)
            return true;
    return false;
}

/* The DNN criterion of the UPF selection of PDU sessions */
static bool peer_has_dnn(const ogs_pfcp_node_t *node, const smf_mbs_sess_t *mbs_sess)
{
    int i;

    for (i = 0; mbs_sess->dnn && i < node->num_of_dnn; i++)
        if (ogs_strcasecmp(node->dnn[i], mbs_sess->dnn) == 0)
            return true;
    return false;
}

/* [Implementation-defined] Jaime (UPV): TS 23.247 V19.3.0 clause 7.1.3 names the service area and leaves the other criteria open.
 * With `smf.mbUpf` only its MB-UPFs are used, and only those that serve the whole MBS service area, the S-NSSAI and the DNN of the
 * MBS session. Among them, and among all the peers without it, the peers of the DNN go first, then those that can charge when
 * the MBS sessions are charged, and then it is by turns. -1: not for this session. */
static int suitability(const ogs_pfcp_node_t *node, const smf_mbs_sess_t *mbs_sess)
{
    const mb_upf_t *mb_upf = configured(node);

    if (!OGS_FSM_CHECK(&node->sm, smf_pfcp_state_associated))
        return -1;
    if (mb_upf ? !serves_area(mb_upf, mbs_sess->mbs_service_area) || !serves_s_nssai(mb_upf, mbs_sess) ||
            !serves_dnn(mb_upf, mbs_sess) : !ogs_list_empty(&mb_upf_list))
        return -1;
    return (peer_has_dnn(node, mbs_sess) ? 2 : 0) +
        (smf_mbs_charging_enabled(NULL, NULL) && node->up_function_features.mbsch ? 1 : 0);
}

ogs_pfcp_node_t *smf_mbs_select_upf(const smf_mbs_sess_t *mbs_sess, const ogs_pfcp_node_t *failed)
{
    ogs_list_t *peers = &ogs_pfcp_self()->pfcp_peer_list;
    ogs_pfcp_node_t *node = NULL, *selected = NULL, *last = ogs_pfcp_self()->pfcp_node;
    int best = -1, i, n = ogs_list_count(peers);

    ogs_assert(mbs_sess);

    /* round the list from the one after the last selected; from the first with parameter.no_pfcp_rr_select */
    node = last && !ogs_global_conf()->parameter.no_pfcp_rr_select ? ogs_list_next(last) : NULL;
    for (i = 0; i < n; i++, node = ogs_list_next(node)) {
        int value;

        if (!node)
            node = ogs_list_first(peers);
        value = node == failed ? -1 : suitability(node, mbs_sess);
        if (value > best) {
            best = value;
            selected = node;
        }
    }
    if (selected)
        ogs_pfcp_self()->pfcp_node = selected;
    else
        ogs_error("No associated MB-UPF serves the area, the S-NSSAI and the DNN of the MBS session");
    return selected;
}
