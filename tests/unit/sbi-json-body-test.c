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


/* The helpers of the services whose bodies are handled as JSON */
#include "ogs-sbi.h"
#include "bounded.h"

static int failures = 0;
static int checks = 0;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

#define DOCUMENT "{\"a\":{\"b\":[1,2]},\"c/d\":\"x\"}"

/* The document is the expected one after the merge patch or, if the patch is an array, after the operations of the JSON Patch */
static bool gives(const char *patch, const char *expected)
{
    cJSON *target = cJSON_Parse(DOCUMENT), *json = cJSON_Parse(patch), *wanted = cJSON_Parse(expected);
    const cJSON *item = NULL;
    bool same;

    ogs_assert(target && json && wanted);
    if (cJSON_IsArray(json)) {
        cJSON_ArrayForEach(item, json)
            ogs_sbi_json_patch(target, item);
    } else {
        ogs_sbi_json_merge_patch(target, json);
    }
    same = cJSON_Compare(target, wanted, 1);
    cJSON_Delete(target);
    cJSON_Delete(json);
    cJSON_Delete(wanted);
    return same;
}

static bool is_refused(const char *operation)
{
    cJSON *target = cJSON_Parse(DOCUMENT), *before = cJSON_Parse(DOCUMENT), *item = cJSON_Parse(operation);
    bool refused;

    ogs_assert(target && before && item);
    refused = ogs_sbi_json_patch(target, item) != NULL && cJSON_Compare(target, before, 1);
    cJSON_Delete(target);
    cJSON_Delete(before);
    cJSON_Delete(item);
    return refused;
}

static void test_merge_patch(void)
{
    CHECK(gives("{\"a\":{\"b\":[3]},\"e\":{\"f\":null,\"g\":1}}", "{\"a\":{\"b\":[3]},\"c/d\":\"x\",\"e\":{\"g\":1}}"));
    CHECK(gives("{\"a\":null}", "{\"c/d\":\"x\"}"));
    CHECK(gives("{\"c/d\":{\"y\":1}}", "{\"a\":{\"b\":[1,2]},\"c/d\":{\"y\":1}}"));
}

static bool copies_are_limited(void)
{
    cJSON *target = cJSON_Parse(DOCUMENT), *patch, *item;
    char *text = copies_into_itself("/a", 40);
    int done = 0;

    patch = cJSON_Parse(text);
    ogs_assert(target && patch);
    cJSON_ArrayForEach(item, patch)
        done += !ogs_sbi_json_patch(target, item);
    CHECK(done > 10 && done < 20);
    cJSON_Delete(patch);
    cJSON_Delete(target);
    ogs_free(text);
    return !failures;
}

/* A value that the parser reads, in a place where it would not */
static void test_depth_of_the_document(void)
{
    cJSON *target = cJSON_CreateObject(), *item = cJSON_CreateObject();

    ogs_assert(target && item);
    cJSON_AddStringToObject(item, "op", "add");
    cJSON_AddStringToObject(item, "path", "/a");
    cJSON_AddItemToObject(item, "value", cJSON_Parse(nested(CJSON_NESTING_LIMIT - 1)));
    CHECK(!ogs_sbi_json_patch(target, item));
    ogs_sbi_json_set(item, "path", cJSON_CreateString("/a/b"));
    CHECK(ogs_sbi_json_patch(target, item));
    ogs_sbi_json_set(item, "op", cJSON_CreateString("copy"));
    cJSON_AddStringToObject(item, "from", "/a");
    CHECK(ogs_sbi_json_patch(target, item));
    ogs_sbi_json_set(item, "op", cJSON_CreateString("move"));
    ogs_sbi_json_set(item, "from", cJSON_CreateString("/c"));
    cJSON_AddItemToObject(target, "c", cJSON_Parse(nested(CJSON_NESTING_LIMIT - 1)));
    CHECK(ogs_sbi_json_patch(target, item) && ogs_sbi_json_get(target, "c"));
    cJSON_Delete(item);
    cJSON_Delete(target);
}

static void test_json_patch(void)
{
    CHECK(gives("[{\"op\":\"add\",\"path\":\"/a/b/0\",\"value\":0},{\"op\":\"add\",\"path\":\"/a/b/-\",\"value\":3}]",
            "{\"a\":{\"b\":[0,1,2,3]},\"c/d\":\"x\"}"));
    CHECK(gives("[{\"op\":\"replace\",\"path\":\"/c~1d\",\"value\":\"z\"},{\"op\":\"remove\",\"path\":\"/a\"}]", "{\"c/d\":\"z\"}"));
    CHECK(gives("[{\"op\":\"move\",\"from\":\"/a/b\",\"path\":\"/e\"},{\"op\":\"copy\",\"from\":\"/e/1\",\"path\":\"/a/f\"}]",
            "{\"a\":{\"f\":2},\"c/d\":\"x\",\"e\":[1,2]}"));
    CHECK(is_refused("{\"op\":\"replace\",\"path\":\"/none\",\"value\":1}"));
    CHECK(is_refused("{\"op\":\"remove\",\"path\":\"/a/b/2\"}"));
    CHECK(is_refused("{\"op\":\"add\",\"path\":\"/a/b/3\",\"value\":1}"));
    CHECK(is_refused("{\"op\":\"add\",\"path\":\"/x/y\",\"value\":1}"));
    CHECK(gives("[{\"op\":\"add\",\"path\":\"/a/b/1\",\"value\":{}},{\"op\":\"add\",\"path\":\"/a/b/01/c\",\"value\":1},"
                "{\"op\":\"add\",\"path\":\"/a/b/1x/c\",\"value\":1},{\"op\":\"add\",\"path\":\"/a/b/4294967297/c\",\"value\":1},"
                "{\"op\":\"add\",\"path\":\"/a/b/1/d\",\"value\":1}]", "{\"a\":{\"b\":[1,{\"d\":1},2]},\"c/d\":\"x\"}"));
    CHECK(is_refused("{\"op\":\"add\",\"path\":\"/a\"}"));
    CHECK(is_refused("{\"op\":\"remove\",\"path\":\"\"}"));
    CHECK(is_refused("{\"op\":\"test\",\"path\":\"/c~1d\",\"value\":\"z\"}"));
    CHECK(is_refused("{\"op\":\"move\",\"from\":\"/a\",\"path\":\"/a/b\"}"));
    CHECK(is_refused("{\"op\":\"move\",\"from\":\"/a/b/0\",\"path\":\"/x/y\"}"));
    CHECK(is_refused("{\"op\":\"replace\",\"path\":\"\",\"value\":{}}"));
    CHECK(!is_refused("{\"op\":\"test\",\"path\":\"\",\"value\":" DOCUMENT "}"));
    CHECK(is_bounded(copies_are_limited));
    test_depth_of_the_document();
}

static bool are_equal(const char *a, const char *b)
{
    cJSON *x = cJSON_Parse(a), *y = cJSON_Parse(b);
    bool equal;

    ogs_assert(x && y);
    equal = ogs_sbi_json_is_equal(x, y);
    CHECK(ogs_sbi_json_is_equal(y, x) == equal);
    cJSON_Delete(x);
    cJSON_Delete(y);
    return equal;
}

static bool nested_are_equal(void)
{
    return are_equal(nested(900), nested(900));
}

static void test_comparison(void)
{
    CHECK(are_equal(DOCUMENT, "{\"c/d\":\"x\",\"a\":{\"b\":[1,2]}}"));
    CHECK(!are_equal(DOCUMENT, "{\"c/d\":\"x\",\"a\":{\"b\":[2,1]}}"));
    CHECK(!are_equal(DOCUMENT, "{\"c/d\":\"x\",\"a\":{\"b\":[1,2,3]}}"));
    CHECK(!are_equal(DOCUMENT, "{\"c/d\":\"x\",\"a\":{\"b\":[1,2]},\"e\":null}"));
    CHECK(!are_equal(DOCUMENT, "{\"C/D\":\"x\",\"a\":{\"b\":[1,2]}}"));
    CHECK(!are_equal("{}", "[]") && !are_equal("[{}]", "[[]]") && !are_equal("null", "false"));
    CHECK(are_equal("[1,true,\"x\",null,{}]", "[1.0,true,\"x\",null,{}]"));
    CHECK(!ogs_sbi_json_is_equal(NULL, NULL));
    CHECK(is_bounded(nested_are_equal));
}

static bool large_patterns_match_nothing(void)
{
    static const char *const patterns[] = {
        "(((.{0,100}){100}){100}){100}", "((((((((((((((((((((((((.+)+)+)+)+)+)+)+)+)+)+)+)+)+)+)+)+)+)+)+)+)+)+)+",
        "(.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?.?){4000}", ".{0,900}(.{0,900}(.{0,900}))", "(.)\\1?"
    };
    int i;

    for (i = 0; i < (int)OGS_ARRAY_SIZE(patterns); i++)
        CHECK(!ogs_sbi_pattern_matches(patterns[i], "54E0FF", false));
    return !failures;
}

static void test_pattern(void)
{
    CHECK(ogs_sbi_pattern_matches("54E[0-9]", "54E0", true) && ogs_sbi_pattern_matches("54E[0-9]", "54E0FF", false));
    CHECK(!ogs_sbi_pattern_matches("54E[0-9]", "54E0FF", true) && !ogs_sbi_pattern_matches("E0FF", "54E0FF", true));
    CHECK(ogs_sbi_pattern_matches("^([0-9]{2}){1,2}([[:alpha:]]|[]({]){2,}$", "5400FF", true));
    CHECK(ogs_sbi_pattern_matches("^[a-z0-9]([a-z0-9-]{0,61}[a-z0-9])?(\\.[a-z0-9]([a-z0-9-]{0,61}[a-z0-9])?)+$",
                "smf.5gc.mnc070.mcc999.3gppnetwork.org", true));
    CHECK(!ogs_sbi_pattern_matches("(", "(", false) && !ogs_sbi_pattern_matches(")", ")", false) && !ogs_sbi_pattern_matches("[", "[", false));
    CHECK(!ogs_sbi_pattern_matches("a{", "a{", false) && !ogs_sbi_pattern_matches("a{x}", "a{x}", false));
    CHECK(is_bounded(large_patterns_match_nothing));
}

static void test_bitrate(void)
{
    static const char *const wrong[] = { "", "5", "5 Mbit", "5Mbps", "-5 bps", "5. Kbps", ".5 Kbps", "5 Mbps " };
    uint64_t bps = 0;
    char *text;
    int i;

    CHECK(ogs_sbi_bitrate_parse("2.5 Mbps", &bps) && bps == 2500000);
    CHECK(ogs_sbi_bitrate_parse("128 bps", &bps) && bps == 128);
    CHECK(ogs_sbi_bitrate_parse("3 Gbps", &bps) && bps == 3000000000ULL);
    for (i = 0; i < (int)OGS_ARRAY_SIZE(wrong); i++)
        CHECK(!ogs_sbi_bitrate_parse(wrong[i], &bps));
    text = ogs_sbi_bitrate_print(2500000);
    CHECK(!strcmp(text, "2500 Kbps"));
    ogs_free(text);
}

static bool match(const char *a, const char *b)
{
    cJSON *x = cJSON_Parse(a), *y = cJSON_Parse(b);
    bool same;

    ogs_assert(x && y);
    same = ogs_sbi_mbs_session_id_match(x, y);
    cJSON_Delete(x);
    cJSON_Delete(y);
    return same;
}

static void test_mbs_session_id(void)
{
    #define TMGI(__id, __mnc) "\"tmgi\":{\"mbsServiceId\":\"" __id "\",\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"" __mnc "\"}}"
    #define SSM(__dest) "\"ssm\":{\"sourceIpAddr\":{\"ipv6Addr\":\"2001:db8::1\"},\"destIpAddr\":{\"ipv6Addr\":\"" __dest "\"}}"

    CHECK(match("{" TMGI("00000a", "01") "}", "{" TMGI("00000A", "01") "}"));
    CHECK(!match("{" TMGI("00000a", "01") "}", "{" TMGI("00000a", "001") "}"));
    CHECK(!match("{" TMGI("00000a", "01") "}", "{" TMGI("00000a", "01") ",\"nid\":\"00000000001\"}"));
    CHECK(match("{" SSM("ff35::0:1") "}", "{" SSM("FF35::1") "}"));
    CHECK(match("{" TMGI("00000a", "01") "," SSM("ff35::1") "}", "{" SSM("ff35::1") "}"));
    CHECK(!match("{" TMGI("00000a", "01") "}", "{" SSM("ff35::1") "}"));
    CHECK(!match("{}", "{}"));

    CHECK(ogs_sbi_is_ext_group_id("extgroupid-a@example.com"));
    CHECK(!ogs_sbi_is_ext_group_id("extid-a@example.com") && !ogs_sbi_is_ext_group_id("extgroupid-@example.com"));
    CHECK(!ogs_sbi_is_ext_group_id("extgroupid-a") && !ogs_sbi_is_ext_group_id(NULL));
}

int main(void)
{
    ogs_pkbuf_config_t config;

    ogs_core_initialize();
    ogs_pkbuf_default_init(&config);
    ogs_pkbuf_default_create(&config);
    ogs_log_install_domain(&__ogs_sbi_domain, "sbi", OGS_LOG_FATAL);

    test_merge_patch();
    test_json_patch();
    test_comparison();
    test_pattern();
    test_bitrate();
    test_mbs_session_id();

    printf("sbi-json-body: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
