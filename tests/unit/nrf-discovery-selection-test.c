/*
 * Unit test of the address and the FQDN a consumer takes from the profile it gets.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test nrf-discovery-selection`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

#define CHECK_STR(expected, actual) do { \
    const char *a_ = (actual); \
    checks++; \
    if (!a_ || strcmp((expected), a_) != 0) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: expected [%s] got [%s]\n", \
                __FILE__, __LINE__, (expected), a_ ? a_ : "(null)"); \
    } \
} while (0)

static const char *test_config =
    "logger:\n"
    "  level: error\n"
    "global:\n"
    "  max:\n"
    "    ue: 1024\n"
    "nef:\n"
    "  sbi:\n"
    "    server:\n"
    "      - address: 127.0.0.16\n"
    "        port: 7777\n"
    "    client:\n"
    "      nrf:\n"
    "        - uri: http://127.0.0.10:7777\n";

static int setup(void)
{
    char dir[] = "/tmp/nrf-discovery-selection-test-XXXXXX";
    char path[96];
    FILE *fp;
    const char *argv[] = { "nrf-discovery-selection", "-c", path, NULL };

    if (!mkdtemp(dir)) return OGS_ERROR;
    snprintf(path, sizeof(path), "%s/nef.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return OGS_ERROR;
    fputs(test_config, fp);
    fclose(fp);

    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) return OGS_ERROR;
    unlink(path);
    rmdir(dir);

    if (ogs_app_parse_local_conf("nef") != OGS_OK) return OGS_ERROR;
    ogs_sbi_context_init(OpenAPI_nf_type_NEF);
    if (ogs_sbi_context_parse_config("nef", "nrf", "scp") != OGS_OK) return OGS_ERROR;
    return OGS_OK;
}

static ogs_sbi_nf_instance_t *new_instance(OpenAPI_nf_type_e type, const char *id)
{
    ogs_sbi_nf_instance_t *nf_instance = ogs_sbi_nf_instance_add();

    ogs_assert(nf_instance);
    ogs_sbi_nf_instance_set_id(nf_instance, (char *)id);
    ogs_sbi_nf_instance_set_type(nf_instance, type);
    ogs_sbi_nf_instance_set_status(nf_instance, OpenAPI_nf_status_REGISTERED);
    return nf_instance;
}

static ogs_sockaddr_t *make_addr(const char *ip)
{
    ogs_sockaddr_t *addr = NULL;

    ogs_assert(OGS_OK == ogs_getaddrinfo(&addr, AF_UNSPEC, ip, 7777, 0));
    return addr;
}

static int count_of(int *seen, int n)
{
    int i, count = 0;

    for (i = 0; i < n; i++)
        if (seen[i])
            count++;
    return count;
}

/*
 * A consumer that finds several addresses in the profile does not always take the first one: over many selections it takes each
 * of them, and one address is always the one it takes.
 *
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “If multiple ipv4 addresses and/or ipv6 addresses are included in the NF Profile, the NF Service Consumer of the discovery service shall select one of these addresses randomly, unless operator defined local policy of IP address selection, in order to avoid overload for a specific ipv4 address and/or ipv6 address.”
 */
static void test_88abee9def38_the_consumer_takes_one_of_the_addresses_at_random(void)
{
    static const char *const addresses[] = { "127.0.3.1", "127.0.3.2", "127.0.3.3" };
    ogs_sbi_nf_instance_t *nf_instance = new_instance(OpenAPI_nf_type_MB_SMF, "3f2fa9d4-4ea1-41ed-9a0a-5b3d79f1c501");
    ogs_sbi_nf_service_t *service;
    int seen[3] = { 0, 0, 0 }, seen_service[3] = { 0, 0, 0 };
    int i, j;

    for (i = 0; i < 3; i++)
        nf_instance->ipv4[nf_instance->num_of_ipv4++] = make_addr(addresses[i]);

    service = ogs_sbi_nf_service_add(nf_instance, "mbssession", OpenAPI_service_name_nmbsmf_mbssession, OpenAPI_uri_scheme_http);
    for (i = 0; i < 3; i++) {
        service->addr[service->num_of_addr].ipv4 = make_addr(addresses[i]);
        service->num_of_addr++;
    }

    for (i = 0; i < 200; i++) {
        char buf[OGS_ADDRSTRLEN];
        ogs_sbi_client_t *client;

        ogs_sbi_client_associate(nf_instance);

        client = NF_INSTANCE_CLIENT(nf_instance);
        CHECK(client != NULL && client->addr != NULL);
        if (client && client->addr) {
            for (j = 0; j < 3; j++)
                if (strcmp(OGS_ADDR(client->addr, buf), addresses[j]) == 0)
                    seen[j] = 1;
        }

        client = service->client;
        CHECK(client != NULL && client->addr != NULL);
        if (client && client->addr) {
            for (j = 0; j < 3; j++)
                if (strcmp(OGS_ADDR(client->addr, buf), addresses[j]) == 0)
                    seen_service[j] = 1;
        }
    }
    CHECK(count_of(seen, 3) == 3);
    CHECK(count_of(seen_service, 3) == 3);

    /* the one address of a profile is the one that is taken */
    ogs_sbi_nf_instance_remove(nf_instance);
    nf_instance = new_instance(OpenAPI_nf_type_MB_SMF, "3f2fa9d4-4ea1-41ed-9a0a-5b3d79f1c502");
    nf_instance->ipv4[nf_instance->num_of_ipv4++] = make_addr(addresses[1]);
    for (i = 0; i < 20; i++) {
        char buf[OGS_ADDRSTRLEN];
        ogs_sbi_client_t *client;

        ogs_sbi_client_associate(nf_instance);
        client = NF_INSTANCE_CLIENT(nf_instance);
        CHECK(client != NULL && client->addr != NULL);
        if (client && client->addr)
            CHECK_STR(addresses[1], OGS_ADDR(client->addr, buf));
    }

    ogs_sbi_nf_instance_remove_all();
}

static ogs_sbi_client_t *associated_service_client(ogs_sbi_nf_instance_t *nf_instance, OpenAPI_uri_scheme_e scheme,
        const char *service_fqdn)
{
    ogs_sbi_nf_service_t *service;

    service = ogs_sbi_nf_service_add(nf_instance, "mbssession", OpenAPI_service_name_nmbsmf_mbssession, scheme);
    if (service_fqdn)
        service->fqdn = ogs_strdup(service_fqdn);
    service->addr[0].ipv4 = make_addr("127.0.4.1");
    service->num_of_addr = 1;

    ogs_sbi_client_associate(nf_instance);
    return service->client;
}

/*
 * The target URI of a service that uses TLS is built with the FQDN of the NF service, and with that of the NF profile when the
 * service has none; without TLS the address of the service is used.
 *
 * TS 29.510 V19.8.0 clause 6.1.6.2.2: “If the NF supports the NF services with "https" URI scheme (i.e use of TLS is mandatory), then the FQDN shall be provided in the NF Profile or the NF Service profile (see clause 6.1.6.2.3) and it shall be used to construct the target URI (unless overriden by a NFService-specific FQDN).”
 * TS 29.510 V19.8.0 clause 6.1.6.2.3: “If TLS is used, the FQDN present in the NF Service Profile, if any; otherwise, the FQDN present in the NF Profile.”
 */
static void test_88abee9def38_the_fqdn_is_used_with_https(void)
{
    ogs_sbi_nf_instance_t *nf_instance;
    ogs_sbi_client_t *client;

    nf_instance = new_instance(OpenAPI_nf_type_MB_SMF, "3f2fa9d4-4ea1-41ed-9a0a-5b3d79f1c601");
    nf_instance->fqdn = ogs_strdup("mbsmf.example.org");
    nf_instance->ipv4[nf_instance->num_of_ipv4++] = make_addr("127.0.4.1");
    client = associated_service_client(nf_instance, OpenAPI_uri_scheme_https, NULL);
    CHECK(client != NULL);
    CHECK(client != NULL && client->scheme == OpenAPI_uri_scheme_https);
    CHECK_STR("mbsmf.example.org", client ? client->fqdn : NULL);
    ogs_sbi_nf_instance_remove_all();

    /* the FQDN of the NF service overrides that of the NF profile */
    nf_instance = new_instance(OpenAPI_nf_type_MB_SMF, "3f2fa9d4-4ea1-41ed-9a0a-5b3d79f1c602");
    nf_instance->fqdn = ogs_strdup("mbsmf.example.org");
    nf_instance->ipv4[nf_instance->num_of_ipv4++] = make_addr("127.0.4.1");
    client = associated_service_client(nf_instance, OpenAPI_uri_scheme_https, "mbssession.example.org");
    CHECK_STR("mbssession.example.org", client ? client->fqdn : NULL);
    ogs_sbi_nf_instance_remove_all();

    /* without TLS the address of the service is the one that identifies the client (the FQDN may be used too) */
    nf_instance = new_instance(OpenAPI_nf_type_MB_SMF, "3f2fa9d4-4ea1-41ed-9a0a-5b3d79f1c603");
    nf_instance->fqdn = ogs_strdup("mbsmf.example.org");
    nf_instance->ipv4[nf_instance->num_of_ipv4++] = make_addr("127.0.4.1");
    client = associated_service_client(nf_instance, OpenAPI_uri_scheme_http, NULL);
    CHECK(client != NULL);
    CHECK(client != NULL && client->scheme == OpenAPI_uri_scheme_http);
    CHECK(client != NULL && client->addr != NULL);
    ogs_sbi_nf_instance_remove_all();
}

int main(void)
{
    if (setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SBI context\n");
        return 2;
    }

    test_88abee9def38_the_consumer_takes_one_of_the_addresses_at_random();
    test_88abee9def38_the_fqdn_is_used_with_https();

    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
