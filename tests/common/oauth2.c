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

#include <ctype.h>

#include "test-common.h"
#include "unit/sbi-keys.h"

#define CONF_NAME "test.yaml"
#define ISSUER "4a4b5c6d-0000-41ee-9b1a-0123456789ab"
#define CONSUMER "4a4b5c6d-0001-41ee-9b1a-0123456789ab"

static bool enabled;

/* === Configuration === */

static bool is_nf(const char *name, size_t len)
{
    static const char *const names[] =
        { "nrf", "scp", "amf", "smf", "ausf", "udm", "udr", "pcf", "nssf", "bsf", "nef" };
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(names); i++)
        if (strlen(names[i]) == len && !memcmp(names[i], name, len))
            return true;
    return false;
}

/* The address of the first server of the section nf */
static void read_address(FILE *in, const char *nf, char *address, size_t len)
{
    char line[OGS_HUGE_LEN];
    size_t nf_len = strlen(nf);
    bool found = false;

    address[0] = 0;
    rewind(in);
    while (!address[0] && fgets(line, sizeof(line), in)) {
        if (line[0] != ' ' && line[0] != '#' && line[0] != '\n')
            found = !strncmp(line, nf, nf_len) && line[nf_len] == ':';
        else if (found && !strncmp(line, "      - address: ", strlen("      - address: ")))
            ogs_cpystrn(address, line + strlen("      - address: "),
                    ogs_min(len, strcspn(line + strlen("      - address: "), " \n") + 1));
    }
    ogs_assert(address[0]);
    rewind(in);
}

const char *test_oauth2_configure(const char *conf_file)
{
    static char path[OGS_MAX_FILEPATH_LEN];
    const char *mode = getenv("TEST_OAUTH2");
    char line[OGS_HUGE_LEN], nf[32] = "", nrf[64], scp[64];
    FILE *in = NULL, *out = NULL;
    EVP_PKEY *pkey = NULL;
    bool direct;

    if (!mode || !*mode)
        return conf_file;
    direct = !strcmp(mode, "direct");
    ogs_assert(direct || !strcmp(mode, "scp"));

    keys_init();
    pkey = key_write("nrf", key_generate(EVP_PKEY_EC, NID_X9_62_prime256v1));
    EVP_PKEY_free(pkey);
    ogs_assert(atexit(keys_final) == 0);
    ogs_cpystrn(path, key_path(CONF_NAME), sizeof(path));

    in = fopen(conf_file, "r");
    out = fopen(path, "w");
    ogs_assert(in && out);
    read_address(in, "nrf", nrf, sizeof(nrf));
    read_address(in, "scp", scp, sizeof(scp));

    while (fgets(line, sizeof(line), in)) {
        size_t len = strcspn(line, ":");
        char *uri = strstr(line, scp);

        if (line[0] != ' ' && line[0] != '#' && line[len] == ':')
            ogs_cpystrn(nf, is_nf(line, len) ? line : "", ogs_min(sizeof(nf), len + 1));
        /* the client of the SCP is the NRF in both */
        if (direct && nf[0] && !strcmp(line, "      scp:\n"))
            fputs("      nrf:\n", out);
        else if (direct && nf[0] && uri && !strncmp(line, "        - uri: ", strlen("        - uri: ")))
            fprintf(out, "%.*s%s%s", (int)(uri - line), line, nrf, uri + strlen(scp));
        else
            fputs(line, out);
        if (!nf[0] || strcmp(line, "  sbi:\n"))
            continue;
        if (!strcmp(nf, "nrf"))
            fprintf(out, "    oauth2:\n      issuer: %s\n      private_key: %s\n", ISSUER, key_path("nrf.key"));
        else if (!strcmp(nf, "scp"))
            fprintf(out, "    oauth2:\n      enabled: true\n");
        else
            fprintf(out, "    oauth2:\n      issuer: %s\n      nrf_key: %s\n", ISSUER, key_path("nrf.pub"));
    }
    fclose(in);
    fclose(out);
    enabled = true;
    return path;
}

bool test_oauth2_is_enabled(void)
{
    return enabled;
}

/* === Requests of the test === */

/* The test signs with the key of the NRF, that has no NFProfile of it (TS 29.510 V19.8.0 table 6.3.5.2.4-1) */
char *test_oauth2_header(const char *url)
{
    ogs_sbi_message_t message;
    ogs_sbi_header_t header;
    ogs_sbi_jwt_key_t *key = NULL;
    cJSON *claims = NULL;
    char *text = NULL, *token = NULL, audience[16] = "";
    const char *service;
    size_t i;

    ogs_assert(url);
    if (!enabled)
        return NULL;
    memset(&header, 0, sizeof(header));
    header.uri = (char *)url;
    ogs_assert(ogs_sbi_parse_header(&message, &header) == OGS_OK);
    service = message.h.service.name;
    /* n<nf>-<service> */
    if (service[0] == 'n' && strchr(service, '-') && strcspn(service, "-") < sizeof(audience)) {
        for (i = 1; service[i] != '-'; i++)
            audience[i - 1] = toupper((unsigned char)service[i]);

        claims = cJSON_CreateObject();
        ogs_assert(claims);
        cJSON_AddStringToObject(claims, "iss", ISSUER);
        cJSON_AddStringToObject(claims, "sub", CONSUMER);
        cJSON_AddStringToObject(claims, "aud", !strcmp(audience, "MBSMF") ? "MB_SMF" : audience);
        cJSON_AddStringToObject(claims, "scope", service);
        cJSON_AddNumberToObject(claims, "exp", ogs_sbi_jwt_now() + 60);
        key = ogs_sbi_jwt_key_load_private(key_path("nrf.key"), NULL);
        ogs_assert(key);
        token = ogs_sbi_jwt_sign(key, NULL, claims);
        ogs_assert(token);
        ogs_sbi_jwt_key_free(key);
        text = ogs_msprintf("Authorization: Bearer %s", token);
        ogs_assert(text);
        ogs_free(token);
        cJSON_Delete(claims);
    }
    ogs_sbi_header_free(&header);
    return text;
}
