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

/*
 * The AFs with an access token.
 *
 * TS 33.501 V19.7.0 clause 12.4: “The NEF shall authorize the requests from AF using OAuth-based authorization mechanism, the specific authorization mechanisms shall follow the provisions given in RFC 6749 [43].”
 */

#include "nef-fixture.h"
#include "af-token.h"
#include "sbi-keys.h"

#define ISSUER "https://auth.example.org"
#define NEF "https://nef.example.org"
#define PLMN "{'mcc':'999','mnc':'70'}"
#define ALLOCATE "/3gpp-mbs-tmgi/v1/allocate"
#define SERVICES "/3gpp-mbs-us/v1/mbs-user-services"
#define SERVICE "{'extServiceIds':['urn:x:1'],'servType':'BROADCAST','servClass':'urn:x','servAnnModes':['PASSED_BACK']," \
    "'servNameDescs':[{'language':'en','servName':'News'}]}"
#define CLAIMS(iss, aud, more) "{\"iss\":\"" iss "\",\"aud\":" aud more "}"
#define OF(af) CLAIMS(ISSUER, "\"" NEF "\"", ",\"sub\":\"" af "\"")

static ogs_sbi_jwt_key_t *key, *other_key;

/* The next requests of the AF have this token, which is valid for some seconds; the claims can have their own "exp" */
static void use_token(ogs_sbi_jwt_key_t *with, const char *claims, int seconds)
{
    static char authorization[2048];
    cJSON *json = cJSON_Parse(claims);
    char *token;

    ogs_assert(json);
    if (!cJSON_GetObjectItem(json, "exp"))
        cJSON_AddNumberToObject(json, "exp", ogs_sbi_jwt_now() + seconds);
    token = ogs_sbi_jwt_sign(with, NULL, json);
    snprintf(authorization, sizeof(authorization), "Bearer %s", token);
    af_authorization = authorization;
    ogs_free(token);
    cJSON_Delete(json);
}

static bool allocates(const char *af_id)
{
    char body[100];
    ogs_pool_id_t s;
    sent_t *r;

    snprintf(body, sizeof(body), "{'afId':'%s','tmgiParams':{'tmgiNumber':1}}", af_id);
    s = af_sends("POST", ALLOCATE, body);
    r = next_request();
    if (!r)
        return false;
    answer(r, 403, NULL, NULL);
    CHECK(response_of(s) != NULL);
    return true;
}

static void test_token_of_the_af(void)
{
    static const struct {
        const char *claims;
        int seconds;
    } invalid[] = {
        { OF("af-1"), 0 },
        { OF("af-1"), -10 },
        { CLAIMS("https://other.example.org", "\"" NEF "\"", ",\"sub\":\"af-1\""), 60 },
        { "{\"aud\":\"" NEF "\",\"sub\":\"af-1\"}", 60 },
        { CLAIMS(ISSUER, "\"other\"", ",\"sub\":\"af-1\""), 60 },
        { CLAIMS(ISSUER, "[\"other\"]", ",\"sub\":\"af-1\""), 60 },
        { "{\"iss\":\"" ISSUER "\",\"sub\":\"af-1\"}", 60 },
        { CLAIMS(ISSUER, "\"" NEF "\"", ""), 60 },
        { CLAIMS(ISSUER, "\"" NEF "\"", ",\"sub\":\"af-1\",\"nbf\":4000000000"), 60 },
        { CLAIMS(ISSUER, "\"" NEF "\"", ",\"sub\":\"af-1\",\"exp\":\"soon\""), 60 },
    };
    ogs_pool_id_t s;
    int i;

    use_token(key, OF("af-1"), 60);
    CHECK(allocates("af-1"));
    use_token(key, CLAIMS(ISSUER, "[\"other\",\"" NEF "\"]", ",\"sub\":\"user\",\"client_id\":\"af-1\""), 60);
    CHECK(allocates("af-1"));

    /* TS 29.500 V19.7.1 clause 6.7.3 has the same for the NFs */
    af_authorization = NULL;
    CHECK(!allocates("af-1"));
    s = af_sends("POST", ALLOCATE, "{'afId':'af-1','tmgiParams':{'tmgiNumber':1}}");
    CHECK(response_of(s) && response_of(s)->status == 401 && response_of(s)->challenge &&
            !strcmp(response_of(s)->challenge, "Bearer realm=\"http://127.0.0.122:7777/3gpp-mbs-tmgi/v1\""));
    af_authorization = "Basic YWY6MQ==";
    CHECK(!allocates("af-1"));
    af_authorization = "Bearer a.b.c";
    CHECK(!allocates("af-1"));
    use_token(other_key, OF("af-1"), 60);
    CHECK(!allocates("af-1"));
    for (i = 0; i < OGS_ARRAY_SIZE(invalid); i++) {
        use_token(key, invalid[i].claims, invalid[i].seconds);
        s = af_sends("POST", ALLOCATE, "{'afId':'af-1','tmgiParams':{'tmgiNumber':1}}");
        CHECK(!next_request() && response_of(s) && response_of(s)->status == 401 && response_of(s)->challenge &&
                strstr(response_of(s)->challenge, ", error=\"invalid_token\""));
    }

    /* of another AF */
    use_token(key, OF("af-2"), 60);
    s = af_sends("POST", ALLOCATE, "{'afId':'af-1','tmgiParams':{'tmgiNumber':1}}");
    CHECK(!next_request() && response_of(s) && response_of(s)->status == 403);
}

/* The requests of this API do not tell the AF */
static void test_resource_of_another_af(void)
{
    ogs_pool_id_t s;
    char *path;

    use_token(key, OF("af-1"), 60);
    s = af_sends("POST", SERVICES, SERVICE);
    answer(next_request(), 201, SERVICE,
            "http://127.0.0.9:7777/nmbsf-mbs-us/v1/mbs-user-services/1");
    CHECK(response_of(s) && response_of(s)->status == 201 && response_of(s)->location);
    if (!response_of(s) || !response_of(s)->location)
        return;
    path = strstr(response_of(s)->location, SERVICES);
    CHECK(path != NULL);

    use_token(key, OF("af-2"), 60);
    s = af_sends("DELETE", path, NULL);
    CHECK(!next_request() && response_of(s) && response_of(s)->status == 403);
    s = af_sends("GET", SERVICES, NULL);
    CHECK(response_of(s) && response_of(s)->status == 200 && cJSON_GetArraySize(response_of(s)->json) == 0);
    af_authorization = NULL;
    s = af_sends("DELETE", path, NULL);
    CHECK(!next_request() && response_of(s) && response_of(s)->status == 401);

    use_token(key, OF("af-1"), 60);
    s = af_sends("GET", SERVICES, NULL);
    CHECK(response_of(s) && response_of(s)->status == 200 && cJSON_GetArraySize(response_of(s)->json) == 1);
    s = af_sends("DELETE", path, NULL);
    answer(next_request(), 204, NULL, NULL);
    CHECK(response_of(s) && response_of(s)->status == 204);
}

/* The list of AFs knows who asks, also in that API */
static void test_af_that_is_not_in_the_list(void)
{
    ogs_pool_id_t s;

    nef_self()->af_list = cJSON_Parse("[{\"id\":\"af-1\"},{\"id\":\"af-2\",\"service_name\":\"3gpp-mbs-tmgi\"}]");
    use_token(key, OF("af-2"), 60);
    CHECK(allocates("af-2"));
    s = af_sends("POST", SERVICES, SERVICE);
    CHECK(!next_request() && response_of(s) && response_of(s)->status == 403);
    cJSON_Delete(nef_self()->af_list);
    nef_self()->af_list = NULL;
}

/* An NF in the SBI server does not have a token of the AFs */
static void test_other_servers(void)
{
    af_authorization = NULL;
    give_request("POST", "http://127.0.0.21:7777" ALLOCATE, "application/json", "{'afId':'af-1','tmgiParams':{'tmgiNumber':1}}");
    CHECK(next_request() != NULL);
}

int main(void)
{
    char config[512];

    keys_init();
    EVP_PKEY_free(key_write("af", key_generate(EVP_PKEY_EC, NID_X9_62_prime256v1)));
    EVP_PKEY_free(key_write("other", key_generate(EVP_PKEY_EC, NID_X9_62_prime256v1)));
    snprintf(config, sizeof(config),
            "  northbound:\n    oauth2:\n      issuer: " ISSUER "\n      key: %s\n      audience: " NEF "\n", key_path("af.pub"));
    fixture_setup(config);
    key = ogs_sbi_jwt_key_load_private(key_path("af.key"), NULL);
    other_key = ogs_sbi_jwt_key_load_private(key_path("other.key"), NULL);
    ogs_assert(key && other_key);

    test_token_of_the_af();
    test_resource_of_another_af();
    test_af_that_is_not_in_the_list();
    test_other_servers();

    ogs_sbi_jwt_key_free(key);
    ogs_sbi_jwt_key_free(other_key);
    fixture_teardown();
    keys_final();

    printf("nef-af-token: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
