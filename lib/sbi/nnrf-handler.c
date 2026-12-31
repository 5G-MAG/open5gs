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

#include "ogs-sbi.h"
#include "include/mapOfArrays.h"
#include "nnrf-mbsmf.h"
#include "nnrf-mbupf.h"

static void handle_nf_service(
        ogs_sbi_nf_service_t *nf_service, OpenAPI_nf_service_t *NFService);
static cJSON *keep_map_of_arrays(OpenAPI_list_t *map, OpenAPI_map_of_arrays_e kind);
static char *default_notification_subscription_to_json(OpenAPI_default_notification_subscription_t *Subscription);
static bool handle_smf_info(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_smf_info_t *SmfInfo);
static bool handle_upf_info(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_upf_info_t *UpfInfo);
static bool handle_scp_info(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_scp_info_t *ScpInfo);
static bool handle_sepp_info(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_sepp_info_t *SeppInfo);
static bool handle_amf_info(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_amf_info_t *AmfInfo);
static bool handle_tai_scope_info(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_nf_type_e nf_type,
        OpenAPI_list_t *TaiList, OpenAPI_list_t *TaiRangeList);

/*
 * The attributes of an NFProfile and of an NFService that give the slices, the PLMNs and the NF domains: the same type in both, read
 * the same way. Each returns the number of entries it took (at most \p max).
 * Basis: 3GPP TS 29.510 V19.8.0, clauses 6.1.6.2.2 and 6.1.6.2.3.
 */
static int handle_ext_snssai_list(OpenAPI_list_t *list, ogs_s_nssai_t *s_nssai, ogs_sbi_snssai_ext_t *ext, int max, const char *what)
{
    OpenAPI_lnode_t *node = NULL;
    int n = 0;

    OpenAPI_list_for_each(list, node) {
        OpenAPI_ext_snssai_t *ExtSnssai = node->data;

        if (!ExtSnssai)
            continue;
        if (n >= max) {
            ogs_warn("Overflow: %s exceeds %d", what, max);
            break;
        }
        /* the ranges of SD and the wildcard of an ExtSnssai. Basis: 3GPP TS 29.571 V19.8.0, clause 5.4.4.66. */
        ogs_sbi_snssai_ext_parse(&s_nssai[n], &ext[n], ExtSnssai);
        n++;
    }
    return n;
}

static int handle_per_plmn_snssai_list(OpenAPI_list_t *list, ogs_sbi_plmn_snssai_t *entries, int max, const char *what)
{
    OpenAPI_lnode_t *node = NULL;
    int n = 0;

    OpenAPI_list_for_each(list, node) {
        OpenAPI_plmn_snssai_t *PlmnSnssai = node->data;

        if (!PlmnSnssai || !PlmnSnssai->plmn_id)
            continue;
        if (n >= max) {
            ogs_warn("Overflow: %s exceeds %d", what, max);
            break;
        }
        memset(&entries[n], 0, sizeof(entries[n]));
        ogs_sbi_parse_plmn_id(&entries[n].plmn_id, PlmnSnssai->plmn_id);
        entries[n].num_of_s_nssai = handle_ext_snssai_list(PlmnSnssai->s_nssai_list, entries[n].s_nssai,
                entries[n].s_nssai_ext, OGS_MAX_NUM_OF_SLICE, what);
        n++;
    }
    return n;
}

static int handle_allowed_plmn_list(OpenAPI_list_t *list, ogs_plmn_id_t *plmn_id, int max, const char *what)
{
    OpenAPI_lnode_t *node = NULL;
    int n = 0;

    OpenAPI_list_for_each(list, node) {
        OpenAPI_plmn_id_t *PlmnId = node->data;

        if (!PlmnId)
            continue;
        if (n >= max) {
            ogs_warn("Overflow: %s exceeds %d", what, max);
            break;
        }
        ogs_sbi_parse_plmn_id(&plmn_id[n], PlmnId);
        n++;
    }
    return n;
}

static int handle_allowed_nf_domain_list(OpenAPI_list_t *list, char **domain, int max, const char *what)
{
    OpenAPI_lnode_t *node = NULL;
    int n = 0;

    OpenAPI_list_for_each(list, node) {
        if (!node->data)
            continue;
        if (n >= max) {
            ogs_warn("Overflow: %s exceeds %d", what, max);
            break;
        }
        domain[n++] = ogs_strdup(node->data);
    }
    return n;
}

/*
 * Why: the NRF authorizes a subscription for a set of NF instances like a discovery, with what the subscriber says about itself.
 * Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.2.16.
 */
void ogs_nnrf_nfm_handle_subscription_requester(
        ogs_sbi_subscription_data_t *subscription_data, OpenAPI_subscription_data_t *SubscriptionData)
{
    ogs_sbi_discovery_option_t *requester = NULL;

    ogs_assert(subscription_data);
    ogs_assert(SubscriptionData);

    if (subscription_data->requester) {
        ogs_sbi_discovery_option_free(subscription_data->requester);
        subscription_data->requester = NULL;
    }

    requester = ogs_sbi_discovery_option_new();
    ogs_assert(requester);

    if (SubscriptionData->req_nf_instance_id)
        ogs_sbi_discovery_option_set_requester_nf_instance_id(requester, SubscriptionData->req_nf_instance_id);
    if (SubscriptionData->req_nf_fqdn)
        ogs_sbi_discovery_option_set_requester_nf_instance_fqdn(requester, SubscriptionData->req_nf_fqdn);
    requester->num_of_requester_snssais = handle_ext_snssai_list(SubscriptionData->req_snssais,
            requester->requester_snssais, requester->requester_snssais_ext, OGS_MAX_NUM_OF_SLICE, "reqSnssais");
    requester->num_of_requester_plmn_specific_snssai_list = handle_per_plmn_snssai_list(SubscriptionData->req_per_plmn_snssais,
            requester->requester_plmn_specific_snssai_list, OGS_MAX_NUM_OF_PLMN, "reqPerPlmnSnssais");
    requester->num_of_requester_plmn_list = handle_allowed_plmn_list(SubscriptionData->req_plmn_list,
            requester->requester_plmn_list, OGS_MAX_NUM_OF_PLMN, "reqPlmnList");

    subscription_data->requester = requester;
}

void ogs_nnrf_nfm_handle_nf_register(
        ogs_sbi_nf_instance_t *nf_instance, ogs_sbi_message_t *recvmsg)
{
    OpenAPI_nf_profile_t *NFProfile = NULL;
    OpenAPI_lnode_t *node;

    ogs_assert(recvmsg);
    ogs_assert(nf_instance);

    NFProfile = recvmsg->NFProfile;
    if (!NFProfile) {
        ogs_error("No NFProfile");
        return;
    }

    /* TIME : Update heartbeat from NRF */
    if (NFProfile->is_heart_beat_timer == true)
        nf_instance->time.heartbeat_interval = NFProfile->heart_beat_timer;

    if (NFProfile->plmn_list) {
        ogs_local_conf()->num_of_serving_plmn_id = 0;
        OpenAPI_list_for_each(NFProfile->plmn_list, node) {
            OpenAPI_plmn_id_t *PlmnId = node->data;
            if (PlmnId) {
                if (ogs_local_conf()->num_of_serving_plmn_id >=
                        OGS_ARRAY_SIZE(ogs_local_conf()->serving_plmn_id)) {
                    ogs_error("OVERFLOW NFProfile->plmn_list [%d:%d:%d]",
                            ogs_local_conf()->num_of_serving_plmn_id,
                            OGS_MAX_NUM_OF_PLMN,
                            (int)OGS_ARRAY_SIZE(
                                ogs_local_conf()->serving_plmn_id));
                    break;
                }
                ogs_sbi_parse_plmn_id(
                    &ogs_local_conf()->serving_plmn_id[
                        ogs_local_conf()->num_of_serving_plmn_id], PlmnId);
                ogs_local_conf()->num_of_serving_plmn_id++;
            }
        }
    }
}

bool ogs_nnrf_nfm_handle_nf_profile(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_nf_profile_t *NFProfile)
{
    int rv;
    OpenAPI_lnode_t *node;

    ogs_assert(nf_instance);
    ogs_assert(NFProfile);
    ogs_assert(NFProfile->nf_instance_id);
    ogs_assert(NFProfile->nf_type);
    ogs_assert(NFProfile->nf_status);

    ogs_sbi_nf_instance_clear(nf_instance);

    nf_instance->nf_type = NFProfile->nf_type;
    nf_instance->nf_status = NFProfile->nf_status;

    OpenAPI_list_for_each(NFProfile->collocated_nf_instances, node) {
        OpenAPI_collocated_nf_instance_t *CollocatedNfInstance = node->data;

        if (!CollocatedNfInstance || !CollocatedNfInstance->nf_instance_id ||
            !CollocatedNfInstance->nf_type) {
            ogs_error("[%s] Invalid CollocatedNfInstance in NFProfile",
                    NFProfile->nf_instance_id);
            continue;
        }

        ogs_list_add(&nf_instance->collocated_nf_list,
                ogs_collocated_nf_instance_create(
                    CollocatedNfInstance->nf_instance_id,
                    CollocatedNfInstance->nf_type));
    }

    if (NFProfile->is_heart_beat_timer == true)
        nf_instance->time.heartbeat_interval = NFProfile->heart_beat_timer;

    if (NFProfile->fqdn)
        nf_instance->fqdn = ogs_strdup(NFProfile->fqdn);

    if (NFProfile->locality)
        nf_instance->locality = ogs_strdup(NFProfile->locality);

    if (NFProfile->recovery_time)
        nf_instance->recovery_time = ogs_strdup(NFProfile->recovery_time);

    if (NFProfile->is_priority == true)
        nf_instance->priority = NFProfile->priority;
    if (NFProfile->is_capacity == true)
        nf_instance->capacity = NFProfile->capacity;
    if (NFProfile->is_load == true)
        nf_instance->load = NFProfile->load;

    nf_instance->num_of_plmn_id = 0;
    OpenAPI_list_for_each(NFProfile->plmn_list, node) {
        OpenAPI_plmn_id_t *PlmnId = node->data;
        if (PlmnId) {
            if (nf_instance->num_of_plmn_id >=
                    OGS_ARRAY_SIZE(nf_instance->plmn_id)) {
                ogs_error("OVERFLOW NFProfile->plmn_list [%d:%d:%d]",
                        nf_instance->num_of_plmn_id, OGS_MAX_NUM_OF_PLMN,
                        (int)OGS_ARRAY_SIZE(nf_instance->plmn_id));
                break;
            }
            ogs_sbi_parse_plmn_id(
                &nf_instance->plmn_id[nf_instance->num_of_plmn_id], PlmnId);
            nf_instance->num_of_plmn_id++;
        }
    }

    OpenAPI_list_for_each(NFProfile->ipv4_addresses, node) {
        ogs_sockaddr_t *addr = NULL;

        if (!node->data) {
            ogs_error("No IPv4 Address");
            continue;
        }

        if (nf_instance->num_of_ipv4 < OGS_SBI_MAX_NUM_OF_IP_ADDRESS) {

            rv = ogs_getaddrinfo(
                    &addr, AF_UNSPEC,
                    node->data,
                    ogs_sbi_default_client_port(OpenAPI_uri_scheme_NULL), 0);
            if (rv != OGS_OK) {
                ogs_error("ogs_getaddrinfo[%s] failed", (char *)node->data);
                continue;
            }

            nf_instance->ipv4[nf_instance->num_of_ipv4] = addr;
            nf_instance->num_of_ipv4++;
        }
    }
    OpenAPI_list_for_each(NFProfile->ipv6_addresses, node) {
        ogs_sockaddr_t *addr = NULL;

        if (!node->data) {
            ogs_error("No IPv6 Address");
            continue;
        }

        if (nf_instance->num_of_ipv6 < OGS_SBI_MAX_NUM_OF_IP_ADDRESS) {

            rv = ogs_getaddrinfo(
                    &addr, AF_UNSPEC,
                    node->data,
                    ogs_sbi_default_client_port(OpenAPI_uri_scheme_NULL), 0);
            if (rv != OGS_OK) {
                ogs_error("ogs_getaddrinfo[%s] failed", (char *)node->data);
                continue;
            }

            nf_instance->ipv6[nf_instance->num_of_ipv6] = addr;
            nf_instance->num_of_ipv6++;
        }
    }

    OpenAPI_list_for_each(NFProfile->allowed_nf_types, node) {
        OpenAPI_nf_type_e AllowedNfType = (uintptr_t)node->data;

        if (!AllowedNfType) {
            ogs_error("AllowedNfType");
            continue;
        }

        if (nf_instance->num_of_allowed_nf_type <
                OGS_SBI_MAX_NUM_OF_NF_TYPE) {
            nf_instance->allowed_nf_type[
                nf_instance->num_of_allowed_nf_type] = AllowedNfType;
            nf_instance->num_of_allowed_nf_type++;
        }
    }

    /*
     * TS 33.518 4.2.2.2.1 - Store S-NSSAIs for slice-based discovery
     * authorization.  sNssais identifies the slices this NF serves;
     * allowedNssais restricts for which slices the NF may be discovered.
     */
    nf_instance->num_of_s_nssai = handle_ext_snssai_list(NFProfile->s_nssais, nf_instance->s_nssai,
            nf_instance->s_nssai_ext, OGS_MAX_NUM_OF_SLICE, "NFProfile.sNssais");

    /*
     * The S-NSSAIs per PLMN, the PLMNs and the NF domains that are allowed to access the NF, and the time of the planned
     * shutdown. Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.2.2.
     */
    nf_instance->num_of_per_plmn_snssai = handle_per_plmn_snssai_list(NFProfile->per_plmn_snssai_list,
            nf_instance->per_plmn_snssai, OGS_MAX_NUM_OF_PLMN, "NFProfile.perPlmnSnssaiList");

    nf_instance->num_of_allowed_plmn = handle_allowed_plmn_list(NFProfile->allowed_plmns,
            nf_instance->allowed_plmn, OGS_MAX_NUM_OF_PLMN, "NFProfile.allowedPlmns");

    nf_instance->num_of_allowed_nf_domain = handle_allowed_nf_domain_list(NFProfile->allowed_nf_domains,
            nf_instance->allowed_nf_domain, OGS_SBI_MAX_NUM_OF_NF_DOMAIN, "NFProfile.allowedNfDomains");

    if (NFProfile->shutdown_time)
        nf_instance->shutdown_time = ogs_strdup(NFProfile->shutdown_time);

    /* the vendor-specific features of the NF. Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.2.2 (NOTE 19). */
    nf_instance->supported_vendor_specific_features = keep_map_of_arrays(
            NFProfile->supported_vendor_specific_features, OpenAPI_map_of_arrays_of_vendor_specific_feature);

    nf_instance->num_of_allowed_nssai = handle_ext_snssai_list(NFProfile->allowed_nssais, nf_instance->allowed_nssai,
            nf_instance->allowed_nssai_ext, OGS_MAX_NUM_OF_SLICE, "NFProfile.allowedNssais");

    /*
     * Every default notification subscription of the profile is kept with all its attributes, also when several have one
     * notification type (they are alternative endpoints).
     * Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.2.2 (NOTE 10).
     */
    OpenAPI_list_for_each(NFProfile->default_notification_subscriptions, node) {
        OpenAPI_default_notification_subscription_t *Subscription = node->data;
        char *json = NULL;
        bool added;

        if (!Subscription || !Subscription->callback_uri) {
            ogs_error("[%s] Invalid defaultNotificationSubscriptions item in NFProfile", NFProfile->nf_instance_id);
            continue;
        }
        json = default_notification_subscription_to_json(Subscription);
        added = ogs_sbi_nf_instance_add_default_notification_subscription_json(
                    nf_instance, Subscription->notification_type, Subscription->callback_uri,
                    Subscription->n1_message_class, json);
        if (json)
            cJSON_free(json);
        if (!added)
            break;
    }

    OpenAPI_list_for_each(NFProfile->nf_services, node) {
        ogs_sbi_nf_service_t *nf_service = NULL;
        OpenAPI_nf_service_t *NFService = node->data;

        if (!NFService) {
            ogs_error("No NFService");
            continue;
        }

        if (!NFService->service_instance_id) {
            ogs_error("No NFService.service_instance_id");
            continue;
        }

        if (!NFService->service_name) {
            ogs_error("No NFService.service_name");
            continue;
        }

        if (!NFService->scheme) {
            ogs_error("No NFService.scheme");
            continue;
        }

        nf_service = ogs_sbi_nf_service_find_by_id(
                        nf_instance, NFService->service_instance_id);
        if (!nf_service) {
            nf_service = ogs_sbi_nf_service_add(
                            nf_instance,
                            NFService->service_instance_id,
                            NFService->service_name, NFService->scheme);
            if (!nf_service) {
                ogs_error("Failed to add NFService [%s]",
                        NFService->service_instance_id);
                return false;
            }
        }

        ogs_sbi_nf_service_clear(nf_service);

        handle_nf_service(nf_service, NFService);
    }

    OpenAPI_list_for_each(NFProfile->nf_service_list, node) {
        ogs_sbi_nf_service_t *nf_service = NULL;
        OpenAPI_map_t *NFServiceMap = NULL;
        OpenAPI_nf_service_t *NFService = node->data;

        NFServiceMap = node->data;
        if (NFServiceMap) {
            NFService = NFServiceMap->value;
            if (!NFService) {
                ogs_error("No NFService");
                continue;
            }

            if (!NFService->service_instance_id) {
                ogs_error("No NFService.service_instance_id");
                continue;
            }

            if (!NFService->service_name) {
                ogs_error("No NFService.service_name");
                continue;
            }

            if (!NFService->scheme) {
                ogs_error("No NFService.scheme");
                continue;
            }

            nf_service = ogs_sbi_nf_service_find_by_id(
                            nf_instance, NFService->service_instance_id);
            if (!nf_service) {
                nf_service = ogs_sbi_nf_service_add(
                                nf_instance,
                                NFService->service_instance_id,
                                NFService->service_name, NFService->scheme);
                if (!nf_service) {
                    ogs_error("Failed to add NFService [%s]",
                            NFService->service_instance_id);
                    return false;
                }
            }

            ogs_sbi_nf_service_clear(nf_service);

            handle_nf_service(nf_service, NFService);
        }
    }

    ogs_sbi_nf_info_remove_all(&nf_instance->nf_info_list);

    if (NFProfile->smf_info &&
            handle_smf_info(nf_instance, NFProfile->smf_info) == false)
        return false;

    OpenAPI_list_for_each(NFProfile->smf_info_list, node) {
        OpenAPI_map_t *SmfInfoMap = node->data;
        if (SmfInfoMap && SmfInfoMap->value &&
                handle_smf_info(nf_instance, SmfInfoMap->value) == false)
            return false;
    }
    /* the UpfInfo of a UPF: each object is an independent combination (NOTE 26). Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.2.2. */
    if (NFProfile->upf_info &&
            handle_upf_info(nf_instance, NFProfile->upf_info) == false)
        return false;
    OpenAPI_list_for_each(NFProfile->upf_info_list, node) {
        OpenAPI_map_t *UpfInfoMap = node->data;
        if (UpfInfoMap && UpfInfoMap->value &&
                handle_upf_info(nf_instance, UpfInfoMap->value) == false)
            return false;
    }
    OpenAPI_list_for_each(NFProfile->mb_smf_info_list, node) {
        OpenAPI_map_t *MbSmfInfoMap = node->data;
        if (MbSmfInfoMap && MbSmfInfoMap->value &&
                ogs_nnrf_handle_mb_smf_info(
                    nf_instance, MbSmfInfoMap->key,
                    MbSmfInfoMap->value) == false)
            return false;
    }
    OpenAPI_list_for_each(NFProfile->mb_upf_info_list, node) {
        OpenAPI_map_t *MbUpfInfoMap = node->data;
        if (MbUpfInfoMap && MbUpfInfoMap->value &&
                ogs_nnrf_handle_mb_upf_info(
                    nf_instance, MbUpfInfoMap->value) == false)
            return false;
    }
    if (NFProfile->amf_info &&
            handle_amf_info(nf_instance, NFProfile->amf_info) == false)
        return false;

    OpenAPI_list_for_each(NFProfile->amf_info_list, node) {
        OpenAPI_map_t *AmfInfoMap = node->data;
        if (AmfInfoMap && AmfInfoMap->value &&
                handle_amf_info(nf_instance, AmfInfoMap->value) == false)
            return false;
    }
    /*
     * The TAIs that an NEF, an NWDAF, a DCCF and an MFAF serve, which the tai-list of a discovery is held against.
     * Basis: 3GPP TS 29.510 V19.8.0, clause 6.2.3.2.3.1.
     */
    if (NFProfile->nef_info) {
        ogs_sbi_nf_info_t *nf_info = NULL, *nef_info = NULL;

        if (handle_tai_scope_info(nf_instance, OpenAPI_nf_type_NEF,
                NFProfile->nef_info->tai_list, NFProfile->nef_info->tai_range_list) == false)
            return false;

        /* the NEF ID of the NEF, which a discovery with a nef-id looks for. Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.2.48. */
        if (NFProfile->nef_info->nef_id) {
            ogs_list_for_each(&nf_instance->nf_info_list, nf_info) {
                if (nf_info->nf_type == OpenAPI_nf_type_NEF)
                    nef_info = nf_info;
            }
            ogs_assert(nef_info);
            if (nef_info->tai_scope.nef_id)
                ogs_free(nef_info->tai_scope.nef_id);
            nef_info->tai_scope.nef_id = ogs_strdup(NFProfile->nef_info->nef_id);
        }
    }
    if (NFProfile->nwdaf_info &&
            handle_tai_scope_info(nf_instance, OpenAPI_nf_type_NWDAF,
                NFProfile->nwdaf_info->tai_list, NFProfile->nwdaf_info->tai_range_list) == false)
        return false;
    OpenAPI_list_for_each(NFProfile->nwdaf_info_list, node) {
        OpenAPI_map_t *NwdafInfoMap = node->data;
        OpenAPI_nwdaf_info_t *NwdafInfo = NwdafInfoMap ? NwdafInfoMap->value : NULL;

        if (NwdafInfo &&
                handle_tai_scope_info(nf_instance, OpenAPI_nf_type_NWDAF,
                    NwdafInfo->tai_list, NwdafInfo->tai_range_list) == false)
            return false;
    }
    if (NFProfile->dccf_info &&
            handle_tai_scope_info(nf_instance, OpenAPI_nf_type_DCCF,
                NFProfile->dccf_info->tai_list, NFProfile->dccf_info->tai_range_list) == false)
        return false;
    if (NFProfile->mfaf_info &&
            handle_tai_scope_info(nf_instance, OpenAPI_nf_type_MFAF,
                NFProfile->mfaf_info->tai_list, NFProfile->mfaf_info->tai_range_list) == false)
        return false;

    if (NFProfile->scp_info &&
            handle_scp_info(nf_instance, NFProfile->scp_info) == false)
        return false;
    if (NFProfile->sepp_info &&
            handle_sepp_info(nf_instance, NFProfile->sepp_info) == false)
        return false;

    return true;
}

/* the JSON object of a map of arrays that an NF registered (the NRF keeps it as it is); NULL when there is none */
static cJSON *keep_map_of_arrays(OpenAPI_list_t *map, OpenAPI_map_of_arrays_e kind)
{
    cJSON *object = NULL;

    if (!map)
        return NULL;
    object = cJSON_CreateObject();
    ogs_assert(object);
    if (!OpenAPI_map_of_arrays_addToJSON(object, map, kind)) {
        cJSON_Delete(object);
        return NULL;
    }
    return object;
}

/* the JSON text of a DefaultNotificationSubscription, all its attributes (free it with cJSON_free()); NULL when it cannot be made */
static char *default_notification_subscription_to_json(OpenAPI_default_notification_subscription_t *Subscription)
{
    cJSON *json = OpenAPI_default_notification_subscription_convertToJSON(Subscription);
    char *text = json ? cJSON_PrintUnformatted(json) : NULL;

    if (json)
        cJSON_Delete(json);
    return text;
}

static void handle_nf_service(
        ogs_sbi_nf_service_t *nf_service, OpenAPI_nf_service_t *NFService)
{
    int rv;
    OpenAPI_lnode_t *node = NULL;

    ogs_assert(nf_service);
    ogs_assert(NFService);

    OpenAPI_list_for_each(NFService->versions, node) {
        OpenAPI_nf_service_version_t *NFServiceVersion = node->data;

        if (!NFServiceVersion) {
            ogs_error("No NFServiceVersion");
            continue;
        }

        ogs_sbi_nf_service_add_version(nf_service,
                    NFServiceVersion->api_version_in_uri,
                    NFServiceVersion->api_full_version,
                    NFServiceVersion->expiry);
    }

    if (NFService->fqdn)
        nf_service->fqdn = ogs_strdup(NFService->fqdn);

    OpenAPI_list_for_each(NFService->ip_end_points, node) {
        OpenAPI_ip_end_point_t *IpEndPoint = node->data;
        ogs_sockaddr_t *addr = NULL, *addr6 = NULL;
        int port = 0;

        if (!IpEndPoint) {
            ogs_error("No IpEndPoint");
            continue;
        }

        if (nf_service->num_of_addr < OGS_SBI_MAX_NUM_OF_IP_ADDRESS) {
            if (!IpEndPoint->is_port)
                port = ogs_sbi_default_client_port(nf_service->scheme);
            else
                port = IpEndPoint->port;

            if (IpEndPoint->ipv4_address) {
                rv = ogs_getaddrinfo(&addr, AF_UNSPEC,
                        IpEndPoint->ipv4_address, port, 0);
                if (rv != OGS_OK) {
                    ogs_error("ogs_getaddrinfo[%s] failed",
                                IpEndPoint->ipv4_address);
                    continue;
                }
            }
            if (IpEndPoint->ipv6_address) {
                rv = ogs_getaddrinfo(&addr6, AF_UNSPEC,
                        IpEndPoint->ipv6_address, port, 0);
                if (rv != OGS_OK) {
                    ogs_error("ogs_getaddrinfo[%s] failed",
                                IpEndPoint->ipv6_address);
                    continue;
                }
            }

            if (addr || addr6) {
                nf_service->addr[nf_service->num_of_addr].
                    is_port = IpEndPoint->is_port;
                nf_service->addr[nf_service->num_of_addr].
                    port = port;
                nf_service->addr[nf_service->num_of_addr].
                    ipv4 = addr;
                nf_service->addr[nf_service->num_of_addr].
                    ipv6 = addr6;
                nf_service->num_of_addr++;
            }
        }
    }

    OpenAPI_list_for_each(NFService->allowed_nf_types, node) {
        OpenAPI_nf_type_e AllowedNfType = (uintptr_t)node->data;

        if (!AllowedNfType) {
            ogs_error("AllowedNfType");
            continue;
        }

        if (nf_service->num_of_allowed_nf_type <
                OGS_SBI_MAX_NUM_OF_NF_TYPE) {
            nf_service->allowed_nf_type[
                nf_service->num_of_allowed_nf_type] = AllowedNfType;
            nf_service->num_of_allowed_nf_type++;
        }
    }

    /*
     * What the NFService gives as the NFProfile does: the PLMNs, the NF domains and the slices that may access the service, the
     * S-NSSAIs it supports and the time of its planned shutdown.
     * Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.2.3.
     */
    nf_service->num_of_allowed_plmn = handle_allowed_plmn_list(NFService->allowed_plmns,
            nf_service->allowed_plmn, OGS_MAX_NUM_OF_PLMN, "NFService.allowedPlmns");
    nf_service->num_of_allowed_nf_domain = handle_allowed_nf_domain_list(NFService->allowed_nf_domains,
            nf_service->allowed_nf_domain, OGS_SBI_MAX_NUM_OF_NF_DOMAIN, "NFService.allowedNfDomains");
    nf_service->num_of_allowed_nssai = handle_ext_snssai_list(NFService->allowed_nssais, nf_service->allowed_nssai,
            nf_service->allowed_nssai_ext, OGS_MAX_NUM_OF_SLICE, "NFService.allowedNssais");
    nf_service->num_of_s_nssai = handle_ext_snssai_list(NFService->s_nssais, nf_service->s_nssai,
            nf_service->s_nssai_ext, OGS_MAX_NUM_OF_SLICE, "NFService.sNssais");
    if (NFService->per_plmn_snssai_list && NFService->per_plmn_snssai_list->count) {
        nf_service->per_plmn_snssai = ogs_calloc(OGS_MAX_NUM_OF_PLMN, sizeof(*nf_service->per_plmn_snssai));
        ogs_assert(nf_service->per_plmn_snssai);
        nf_service->num_of_per_plmn_snssai = handle_per_plmn_snssai_list(NFService->per_plmn_snssai_list,
                nf_service->per_plmn_snssai, OGS_MAX_NUM_OF_PLMN, "NFService.perPlmnSnssaiList");
    }
    if (NFService->shutdown_time)
        nf_service->shutdown_time = ogs_strdup(NFService->shutdown_time);

    /*
     * The operations that the NF types and the NF instances of the consumers are allowed to use, and the vendor-specific features of
     * the service.
     * Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.2.3 (NOTE 10 and NOTE 11).
     */
    nf_service->allowed_operations_per_nf_type = keep_map_of_arrays(
            NFService->allowed_operations_per_nf_type, OpenAPI_map_of_arrays_of_string);
    nf_service->allowed_operations_per_nf_instance = keep_map_of_arrays(
            NFService->allowed_operations_per_nf_instance, OpenAPI_map_of_arrays_of_string);
    if (NFService->is_allowed_operations_per_nf_instance_overrides) {
        nf_service->is_allowed_operations_per_nf_instance_overrides = true;
        nf_service->allowed_operations_per_nf_instance_overrides = NFService->allowed_operations_per_nf_instance_overrides ? true : false;
    }
    nf_service->supported_vendor_specific_features = keep_map_of_arrays(
            NFService->supported_vendor_specific_features, OpenAPI_map_of_arrays_of_vendor_specific_feature);

    /*
     * The default notification subscriptions of the NF service, which an NF sends the notifications of their type to instead of those
     * of the NF profile.
     * Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.2.2 (NOTE 10).
     */
    OpenAPI_list_for_each(NFService->default_notification_subscriptions, node) {
        OpenAPI_default_notification_subscription_t *Subscription = node->data;
        char *json = NULL;
        bool added;

        if (!Subscription || !Subscription->callback_uri) {
            ogs_error("Invalid defaultNotificationSubscriptions item in NFService");
            continue;
        }
        json = default_notification_subscription_to_json(Subscription);
        added = ogs_sbi_nf_service_add_default_notification_subscription_json(
                    nf_service, Subscription->notification_type, Subscription->callback_uri,
                    Subscription->n1_message_class, json);
        if (json)
            cJSON_free(json);
        if (!added)
            break;
    }

    if (NFService->is_priority == true) {
        nf_service->priority = NFService->priority;
        nf_service->is_priority = true;
    }
    if (NFService->is_capacity == true) {
        nf_service->capacity = NFService->capacity;
        nf_service->is_capacity = true;
    }
    if (NFService->is_load == true)
        nf_service->load = NFService->load;

    if (NFService->supported_features)
       nf_service->supported_features = ogs_strdup(NFService->supported_features);

}

static bool handle_upf_info(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_upf_info_t *UpfInfo)
{
    ogs_sbi_nf_info_t *nf_info = NULL;
    cJSON *json = NULL;
    char *text = NULL;

    ogs_assert(nf_instance);
    ogs_assert(UpfInfo);

    nf_info = ogs_sbi_nf_info_add(&nf_instance->nf_info_list, OpenAPI_nf_type_UPF);
    if (!nf_info) {
        ogs_error("Failed to add UPF nfInfo");
        return false;
    }

    if (!ogs_nnrf_handle_served_upf_snssai(&nf_info->upf.served, UpfInfo->s_nssai_upf_info_list) ||
            !ogs_nnrf_handle_served_tai(&nf_info->upf.served, UpfInfo->tai_list, UpfInfo->tai_range_list)) {
        ogs_sbi_nf_info_remove(&nf_instance->nf_info_list, nf_info);
        return false;
    }

    if (UpfInfo->is_iwk_eps_ind) {
        nf_info->upf.is_iwk_eps_ind = true;
        nf_info->upf.iwk_eps_ind = UpfInfo->iwk_eps_ind ? true : false;
    }

    /* the UpfInfo as it was registered, which the profile returned has */
    json = OpenAPI_upf_info_convertToJSON(UpfInfo);
    if (json) {
        text = cJSON_PrintUnformatted(json);
        if (text) {
            nf_info->upf.json = ogs_strdup(text);
            cJSON_free(text);
        }
        cJSON_Delete(json);
    } else {
        ogs_error("[%s] The UpfInfo cannot be kept", nf_instance->id ? nf_instance->id : "");
    }

    return true;
}

static bool handle_smf_info(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_smf_info_t *SmfInfo)
{
    bool rv = true;
    ogs_sbi_nf_info_t *nf_info = NULL;

    OpenAPI_list_t *sNssaiSmfInfoList = NULL;
    OpenAPI_snssai_smf_info_item_t *sNssaiSmfInfoItem = NULL;
    OpenAPI_ext_snssai_t *sNssai = NULL;
    OpenAPI_list_t *DnnSmfInfoList = NULL;
    OpenAPI_dnn_smf_info_item_t *DnnSmfInfoItem = NULL;

    OpenAPI_list_t *TaiList = NULL;
    OpenAPI_tai_t *TaiItem = NULL;
    OpenAPI_list_t *TaiRangeList = NULL;
    OpenAPI_tai_range_t *TaiRangeItem = NULL;
    OpenAPI_list_t *TacRangeList = NULL;
    OpenAPI_tac_range_t *TacRangeItem = NULL;

    OpenAPI_lnode_t *node = NULL, *node2 = NULL;

    ogs_assert(nf_instance);
    ogs_assert(SmfInfo);

    nf_info = ogs_sbi_nf_info_add(
            &nf_instance->nf_info_list, OpenAPI_nf_type_SMF);
    if (!nf_info) {
        ogs_error("Failed to add SMF nfInfo");
        return false;
    }

    /* a combined SMF/PGW-C registers its pgwFqdn */
    if (SmfInfo->pgw_fqdn)
        nf_info->smf.pgw_fqdn = ogs_strdup(SmfInfo->pgw_fqdn);

    sNssaiSmfInfoList = SmfInfo->s_nssai_smf_info_list;
    OpenAPI_list_for_each(sNssaiSmfInfoList, node) {
        sNssaiSmfInfoItem = node->data;
        if (sNssaiSmfInfoItem) {
            if (nf_info->smf.num_of_slice >= OGS_MAX_NUM_OF_SLICE) {
                ogs_error("OVERFLOW Slice [%d:%d]",
                        nf_info->smf.num_of_slice, OGS_MAX_NUM_OF_SLICE);
                rv = false;
                break;
            }

            DnnSmfInfoList = sNssaiSmfInfoItem->dnn_smf_info_list;
            OpenAPI_list_for_each(DnnSmfInfoList, node2) {
                DnnSmfInfoItem = node2->data;
                if (DnnSmfInfoItem && DnnSmfInfoItem->dnn) {
                    int dnn_index = nf_info->smf.slice
                        [nf_info->smf.num_of_slice].num_of_dnn;

                    if (dnn_index >= OGS_MAX_NUM_OF_DNN) {
                        ogs_error("OVERFLOW DNN [%d:%d]",
                                dnn_index, OGS_MAX_NUM_OF_DNN);
                        rv = false;
                        break;
                    }
                    nf_info->smf.slice[nf_info->smf.num_of_slice].
                        dnn[dnn_index] = ogs_strdup(DnnSmfInfoItem->dnn);
                    if (!nf_info->smf.slice[nf_info->smf.num_of_slice].
                            dnn[dnn_index]) {
                        ogs_error("No memory for DNN");
                        rv = false;
                        break;
                    }
                    nf_info->smf.slice[nf_info->smf.num_of_slice].
                        num_of_dnn++;
                }
            }

            if (rv == false)
                break;

            if (!nf_info->smf.slice[nf_info->smf.num_of_slice].num_of_dnn) {
                ogs_error("No DNN");
                continue;
            }

            sNssai = sNssaiSmfInfoItem->s_nssai;
            if (sNssai) {
                ogs_s_nssai_t *s_nssai = NULL;

                s_nssai = &nf_info->smf.
                    slice[nf_info->smf.num_of_slice].s_nssai;
                /* the sdRanges and the wildcardSd of the ExtSnssai are kept. Basis: 3GPP TS 29.571 V19.8.0, clause 5.4.4.66. */
                ogs_sbi_snssai_ext_parse(s_nssai,
                        &nf_info->smf.slice[nf_info->smf.num_of_slice].s_nssai_ext, sNssai);
                nf_info->smf.num_of_slice++;
            }
        }
    }

    if (rv == false) goto out;

    if (nf_info->smf.num_of_slice == 0) {
        ogs_error("No S-NSSAI(DNN) in smfInfo");
        ogs_sbi_nf_info_remove(&nf_instance->nf_info_list, nf_info);
        return true;
    }

    TaiList = SmfInfo->tai_list;
    OpenAPI_list_for_each(TaiList, node) {
        TaiItem = node->data;
        if (TaiItem && TaiItem->plmn_id && TaiItem->tac) {
            ogs_5gs_tai_t *nr_tai = NULL;
            if (nf_info->smf.num_of_nr_tai >= OGS_MAX_NUM_OF_TAI) {
                ogs_error("OVERFLOW TAI [%d:%d]",
                        nf_info->smf.num_of_nr_tai, OGS_MAX_NUM_OF_TAI);
                rv = false;
                break;
            }

            nr_tai = &nf_info->smf.nr_tai[nf_info->smf.num_of_nr_tai];
            ogs_assert(nr_tai);
            ogs_sbi_parse_plmn_id(&nr_tai->plmn_id, TaiItem->plmn_id);
            nr_tai->tac = ogs_uint24_from_string_hexadecimal(TaiItem->tac);

            nf_info->smf.num_of_nr_tai++;
        }
    }

    if (rv == false) goto out;

    TaiRangeList = SmfInfo->tai_range_list;
    OpenAPI_list_for_each(TaiRangeList, node) {
        TaiRangeItem = node->data;
        if (TaiRangeItem && TaiRangeItem->plmn_id &&
                TaiRangeItem->tac_range_list) {

            if (nf_info->smf.num_of_nr_tai_range >= OGS_MAX_NUM_OF_TAI) {
                ogs_error("OVERFLOW TaiRangeItem [%d:%d]",
                        nf_info->smf.num_of_nr_tai_range, OGS_MAX_NUM_OF_TAI);
                rv = false;
                break;
            }

            ogs_sbi_parse_plmn_id(
                &nf_info->smf.nr_tai_range
                    [nf_info->smf.num_of_nr_tai_range].plmn_id,
                TaiRangeItem->plmn_id);

            TacRangeList = TaiRangeItem->tac_range_list;
            OpenAPI_list_for_each(TacRangeList, node2) {
                TacRangeItem = node2->data;
                if (TacRangeItem &&
                        TacRangeItem->start && TacRangeItem->end) {
                    int tac_index = nf_info->smf.nr_tai_range
                        [nf_info->smf.num_of_nr_tai_range].num_of_tac_range;
                    if (tac_index >= OGS_MAX_NUM_OF_TAI) {
                        ogs_error("OVERFLOW TAI [%d:%d]",
                                tac_index, OGS_MAX_NUM_OF_TAI);
                        rv = false;
                        break;
                    }

                    nf_info->smf.nr_tai_range
                        [nf_info->smf.num_of_nr_tai_range].
                            start[tac_index] =
                                ogs_uint24_from_string_hexadecimal(
                                        TacRangeItem->start);
                    nf_info->smf.nr_tai_range
                        [nf_info->smf.num_of_nr_tai_range].
                            end[tac_index] =
                                ogs_uint24_from_string_hexadecimal(
                                        TacRangeItem->end);

                    nf_info->smf.nr_tai_range
                        [nf_info->smf.num_of_nr_tai_range].
                            num_of_tac_range++;
                }
            }

            if (rv == false)
                break;

            nf_info->smf.num_of_nr_tai_range++;
        }
    }

out:
    if (rv == false) {
        ogs_sbi_nf_info_remove(&nf_instance->nf_info_list, nf_info);
        return false;
    }

    return true;
}

static void scp_info_free(ogs_sbi_scp_info_t *scp_info)
{
    int i;

    ogs_assert(scp_info);

    for (i = 0; i < scp_info->num_of_domain; i++) {
        ogs_free(scp_info->domain[i].name);
        ogs_free(scp_info->domain[i].fqdn);
    }
    memset(scp_info, 0, sizeof(*scp_info));
}

static bool handle_scp_info(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_scp_info_t *ScpInfo)
{
    ogs_sbi_nf_info_t *nf_info = NULL;

    OpenAPI_list_t *PortList = NULL;
    OpenAPI_map_t *PortMap = NULL;

    OpenAPI_map_t *DomainInfoMap = NULL;
    OpenAPI_scp_domain_info_t *DomainInfo = NULL;

    OpenAPI_lnode_t *node = NULL, *node2 = NULL;

    ogs_sbi_scp_info_t scp_info;

    ogs_assert(nf_instance);
    ogs_assert(ScpInfo);

    memset(&scp_info, 0, sizeof(scp_info));

    PortList = ScpInfo->scp_ports;
    OpenAPI_list_for_each(PortList, node) {
        PortMap = node->data;
        if (PortMap) {
            if (PortMap->key) {
                double *port = PortMap->value;
                if (strcmp(PortMap->key, "http") == 0) {
                    if (port) {
                        scp_info.http.presence = true;
                        scp_info.http.port = *port;
                    } else {
                        ogs_error("No Port Value");
                    }
                } else if (strcmp(PortMap->key, "https") == 0) {
                    if (port) {
                        scp_info.https.presence = true;
                        scp_info.https.port = *port;
                    } else {
                        ogs_error("No Port Value");
                    }
                } else {
                    ogs_error("Unknown Port Key = %s", PortMap->key);
                }
            }
        }
    }

    OpenAPI_list_for_each(ScpInfo->scp_domain_info_list, node) {
        DomainInfoMap = node->data;
        if (DomainInfoMap && DomainInfoMap->key && DomainInfoMap->value) {
            if (scp_info.num_of_domain >= OGS_MAX_NUM_OF_SCP_DOMAIN) {
                ogs_warn("Exceeded maximum SCP domains (%d)",
                        OGS_MAX_NUM_OF_SCP_DOMAIN);
                break;
            }
            scp_info.domain[scp_info.num_of_domain].name =
                ogs_strdup(DomainInfoMap->key);
            DomainInfo = DomainInfoMap->value;
            if (DomainInfo->scp_fqdn)
                scp_info.domain[scp_info.num_of_domain].fqdn =
                    ogs_strdup(DomainInfo->scp_fqdn);
            OpenAPI_list_for_each(DomainInfo->scp_ports, node2) {
                PortMap = node2->data;
                if (PortMap) {
                    if (PortMap->key) {
                        double *port = PortMap->value;
                        if (strcmp(PortMap->key, "http") == 0) {
                            if (port) {
                                scp_info.domain[scp_info.num_of_domain].
                                    http.presence = true;
                                scp_info.domain[scp_info.num_of_domain].
                                    http.port = *port;
                            } else {
                                ogs_error("No Port Value");
                            }
                        } else if (strcmp(PortMap->key, "https") == 0) {
                            if (port) {
                                scp_info.domain[scp_info.num_of_domain].
                                    https.presence = true;
                                scp_info.domain[scp_info.num_of_domain].
                                    https.port = *port;
                            } else {
                                ogs_error("No Port Value");
                            }
                        } else {
                            ogs_error("Unknown Port Key = %s", PortMap->key);
                        }
                    }
                }
            }
            scp_info.num_of_domain++;
        }
    }

    if (scp_info.http.presence || scp_info.https.presence ||
        scp_info.num_of_domain) {
        nf_info = ogs_sbi_nf_info_add(
                &nf_instance->nf_info_list, OpenAPI_nf_type_SCP);
        if (!nf_info) {
            ogs_error("Failed to add SCP nfInfo");
            scp_info_free(&scp_info);
            return false;
        }

        memcpy(&nf_info->scp, &scp_info, sizeof(scp_info));
    }

    return true;
}

static bool handle_sepp_info(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_sepp_info_t *SeppInfo)
{
    ogs_sbi_nf_info_t *nf_info = NULL;

    OpenAPI_list_t *PortList = NULL;
    OpenAPI_map_t *PortMap = NULL;

    OpenAPI_lnode_t *node = NULL;

    ogs_port_t http, https;

    ogs_assert(nf_instance);
    ogs_assert(SeppInfo);

    http.port = 0;
    https.port = 0;
    http.presence = false;
    https.presence = false;

    PortList = SeppInfo->sepp_ports;
    OpenAPI_list_for_each(PortList, node) {
        PortMap = node->data;
        if (PortMap) {
            if (PortMap->key) {
                double *port = PortMap->value;
                if (strcmp(PortMap->key, "http") == 0) {
                    if (port) {
                        http.presence = true;
                        http.port = *port;
                    } else {
                        ogs_error("No Port Value");
                    }
                } else if (strcmp(PortMap->key, "https") == 0) {
                    if (port) {
                        https.presence = true;
                        https.port = *port;
                    } else {
                        ogs_error("No Port Value");
                    }
                } else {
                    ogs_error("Unknown Port Key = %s", PortMap->key);
                }
            }
        }
    }

    if (http.presence || https.presence) {
        nf_info = ogs_sbi_nf_info_add(
                &nf_instance->nf_info_list, OpenAPI_nf_type_SEPP);
        if (!nf_info) {
            ogs_error("Failed to add SEPP nfInfo");
            return false;
        }

        nf_info->sepp.http.presence = http.presence;
        nf_info->sepp.http.port = http.port;

        nf_info->sepp.https.presence = https.presence;
        nf_info->sepp.https.port = https.port;
    }

    return true;
}

/* The GUAMIs of a list of the AmfInfo (backupInfoAmfFailure, backupInfoAmfRemoval) */
static bool handle_amf_info_guami_list(
        OpenAPI_list_t *GuamiList, ogs_guami_t *guami, int *num_of_guami)
{
    OpenAPI_lnode_t *node = NULL;

    OpenAPI_list_for_each(GuamiList, node) {
        OpenAPI_guami_t *GuamiItem = node->data;

        if (!GuamiItem || !GuamiItem->amf_id || !GuamiItem->plmn_id ||
                !GuamiItem->plmn_id->mnc || !GuamiItem->plmn_id->mcc)
            continue;

        if (*num_of_guami >= OGS_MAX_NUM_OF_SERVED_GUAMI) {
            ogs_error("OVERFLOW Guami [%d:%d]",
                    *num_of_guami, OGS_MAX_NUM_OF_SERVED_GUAMI);
            return false;
        }

        ogs_sbi_parse_guami(&guami[*num_of_guami], GuamiItem);
        (*num_of_guami)++;
    }

    return true;
}

static bool handle_tai_scope_info(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_nf_type_e nf_type,
        OpenAPI_list_t *TaiList, OpenAPI_list_t *TaiRangeList)
{
    ogs_sbi_nf_info_t *nf_info = NULL;
    ogs_sbi_tai_scope_info_t *scope = NULL;
    OpenAPI_lnode_t *node = NULL, *node2 = NULL;

    ogs_assert(nf_instance);

    nf_info = ogs_sbi_nf_info_add(&nf_instance->nf_info_list, nf_type);
    if (!nf_info) {
        ogs_error("Failed to add %s nfInfo", OpenAPI_nf_type_ToString(nf_type));
        return false;
    }
    scope = &nf_info->tai_scope;

    OpenAPI_list_for_each(TaiList, node) {
        OpenAPI_tai_t *TaiItem = node->data;

        if (TaiItem && TaiItem->plmn_id && TaiItem->tac) {
            ogs_5gs_tai_t *nr_tai = NULL;

            if (scope->num_of_nr_tai >= OGS_MAX_NUM_OF_TAI) {
                ogs_error("OVERFLOW TaiItem [%d:%d]", scope->num_of_nr_tai, OGS_MAX_NUM_OF_TAI);
                return false;
            }
            nr_tai = &scope->nr_tai[scope->num_of_nr_tai++];
            ogs_sbi_parse_plmn_id(&nr_tai->plmn_id, TaiItem->plmn_id);
            nr_tai->tac = ogs_uint24_from_string_hexadecimal(TaiItem->tac);
        }
    }

    OpenAPI_list_for_each(TaiRangeList, node) {
        OpenAPI_tai_range_t *TaiRangeItem = node->data;

        if (TaiRangeItem && TaiRangeItem->plmn_id && TaiRangeItem->tac_range_list) {
            int range = scope->num_of_nr_tai_range;

            if (range >= OGS_MAX_NUM_OF_TAI) {
                ogs_error("OVERFLOW TaiRangeItem [%d:%d]", range, OGS_MAX_NUM_OF_TAI);
                return false;
            }
            ogs_sbi_parse_plmn_id(&scope->nr_tai_range[range].plmn_id, TaiRangeItem->plmn_id);

            OpenAPI_list_for_each(TaiRangeItem->tac_range_list, node2) {
                OpenAPI_tac_range_t *TacRangeItem = node2->data;
                int tac_index = scope->nr_tai_range[range].num_of_tac_range;

                if (TacRangeItem && TacRangeItem->start && TacRangeItem->end) {
                    if (tac_index >= OGS_MAX_NUM_OF_TAI) {
                        ogs_error("OVERFLOW TAI [%d:%d]", tac_index, OGS_MAX_NUM_OF_TAI);
                        return false;
                    }
                    scope->nr_tai_range[range].start[tac_index] = ogs_uint24_from_string_hexadecimal(TacRangeItem->start);
                    scope->nr_tai_range[range].end[tac_index] = ogs_uint24_from_string_hexadecimal(TacRangeItem->end);
                    scope->nr_tai_range[range].num_of_tac_range++;
                }
            }
            scope->num_of_nr_tai_range++;
        }
    }

    return true;
}

static bool handle_amf_info(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_amf_info_t *AmfInfo)
{
    bool rv = true;
    ogs_sbi_nf_info_t *nf_info = NULL;
    OpenAPI_list_t *GuamiList = NULL;
    OpenAPI_guami_t *GuamiAmfInfoItem = NULL;
    OpenAPI_list_t *TaiList = NULL;
    OpenAPI_tai_t *TaiItem = NULL;
    OpenAPI_list_t *TaiRangeList = NULL;
    OpenAPI_tai_range_t *TaiRangeItem = NULL;
    OpenAPI_list_t *TacRangeList = NULL;
    OpenAPI_tac_range_t *TacRangeItem = NULL;
    OpenAPI_lnode_t *node = NULL, *node2 = NULL;

    ogs_assert(nf_instance);
    ogs_assert(AmfInfo);

    nf_info = ogs_sbi_nf_info_add(
            &nf_instance->nf_info_list, OpenAPI_nf_type_AMF);
    if (!nf_info) {
        ogs_error("Failed to add AMF nfInfo");
        return false;
    }

    nf_info->amf.amf_set_id = ogs_uint64_from_string_hexadecimal(
            AmfInfo->amf_set_id);
    nf_info->amf.amf_region_id = ogs_uint64_from_string_hexadecimal(
            AmfInfo->amf_region_id);

    GuamiList = AmfInfo->guami_list;
    OpenAPI_list_for_each(GuamiList, node) {
        GuamiAmfInfoItem = node->data;
        if (GuamiAmfInfoItem) {
            if (nf_info->amf.num_of_guami >= OGS_MAX_NUM_OF_SERVED_GUAMI) {
                ogs_error("OVERFLOW Guami [%d:%d]",
                        nf_info->amf.num_of_guami, OGS_MAX_NUM_OF_SERVED_GUAMI);
                rv = false;
                break;
            }

            if (GuamiAmfInfoItem->amf_id && GuamiAmfInfoItem->plmn_id &&
                    GuamiAmfInfoItem->plmn_id->mnc &&
                    GuamiAmfInfoItem->plmn_id->mcc) {

                ogs_sbi_parse_guami(
                        &nf_info->amf.guami[nf_info->amf.num_of_guami],
                        GuamiAmfInfoItem);
                nf_info->amf.num_of_guami++;
            }
        }
    }
    if (rv == false) goto out;

    /*
     * The GUAMIs the AMF acts as a backup for.
     * Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.2.11.
     */
    rv = handle_amf_info_guami_list(AmfInfo->backup_info_amf_failure,
            nf_info->amf.backup_info_amf_failure,
            &nf_info->amf.num_of_backup_info_amf_failure);
    if (rv == false) goto out;
    rv = handle_amf_info_guami_list(AmfInfo->backup_info_amf_removal,
            nf_info->amf.backup_info_amf_removal,
            &nf_info->amf.num_of_backup_info_amf_removal);
    if (rv == false) goto out;

    TaiList = AmfInfo->tai_list;
    OpenAPI_list_for_each(TaiList, node) {
        TaiItem = node->data;
        if (TaiItem && TaiItem->plmn_id && TaiItem->tac) {
            ogs_5gs_tai_t *nr_tai = NULL;

            if (nf_info->amf.num_of_nr_tai >= OGS_MAX_NUM_OF_TAI) {
                ogs_error("OVERFLOW TaiItem [%d:%d]",
                        nf_info->amf.num_of_nr_tai, OGS_MAX_NUM_OF_TAI);
                rv = false;
                break;
            }

            nr_tai = &nf_info->amf.nr_tai[nf_info->amf.num_of_nr_tai];

            ogs_sbi_parse_plmn_id(&nr_tai->plmn_id, TaiItem->plmn_id);
            nr_tai->tac = ogs_uint24_from_string_hexadecimal(TaiItem->tac);
            nf_info->amf.num_of_nr_tai++;
        }
    }
    if (rv == false) goto out;

    TaiRangeList = AmfInfo->tai_range_list;
    OpenAPI_list_for_each(TaiRangeList, node) {
        TaiRangeItem = node->data;
        if (TaiRangeItem && TaiRangeItem->plmn_id &&
                TaiRangeItem->tac_range_list) {
            if (nf_info->amf.num_of_nr_tai_range >= OGS_MAX_NUM_OF_TAI) {
                ogs_error("OVERFLOW TaiRangeItem [%d:%d]",
                        nf_info->amf.num_of_nr_tai_range, OGS_MAX_NUM_OF_TAI);
                rv = false;
                break;
            }

            ogs_sbi_parse_plmn_id(
                &nf_info->amf.nr_tai_range
                    [nf_info->amf.num_of_nr_tai_range].plmn_id,
                TaiRangeItem->plmn_id);

            TacRangeList = TaiRangeItem->tac_range_list;
            OpenAPI_list_for_each(TacRangeList, node2) {
                TacRangeItem = node2->data;
                if (TacRangeItem &&
                        TacRangeItem->start && TacRangeItem->end) {
                    int tac_index = nf_info->amf.nr_tai_range
                        [nf_info->amf.num_of_nr_tai_range].num_of_tac_range;
                    if (tac_index >= OGS_MAX_NUM_OF_TAI) {
                        ogs_error("OVERFLOW TAI [%d:%d]",
                                tac_index, OGS_MAX_NUM_OF_TAI);
                        rv = false;
                        break;
                    }

                    nf_info->amf.nr_tai_range
                        [nf_info->amf.num_of_nr_tai_range].start[tac_index] =
                                ogs_uint24_from_string_hexadecimal(
                                        TacRangeItem->start);
                    nf_info->amf.nr_tai_range
                        [nf_info->amf.num_of_nr_tai_range].end[tac_index] =
                                ogs_uint24_from_string_hexadecimal(
                                        TacRangeItem->end);

                    nf_info->amf.nr_tai_range
                        [nf_info->amf.num_of_nr_tai_range].num_of_tac_range++;
                }
            }

            if (rv == false)
                break;

            nf_info->amf.num_of_nr_tai_range++;
        }
    }

out:
    if (rv == false) {
        ogs_sbi_nf_info_remove(&nf_instance->nf_info_list, nf_info);
        return false;
    }

    return true;
}

static void handle_validity_time(
        ogs_sbi_subscription_data_t *subscription_data,
        char *validity_time, const char *action)
{
    ogs_time_t time, validity, patch;
    char *validity_time_string = NULL;

    ogs_assert(subscription_data);
    ogs_assert(action);

    /*
     * If there is a validity_time, then the NRF is updating
     * the validity_time by sending HTTP_STATUS to 200.
     * Therefore, change subscription_data->valdity_duration
     * according to this value.
     *
     * If validity_time is NULL, NRF sent an HTTP_STATUS of 204 (No content).
     * In this case, use the existing subscription_data->validity_duration.
     */
    if (validity_time) {
        if (ogs_sbi_time_from_string(&time, validity_time) == false) {
            ogs_error("[%s] Subscription %s until %s [parser error]",
                    subscription_data->id, action, validity_time);
            return;
        }

        validity = time - ogs_time_now();
        if (validity < 0) {
            ogs_error("[%s] Subscription %s until %s [validity:%d.%06d]",
                    subscription_data->id, action, validity_time,
                    (int)ogs_time_sec(validity), (int)ogs_time_usec(validity));
            return;
        }

        /*
         * Store subscription_data->validity_duration to derive NRF validity.
         * It will be used in ogs_nnrf_nfm_build_status_update().
         *
         * So, you should not remove the following lines.
         */
        subscription_data->validity_duration =
            /* Normalize seconds */
            ogs_time_from_sec(ogs_time_to_sec(validity));
    }

    if (!subscription_data->t_validity) {
        subscription_data->t_validity =
            ogs_timer_add(ogs_app()->timer_mgr,
                ogs_timer_subscription_validity, subscription_data);
        ogs_assert(subscription_data->t_validity);
    }
    ogs_timer_start(subscription_data->t_validity,
            subscription_data->validity_duration);

    /*
     * PATCH request will be sent before VALIDITY is expired.
     */
#define PATCH_TIME_FROM_VALIDITY(x) ((x) / 2)
    patch = PATCH_TIME_FROM_VALIDITY(subscription_data->validity_duration);

    if (!subscription_data->t_patch) {
        subscription_data->t_patch =
            ogs_timer_add(ogs_app()->timer_mgr,
                ogs_timer_subscription_patch, subscription_data);
        ogs_assert(subscription_data->t_patch);
    }
    ogs_timer_start(subscription_data->t_patch, patch);

    if (validity_time) {
        validity_time_string = ogs_strdup(validity_time);
        ogs_assert(validity_time_string);
    } else {
        validity_time_string = ogs_sbi_localtime_string(
                ogs_time_now() + subscription_data->validity_duration);
        ogs_assert(validity_time_string);
    }

    ogs_info("[%s] Subscription %s until %s "
            "[duration:%lld,validity:%d.%06d,patch:%d.%06d]",
            subscription_data->id, action, validity_time_string,
            (long long)subscription_data->validity_duration,
            (int)ogs_time_sec(subscription_data->validity_duration),
            (int)ogs_time_usec(subscription_data->validity_duration),
            (int)ogs_time_sec(patch), (int)ogs_time_usec(patch));

    ogs_free(validity_time_string);
}

void ogs_nnrf_nfm_handle_nf_status_subscribe(
        ogs_sbi_subscription_data_t *subscription_data,
        ogs_sbi_message_t *recvmsg)
{
    OpenAPI_subscription_data_t *SubscriptionData = NULL;

    int rv;
    ogs_sbi_message_t message;
    ogs_sbi_header_t header;

    bool rc;
    ogs_sbi_client_t *client = NULL;
    OpenAPI_uri_scheme_e scheme = OpenAPI_uri_scheme_NULL;
    char *fqdn = NULL;
    uint16_t fqdn_port = 0;
    ogs_sockaddr_t *addr = NULL, *addr6 = NULL;

    ogs_assert(recvmsg);
    ogs_assert(subscription_data);

    SubscriptionData = recvmsg->SubscriptionData;
    if (!SubscriptionData) {
        ogs_error("No SubscriptionData");
        return;
    }

    if (!recvmsg->http.location) {
        ogs_error("No http.location");
        return;
    }

    memset(&header, 0, sizeof(header));
    header.uri = recvmsg->http.location;

    rv = ogs_sbi_parse_header(&message, &header);
    if (rv != OGS_OK) {
        ogs_error("Cannot parse http.location [%s]",
            recvmsg->http.location);
        return;
    }

    if (!message.h.resource.component[1]) {
        ogs_error("No Subscription ID [%s]", recvmsg->http.location);
        ogs_sbi_header_free(&header);
        return;
    }

    rc = ogs_sbi_getaddr_from_uri(
            &scheme, &fqdn, &fqdn_port, &addr, &addr6, header.uri);
    if (rc == false || scheme == OpenAPI_uri_scheme_NULL) {
        ogs_error("Invalid URI [%s]", header.uri);
        ogs_sbi_header_free(&header);
        return;
    }

    client = ogs_sbi_client_find(scheme, fqdn, fqdn_port, addr, addr6);
    if (!client) {
        ogs_debug("%s: ogs_sbi_client_add()", OGS_FUNC);
        client = ogs_sbi_client_add(scheme, fqdn, fqdn_port, addr, addr6);
        if (!client) {
            ogs_error("%s: ogs_sbi_client_add() failed", OGS_FUNC);

            ogs_sbi_header_free(&header);
            ogs_free(fqdn);
            ogs_freeaddrinfo(addr);
            ogs_freeaddrinfo(addr6);

            return;
        }
    }
    OGS_SBI_SETUP_CLIENT(subscription_data, client);

    ogs_free(fqdn);
    ogs_freeaddrinfo(addr);
    ogs_freeaddrinfo(addr6);

    ogs_sbi_subscription_data_set_resource_uri(
            subscription_data, header.uri);
    ogs_sbi_subscription_data_set_id(
            subscription_data, message.h.resource.component[1]);

    ogs_sbi_header_free(&header);

    /* SBI Features */
    if (SubscriptionData->nrf_supported_features) {
        subscription_data->nrf_supported_features =
            ogs_uint64_from_string_hexadecimal(
                    SubscriptionData->nrf_supported_features);
    } else {
        subscription_data->nrf_supported_features = 0;
    }

    /* Subscription Validity Time */
    if (SubscriptionData->validity_time)
        handle_validity_time(
                subscription_data, SubscriptionData->validity_time, "created");
}

void ogs_nnrf_nfm_handle_nf_status_update(
        ogs_sbi_subscription_data_t *subscription_data,
        ogs_sbi_message_t *recvmsg)
{
    OpenAPI_subscription_data_t *SubscriptionData = NULL;
    char *validity_time = NULL;
    const char *action = NULL;

    ogs_assert(recvmsg);
    ogs_assert(subscription_data);

    if (recvmsg->res_status == OGS_SBI_HTTP_STATUS_OK) {
        SubscriptionData = recvmsg->SubscriptionData;
        if (!SubscriptionData) {
            ogs_error("No SubscriptionData");
            return;
        }
        if (!SubscriptionData->validity_time) {
            ogs_error("No validityTime");
            return;
        }

        validity_time = SubscriptionData->validity_time;
        action = "updated(200 OK)";
    } else if (recvmsg->res_status == OGS_SBI_HTTP_STATUS_NO_CONTENT) {
        /* No valdityTime. Re-use current subscription_data->valdity_duration */
        action = "updated(204 No Content)";
    } else {
        ogs_fatal("[%s] HTTP response error [%d]",
                subscription_data->id ?  subscription_data->id : "Unknown",
                recvmsg->res_status);
        ogs_assert_if_reached();
    }

    /* Update Subscription Validity Time */
    handle_validity_time(subscription_data, validity_time, action);
}

bool ogs_nnrf_nfm_handle_nf_status_notify(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    int rv;

    ogs_sbi_response_t *response = NULL;
    OpenAPI_notification_data_t *NotificationData = NULL;
    ogs_sbi_nf_instance_t *nf_instance = NULL;

    ogs_sbi_message_t message;
    ogs_sbi_header_t header;

    ogs_assert(stream);
    ogs_assert(recvmsg);

    NotificationData = recvmsg->NotificationData;
    if (!NotificationData) {
        ogs_error("No NotificationData");
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                recvmsg, "No NotificationData", NULL, NULL));
        return false;
    }

    if (!NotificationData->nf_instance_uri) {
        ogs_error("No nfInstanceUri");
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                recvmsg, "No nfInstanceUri", NULL, NULL));
        return false;
    }

    memset(&header, 0, sizeof(header));
    header.uri = NotificationData->nf_instance_uri;

    rv = ogs_sbi_parse_header(&message, &header);
    if (rv != OGS_OK) {
        ogs_error("Cannot parse nfInstanceUri [%s]", header.uri);
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                recvmsg, "Cannot parse nfInstanceUri", header.uri, NULL));
        return false;
    }

    if (!message.h.resource.component[1]) {
        ogs_error("No nfInstanceId [%s]", header.uri);
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                recvmsg, "Cannot parse nfInstanceUri", header.uri, NULL));
        ogs_sbi_header_free(&header);
        return false;
    }

    if (NF_INSTANCE_ID_IS_SELF(message.h.resource.component[1])) {
        ogs_warn("[%s] The notification is not allowed",
                message.h.resource.component[1]);
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_FORBIDDEN,
                recvmsg, "The notification is not allowed",
                message.h.resource.component[1], NULL));
        ogs_sbi_header_free(&header);
        return false;
    }

    /*
     * Why: a change of the profile that comes with the whole profile is taken as a registration is: the profile that the NF
     * instance has here is replaced by it (the other forms of NF_PROFILE_CHANGED, with the changes only, are not supported).
     * Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.2.17.
     */
    if (NotificationData->event ==
            OpenAPI_notification_event_type_NF_REGISTERED ||
        NotificationData->event ==
            OpenAPI_notification_event_type_NF_PROFILE_CHANGED) {

        OpenAPI_nf_profile_t *NFProfile = NULL;
        bool nf_instance_created = false;
        char *old_recovery_time = NULL;

        NFProfile = NotificationData->nf_profile;
        if (!NFProfile) {
            ogs_error("No NFProfile");
            ogs_assert(true ==
                ogs_sbi_server_send_error(
                    stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                    recvmsg, "No NFProfile", NULL, NULL));
            ogs_sbi_header_free(&header);
            return false;
        }

        if (!NFProfile->nf_instance_id) {
            ogs_error("No NFProfile.NFInstanceId");
            ogs_assert(true ==
                ogs_sbi_server_send_error(
                    stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                    recvmsg, "No NFProfile.NFInstanceId", NULL, NULL));
            ogs_sbi_header_free(&header);
            return false;
        }

        if (!NFProfile->nf_type) {
            ogs_error("No NFProfile.NFType");
            ogs_assert(true ==
                ogs_sbi_server_send_error(
                    stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                    recvmsg, "No NFProfile.NFType", NULL, NULL));
            ogs_sbi_header_free(&header);
            return false;
        }

        if (!NFProfile->nf_status) {
            ogs_error("No NFProfile.NFStatus");
            ogs_assert(true ==
                ogs_sbi_server_send_error(
                    stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                    recvmsg, "No NFProfile.NFStatus", NULL, NULL));
            ogs_sbi_header_free(&header);
            return false;
        }

        nf_instance = ogs_sbi_nf_instance_find(message.h.resource.component[1]);
        if (!nf_instance) {
            nf_instance = ogs_sbi_nf_instance_add();
            if (!nf_instance) {
                ogs_error("Can't add notified NF instance [%s] "
                        "due to insufficient space",
                        message.h.resource.component[1]);
                ogs_assert(true == ogs_sbi_server_send_error(
                        stream, OGS_SBI_HTTP_STATUS_PAYLOAD_TOO_LARGE,
                        recvmsg, "Insufficient space",
                        message.h.resource.component[1], NULL));
                ogs_sbi_header_free(&header);
                return false;
            }

            ogs_sbi_nf_instance_set_id(
                    nf_instance, message.h.resource.component[1]);
            ogs_sbi_nf_fsm_init(nf_instance);
            nf_instance_created = true;

            ogs_info("[%s] (NRF-notify) NF registered", nf_instance->id);
        } else {
            ogs_warn("[%s] (NRF-notify) NF has already been added [type:%s]",
                    nf_instance->id,
                    OpenAPI_nf_type_ToString(nf_instance->nf_type));
            if (!OGS_FSM_CHECK(&nf_instance->sm, ogs_sbi_nf_state_registered)) {
                ogs_error("[%s] (NRF-notify) NF invalid state [type:%s]",
                        nf_instance->id,
                        OpenAPI_nf_type_ToString(nf_instance->nf_type));
            }
        }

        if (nf_instance->recovery_time)
            old_recovery_time = ogs_strdup(nf_instance->recovery_time);

        if (ogs_nnrf_nfm_handle_nf_profile(nf_instance, NFProfile) == false) {
            if (old_recovery_time)
                ogs_free(old_recovery_time);
            ogs_error("[%s] (NRF-notify) Invalid NFProfile [type:%s]",
                    NFProfile->nf_instance_id,
                    OpenAPI_nf_type_ToString(NFProfile->nf_type));

            /*
             * ogs_nnrf_nfm_handle_nf_profile() rebuilds the NF profile in
             * place. If parsing fails for a newly created cache entry, remove
             * it because it may contain a partial profile. If the entry
             * already existed, keep it in the registry to avoid deleting a
             * previously usable local cache entry because of one bad notify.
             */
            if (nf_instance_created == true) {
                ogs_sbi_nf_fsm_fini(nf_instance);
                ogs_sbi_nf_instance_remove(nf_instance);
            }

            ogs_assert(true ==
                ogs_sbi_server_send_error(
                    stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                    recvmsg, "Invalid NFProfile",
                    NFProfile->nf_instance_id, NULL));
            ogs_sbi_header_free(&header);
            return false;
        }

        ogs_info("[%s] (NRF-notify) NF Profile updated [type:%s]",
                    nf_instance->id,
                    OpenAPI_nf_type_ToString(nf_instance->nf_type));

        /* A NF that has restarted may have lost what this NF created in it (the recovery time of the profile moved on). */
        if (old_recovery_time && nf_instance->recovery_time &&
                strcmp(old_recovery_time, nf_instance->recovery_time) != 0)
            ogs_warn("[%s] (NRF-notify) NF restarted [recoveryTime:%s -> %s]",
                    nf_instance->id, old_recovery_time,
                    nf_instance->recovery_time);
        if (old_recovery_time)
            ogs_free(old_recovery_time);

        ogs_sbi_client_associate(nf_instance);

        switch (nf_instance->nf_type) {
        case OpenAPI_nf_type_SEPP:
            ogs_sbi_self()->sepp_instance = nf_instance;
            break;
        default:
            break;
        }

    } else if (NotificationData->event ==
            OpenAPI_notification_event_type_NF_DEREGISTERED) {
        nf_instance = ogs_sbi_nf_instance_find(message.h.resource.component[1]);
        if (nf_instance) {
            ogs_info("[%s] (NRF-notify) NF_DEREGISTERED event [type:%s]",
                    nf_instance->id,
                    OpenAPI_nf_type_ToString(nf_instance->nf_type));
            ogs_sbi_nf_fsm_fini(nf_instance);
            ogs_sbi_nf_instance_remove(nf_instance);
        } else {
            ogs_warn("[%s] (NRF-notify) Not found",
                    message.h.resource.component[1]);
            ogs_assert(true ==
                ogs_sbi_server_send_error(stream,
                    OGS_SBI_HTTP_STATUS_NOT_FOUND,
                    recvmsg, "Not found", message.h.resource.component[1],
                    NULL));
            ogs_sbi_header_free(&header);
            return false;
        }
    } else {
        char *eventstr = OpenAPI_notification_event_type_ToString(
                            NotificationData->event);
        ogs_error("Not supported event [%d:%s]",
                NotificationData->event, eventstr ? eventstr : "Unknown");
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                recvmsg, "Not supported event",
                eventstr ? eventstr : "Unknown", NULL));
        ogs_sbi_header_free(&header);
        return false;
    }

    response = ogs_sbi_build_response(recvmsg, OGS_SBI_HTTP_STATUS_NO_CONTENT);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));

    ogs_sbi_header_free(&header);
    return true;
}

void ogs_nnrf_disc_handle_nf_discover_search_result(
        OpenAPI_search_result_t *SearchResult)
{
    OpenAPI_lnode_t *node = NULL;
    ogs_sbi_nf_instance_t *nf_instance = NULL;

    ogs_assert(SearchResult);
    ogs_assert(SearchResult->validity_period);
    ogs_assert(SearchResult->nf_instances);

    OpenAPI_list_for_each(SearchResult->nf_instances, node) {
        OpenAPI_nf_profile_t *NFProfile = NULL;
        bool nf_instance_created = false;

        if (!node->data) continue;

        NFProfile = node->data;

        if (!NFProfile) {
            ogs_error("No NFProfile");
            continue;
        }

        if (!NFProfile->nf_instance_id) {
            ogs_error("No NFProfile.NFInstanceId");
            continue;
        }

        if (!NFProfile->nf_type) {
            ogs_error("No NFProfile.NFType");
            continue;
        }

        if (!NFProfile->nf_status) {
            ogs_error("No NFProfile.NFStatus");
            continue;
        }

        nf_instance = ogs_sbi_nf_instance_find(NFProfile->nf_instance_id);
        if (!nf_instance) {
            nf_instance = ogs_sbi_nf_instance_add();
            if (!nf_instance) {
                ogs_error("Can't add discovered NF instance [%s:%s] "
                        "due to insufficient space",
                        NFProfile->nf_instance_id,
                        OpenAPI_nf_type_ToString(NFProfile->nf_type));
                continue;
            }

            ogs_sbi_nf_instance_set_id(nf_instance, NFProfile->nf_instance_id);
            ogs_sbi_nf_fsm_init(nf_instance);
            nf_instance_created = true;

            ogs_info("[%s] (NRF-discover) NF registered [type:%s]",
                    NFProfile->nf_instance_id,
                    OpenAPI_nf_type_ToString(NFProfile->nf_type));
        } else {
            ogs_warn("[%s] (NRF-discover) NF has already been added [type:%s]",
                    NFProfile->nf_instance_id,
                    OpenAPI_nf_type_ToString(NFProfile->nf_type));
            if (!OGS_FSM_CHECK(&nf_instance->sm, ogs_sbi_nf_state_registered)) {
                ogs_error("[%s] (NRF-notify) NF invalid state [type:%s]",
                        NFProfile->nf_instance_id,
                        OpenAPI_nf_type_ToString(NFProfile->nf_type));
            }
        }

        if (NF_INSTANCE_ID_IS_OTHERS(nf_instance->id)) {
            if (ogs_nnrf_nfm_handle_nf_profile(
                        nf_instance, NFProfile) == false) {
                ogs_error("[%s] (NRF-discover) Invalid NFProfile [type:%s]",
                        NFProfile->nf_instance_id,
                        OpenAPI_nf_type_ToString(NFProfile->nf_type));

                /*
                 * Do not leave a newly created partial NFProfile in the
                 * registry. If the entry already existed, keep it to avoid
                 * deleting a previously usable local cache entry because of
                 * one bad discovery result.
                 */
                if (nf_instance_created == true) {
                    ogs_sbi_nf_fsm_fini(nf_instance);
                    ogs_sbi_nf_instance_remove(nf_instance);
                }

                continue;
            }

            ogs_sbi_client_associate(nf_instance);

            switch (nf_instance->nf_type) {
            case OpenAPI_nf_type_SEPP:
                ogs_sbi_self()->sepp_instance = nf_instance;
                break;
            default:
                break;
            }

            /* TIME : Update validity from NRF */
            nf_instance->time.validity_duration = SearchResult->validity_period;

            ogs_assert(nf_instance->t_validity);
            ogs_timer_start(nf_instance->t_validity,
                ogs_time_from_sec(nf_instance->time.validity_duration));

            ogs_info("[%s] (NF-discover) NF Profile updated "
                    "[type:%s validity:%ds]",
                    NFProfile->nf_instance_id,
                    OpenAPI_nf_type_ToString(NFProfile->nf_type),
                    nf_instance->time.validity_duration);
        }
    }
}
