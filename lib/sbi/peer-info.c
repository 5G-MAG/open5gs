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

#include "ogs-sbi.h"

/* What the header field has about each side */
typedef struct side_s {
    char *instance, *service_instance, *scp, *sepp, *fqdn;
} side_t;
typedef struct peer_info_s {
    side_t source, destination;
} peer_info_t;

static bool parse(ogs_hash_t *headers, peer_info_t *info);
static void set(char **member, const char *prefix, const char *value);
static void write_and_clear(ogs_hash_t *headers, peer_info_t *info);
static void set_proxy(side_t *source);
static bool is_proxy(void);
static bool is_own(const char *id);
static ogs_sbi_nf_instance_t *mb_smf_of_smf(void);

/* === Requests === */

static const char *default_source(const ogs_sbi_request_t *request);
static void set_next_hop(side_t *destination, const ogs_sbi_client_t *client);

/*
 * TS 29.500 V19.7.1 clause 6.13.3.2: “An HTTP client originating a request should include in the request the 3gpp-Sbi-NF-Peer-Info header containing
 * the Source NF (Service) instance ID and if available the Destination NF (Service) instance ID.”
 */
void ogs_sbi_peer_info_add(ogs_sbi_client_t *client, ogs_sbi_request_t *request)
{
    peer_info_t info;
    ogs_sbi_nf_instance_t *target = NULL;
    const char *source = NULL, *id = NULL;

    ogs_assert(client);
    ogs_assert(request);

    if (client->is_untrusted || request->is_relayed || !ogs_sbi_self()->nf_instance)
        return;
    source = default_source(request);
    if (!source)
        return;

    parse(request->http.headers, &info);
    if (!info.source.instance)
        set(&info.source.instance, "", source);
    if (is_proxy())
        set_proxy(&info.source);

    target = ogs_sbi_target_nf_instance(client, request);
    id = target ? target->id : ogs_sbi_header_find(request->http.headers, OGS_SBI_CUSTOM_DISCOVERY_TARGET_NF_INSTANCE_ID);
    set(&info.destination.instance, "", id);
    set(&info.destination.service_instance, "", NULL);
    set_next_hop(&info.destination, client);
    /*
     * TS 29.500 V19.7.1 clause 5.2.3.2.21: “this parameter shall only be included in HTTP requests by the client if the client knows the FQDN of the
     * destination NF but the NF (Service) instance ID of the destination NF is unknown”
     */
    set(&info.destination.fqdn, "", id || info.destination.scp || info.destination.sepp ? NULL : client->fqdn);
    write_and_clear(request->http.headers, &info);
}

void ogs_sbi_peer_info_set_source(ogs_sbi_request_t *request, const ogs_sbi_nf_instance_t *nf_instance)
{
    peer_info_t info;

    ogs_assert(request);
    if (!nf_instance)
        return;
    parse(request->http.headers, &info);
    set(&info.source.instance, "", nf_instance->id);
    write_and_clear(request->http.headers, &info);
}

char *ogs_sbi_peer_info_source(ogs_hash_t *headers)
{
    peer_info_t info;
    char *source = NULL;

    parse(headers, &info);
    if (info.source.instance)
        source = ogs_strdup(info.source.instance);
    write_and_clear(NULL, &info);
    return source;
}

static const char *default_source(const ogs_sbi_request_t *request)
{
    const ogs_sbi_nf_instance_t *mb_smf = mb_smf_of_smf();

    /* The profile of the MB-SMF */
    if (mb_smf && strstr(request->h.uri, mb_smf->id))
        return mb_smf->id;
    return ogs_sbi_access_token_consumer(ogs_sbi_service_from_uri(request->h.uri, NULL))->id;
}

static void set_next_hop(side_t *destination, const ogs_sbi_client_t *client)
{
    bool is_scp = client == NF_INSTANCE_CLIENT(ogs_sbi_self()->scp_instance);
    bool is_sepp = client == NF_INSTANCE_CLIENT(ogs_sbi_self()->sepp_instance);

    set(&destination->scp, "SCP-", is_scp ? client->fqdn : NULL);
    set(&destination->sepp, "SEPP-", is_sepp ? client->fqdn : NULL);
}

ogs_sbi_nf_instance_t *ogs_sbi_target_nf_instance(const ogs_sbi_client_t *client, const ogs_sbi_request_t *request)
{
    const char *header = ogs_sbi_header_find(request->http.headers, OGS_SBI_CUSTOM_TARGET_APIROOT);
    OpenAPI_service_name_e service = ogs_sbi_service_from_uri(request->h.uri, NULL);
    ogs_sbi_nf_instance_t *nf_instance = NULL, *found = NULL;
    ogs_sbi_nf_service_t *nf_service = NULL;
    char *target = NULL;
    int num = 0;

    if (!header && (client == NF_INSTANCE_CLIENT(ogs_sbi_self()->scp_instance) || client == NF_INSTANCE_CLIENT(ogs_sbi_self()->sepp_instance)))
        return NULL;
    target = header ? ogs_strdup(header) : ogs_sbi_client_apiroot((ogs_sbi_client_t *)client);
    ogs_assert(target);
    ogs_list_for_each(&ogs_sbi_self()->nf_instance_list, nf_instance) {
        bool matches = false;

        if (NF_INSTANCE_EXCLUDED_FROM_DISCOVERY(nf_instance))
            continue;
        ogs_list_for_each(&nf_instance->nf_service_list, nf_service) {
            char *apiroot = nf_service->client && (!service || nf_service->name == service) ? ogs_sbi_client_apiroot(nf_service->client) : NULL;

            if (apiroot) {
                matches = matches || !strcmp(apiroot, target);
                ogs_free(apiroot);
            }
        }
        if (matches) {
            found = nf_instance;
            num++;
        }
    }
    ogs_free(target);
    /* Two NFs can have the same address, as the SMF and the MB-SMF */
    return num == 1 ? found : NULL;
}

/* === Responses === */

/*
 * TS 29.500 V19.7.1 clause 6.13.3.2: “the HTTP server should insert the header in the response sent to the HTTP client, with source and destination
 * peer info corresponding to the destination and source peer info in the request respectively” and “The HTTP server should include the
 * 3gpp-Sbi-NF-Peer-Info header in a response even when the header is not included in the request received from the HTTP client.”
 */
void ogs_sbi_peer_info_answer(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    ogs_sbi_stream_common_t *common = (ogs_sbi_stream_common_t *)stream;
    const ogs_sbi_nf_instance_t *self = ogs_sbi_self()->nf_instance, *mb_smf = mb_smf_of_smf();
    peer_info_t asked, info;
    const char *interface = NULL;
    OpenAPI_service_name_e service;

    ogs_assert(stream);
    ogs_assert(response);

    interface = common->server->interface;
    if (!self || !self->id || !common->request || common->is_relayed ||
            (interface && !strcmp(interface, OGS_SBI_INTERFACE_NAME_NORTHBOUND)))
        return;

    parse(common->request->http.headers, &asked);
    memset(&info, 0, sizeof(info));
    /*
     * TS 29.500 V19.7.1 clause 6.13.3.2: “the HTTP server should include the updated NF (Service) instance ID values in the response header sent to
     * HTTP client.”
     */
    if (is_own(asked.destination.instance)) {
        set(&info.source.instance, "", asked.destination.instance);
    } else {
        service = common->request->h.uri ? ogs_sbi_service_from_uri(common->request->h.uri, NULL) : OpenAPI_service_name_NULL;
        if (mb_smf && service && ogs_sbi_service_name_to_nf_type(service) == OpenAPI_nf_type_MB_SMF)
            self = mb_smf;
        set(&info.source.instance, "", self->id);
    }
    set(&info.source.fqdn, "", asked.destination.fqdn);
    if (is_proxy())
        set_proxy(&info.source);
    set(&info.destination.instance, "", asked.source.instance);
    set(&info.destination.service_instance, "", asked.source.service_instance);
    set(&info.destination.scp, "", asked.source.scp);
    set(&info.destination.sepp, "", asked.source.sepp);
    write_and_clear(NULL, &asked);
    write_and_clear(response->http.headers, &info);
}

/* === SCP and SEPP === */

/*
 * TS 29.500 V19.7.1 clause 6.13.3.2: “the SCP should forward this header and may update the destination peer info if the receiver NF is
 * (re)selected; the SCP shall also update the srcscp/dstscp components, based on the source and destination SCP of the forwarded HTTP request or
 * response, as described in clause 5.2.3.2.21; the SEPP shall also update the dstscp component (if SEPP relays the request towards an SCP).”
 */
void ogs_sbi_peer_info_relay_request(const ogs_sbi_client_t *next_hop, const char *producer_id, ogs_sbi_request_t *request)
{
    peer_info_t info;

    ogs_assert(next_hop);
    ogs_assert(request);

    request->is_relayed = true;
    if (!parse(request->http.headers, &info))
        return;
    set_proxy(&info.source);
    set_next_hop(&info.destination, next_hop);
    if (producer_id && (!info.destination.instance || strcmp(info.destination.instance, producer_id))) {
        set(&info.destination.instance, "", producer_id);
        set(&info.destination.service_instance, "", NULL);
    }
    write_and_clear(request->http.headers, &info);
}

void ogs_sbi_peer_info_relay_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    ogs_sbi_stream_common_t *common = (ogs_sbi_stream_common_t *)stream;
    peer_info_t asked, info;

    ogs_assert(stream);
    ogs_assert(response);

    common->is_relayed = true;
    if (!parse(response->http.headers, &info))
        return;
    parse(common->request->http.headers, &asked);
    set_proxy(&info.source);
    set(&info.destination.scp, "", asked.source.scp);
    set(&info.destination.sepp, "", asked.source.sepp);
    write_and_clear(NULL, &asked);
    write_and_clear(response->http.headers, &info);
}

static bool is_proxy(void)
{
    OpenAPI_nf_type_e nf_type = NF_INSTANCE_TYPE(ogs_sbi_self()->nf_instance);

    return nf_type == OpenAPI_nf_type_SCP || nf_type == OpenAPI_nf_type_SEPP;
}

/* This is the SCP or the SEPP that sends the message, and not another one before it; without an FQDN, there is not a value for it */
static void set_proxy(side_t *source)
{
    const ogs_sbi_nf_instance_t *self = ogs_sbi_self()->nf_instance;

    set(&source->scp, "SCP-", self->nf_type == OpenAPI_nf_type_SCP ? self->fqdn : NULL);
    set(&source->sepp, "SEPP-", self->nf_type == OpenAPI_nf_type_SEPP ? self->fqdn : NULL);
}

/* === The NFs of this process === */

static ogs_sbi_nf_instance_t *mb_smf_of_smf(void)
{
    ogs_sbi_nf_instance_t *collocated = ogs_sbi_self()->collocated_instance;

    return NF_INSTANCE_TYPE(collocated) == OpenAPI_nf_type_MB_SMF && collocated->id ? collocated : NULL;
}

static bool is_own(const char *id)
{
    const ogs_sbi_nf_instance_t *mb_smf = mb_smf_of_smf();

    return id && (!ogs_strcasecmp(id, ogs_sbi_self()->nf_instance->id) || (mb_smf && !ogs_strcasecmp(id, mb_smf->id)));
}

/* === The header field === */

#define NUM_OF_PEERTYPE 10
static const char *const names[NUM_OF_PEERTYPE] = {
    "srcinst", "srcservinst", "srcscp", "srcsepp", "srcfqdn", "dstinst", "dstservinst", "dstscp", "dstsepp", "dstfqdn",
};

static void members_of(peer_info_t *info, char **members[NUM_OF_PEERTYPE])
{
    side_t *sides[] = { &info->source, &info->destination };
    int i, n = 0;

    for (i = 0; i < 2; i++) {
        members[n++] = &sides[i]->instance;
        members[n++] = &sides[i]->service_instance;
        members[n++] = &sides[i]->scp;
        members[n++] = &sides[i]->sepp;
        members[n++] = &sides[i]->fqdn;
    }
}

/* False if there is no header field. In an example of the TS there is a space after the "=" */
static bool parse(ogs_hash_t *headers, peer_info_t *info)
{
    const char *value = ogs_sbi_header_find(headers, OGS_SBI_CUSTOM_NF_PEER_INFO);
    char **members[NUM_OF_PEERTYPE];
    char *copy = NULL, *item = NULL, *saveptr = NULL;
    int i;

    memset(info, 0, sizeof(*info));
    if (!value)
        return false;
    members_of(info, members);
    copy = ogs_strdup(value);
    ogs_assert(copy);
    for (item = ogs_strtok_r(copy, ";", &saveptr); item; item = ogs_strtok_r(NULL, ";", &saveptr)) {
        char *text = strchr(item, '=');

        if (!text)
            continue;
        *text++ = 0;
        text = ogs_trimwhitespace(text);
        item = ogs_trimwhitespace(item);
        for (i = 0; i < NUM_OF_PEERTYPE; i++)
            if (!ogs_strcasecmp(item, names[i]) && *text)
                set(members[i], "", text);
    }
    ogs_free(copy);
    return true;
}

static void set(char **member, const char *prefix, const char *value)
{
    char *old = *member;

    *member = value ? ogs_msprintf("%s%s", prefix, value) : NULL;
    if (old)
        ogs_free(old);
}

/* Without the header fields, it is only cleared */
static void write_and_clear(ogs_hash_t *headers, peer_info_t *info)
{
    char **members[NUM_OF_PEERTYPE], *text = NULL;
    int i;

    members_of(info, members);
    for (i = 0; i < NUM_OF_PEERTYPE; i++) {
        if (!*members[i])
            continue;
        text = ogs_mstrcatf(text, "%s%s=%s", text ? "; " : "", names[i], *members[i]);
        ogs_assert(text);
        ogs_free(*members[i]);
        *members[i] = NULL;
    }
    if (text && headers)
        ogs_sbi_header_replace(headers, OGS_SBI_CUSTOM_NF_PEER_INFO, text);
    if (text)
        ogs_free(text);
}
