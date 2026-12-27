/*
 * The access token of a request of an AF to a northbound API of the NEF, and the NF services the NEF lists for the scopes of the tokens.
 * Basis: 3GPP TS 29.522 V19.7.0 clause 6, 3GPP TS 33.501 V19.7.0 clause 12.4, 3GPP TS 29.500 V19.7.1 clause 6.7.3.
 */
#include "nnef-oauth2.h"
#include "relay.h"

/*
 * The scope of a token is the service name of the API; TS 29.510 spells two of them "3gpp-mb-us" and "3gpp-mb-ud-ingest", so either spelling is taken.
 * Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.3.11.
 */
static const struct {
    const char *api_name;
    const char *service_name;           /* the other spelling, NULL if there is none */
    OpenAPI_service_name_e service;     /* the NF service of the NF profile */
} apis[] = {
    { NEF_API_NAME_MBS_US, "3gpp-mb-us", OpenAPI_service_name__3gpp_mb_us },
    { NEF_API_NAME_MBS_UD_INGEST, "3gpp-mb-ud-ingest", OpenAPI_service_name__3gpp_mb_ud_ingest },
    { NEF_API_NAME_MBS_TMGI, NULL, OpenAPI_service_name__3gpp_mbs_tmgi },
    { NEF_API_NAME_MBS_SESSION, NULL, OpenAPI_service_name__3gpp_mbs_session },
    { NEF_API_NAME_MBS_GROUP_MSG, NULL, OpenAPI_service_name__3gpp_mbs_group_msg },
    { NEF_API_NAME_IPTV, NULL, OpenAPI_service_name__3gpp_iptvconfiguration },
};

/* The version segment of the API URI of \p uri (the segment after the API name), "v1" when the URI has none */
static void api_version(const char *uri, const char *api_name, char *version, size_t size)
{
    const char *p = uri;
    size_t len;

    snprintf(version, size, "%s", OGS_SBI_API_V1);
    if (*p != '/') {
        p = strstr(p, "://");
        if (!p || !(p = strchr(p + 3, '/'))) return;
    }
    p += 1 + strlen(api_name);
    if (*p != '/') return;
    p++;
    len = strcspn(p, "/?#");
    if (len > 0 && len < size) {
        memcpy(version, p, len);
        version[len] = '\0';
    }
}

ogs_sbi_response_t *nef_oauth2_check(const ogs_sbi_request_t *request, const char *api_root, int64_t now)
{
    ogs_sbi_oauth2_config_t *config = ogs_sbi_oauth2_config();
    ogs_sbi_oauth2_check_t check;
    ogs_sbi_oauth2_result_t result;
    ogs_sbi_response_t *response;
    ogs_sbi_nf_instance_t *self = ogs_sbi_self()->nf_instance;
    const char *authorization, *api_name = NULL, *other_name = NULL;
    char version[16], *realm;
    int i;

    ogs_assert(request);
    ogs_assert(api_root);
    if (!config->require_token) return NULL;

    for (i = 0; i < (int)OGS_ARRAY_SIZE(apis); i++) {
        if (nef_uri_is_service(request->h.uri, apis[i].api_name)) {
            api_name = apis[i].api_name;
            other_name = apis[i].service_name;
            break;
        }
    }
    /* the notifications and the objects the MBSTF pulls are no northbound API, and no token is used for a notification */
    if (!api_name) return NULL;

    api_version(request->h.uri, api_name, version, sizeof(version));
    realm = ogs_msprintf("%s/%s/%s", api_root, api_name, version);
    memset(&check, 0, sizeof(check));
    check.own_nf_instance_id = self ? self->id : NULL;
    check.own_nf_type = self ? self->nf_type : OpenAPI_nf_type_NEF;
    check.service_name = api_name;
    check.realm = realm;
    check.issuer = config->issuer;
    check.key = ogs_sbi_oauth2_issuer_key();
    check.now = now;
    authorization = ogs_sbi_oauth2_header_get(request->http.headers, "Authorization");

    ogs_sbi_oauth2_check_request(&check, authorization, &result);
    /* a token without the scope of the API URI name may carry the name of TS 29.510 (Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.3.11) */
    if (result.status == OGS_SBI_HTTP_STATUS_FORBIDDEN && !result.cause && other_name) {
        ogs_sbi_oauth2_result_t again;

        check.service_name = other_name;
        ogs_sbi_oauth2_check_request(&check, authorization, &again);
        if (again.status == 0) {
            ogs_sbi_oauth2_result_clear(&result);
            result = again;
        } else {
            ogs_sbi_oauth2_result_clear(&again);
        }
    }
    ogs_free(realm);

    if (result.status == 0) {
        ogs_sbi_oauth2_result_clear(&result);
        return NULL;
    }
    ogs_warn("[%s] Access token rejected [%d] %s", api_name, result.status, result.detail ? result.detail : "");
    response = ogs_sbi_oauth2_build_rejection(&result);
    ogs_sbi_oauth2_result_clear(&result);
    return response;
}

bool nef_oauth2_reject(ogs_sbi_stream_t *stream, ogs_sbi_request_t *request)
{
    ogs_sbi_server_t *server;
    ogs_sbi_response_t *response;
    char *api_root;

    ogs_assert(stream);
    ogs_assert(request);
    if (!ogs_sbi_oauth2_config()->require_token) return false;

    server = ogs_sbi_server_from_stream(stream);
    api_root = ogs_sbi_server_uri(server, NULL);
    ogs_assert(api_root);
    response = nef_oauth2_check(request, api_root, (int64_t)time(NULL));
    ogs_free(api_root);
    if (!response) return false;

    /* the request is answered here, it must not reach the APIs as well */
    if (!ogs_sbi_server_send_response(stream, response))
        ogs_error("Cannot send the rejection of a request");
    return true;
}

void nef_oauth2_build_nf_services(ogs_sbi_nf_instance_t *nf_instance)
{
    ogs_sbi_nf_service_t *service;
    int i;

    ogs_assert(nf_instance);
    if (!ogs_sbi_oauth2_config()->require_token) return;

    for (i = 0; i < (int)OGS_ARRAY_SIZE(apis); i++) {
        if (ogs_sbi_nf_service_find_by_name(nf_instance, apis[i].service)) continue;
        service = ogs_sbi_nf_service_build_default(nf_instance, apis[i].service);
        ogs_assert(service);
        ogs_sbi_nf_service_add_version(service, OGS_SBI_API_V1, OGS_SBI_API_V1_0_0, NULL);
        ogs_sbi_nf_service_add_allowed_nf_type(service, OpenAPI_nf_type_AF);
    }
}
