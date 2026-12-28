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
#include "mbs-upf-nrf.h"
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

/* The TAIs that the MB-UPFs of an MBS session are to serve */
typedef struct cover_s {
    const smf_mbs_sess_t *mbs_sess;
    ogs_5gs_tai_t *tai;
    bool *covered;
    int num, max;
} cover_t;

static void cover_init(cover_t *cover, const smf_mbs_sess_t *mbs_sess, const ogs_mbs_service_area_t *area);

static void cover_free(cover_t *cover)
{
    if (cover->tai)
        ogs_free(cover->tai);
    if (cover->covered)
        ogs_free(cover->covered);
}

static void cover_add_tai(void *data, const ogs_5gs_tai_t *tai)
{
    cover_t *cover = data;
    int i;

    for (i = 0; i < cover->num; i++)
        if (memcmp(&cover->tai[i].plmn_id, &tai->plmn_id, OGS_PLMN_ID_LEN) == 0 && cover->tai[i].tac.v == tai->tac.v)
            return;
    if (cover->num == cover->max) {
        cover->max = cover->max ? cover->max * 2 : 16;
        cover->tai = ogs_realloc(cover->tai, cover->max * sizeof(*cover->tai));
        cover->covered = ogs_realloc(cover->covered, cover->max * sizeof(*cover->covered));
        ogs_assert(cover->tai && cover->covered);
    }
    cover->tai[cover->num] = *tai;
    cover->covered[cover->num++] = false;
}

static void cover_add(cover_t *cover, const ogs_tai_t *tai)
{
    ogs_5gs_tai_t added;

    if (!tai->tac)
        return;
    memset(&added, 0, sizeof(added));
    added.plmn_id = tai->plmn_id;
    added.tac = ogs_uint24_from_string_hexadecimal(tai->tac);
    cover_add_tai(cover, &added);
}

static void cover_add_area(cover_t *cover, const ogs_mbs_service_area_t *area)
{
    ogs_tai_t *tai = NULL;
    ogs_ncgi_tai_t *ncgi_tai = NULL;

    if (area->tai_list)
        ogs_list_for_each(area->tai_list, tai)
            cover_add(cover, tai);
    if (area->ncgi_tai_list)
        ogs_list_for_each(area->ncgi_tai_list, ncgi_tai)
            cover_add(cover, &ncgi_tai->tai);
}

static bool serves_tai(const smf_mbs_sess_t *mbs_sess, const ogs_pfcp_node_t *node, const ogs_5gs_tai_t *tai)
{
    const mb_upf_t *mb_upf = configured(node);
    ogs_tai_t *own = NULL;

    if (!mb_upf) {
        ogs_sbi_nf_instance_t *nf_instance = smf_mbs_upf_nrf_find(node);

        return !nf_instance || smf_mbs_upf_nrf_serves(nf_instance, mbs_sess, tai, NULL);
    }
    if (!mb_upf->area)
        return true;
    ogs_list_for_each(mb_upf->area->tai_list, own)
        if (memcmp(&tai->plmn_id, &own->plmn_id, OGS_PLMN_ID_LEN) == 0 && own->tac &&
                tai->tac.v == ogs_uint24_from_string_hexadecimal(own->tac).v)
            return true;
    return false;
}

/* The TAIs that no MB-UPF serves so far and that \p node does */
static int num_of_gained(const cover_t *cover, const ogs_pfcp_node_t *node)
{
    int i, n = 0;

    for (i = 0; i < cover->num; i++)
        if (!cover->covered[i] && serves_tai(cover->mbs_sess, node, &cover->tai[i]))
            n++;
    return n;
}

static int num_of_uncovered(const cover_t *cover)
{
    int i, n = 0;

    for (i = 0; i < cover->num; i++)
        if (!cover->covered[i])
            n++;
    return n;
}

static void cover_with(cover_t *cover, const ogs_pfcp_node_t *node)
{
    int i;

    for (i = 0; i < cover->num; i++)
        if (serves_tai(cover->mbs_sess, node, &cover->tai[i]))
            cover->covered[i] = true;
}

static bool serves_s_nssai(const mb_upf_t *mb_upf, const smf_mbs_sess_t *mbs_sess)
{
    const ogs_s_nssai_t *s_nssai = mbs_sess->has_s_nssai ? &mbs_sess->s_nssai : smf_mbs_default_s_nssai();
    int i;

    if (!mb_upf->num_of_s_nssai)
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

static bool is_in_service(const ogs_pfcp_node_t *node, const ogs_sbi_nf_instance_t *nf_instance)
{
    if (!OGS_FSM_CHECK(&node->sm, smf_pfcp_state_associated))
        return false;
    /* TS 29.510 V19.8.0 clause 6.1.6.3.7: “An NF instance cannot be discovered by other NFs if the NF status is set to "SUSPENDED"
     * or "UNDISCOVERABLE".” (NOTE 1). The selectionConditions of "CANARY_RELEASE" are not supported. */
    if (nf_instance && nf_instance->nf_status != OpenAPI_nf_status_REGISTERED)
        return false;
    return configured(node) || nf_instance || (ogs_list_empty(&mb_upf_list) && !smf_mbs_upf_nrf_enabled());
}

bool smf_mbs_upf_any_in_service(void)
{
    ogs_pfcp_node_t *node = NULL;

    ogs_list_for_each(&ogs_pfcp_self()->pfcp_peer_list, node)
        if (is_in_service(node, smf_mbs_upf_nrf_find(node)))
            return true;
    return false;
}

/* [Implementation-defined] Jaime (UPV): TS 23.247 V19.3.0 clause 7.1.3 names the service area and leaves the other criteria open.
 * With `smf.mbUpf` only its MB-UPFs are used, and only those that serve the S-NSSAI and the DNN of the MBS session. One that
 * serves the whole MBS service area is preferred, and without it the fewest that serve it together, each time the one that
 * serves the most of what is left. Among them, and among all the peers without `smf.mbUpf`, the peers of the DNN go first, then
 * those that can charge when the MBS sessions are charged, then the priority in the NRF, and then it is by turns. With
 * `smf.mbUpfDiscovery` the MB-UPFs that the NRF has are used too; what `smf.mbUpf` says of one prevails over its NF profile. One
 * that leaves the NRF, or no longer serves the area, gets no other MBS sessions and keeps those it has. -1: not for this
 * session. */
static int64_t suitability(const ogs_pfcp_node_t *node, const smf_mbs_sess_t *mbs_sess)
{
    const mb_upf_t *mb_upf = configured(node);
    ogs_sbi_nf_instance_t *nf_instance = smf_mbs_upf_nrf_find(node);
    uint32_t priority = 0;
    int preference;

    if (!is_in_service(node, nf_instance))
        return -1;
    if (mb_upf) {
        if (!serves_s_nssai(mb_upf, mbs_sess) || !serves_dnn(mb_upf, mbs_sess))
            return -1;
    } else if (nf_instance) {
        if (!smf_mbs_upf_nrf_serves(nf_instance, mbs_sess, NULL, &priority))
            return -1;
    }
    preference = (peer_has_dnn(node, mbs_sess) ? 2 : 0) +
        (smf_mbs_charging_enabled(NULL, NULL) && node->up_function_features.mbsch ? 1 : 0);
    return ((int64_t)preference << 32) + (UINT32_MAX - priority);
}

/* [Implementation-defined] Jaime (UPV): an MBS session without an MBS service area is for that of the MB-SMF, if it is
 * configured, or else for those of all the MB-UPFs that suit it, unless one of them has no area. What no MB-UPF serves of them
 * does not refuse the session. */
static void cover_init(cover_t *cover, const smf_mbs_sess_t *mbs_sess, const ogs_mbs_service_area_t *area)
{
    ogs_pfcp_node_t *node = NULL;

    memset(cover, 0, sizeof(*cover));
    cover->mbs_sess = mbs_sess;
    if (area || smf_self()->mbs_service_area) {
        cover_add_area(cover, area ? area : smf_self()->mbs_service_area);
        return;
    }
    ogs_list_for_each(&ogs_pfcp_self()->pfcp_peer_list, node) {
        const mb_upf_t *mb_upf = configured(node);
        ogs_sbi_nf_instance_t *nf_instance = mb_upf ? NULL : smf_mbs_upf_nrf_find(node);

        if (suitability(node, mbs_sess) < 0)
            continue;
        if (mb_upf && mb_upf->area) {
            cover_add_area(cover, mb_upf->area);
        } else if (!nf_instance || !smf_mbs_upf_nrf_for_each_tai(nf_instance, mbs_sess, cover_add_tai, cover)) {
            cover->num = 0;
            return;
        }
    }
}

static bool is_in(const ogs_pfcp_node_t *node, ogs_pfcp_node_t *const *nodes, int num)
{
    int i;

    for (i = 0; i < num; i++)
        if (nodes[i] == node)
            return true;
    return false;
}

/* The MB-UPF that serves all of what is left with \p all, or the most of it, neither one of \p used nor \p failed */
static ogs_pfcp_node_t *next_upf(const smf_mbs_sess_t *mbs_sess, const cover_t *cover, bool all,
        ogs_pfcp_node_t *const *used, int num_of_used, const ogs_pfcp_node_t *failed)
{
    ogs_list_t *peers = &ogs_pfcp_self()->pfcp_peer_list;
    ogs_pfcp_node_t *node = NULL, *selected = NULL, *last = ogs_pfcp_self()->pfcp_node;
    int uncovered = num_of_uncovered(cover), most = 0, i, n = ogs_list_count(peers);
    int64_t best = -1;

    /* round the list from the one after the last selected; from the first with parameter.no_pfcp_rr_select */
    node = last && !ogs_global_conf()->parameter.no_pfcp_rr_select ? ogs_list_next(last) : NULL;
    for (i = 0; i < n; i++, node = ogs_list_next(node)) {
        int64_t value;
        int gained;

        if (!node)
            node = ogs_list_first(peers);
        value = node == failed || is_in(node, used, num_of_used) ? -1 : suitability(node, mbs_sess);
        if (value < 0)
            continue;
        gained = num_of_gained(cover, node);
        if (all ? gained < uncovered : !gained)
            continue;
        if (gained > most || value > best) {
            if (gained < most)
                continue;
            most = gained;
            best = value;
            selected = node;
        }
    }
    if (selected)
        ogs_pfcp_self()->pfcp_node = selected;
    return selected;
}

int smf_mbs_select_upfs(const smf_mbs_sess_t *mbs_sess, const ogs_mbs_service_area_t *area,
        ogs_pfcp_node_t *const *kept, int num_of_kept, const ogs_pfcp_node_t *failed, ogs_pfcp_node_t **added)
{
    ogs_pfcp_node_t *used[SMF_MBS_MAX_NUM_OF_UPF], *node = NULL;
    int i, num = 0, rv = -1;
    cover_t cover;

    ogs_assert(mbs_sess);
    ogs_assert(num_of_kept <= SMF_MBS_MAX_NUM_OF_UPF);
    ogs_assert(added);

    cover_init(&cover, mbs_sess, area);
    for (i = 0; i < num_of_kept; i++) {
        used[i] = kept[i];
        cover_with(&cover, kept[i]);
    }
    if (num_of_kept && !num_of_uncovered(&cover)) {
        cover_free(&cover);
        return 0;
    }

    while (num_of_kept + num < SMF_MBS_MAX_NUM_OF_UPF) {
        node = next_upf(mbs_sess, &cover, true, used, num_of_kept + num, failed);
        if (!node)
            node = next_upf(mbs_sess, &cover, false, used, num_of_kept + num, failed);
        if (!node)
            break;
        cover_with(&cover, node);
        used[num_of_kept + num] = added[num] = node;
        num++;
        if (!num_of_uncovered(&cover))
            break;
    }
    if (!num_of_uncovered(&cover) || !area)
        rv = num || num_of_kept ? num : -1;
    cover_free(&cover);
    if (rv < 0)
        ogs_error("No associated MB-UPFs serve the area, the S-NSSAI and the DNN of the MBS session");
    return rv;
}

/* === The area that each one serves === */

int smf_mbs_upf_num_of_own_tais(const smf_mbs_sess_t *mbs_sess, const ogs_pfcp_node_t *node, ogs_pfcp_node_t *const *others,
        int num)
{
    cover_t cover;
    int i, n;

    ogs_assert(mbs_sess);
    ogs_assert(node);

    cover_init(&cover, mbs_sess, mbs_sess->mbs_service_area);
    for (i = 0; i < num; i++)
        cover_with(&cover, others[i]);
    n = num_of_gained(&cover, node);
    cover_free(&cover);
    return n;
}

int smf_mbs_upf_num_of_tais(const smf_mbs_sess_t *mbs_sess, const ogs_pfcp_node_t *node, ogs_sbi_nf_instance_t *amf)
{
    cover_t cover;
    int i, n = 0;

    ogs_assert(mbs_sess);
    ogs_assert(amf);

    cover_init(&cover, mbs_sess, mbs_sess->mbs_service_area);
    for (i = 0; i < cover.num; i++)
        if ((!node || serves_tai(mbs_sess, node, &cover.tai[i])) && ogs_sbi_amf_serves_tai(amf, &cover.tai[i]))
            n++;
    cover_free(&cover);
    return n;
}
