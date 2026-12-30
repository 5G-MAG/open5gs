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

#include "context.h"
#include "mbs-n3mb.h"
#include "mbs-upf-group.h"
#include "mbs-subsc.h"
#include "mbs-activity.h"
#include "mbs-charging.h"
#include "mbs-chf.h"
#include "n4mb-build.h"
#include "ngap-build.h"
#include "pfcp-path.h"

/* TS 29.571 V19.8.0 clauses 5.4.2 and 5.4.4.29: the NID and the gNB ID are hexadecimal, "a" to "f" or "A" to "F" */
static void to_lower_case(cJSON *item)
{
    char *p = NULL;

    if (cJSON_IsString(item))
        for (p = item->valuestring; *p; p++)
            *p = tolower((unsigned char)*p);
}

char *smf_mbs_ran_id_text(OpenAPI_global_ran_node_id_t *ran_id)
{
    cJSON *json;
    char *text;

    if (!ran_id)
        return ogs_strdup("(none)");
    json = OpenAPI_global_ran_node_id_convertToJSON(ran_id);
    if (!json)
        return ogs_strdup("(none)");
    /* the texts are compared: AMFs may write the same node in one way or the other */
    to_lower_case(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(json, "gNbId"), "gNBValue"));
    to_lower_case(cJSON_GetObjectItemCaseSensitive(json, "nid"));
    text = cJSON_PrintUnformatted(json);
    cJSON_Delete(json);
    /* cJSON allocates with its own allocator, which is ogs's */
    return text;
}

static bool tunnel_of(NGAP_UPTransportLayerInformation_t *info, bool *has_tunnel, ogs_ip_t *addr, uint32_t *teid)
{
    NGAP_GTPTunnel_t *gtp;

    if (!info || info->present != NGAP_UPTransportLayerInformation_PR_gTPTunnel || !info->choice.gTPTunnel)
        return true;    /* no tunnel offered */

    gtp = info->choice.gTPTunnel;
    memset(addr, 0, sizeof(*addr));
    if (ogs_asn_BIT_STRING_to_ip(&gtp->transportLayerAddress, addr) != OGS_OK) {
        ogs_error("N3mb DL tunnel: the transport layer address cannot be read");
        return false;
    }
    if (gtp->gTP_TEID.size != 4) {
        ogs_error("N3mb DL tunnel: the GTP-TEID has %d octets", (int)gtp->gTP_TEID.size);
        return false;
    }
    ogs_asn_OCTET_STRING_to_uint32(&gtp->gTP_TEID, teid);
    *has_tunnel = true;
    return true;
}

/* The shared NG-U unicast tunnel of an MBS Session TNL Information NG-RAN (TS 38.413 clause 9.3.2.17); for a location
 * dependent session the item of the Area Session ID. *has_tunnel stays false when it carries none. */
static bool tunnel_of_tnl_info(NGAP_MBS_SessionTNLInfoNGRAN_t *tnl, bool has_area_session_id,
        uint16_t area_session_id, bool *has_tunnel, ogs_ip_t *addr, uint32_t *teid)
{
    bool ok = true;
    int i;

    if (tnl && tnl->present == NGAP_MBS_SessionTNLInfoNGRAN_PR_locationindependent) {
        ok = tunnel_of(tnl->choice.locationindependent, has_tunnel, addr, teid);
    } else if (tnl && tnl->present == NGAP_MBS_SessionTNLInfoNGRAN_PR_locationdependent &&
            tnl->choice.locationdependent && has_area_session_id) {
        /* one item for each Area Session ID: the item of this session's part */
        for (i = 0; i < tnl->choice.locationdependent->list.count; i++) {
            NGAP_MBS_SessionTNLInfoNGRANItem_t *item = tnl->choice.locationdependent->list.array[i];

            if (item && item->mBS_AreaSessionID == area_session_id) {
                ok = tunnel_of(item->sharedNGU_UnicastTNLInformation, has_tunnel, addr, teid);
                break;
            }
        }
    }
    return ok;
}

static bool decode_response_transfer(ogs_pkbuf_t *pkbuf, NGAP_MBSSessionSetupOrModResponseTransfer_t *transfer)
{
    memset(transfer, 0, sizeof(*transfer));
    if (ogs_asn_decode(&asn_DEF_NGAP_MBSSessionSetupOrModResponseTransfer, transfer, sizeof(*transfer), pkbuf) !=
            OGS_OK) {
        ogs_error("MBS Session Setup or Modification Response Transfer: cannot decode");
        return false;
    }
    return true;
}

bool smf_mbs_n3mb_parse_response_transfer(ogs_pkbuf_t *pkbuf, bool has_area_session_id, uint16_t area_session_id,
        bool *has_tunnel, ogs_ip_t *addr, uint32_t *teid)
{
    NGAP_MBSSessionSetupOrModResponseTransfer_t transfer;
    bool ok = true;

    ogs_assert(pkbuf);
    ogs_assert(has_tunnel);
    ogs_assert(addr);
    ogs_assert(teid);

    *has_tunnel = false;
    if (!decode_response_transfer(pkbuf, &transfer))
        return false;

    ok = tunnel_of_tnl_info(transfer.mBS_SessionTNLInfoNGRAN, has_area_session_id, area_session_id, has_tunnel, addr,
            teid);

    ogs_asn_free(&asn_DEF_NGAP_MBSSessionSetupOrModResponseTransfer, &transfer);
    return ok;
}

bool smf_mbs_n3mb_parse_release_response_transfer(ogs_pkbuf_t *pkbuf, bool has_area_session_id,
        uint16_t area_session_id, bool *has_tunnel, ogs_ip_t *addr, uint32_t *teid)
{
    NGAP_MBSSessionReleaseResponseTransfer_t transfer;
    bool ok = true;

    ogs_assert(pkbuf);
    ogs_assert(has_tunnel);
    ogs_assert(addr);
    ogs_assert(teid);

    *has_tunnel = false;
    memset(&transfer, 0, sizeof(transfer));
    if (ogs_asn_decode(&asn_DEF_NGAP_MBSSessionReleaseResponseTransfer, &transfer, sizeof(transfer), pkbuf) !=
            OGS_OK) {
        ogs_error("MBS Session Release Response Transfer: cannot decode");
        return false;
    }

    /* "MBS Session TNL Information NG-RAN | O" (TS 38.413 V18.8.0 clause 9.3.5.14) */
    if (transfer.mBS_SessionTNLInfoNGRAN)
        ok = tunnel_of_tnl_info(transfer.mBS_SessionTNLInfoNGRAN, has_area_session_id, area_session_id, has_tunnel,
                addr, teid);

    ogs_asn_free(&asn_DEF_NGAP_MBSSessionReleaseResponseTransfer, &transfer);
    return ok;
}

bool smf_mbs_n3mb_parse_failure_transfer(ogs_pkbuf_t *pkbuf, int *group, long *value)
{
    NGAP_MBSSessionSetupOrModFailureTransfer_t transfer;

    ogs_assert(pkbuf);
    ogs_assert(group);
    ogs_assert(value);

    memset(&transfer, 0, sizeof(transfer));
    if (ogs_asn_decode(&asn_DEF_NGAP_MBSSessionSetupOrModFailureTransfer, &transfer, sizeof(transfer), pkbuf) !=
            OGS_OK) {
        ogs_error("MBS Session Setup or Modification Failure Transfer: cannot decode");
        return false;
    }

    if (!transfer.cause) {
        ogs_error("MBS Session Setup or Modification Failure Transfer: no Cause");
        return false;
    }
    *group = transfer.cause->present;
    switch (transfer.cause->present) {
    case NGAP_Cause_PR_radioNetwork: *value = transfer.cause->choice.radioNetwork; break;
    case NGAP_Cause_PR_transport: *value = transfer.cause->choice.transport; break;
    case NGAP_Cause_PR_nas: *value = transfer.cause->choice.nas; break;
    case NGAP_Cause_PR_protocol: *value = transfer.cause->choice.protocol; break;
    case NGAP_Cause_PR_misc: *value = transfer.cause->choice.misc; break;
    default: *value = -1; break;
    }

    ogs_asn_free(&asn_DEF_NGAP_MBSSessionSetupOrModFailureTransfer, &transfer);
    return true;
}

static ogs_mbs_service_area_t *tais_of_the_node(const NGAP_MBS_DistributionSetupRequestTransfer_t *transfer);

bool smf_mbs_n3mb_parse_distribution_request_transfer(ogs_pkbuf_t *pkbuf, OpenAPI_ngap_ie_type_e type,
        bool *has_tunnel, ogs_ip_t *addr, uint32_t *teid, ogs_mbs_service_area_t **node_tais)
{
    bool ok = true;

    ogs_assert(pkbuf);
    ogs_assert(has_tunnel);
    ogs_assert(addr);
    ogs_assert(teid);
    ogs_assert(node_tais);

    *has_tunnel = false;
    *node_tais = NULL;
    if (type == OpenAPI_ngap_ie_type_MBS_DIS_SETUP_REQ) {
        NGAP_MBS_DistributionSetupRequestTransfer_t transfer;

        memset(&transfer, 0, sizeof(transfer));
        if (ogs_asn_decode(&asn_DEF_NGAP_MBS_DistributionSetupRequestTransfer, &transfer, sizeof(transfer), pkbuf) !=
                OGS_OK) {
            ogs_error("MBS Distribution Setup Request Transfer: cannot decode");
            return false;
        }
        ok = tunnel_of(transfer.sharedNGU_UnicastTNLInformation, has_tunnel, addr, teid);
        if (ok)
            *node_tais = tais_of_the_node(&transfer);
        ogs_asn_free(&asn_DEF_NGAP_MBS_DistributionSetupRequestTransfer, &transfer);
    } else if (type == OpenAPI_ngap_ie_type_MBS_DIS_REL_REQ) {
        NGAP_MBS_DistributionReleaseRequestTransfer_t transfer;

        memset(&transfer, 0, sizeof(transfer));
        if (ogs_asn_decode(&asn_DEF_NGAP_MBS_DistributionReleaseRequestTransfer, &transfer, sizeof(transfer), pkbuf) !=
                OGS_OK) {
            ogs_error("MBS Distribution Release Request Transfer: cannot decode");
            return false;
        }
        ok = tunnel_of(transfer.sharedNGU_UnicastTNLInformation, has_tunnel, addr, teid);
        ogs_asn_free(&asn_DEF_NGAP_MBS_DistributionReleaseRequestTransfer, &transfer);
    } else {
        ogs_error("N2 MBS Session Management container of type [%s] in a ContextUpdate",
                OpenAPI_ngap_ie_type_ToString(type));
        return false;
    }
    return ok;
}

/* The TAI MBS Support List: “Supported TAs in the NG-RAN node.” (TS 38.413 V19.4.0 clause 9.3.5.7). NULL without it. */
static ogs_mbs_service_area_t *tais_of_the_node(const NGAP_MBS_DistributionSetupRequestTransfer_t *transfer)
{
    const NGAP_ProtocolExtensionContainer_14713P213_t *extensions =
        (const NGAP_ProtocolExtensionContainer_14713P213_t *)transfer->iE_Extensions;
    ogs_mbs_service_area_t *tais = NULL;
    int i, k;

    for (i = 0; extensions && i < extensions->list.count; i++) {
        const NGAP_MBS_DistributionSetupRequestTransfer_ExtIEs_t *ie = extensions->list.array[i];
        const NGAP_TAIMBSSupportList_t *list = NULL;

        if (!ie || ie->id != NGAP_ProtocolIE_ID_id_TAIMBSSupportList || tais)
            continue;
        list = ie->extensionValue.choice.TAIMBSSupportList;
        if (!list || !list->list.count)
            continue;
        tais = ogs_calloc(1, sizeof(*tais));
        ogs_assert(tais);
        tais->tai_list = ogs_calloc(1, sizeof(*tais->tai_list));
        ogs_assert(tais->tai_list);
        for (k = 0; k < list->list.count; k++) {
            ogs_tai_t *tai = ogs_calloc(1, sizeof(*tai));
            ogs_5gs_tai_t value;

            ogs_assert(tai);
            ogs_ngap_ASN_to_5gs_tai(list->list.array[k]->tAI, &value);
            tai->plmn_id = value.plmn_id;
            tai->tac = ogs_uint24_to_0string(value.tac);
            ogs_assert(tai->tac);
            ogs_list_add(tais->tai_list, tai);
        }
    }
    return tais;
}

/* A chargeable event of the tunnel (TS 32.279 V19.0.0 table 5.2.1.2-1). \p told: the MB-UPF is told of the change, and asked
 * then for its usage reports; otherwise it is asked for them here. */
static void charge_tunnel(smf_mbs_sess_t *mbs_sess, const smf_mbs_dl_tunnel_t *tunnel, bool established, bool told)
{
    smf_mbs_upf_t *upf = smf_mbs_sess_charging_upf(mbs_sess);
    bool query = upf != NULL;
    smf_n4mb_modification_t mod;

    if (query && !(told && tunnel->upf == upf) && upf->upf_n4mb_seid) {
        memset(&mod, 0, sizeof(mod));
        mod.query_all_urrs = true;
        query = smf_5gc_pfcp_n4mb_send_session_modification_request(upf, &mod) == OGS_OK;
    }
    if (tunnel->n19mb)
        /* "Connection established with UPF" and "Connection released with UPF" */
        smf_mbs_chf_upf_connection_event(mbs_sess, established, query);
    else
        /* "Connection established with NG-RAN" and "Connection released with NG-RAN" */
        smf_mbs_chf_connection_event(mbs_sess, established, tunnel->ran_id, query);
}

/* Whether the MB-UPF is to stop sending to the tunnel with the ID: no node has it any more */
static bool tunnel_id_is_unused(smf_mbs_sess_t *mbs_sess, uint16_t unicast_params_id)
{
    smf_mbs_dl_tunnel_t *tunnel = NULL;

    ogs_list_for_each(&mbs_sess->dl_tunnel_list, tunnel)
        if (tunnel->unicast_params_id == unicast_params_id)
            return false;
    return true;
}

/* Another node with the same tunnel endpoint at the same MB-UPF, by TS 23.247 V19.3.0 clause 7.2.1.4: “If the MB-SMF receives the
 * unicast DL tunnel Info in step 3 in a deployment where NG-RAN nodes share a common user plane entity, the MB-SMF only
 * establishes the shared tunnel towards the DL GTP tunnel endpoint if the shared tunnel has not yet been established” (step 4) */
static smf_mbs_dl_tunnel_t *node_with_the_same_tunnel(smf_mbs_sess_t *mbs_sess, const smf_mbs_dl_tunnel_t *tunnel)
{
    smf_mbs_dl_tunnel_t *other = NULL;

    ogs_list_for_each(&mbs_sess->dl_tunnel_list, other)
        if (other != tunnel && other->upf == tunnel->upf && other->teid == tunnel->teid &&
                memcmp(&other->addr, &tunnel->addr, sizeof(other->addr)) == 0)
            return other;
    return NULL;
}

bool smf_mbs_dl_tunnel_is_repeated(smf_mbs_sess_t *mbs_sess, const smf_mbs_dl_tunnel_t *tunnel)
{
    smf_mbs_dl_tunnel_t *other = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(tunnel);

    ogs_list_for_each(&mbs_sess->dl_tunnel_list, other) {
        if (other == tunnel)
            return false;
        if (other->unicast_params_id == tunnel->unicast_params_id)
            return true;
    }
    return false;
}

/* The DL tunnel \p tunnel is gone: removed from the session, and the change recorded for the MB-UPF, unless other nodes
 * have the same one. TS 23.247 V19.3.0 clause 7.2.2.4: “If the related DL GTP tunnel is not in use by other NG-RAN
 * nodes the MB-SMF sends N4mb Session Modification to the MB-UPF to release the N3mb tunnel” (step 4). Returns 1. */
static int remove_dl_tunnel(smf_mbs_sess_t *mbs_sess, smf_mbs_dl_tunnel_t *tunnel,
        smf_mbs_tunnel_changes_t *tunnel_changes)
{
    smf_mbs_dl_tunnel_t gone = *tunnel;
    bool unused = false;

    gone.ran_id = ogs_strdup(tunnel->ran_id);
    smf_mbs_sess_dl_tunnel_remove(mbs_sess, tunnel);
    unused = tunnel_id_is_unused(mbs_sess, gone.unicast_params_id);
    if (unused && tunnel_changes && tunnel_changes->count < SMF_MBS_MAX_TUNNEL_CHANGES) {
        smf_mbs_tunnel_change_t *tc = &tunnel_changes->change[tunnel_changes->count++];

        memset(tc, 0, sizeof(*tc));
        tc->upf = gone.upf;
        tc->has_remove = true;
        tc->remove_id = gone.unicast_params_id;
    }
    charge_tunnel(mbs_sess, &gone, false, unused && !gone.upf->without_tunnels);
    ogs_free(gone.ran_id);
    return 1;
}

/* The MB-UPF that is to send to the DL tunnel. An NG-RAN node that a multicast MBS session reaches through several AMFs keeps the
 * one that it has while any of them has it: it gets one copy of the data. */
static smf_mbs_upf_t *upf_of_tunnel(smf_mbs_sess_t *mbs_sess, const smf_mbs_amf_t *amf, const char *ran_id, bool n19mb,
        const smf_mbs_dl_tunnel_t *old)
{
    smf_mbs_shared_node_t *node = NULL;

    /* [Implementation-defined] Jaime (UPV): the UPFs get the data by N19mb from the first MB-UPF of the MBS session. TS 29.244
     * V19.6.0 clause 5.34.3.1 NOTE 2 counts on one MB-UPF for N19mb, and Nmbsmf_MBSSession_ContextUpdate does not tell the
     * area of the UPF. */
    if (n19mb)
        return mbs_sess->upf;
    if (amf)
        return amf->upf;
    if (old)
        ogs_list_for_each(&mbs_sess->shared_node_list, node)
            if (node->upf == old->upf && strcmp(node->ran_id, ran_id) == 0)
                return old->upf;
    return smf_mbs_sess_upf_of_ran(mbs_sess, ran_id);
}

/* The DL tunnel of the NG-RAN node \p ran_id, or for \p n19mb of the UPF that it names, taken in; the change for the MB-UPF is
 * recorded in \p tunnel_changes when there is room. Returns 1 when the MB-UPF is to be told of a change, else 0. */
static int set_dl_tunnel(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf, const char *ran_id, bool n19mb, const ogs_ip_t *addr,
        uint32_t teid, smf_mbs_tunnel_changes_t *tunnel_changes)
{
    smf_mbs_dl_tunnel_t *old = smf_mbs_sess_dl_tunnel_find(mbs_sess, ran_id);
    smf_mbs_dl_tunnel_t *tunnel = NULL, *same = NULL, was;
    smf_mbs_upf_t *upf = upf_of_tunnel(mbs_sess, amf, ran_id, n19mb, old);
    smf_mbs_tunnel_change_t tc;
    uint16_t old_id = 0;
    bool changed = false;

    /* another MB-UPF is to send to the node: the one that did stops. The ContextUpdates that set it up are still to be answered. */
    memset(&was, 0, sizeof(was));
    if (old && old->upf != upf) {
        was = *old;
        old->num_of_waiting = 0;
        remove_dl_tunnel(mbs_sess, old, tunnel_changes);
        old = NULL;
    }
    old_id = old ? old->unicast_params_id : 0;

    tunnel = smf_mbs_sess_dl_tunnel_set(mbs_sess, ran_id, addr, teid, &changed);
    tunnel->upf = upf;
    tunnel->n19mb = n19mb;
    if (was.num_of_waiting) {
        tunnel->setup_id = was.setup_id;
        memcpy(tunnel->waiting, was.waiting, sizeof(tunnel->waiting));
        tunnel->num_of_waiting = was.num_of_waiting;
    }
    /* the AMF through which the NG-RAN node serves the session is the one a later ContextUpdate for it goes to */
    tunnel->amf_id = amf ? amf->id : 0;
    ogs_info("%s [%s] %s DL tunnel TEID[0x%x]%s", n19mb ? "UPF" : "NG-RAN", ran_id, n19mb ? "N19mb" : "N3mb", teid,
            changed ? "" : " (unchanged)");
    if (!changed)
        return 0;

    memset(&tc, 0, sizeof(tc));
    tc.upf = upf;
    same = node_with_the_same_tunnel(mbs_sess, tunnel);
    if (same) {
        tunnel->unicast_params_id = same->unicast_params_id;
    } else {
        /* another tunnel of a node that had one is a new one for the MB-UPF: it gets a new ID */
        if (old)
            tunnel->unicast_params_id = ++mbs_sess->next_dl_tunnel_id;
        tc.has_add = true;
        tc.add_addr = tunnel->addr;
        tc.add_teid = tunnel->teid;
        tc.add_id = tunnel->unicast_params_id;
    }
    if (old_id && tunnel_id_is_unused(mbs_sess, old_id)) {
        tc.has_remove = true;
        tc.remove_id = old_id;
    }
    charge_tunnel(mbs_sess, tunnel, true, (tc.has_add || tc.has_remove) && !upf->without_tunnels);
    if (!tc.has_add && !tc.has_remove)
        return 0;
    if (tunnel_changes && tunnel_changes->count < SMF_MBS_MAX_TUNNEL_CHANGES)
        tunnel_changes->change[tunnel_changes->count++] = tc;
    return 1;
}

void smf_mbs_sess_move_tunnel(smf_mbs_sess_t *mbs_sess, smf_mbs_dl_tunnel_t *tunnel, smf_mbs_tunnel_changes_t *tunnel_changes)
{
    smf_mbs_dl_tunnel_t was = *tunnel;

    ogs_assert(mbs_sess);
    ogs_assert(tunnel);

    was.ran_id = ogs_strdup(tunnel->ran_id);
    ogs_assert(was.ran_id);
    set_dl_tunnel(mbs_sess, was.amf_id ? smf_mbs_sess_amf_find(mbs_sess, was.amf_id) : NULL, was.ran_id, was.n19mb, &was.addr,
            was.teid, tunnel_changes);
    ogs_free(was.ran_id);
}

/* The name of a UPF in the list of the DL tunnels, by its tunnel: the ContextUpdate that ends it names it so. No NG-RAN node
 * has a name like it, theirs are JSON objects. */
static void name_upf(char *name, size_t size, const ogs_ip_t *addr, uint32_t teid)
{
    char buf[INET6_ADDRSTRLEN] = "";

    if (addr->ipv4)
        inet_ntop(AF_INET, &addr->addr, buf, sizeof(buf));
    else
        inet_ntop(AF_INET6, addr->addr6, buf, sizeof(buf));
    ogs_snprintf(name, size, "UPF [%s] TEID[0x%x]", buf, teid);
}

smf_mbs_dl_tunnel_t *smf_mbs_sess_take_upf_tunnel(smf_mbs_sess_t *mbs_sess, const ogs_ip_t *addr, uint32_t teid,
        smf_mbs_tunnel_changes_t *tunnel_changes)
{
    char name[INET6_ADDRSTRLEN + 32];

    ogs_assert(mbs_sess);
    ogs_assert(addr);
    ogs_assert(tunnel_changes);

    name_upf(name, sizeof(name), addr, teid);
    set_dl_tunnel(mbs_sess, NULL, name, true, addr, teid, tunnel_changes);
    return smf_mbs_sess_dl_tunnel_find(mbs_sess, name);
}

bool smf_mbs_sess_remove_upf_tunnel(smf_mbs_sess_t *mbs_sess, const ogs_ip_t *addr, uint32_t teid,
        smf_mbs_tunnel_changes_t *tunnel_changes)
{
    smf_mbs_dl_tunnel_t *tunnel = NULL;
    char name[INET6_ADDRSTRLEN + 32];

    ogs_assert(mbs_sess);
    ogs_assert(addr);

    name_upf(name, sizeof(name), addr, teid);
    tunnel = smf_mbs_sess_dl_tunnel_find(mbs_sess, name);
    return tunnel && remove_dl_tunnel(mbs_sess, tunnel, tunnel_changes);
}

int smf_mbs_sess_take_shared_tunnel(smf_mbs_sess_t *mbs_sess, const char *ran_id, const ogs_ip_t *addr, uint32_t teid,
        smf_mbs_tunnel_changes_t *tunnel_changes)
{
    smf_mbs_dl_tunnel_t *tunnel = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(ran_id);
    ogs_assert(tunnel_changes);

    if (addr)
        return set_dl_tunnel(mbs_sess, NULL, ran_id, false, addr, teid, tunnel_changes);

    tunnel = smf_mbs_sess_dl_tunnel_find(mbs_sess, ran_id);
    return tunnel ? remove_dl_tunnel(mbs_sess, tunnel, tunnel_changes) : 0;
}

int smf_mbs_sess_remove_tunnels_without_shared_delivery(
        smf_mbs_sess_t *mbs_sess, smf_mbs_tunnel_changes_t *tunnel_changes)
{
    smf_mbs_dl_tunnel_t *tunnel = NULL, *next = NULL;
    int removed = 0;

    ogs_assert(mbs_sess);
    ogs_assert(tunnel_changes);

    ogs_list_for_each_safe(&mbs_sess->dl_tunnel_list, next, tunnel) {
        smf_mbs_shared_node_t *node = NULL;

        if (tunnel->n19mb)
            continue;
        ogs_list_for_each(&mbs_sess->shared_node_list, node)
            if (strcmp(node->ran_id, tunnel->ran_id) == 0)
                break;
        if (node)
            continue;
        if (tunnel_changes->count >= SMF_MBS_MAX_TUNNEL_CHANGES) {
            /* the MB-UPF is told of these ones now, and of the rest by the caller */
            smf_mbs_tunnel_changes_t full = *tunnel_changes;

            full.stream_id = OGS_INVALID_POOL_ID;
            full.modify_flags = 0;
            smf_mbs_sess_send_tunnel_changes(mbs_sess, &full);
            tunnel_changes->count = 0;
        }
        removed += remove_dl_tunnel(mbs_sess, tunnel, tunnel_changes);
    }
    return removed;
}

/* No DL tunnel of the MB-UPF is left: the FARs send by unicast no more. Returns true when their Apply Action changed. */
static bool clear_unicast_flag(smf_mbs_upf_t *upf)
{
    if (!(upf->apply_action & OGS_PFCP_APPLY_ACTION_MBSU))
        return false;
    upf->apply_action &= ~OGS_PFCP_APPLY_ACTION_MBSU;
    /* The Apply Action is DROP, TS 29.244 V19.6.0 clause 5.34.2.2: “if only unicast transport is used over N3mb
     * or N19mb and N3mb/N19mb DL F-TEIDs are not known yet”: no LL SSM was assigned to the session (the MB-UPF gave
     * none) and the last DL tunnel is gone */
    if (!upf->ll_ssm.dest_ip_addr.ipv4 && !upf->ll_ssm.dest_ip_addr.ipv6)
        upf->apply_action = OGS_PFCP_APPLY_ACTION_DROP;
    return true;
}

static bool has_dl_tunnel(const smf_mbs_upf_t *upf)
{
    smf_mbs_dl_tunnel_t *tunnel = NULL;

    ogs_list_for_each(&upf->mbs_sess->dl_tunnel_list, tunnel)
        if (tunnel->upf == upf)
            return true;
    return false;
}

bool smf_mbs_sess_forget_refused_tunnel(smf_mbs_sess_t *mbs_sess, uint16_t unicast_params_id)
{
    smf_mbs_dl_tunnel_t *tunnel = NULL, *next = NULL;
    smf_mbs_upf_t *upf = NULL;
    bool found = false;

    ogs_assert(mbs_sess);

    ogs_list_for_each_safe(&mbs_sess->dl_tunnel_list, next, tunnel) {
        if (tunnel->unicast_params_id != unicast_params_id)
            continue;
        ogs_error("MBS session mbsSessionRef[%s]: the MB-UPF did not take the DL tunnel of [%s]",
                mbs_sess->mbs_session_ref, tunnel->ran_id);
        upf = tunnel->upf;
        smf_mbs_sess_shared_node_remove_ran(mbs_sess, tunnel->ran_id);
        remove_dl_tunnel(mbs_sess, tunnel, NULL);
        found = true;
    }
    if (found && !has_dl_tunnel(upf))
        clear_unicast_flag(upf);
    return found;
}

/* The items of the other parts of a location dependent session in the MBS Session TNL Information NG-RAN \p tnl that came in
 * an answer to one of them, whose AMF is \p amf: a node sends those of all the areas that it broadcasts (TS 23.247 V19.3.0
 * clause 7.3.4: “The NG-RAN responds for service areas it handles with the Area Session ID(s) and DL tunnel endpoint(s) for the DL
 * tunnel(s) from MB-SMF if unicast transport applies over N3mb between MB-UPF and NG-RAN.”). */
static void take_tunnels_of_other_parts(smf_mbs_sess_t *mbs_sess, const smf_mbs_amf_t *amf, const char *ran_id,
        NGAP_MBS_SessionTNLInfoNGRAN_t *tnl)
{
    smf_mbs_sess_t *part = NULL;

    while ((part = smf_mbs_sess_next_part(mbs_sess, part))) {
        smf_mbs_tunnel_changes_t changes;
        smf_mbs_amf_t *its_amf = NULL;
        bool has_tunnel = false;
        ogs_ip_t addr;
        uint32_t teid = 0;

        if (!tunnel_of_tnl_info(tnl, true, part->area_session_id, &has_tunnel, &addr, &teid) || !has_tunnel)
            continue;
        ogs_list_for_each(&part->amf_list, its_amf)
            if (amf && amf->nf_instance_id && its_amf->nf_instance_id &&
                    strcmp(amf->nf_instance_id, its_amf->nf_instance_id) == 0)
                break;
        if (!its_amf)
            continue;
        memset(&changes, 0, sizeof(changes));
        if (set_dl_tunnel(part, its_amf, ran_id, false, &addr, teid, &changes))
            smf_mbs_sess_send_tunnel_changes(part, &changes);
    }
}

int smf_mbs_sess_take_amf_answer(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf,
        OpenAPI_operation_status_e operation_status, OpenAPI_list_t *n2_mbs_sm_info_list, ogs_sbi_message_t *recvmsg,
        smf_mbs_tunnel_changes_t *tunnel_changes)
{
    OpenAPI_lnode_t *node;
    int changes = 0;

    if (tunnel_changes)
        memset(tunnel_changes, 0, sizeof(*tunnel_changes));

    ogs_assert(mbs_sess);
    ogs_assert(recvmsg);

    /* TS 29.518 V18.14.0 table 6.5.6.2.3-1, operationStatus: "This IE shall be present and indicate the completion
     * of the MBS session start operation, if the AMF received the NG-RAN responses from all involved NG-RAN(s)." The
     * session has started when every AMF that holds a context says so (TS 23.247 V18.8.0 cl. 7.3.5: "the MB-SMF may
     * wait until it has received a Namf_MBSBroadcast_ContextCreate Response or Namf_MBSBroadcast_
     * ContextStatusNotify with the indication of the completion of the operation from each AMF ... before
     * determining that the Broadcast MBS session has been started"). */
    if (amf && operation_status == OpenAPI_operation_status_MBS_SESSION_START_COMPLETE)
        amf->start_complete = true;
    if (!mbs_sess->started && amf && operation_status == OpenAPI_operation_status_MBS_SESSION_START_COMPLETE) {
        smf_mbs_amf_t *other = NULL;
        bool all = true;

        ogs_list_for_each(&mbs_sess->amf_list, other)
            if (other->mbs_context_ref && !other->start_complete)
                all = false;
        if (all) {
            mbs_sess->started = true;
            if (ogs_strcasecmp(mbs_sess->service_type, "BROADCAST") == 0)
                smf_mbs_sess_report_broadcast_delivery_status(mbs_sess, OpenAPI_broadcast_delivery_status_STARTED);
        }
    }

    if (!n2_mbs_sm_info_list)
        return 0;

    OpenAPI_list_for_each(n2_mbs_sm_info_list, node) {
        OpenAPI_n2_mbs_sm_info_t *info = node->data;
        char *ran_id = NULL;
        ogs_pkbuf_t *pkbuf = NULL;
        smf_mbs_dl_tunnel_t *tunnel = NULL;

        if (!info)
            continue;
        ran_id = smf_mbs_ran_id_text(info->ran_id);
        if (info->ngap_data && info->ngap_data->content_id)
            pkbuf = ogs_sbi_find_part_by_content_id(recvmsg, info->ngap_data->content_id);

        switch (info->ngap_ie_type) {
        case OpenAPI_ngap_ie_type_MBS_SES_RSP: {
            NGAP_MBSSessionSetupOrModResponseTransfer_t transfer;
            bool has_tunnel = false;
            ogs_ip_t addr;
            uint32_t teid = 0;

            if (!pkbuf) {
                ogs_warn("MBS Session Setup or Modification Response Transfer of NG-RAN [%s] is not in the message",
                        ran_id);
                break;
            }
            if (mbs_sess->location_dependent && decode_response_transfer(pkbuf, &transfer)) {
                take_tunnels_of_other_parts(mbs_sess, amf, ran_id, transfer.mBS_SessionTNLInfoNGRAN);
                ogs_asn_free(&asn_DEF_NGAP_MBSSessionSetupOrModResponseTransfer, &transfer);
            }
            if (!smf_mbs_n3mb_parse_response_transfer(pkbuf, mbs_sess->location_dependent, mbs_sess->area_session_id,
                        &has_tunnel, &addr, &teid))
                break;
            if (!has_tunnel) {
                ogs_debug("NG-RAN [%s] offers no N3mb unicast tunnel", ran_id);
                break;
            }
            changes += set_dl_tunnel(mbs_sess, amf, ran_id, false, &addr, teid, tunnel_changes);
            break;
        }
        case OpenAPI_ngap_ie_type_MBS_SES_FAIL: {
            int group = 0;
            long value = 0;

            if (pkbuf && smf_mbs_n3mb_parse_failure_transfer(pkbuf, &group, &value))
                ogs_error("NG-RAN [%s] could not set up or modify the MBS session: cause group [%d] value [%ld]",
                        ran_id, group, value);
            else
                ogs_error("NG-RAN [%s] could not set up or modify the MBS session", ran_id);
            /* A node that holds a DL tunnel failed to modify its session (TS 38.413 V19.4.0 clause 8.17.2.3), and serves
             * it as it was: the tunnel stays until the session is released there. */
            break;
        }
        case OpenAPI_ngap_ie_type_MBS_SES_REL_RSP: {
            bool has_tunnel = false;
            ogs_ip_t addr;
            uint32_t teid = 0;
            smf_mbs_dl_tunnel_t *indicated = NULL;

            /* The NG-RAN released the session: its tunnel is gone (TS 23.247 cl. 7.3.2 step 7). TS 29.518 V18.14.0
             * clause 6.5.6.4.2.2, note of table 6.5.6.4.2.2-1: "An MBS Session Release Response Transfer IE shall
             * only be sent to the MB-SMF during a Broadcast MBS Session Release Require procedure (see clause 7.3.6
             * of TS 23.247 [55]), when unicast transport applies over N3mb, to transfer the DL F-TEID of the NG-RAN
             * node in which the MBS session has been released and towards which the delivery of MBS data shall be
             * stopped." So the tunnel the transfer names is stopped as well as the one held for that NG-RAN. */
            memset(&addr, 0, sizeof(addr));
            if (pkbuf && !smf_mbs_n3mb_parse_release_response_transfer(pkbuf, mbs_sess->location_dependent,
                        mbs_sess->area_session_id, &has_tunnel, &addr, &teid))
                ogs_warn("MBS Session Release Response Transfer of NG-RAN [%s] cannot be read", ran_id);
            if (has_tunnel) {
                ogs_list_for_each(&mbs_sess->dl_tunnel_list, tunnel) {
                    if (tunnel->teid == teid && tunnel->addr.ipv4 == addr.ipv4 && tunnel->addr.ipv6 == addr.ipv6 &&
                            (addr.ipv4 ? tunnel->addr.addr == addr.addr :
                             memcmp(tunnel->addr.addr6, addr.addr6, sizeof(addr.addr6)) == 0)) {
                        indicated = tunnel;
                        break;
                    }
                }
                if (!indicated)
                    ogs_warn("MBS Session Release Response Transfer of NG-RAN [%s] names a DL tunnel this MB-SMF "
                            "does not hold (TEID 0x%x)", ran_id, teid);
            }
            tunnel = smf_mbs_sess_dl_tunnel_find(mbs_sess, ran_id);
            if (indicated) {
                changes += remove_dl_tunnel(mbs_sess, indicated, tunnel_changes);
                if (indicated == tunnel)
                    tunnel = NULL;
            }
            if (tunnel)
                changes += remove_dl_tunnel(mbs_sess, tunnel, tunnel_changes);
            break;
        }
        case OpenAPI_ngap_ie_type_BC_TRA_REQ:
            break;      /* smf_mbs_sess_answer_transport_requests() */
        default:
            ogs_warn("N2 MBS Session Management container of type [%s] from NG-RAN [%s] is not handled",
                    OpenAPI_ngap_ie_type_ToString(info->ngap_ie_type), ran_id);
            break;
        }
        ogs_free(ran_id);
    }

    return changes;
}

/* The answer to one Broadcast Session Transport Request Transfer container (TS 38.413 clauses 8.17.5, 9.3.5.15 to
 * 9.3.5.17): the Response Transfer when the shared NG-U transport is taken in, the Failure Transfer with a Cause when
 * it cannot be. */
static bool transport_answer_add(smf_mbs_transport_answer_t *answers, int *count, int max,
        OpenAPI_global_ran_node_id_t *ran_id, ogs_pkbuf_t *transfer, bool failure)
{
    if (!transfer || *count >= max) {
        ogs_error("Broadcast Session Transport Request Transfer: no answer for a container (%s)",
                transfer ? "no room" : "cannot encode");
        if (transfer)
            ogs_pkbuf_free(transfer);
        return false;
    }
    answers[*count].ran_id = ran_id;
    answers[*count].transfer = transfer;
    answers[*count].failure = failure;
    (*count)++;
    return true;
}

int smf_mbs_sess_answer_transport_requests(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf,
        OpenAPI_list_t *n2_mbs_sm_info_list, ogs_sbi_message_t *recvmsg, smf_mbs_tunnel_changes_t *tunnel_changes, smf_mbs_transport_answer_t *answers,
        int max_answers)
{
    OpenAPI_lnode_t *node;
    int count = 0;

    ogs_assert(mbs_sess);
    ogs_assert(recvmsg);
    ogs_assert(answers);

    if (tunnel_changes)
        memset(tunnel_changes, 0, sizeof(*tunnel_changes));
    if (!n2_mbs_sm_info_list)
        return 0;

    /* TS 29.518 V18.14.0 table 6.5.6.2.4-1: "n2MbsSmInfoList | array(N2MbsSmInfo) | O | 1..10". A longer list is not
     * a notification this MB-SMF can answer container by container, and answering a part of it would leave the
     * rest of the NG-RAN nodes without the answer to their request. */
    if (n2_mbs_sm_info_list->count > SMF_MBS_MAX_TRANSPORT_ANSWERS) {
        ogs_error("n2MbsSmInfoList has [%d] containers, more than the [%d] of table 6.5.6.2.4-1",
                (int)n2_mbs_sm_info_list->count, SMF_MBS_MAX_TRANSPORT_ANSWERS);
        return -1;
    }
    {
        int requests = 0;

        OpenAPI_list_for_each(n2_mbs_sm_info_list, node) {
            OpenAPI_n2_mbs_sm_info_t *info = node->data;

            if (info && info->ngap_ie_type == OpenAPI_ngap_ie_type_BC_TRA_REQ)
                requests++;
        }
        if (requests > max_answers) {
            ogs_error("[%d] Broadcast Session Transport Request Transfer containers, room for [%d] answers",
                    requests, max_answers);
            return -1;
        }
    }

    OpenAPI_list_for_each(n2_mbs_sm_info_list, node) {
        OpenAPI_n2_mbs_sm_info_t *info = node->data;
        NGAP_BroadcastTransportRequestTransfer_t transfer;
        ogs_pkbuf_t *pkbuf = NULL;
        char *ran_id = NULL;
        bool has_tunnel = false, decoded = false;
        ogs_ip_t addr;
        uint32_t teid = 0;
        NGAP_Cause_PR group = NGAP_Cause_PR_protocol;
        long cause = NGAP_CauseProtocol_transfer_syntax_error;
        ogs_tmgi_t transfer_tmgi;

        if (!info || info->ngap_ie_type != OpenAPI_ngap_ie_type_BC_TRA_REQ)
            continue;

        ran_id = smf_mbs_ran_id_text(info->ran_id);
        memset(&transfer, 0, sizeof(transfer));
        memset(&transfer_tmgi, 0, sizeof(transfer_tmgi));
        if (info->ngap_data && info->ngap_data->content_id)
            pkbuf = ogs_sbi_find_part_by_content_id(recvmsg, info->ngap_data->content_id);

        if (!pkbuf) {
            ogs_warn("Broadcast Session Transport Request Transfer of NG-RAN [%s] is not in the message", ran_id);
        } else if (ogs_asn_decode(&asn_DEF_NGAP_BroadcastTransportRequestTransfer, &transfer, sizeof(transfer),
                    pkbuf) != OGS_OK) {
            ogs_error("Broadcast Session Transport Request Transfer of NG-RAN [%s]: cannot decode", ran_id);
        } else {
            decoded = transfer.mBS_SessionID && transfer.mBS_SessionID->tMGI.size == 6;   /* TMGI ::= OCTET STRING (SIZE(6)) */
            if (decoded)
                ogs_ngap_ASN_to_5gs_tmgi(&transfer.mBS_SessionID->tMGI, &transfer_tmgi);
            if (!decoded) {
                ogs_error("Broadcast Session Transport Request Transfer of NG-RAN [%s]: the TMGI is not 6 octets",
                        ran_id);
            } else if (!transfer_tmgi.mbs_service_id || !mbs_sess->tmgi ||
                    ogs_strcasecmp(transfer_tmgi.mbs_service_id, mbs_sess->tmgi->mbs_service_id) != 0 ||
                    memcmp(&transfer_tmgi.plmn_id, &mbs_sess->tmgi->plmn_id, sizeof(transfer_tmgi.plmn_id)) != 0) {
                /* TS 38.413 clause 9.3.1.2: "Unknown MBS Session ID | The action failed because the MBS Session ID
                 * is unknown." */
                ogs_warn("Broadcast Session Transport Request Transfer of NG-RAN [%s]: another MBS Session ID", ran_id);
                group = NGAP_Cause_PR_radioNetwork;
                cause = NGAP_CauseRadioNetwork_unknown_MBS_Session_ID;
                decoded = false;
            } else if (!tunnel_of_tnl_info(transfer.mBS_SessionTNLInfoNGRAN, mbs_sess->location_dependent,
                        mbs_sess->area_session_id, &has_tunnel, &addr, &teid)) {
                decoded = false;    /* a transport layer address or TEID that cannot be read: a syntax error */
            }
        }

        if (decoded) {
            /* TS 38.413 clause 8.17.5.2: "If the Shared NG-U Unicast TNL Information IE is included in the MBS
             * Session TNL Information NG-RAN IE within the MBS Session Transport Request Transfer IE in the
             * BROADCAST SESSION TRANSPORT REQUEST message, the MB-SMF shall use the included information as the
             * downlink termination point for the shared NG-U transport." */
            if (has_tunnel)
                set_dl_tunnel(mbs_sess, amf, ran_id, false, &addr, teid, tunnel_changes);
            else
                ogs_debug("NG-RAN [%s] offers no N3mb unicast tunnel in its Broadcast Session Transport Request",
                        ran_id);
            take_tunnels_of_other_parts(mbs_sess, amf, ran_id, transfer.mBS_SessionTNLInfoNGRAN);
            transport_answer_add(answers, &count, max_answers, info->ran_id,
                    ngap_build_broadcast_transport_response_transfer(mbs_sess->tmgi, mbs_sess->mbs_session_id.nid), false);
        } else {
            transport_answer_add(answers, &count, max_answers, info->ran_id,
                    ngap_build_broadcast_transport_failure_transfer(mbs_sess->tmgi, mbs_sess->mbs_session_id.nid, group, cause), true);
        }

        if (pkbuf)
            ogs_asn_free(&asn_DEF_NGAP_BroadcastTransportRequestTransfer, &transfer);
        if (transfer_tmgi.mbs_service_id)
            ogs_free(transfer_tmgi.mbs_service_id);
        ogs_free(ran_id);
    }

    return count;
}

static bool set_unicast_flag(smf_mbs_upf_t *upf, const smf_mbs_tunnel_change_t *change, bool last);
static int send_tunnel_change(smf_mbs_upf_t *upf, const smf_mbs_tunnel_change_t *change, bool query, bool last,
        ogs_pool_id_t stream_id, uint64_t modify_flags);

int smf_mbs_sess_send_tunnel_changes(smf_mbs_sess_t *mbs_sess, const smf_mbs_tunnel_changes_t *changes)
{
    smf_mbs_upf_t *charging_upf = NULL;
    int i, k, failures = 0, last_sent = -1;

    ogs_assert(mbs_sess);
    ogs_assert(changes);

    charging_upf = smf_mbs_sess_charging_upf(mbs_sess);
    for (i = 0; i < changes->count; i++)
        if (!smf_mbs_upf_is_pending(changes->change[i].upf) && !changes->change[i].upf->deleting &&
                !changes->change[i].upf->without_tunnels)
            last_sent = i;

    for (i = 0; i < changes->count; i++) {
        const smf_mbs_tunnel_change_t *change = &changes->change[i];
        smf_mbs_upf_t *upf = change->upf;
        bool query = upf == charging_upf, last = true;

        if (upf->deleting)
            continue;
        /* The PFCP session of an MBS session whose restoration after an MB-UPF restart is pending is not at the MB-UPF
         * yet (TS 23.527 V18.6.0 clause 8.2.2: the MB-SMF "may start restoring the PFCP sessions ... by following PFCP
         * requirements for establishing a PFCP session"): smf_mbs_upf_send_missing_tunnels() tells it of them. */
        if (smf_mbs_upf_is_pending(upf))
            continue;
        for (k = 0; k < changes->count; k++) {
            if (changes->change[k].upf != upf)
                continue;
            if (k < i)
                query = false;
            if (k > i)
                last = false;
        }
        /* the MB-UPF gets the tunnels at the activation */
        if (upf->without_tunnels) {
            set_unicast_flag(upf, change, last);
            continue;
        }
        if (send_tunnel_change(upf, change, query, last, i == last_sent ? changes->stream_id : OGS_INVALID_POOL_ID,
                    i == last_sent ? changes->modify_flags : 0) != OGS_OK) {
            ogs_error("The MB-UPF could not be told of the N3mb DL tunnel change [%d] of mbsSessionRef[%s]", i,
                    mbs_sess->mbs_session_ref);
            failures++;
        }
    }

    return failures;
}

static bool has_tunnel_id(const smf_mbs_upf_t *upf, uint16_t unicast_params_id);
static bool was_given_tunnel_id(const smf_mbs_upf_t *upf, uint16_t unicast_params_id);
static smf_mbs_tunnel_change_t *add_change(smf_mbs_tunnel_changes_t *changes, smf_mbs_upf_t *upf);

void smf_mbs_upf_send_missing_tunnels(smf_mbs_upf_t *upf)
{
    smf_mbs_sess_t *mbs_sess = NULL;
    smf_mbs_dl_tunnel_t *tunnel = NULL;
    smf_mbs_tunnel_changes_t changes;
    smf_mbs_tunnel_change_t *change = NULL;
    int i;

    ogs_assert(upf);
    mbs_sess = upf->mbs_sess;

    memset(&changes, 0, sizeof(changes));
    for (i = 0; i < upf->num_of_given_tunnels; i++) {
        if (has_tunnel_id(upf, upf->given_tunnel_id[i]))
            continue;
        change = add_change(&changes, upf);
        change->has_remove = true;
        change->remove_id = upf->given_tunnel_id[i];
    }
    ogs_list_for_each(&mbs_sess->dl_tunnel_list, tunnel) {
        if (tunnel->upf != upf || smf_mbs_dl_tunnel_is_repeated(mbs_sess, tunnel) ||
                was_given_tunnel_id(upf, tunnel->unicast_params_id))
            continue;
        change = add_change(&changes, upf);
        change->has_add = true;
        change->add_addr = tunnel->addr;
        change->add_teid = tunnel->teid;
        change->add_id = tunnel->unicast_params_id;
    }
    if (changes.count)
        smf_mbs_sess_send_tunnel_changes(mbs_sess, &changes);
}

static bool has_tunnel_id(const smf_mbs_upf_t *upf, uint16_t unicast_params_id)
{
    smf_mbs_dl_tunnel_t *tunnel = NULL;

    ogs_list_for_each(&upf->mbs_sess->dl_tunnel_list, tunnel)
        if (tunnel->upf == upf && tunnel->unicast_params_id == unicast_params_id)
            return true;
    return false;
}

static bool was_given_tunnel_id(const smf_mbs_upf_t *upf, uint16_t unicast_params_id)
{
    int i;

    for (i = 0; i < upf->num_of_given_tunnels; i++)
        if (upf->given_tunnel_id[i] == unicast_params_id)
            return true;
    return false;
}

/* One more change for the MB-UPF. The others are sent first when there is no room. */
static smf_mbs_tunnel_change_t *add_change(smf_mbs_tunnel_changes_t *changes, smf_mbs_upf_t *upf)
{
    smf_mbs_tunnel_change_t *change = NULL;

    if (changes->count == SMF_MBS_MAX_TUNNEL_CHANGES) {
        smf_mbs_sess_send_tunnel_changes(upf->mbs_sess, changes);
        changes->count = 0;
    }
    change = &changes->change[changes->count++];
    memset(change, 0, sizeof(*change));
    change->upf = upf;
    return change;
}

/* \p query: the first change for the MB-UPF that is asked for the usage; \p last: the last one for this MB-UPF */
static int send_tunnel_change(smf_mbs_upf_t *upf, const smf_mbs_tunnel_change_t *change, bool query, bool last,
        ogs_pool_id_t stream_id, uint64_t modify_flags)
{
    smf_n4mb_modification_t mod;

    memset(&mod, 0, sizeof(mod));
    mod.tunnel = change;
    mod.stream_id = stream_id;
    mod.modify_flags = modify_flags;

    /* A chargeable event: TS 32.279 V18.1.0 table 5.2.1.2-1 has "Connection established with NG-RAN" and "Connection
     * released with NG-RAN" among the default triggers of the MB-SMF, and table 5.2.1.2-2 for them "Close the counts
     * and start new counts with time stamps"; TS 29.244 V18.10.0 clause 5.34.2.5: the MB-SMF may request the report
     * of the ongoing volume measurement "by setting the QAURR (Query All URRs) flag ... when a chargeable event
     * requiring to close the counts and starts new counts occurs at the MB-SMF ... e.g. upon the occurrence of the
     * Connection established with NG-RAN event." One request of the batch is enough: the MB-UPF reports before it
     * applies the update. */
    mod.query_all_urrs = query;

    mod.update_apply_action = set_unicast_flag(upf, change, last);

    return smf_5gc_pfcp_n4mb_send_session_modification_request(upf, &mod);
}

/* TS 29.244 V18.10.0 cl. 5.34.2.2: "the MB-SMF shall send a PFCP Session Modification Request to change the FAR by setting the
 * Apply Action to "MBSU", together with one or more Add MBS Unicast Parameters". The flag is set with the first tunnel given and
 * cleared with the last one taken away. Returns true when the Apply Action changed. */
static bool set_unicast_flag(smf_mbs_upf_t *upf, const smf_mbs_tunnel_change_t *change, bool last)
{
    if (change->has_add && !(upf->apply_action & OGS_PFCP_APPLY_ACTION_MBSU)) {
        /* "One and only one of the DROP, FORW, BUFF, IPMA, IPMD and (FFSM and/or MBSU) flags shall be set to
         * "1"" (TS 29.244 V18.10.0 clause 8.2.26): the DROP of a session whose DL tunnels were not known
         * gives way to MBSU */
        if (upf->apply_action & OGS_PFCP_APPLY_ACTION_DROP)
            upf->apply_action = OGS_PFCP_APPLY_ACTION_MBSU;
        else
            upf->apply_action |= OGS_PFCP_APPLY_ACTION_MBSU;
        return true;
    }
    return !change->has_add && last && !has_dl_tunnel(upf) && clear_unicast_flag(upf);
}

void smf_mbs_upf_send_other_tunnels(smf_mbs_upf_t *upf, const smf_mbs_flow_change_t *flows)
{
    smf_mbs_sess_t *mbs_sess = NULL;
    smf_mbs_dl_tunnel_t *tunnel = NULL;
    int n = 0;

    ogs_assert(upf);
    mbs_sess = upf->mbs_sess;

    if ((flows && !flows->num_added) || upf->without_tunnels)
        return;
    ogs_list_for_each(&mbs_sess->dl_tunnel_list, tunnel) {
        smf_mbs_tunnel_change_t change;
        smf_n4mb_modification_t mod;

        if (tunnel->upf != upf || smf_mbs_dl_tunnel_is_repeated(mbs_sess, tunnel) || n++ < SMF_N4MB_MAX_UNICAST_PARAMS)
            continue;
        memset(&change, 0, sizeof(change));
        change.has_add = true;
        change.add_addr = tunnel->addr;
        change.add_teid = tunnel->teid;
        change.add_id = tunnel->unicast_params_id;
        memset(&mod, 0, sizeof(mod));
        mod.tunnel = &change;
        mod.tunnel_flows = flows;
        if (smf_5gc_pfcp_n4mb_send_session_modification_request(upf, &mod) != OGS_OK)
            ogs_error("The MB-UPF could not be told of the DL tunnel of [%s] for the flows of mbsSessionRef[%s]",
                    tunnel->ran_id, mbs_sess->mbs_session_ref);
    }
}

bool smf_mbs_sess_drop_until_dl_tunnels(smf_mbs_upf_t *upf)
{
    ogs_assert(upf);

    if (upf->ll_ssm.dest_ip_addr.ipv4 || upf->ll_ssm.dest_ip_addr.ipv6 ||
            !(upf->apply_action & OGS_PFCP_APPLY_ACTION_FSSM))
        return false;
    upf->apply_action = OGS_PFCP_APPLY_ACTION_DROP;
    return true;
}

/* TS 23.247 V19.3.0 clause 4.3: "Inactive state: Multicast MBS session is established but no MBS data is transmitted
 * to the UEs that have joined the Multicast MBS session." */
bool smf_mbs_sess_forwarding_stopped(const smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    return mbs_sess->service_type && !strcmp(mbs_sess->service_type, "MULTICAST") &&
            (mbs_sess->activity_status == OpenAPI_mbs_session_activity_status_INACTIVE || mbs_sess->without_smfs);
}

static int send_apply_action(smf_mbs_upf_t *upf, bool tunnels, uint64_t modify_flags);

int smf_mbs_sess_send_apply_action(smf_mbs_upf_t *upf)
{
    bool without_tunnels = false, changed = false;
    int rv;

    ogs_assert(upf);

    without_tunnels = smf_self()->mbs_delete_inactive_tunnels && smf_mbs_sess_forwarding_stopped(upf->mbs_sess);
    changed = upf->without_tunnels != without_tunnels;
    upf->without_tunnels = without_tunnels;
    rv = send_apply_action(upf, changed, OGS_PFCP_MODIFY_MBS_APPLY_ACTION | (changed ? OGS_PFCP_MODIFY_MBS_TUNNELS : 0));
    if (rv != OGS_OK && changed)
        upf->without_tunnels = !without_tunnels;
    return rv;
}

void smf_mbs_sess_apply_action_refused(smf_mbs_upf_t *upf, bool tunnels)
{
    ogs_assert(upf);

    /* not marked: a second refusal is only logged */
    send_apply_action(upf, tunnels, 0);
}

/* \p tunnels: with the deletion of the DL tunnels at the MB-UPF, or with all of them, as the session has it now */
static int send_apply_action(smf_mbs_upf_t *upf, bool tunnels, uint64_t modify_flags)
{
    smf_mbs_sess_t *mbs_sess = upf->mbs_sess;
    smf_n4mb_modification_t mod;
    int rv;

    memset(&mod, 0, sizeof(mod));
    mod.update_apply_action = true;
    mod.modify_flags = modify_flags;
    if (tunnels && has_dl_tunnel(upf)) {
        mod.delete_all_tunnels = upf->without_tunnels;
        mod.all_tunnels = !upf->without_tunnels;
    }
    /* TS 29.244 V19.6.0 clause 5.34.2.4: at the activation, "optionally including a User Plane Inactivity Timer IE" */
    mod.inactivity_timer = smf_mbs_sess_inactivity_timer(mbs_sess);
    rv = smf_5gc_pfcp_n4mb_send_session_modification_request(upf, &mod);
    if (rv != OGS_OK)
        ogs_error("The MB-UPF could not be told of the Apply Action of the FARs of mbsSessionRef[%s]",
                mbs_sess->mbs_session_ref);
    else if (mod.all_tunnels)
        smf_mbs_upf_send_other_tunnels(upf, NULL);
    return rv;
}
