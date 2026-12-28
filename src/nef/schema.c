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
#include <math.h>

#include "schema.h"

static bool check(const nef_schema_t *schema, const cJSON *json,
        bool mandatory, nef_schema_error_t *error, size_t len);
static bool check_object(const nef_schema_t *schema, const cJSON *json,
        nef_schema_error_t *error, size_t len);
static bool check_items(const nef_schema_t *schema, const cJSON *json,
        bool mandatory, nef_schema_error_t *error, size_t len);
static bool is_only_choice(
        const nef_schema_t *schema, const cJSON *json, const char *name);
static int count_present(const char *const *names, size_t max,
        const cJSON *json);
static size_t append(nef_schema_error_t *error, size_t len, const char *token);
static bool fail(nef_schema_error_t *error, bool missing, bool mandatory,
        const char *reason);

bool nef_schema_check(const nef_schema_t *schema, const cJSON *json,
        nef_schema_error_t *error)
{
    ogs_assert(schema);
    ogs_assert(error);

    memset(error, 0, sizeof(*error));

    return check(schema, json, true, error, 0);
}

/* error->pointer names the element in its first len characters */
static bool check(const nef_schema_t *schema, const cJSON *json,
        bool mandatory, nef_schema_error_t *error, size_t len)
{
    error->pointer[len] = 0;

    if (schema->nullable && cJSON_IsNull(json))
        return true;

    switch (schema->type) {
    case NEF_JSON_STRING:
        if (!cJSON_IsString(json))
            return fail(error, false, mandatory, "must be a string");
        break;
    case NEF_JSON_BOOLEAN:
        if (!cJSON_IsBool(json))
            return fail(error, false, mandatory, "must be a boolean");
        break;
    case NEF_JSON_INTEGER:
    case NEF_JSON_NUMBER:
        if (!cJSON_IsNumber(json))
            return fail(error, false, mandatory, "must be a number");
        if (schema->type == NEF_JSON_INTEGER &&
            floor(json->valuedouble) < json->valuedouble)
            return fail(error, false, mandatory, "must be an integer");
        if (schema->max > schema->min &&
            (json->valuedouble < schema->min ||
             json->valuedouble > schema->max))
            return fail(error, false, mandatory, "is out of range");
        break;
    case NEF_JSON_OBJECT:
        if (!cJSON_IsObject(json))
            return fail(error, false, mandatory, "must be an object");
        if (!check_object(schema, json, error, len))
            return false;
        error->pointer[len] = 0;
        break;
    case NEF_JSON_ARRAY:
    case NEF_JSON_MAP:
        if (schema->type == NEF_JSON_ARRAY ?
                !cJSON_IsArray(json) : !cJSON_IsObject(json))
            return fail(error, false, mandatory,
                    schema->type == NEF_JSON_ARRAY ?
                        "must be an array" : "must be an object");
        if (!check_items(schema, json, mandatory, error, len))
            return false;
        error->pointer[len] = 0;
        break;
    default:
        break;
    }

    if (schema->is_valid && !schema->is_valid(json))
        return fail(error, false, mandatory, "has not the expected format");

    return true;
}

static bool check_object(const nef_schema_t *schema, const cJSON *json,
        nef_schema_error_t *error, size_t len)
{
    const nef_attribute_t *attribute = NULL;
    int present;

    for (attribute = schema->attributes;
            attribute && attribute->name; attribute++) {
        const cJSON *item =
            cJSON_GetObjectItemCaseSensitive(json, attribute->name);

        if (!item && !attribute->mandatory)
            continue;

        append(error, len, attribute->name);
        if (!item)
            return fail(error, true, true, "is missing");
        if (!check(attribute->schema, item, attribute->mandatory ||
                    is_only_choice(schema, json, attribute->name),
                    error, strlen(error->pointer)))
            return false;
    }

    error->pointer[len] = 0;
    if (schema->one_of[0]) {
        present = count_present(
                schema->one_of, OGS_ARRAY_SIZE(schema->one_of), json);
        if (present != 1) {
            append(error, len, schema->one_of[0]);
            return fail(error, !present, true, present ?
                    "excludes the other attributes of its choice" :
                    "or another attribute of its choice is missing");
        }
    }
    if (schema->any_of[0] && !count_present(
                schema->any_of, OGS_ARRAY_SIZE(schema->any_of), json)) {
        append(error, len, schema->any_of[0]);
        return fail(error, true, true,
                "or another attribute of its choice is missing");
    }
    if (schema->not_both[0] && count_present(
                schema->not_both, OGS_ARRAY_SIZE(schema->not_both), json) > 1) {
        append(error, len, schema->not_both[1]);
        return fail(error, false, false,
                "excludes the other attributes of its choice");
    }

    return true;
}

static bool check_items(const nef_schema_t *schema, const cJSON *json,
        bool mandatory, nef_schema_error_t *error, size_t len)
{
    const cJSON *item = NULL;
    int count = cJSON_GetArraySize(json), i = 0;

    if (count < schema->min_items ||
        (schema->max_items && count > schema->max_items))
        return fail(error, false, mandatory,
                "has not the number of elements expected");

    cJSON_ArrayForEach(item, json) {
        char index[16];

        ogs_snprintf(index, sizeof(index), "%d", i++);
        if (schema->items &&
            !check(schema->items, item, true, error, append(error, len,
                    schema->type == NEF_JSON_MAP ? item->string : index)))
            return false;
    }

    return true;
}

/* Without this attribute the object would not have one that it needs. */
static bool is_only_choice(
        const nef_schema_t *schema, const cJSON *json, const char *name)
{
    const char *const *names = schema->one_of[0] ?
        schema->one_of : schema->any_of;
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(schema->one_of) && names[i]; i++)
        if (!strcmp(names[i], name))
            return count_present(names,
                    OGS_ARRAY_SIZE(schema->one_of), json) == 1;

    return false;
}

static int count_present(const char *const *names, size_t max,
        const cJSON *json)
{
    int i, count = 0;

    for (i = 0; i < max && names[i]; i++)
        if (cJSON_GetObjectItemCaseSensitive(json, names[i]))
            count++;

    return count;
}

/* Adds a reference token (IETF RFC 6901), cut if there is no space for it */
static size_t append(nef_schema_error_t *error, size_t len, const char *token)
{
    size_t max = sizeof(error->pointer) - 1;

    if (len < max) error->pointer[len++] = '/';
    for (; *token && len + 1 < max; token++) {
        if (*token == '~' || *token == '/') {
            error->pointer[len++] = '~';
            error->pointer[len++] = *token == '~' ? '0' : '1';
        } else {
            error->pointer[len++] = *token;
        }
    }
    error->pointer[len] = 0;

    return len;
}

static bool fail(nef_schema_error_t *error, bool missing, bool mandatory,
        const char *reason)
{
    error->missing = missing;
    error->mandatory = mandatory;
    error->reason = reason;
    return false;
}

/* === Formats ============================================================== */

static bool is_hex(const char *s, size_t len)
{
    return strlen(s) == len &&
        strspn(s, "0123456789abcdefABCDEF") == len;
}

static bool is_digits(const char *s, size_t min, size_t max)
{
    size_t len = strlen(s);

    return len >= min && len <= max && strspn(s, "0123456789") == len;
}

static bool is_mcc(const cJSON *json)
{
    return is_digits(json->valuestring, 3, 3);
}

static bool is_mnc(const cJSON *json)
{
    return is_digits(json->valuestring, 2, 3);
}

static bool is_hex6(const cJSON *json)
{
    return is_hex(json->valuestring, 6);
}

static bool is_hex9(const cJSON *json)
{
    return is_hex(json->valuestring, 9);
}

static bool is_nid(const cJSON *json)
{
    return is_hex(json->valuestring, 11);
}

static bool is_tac(const cJSON *json)
{
    return is_hex(json->valuestring, 4) || is_hex(json->valuestring, 6);
}

static bool is_features(const cJSON *json)
{
    return strspn(json->valuestring, "0123456789abcdefABCDEF") ==
        strlen(json->valuestring);
}

static bool is_ipv4(const cJSON *json)
{
    struct in_addr addr;

    return inet_pton(AF_INET, json->valuestring, &addr) == 1;
}

static bool is_ipv6(const cJSON *json)
{
    struct in6_addr addr;

    return inet_pton(AF_INET6, json->valuestring, &addr) == 1;
}

static bool is_ipv6_prefix(const cJSON *json)
{
    char buf[INET6_ADDRSTRLEN];
    struct in6_addr addr;
    const char *slash = strchr(json->valuestring, '/');

    if (!slash || slash - json->valuestring >= sizeof(buf) ||
        !is_digits(slash + 1, 1, 3) || atoi(slash + 1) > 128)
        return false;

    ogs_cpystrn(buf, json->valuestring, slash - json->valuestring + 1);
    return inet_pton(AF_INET6, buf, &addr) == 1;
}

/* YYYY-MM-DDThh:mm:ss, a fraction if there is one, and the time zone: IETF RFC 3339 */
static bool is_date_time(const cJSON *json)
{
    const char *s = json->valuestring, *form = "dddd-dd-ddTdd:dd:dd";

    for (; *form; form++, s++)
        if (*form == 'd' ? !isdigit((unsigned char)*s) :
                toupper((unsigned char)*s) != *form)
            return false;
    if (*s == '.') {
        size_t len = strspn(++s, "0123456789");

        if (!len) return false;
        s += len;
    }
    if (*s == 'Z' || *s == 'z') return !s[1];
    if (*s != '+' && *s != '-') return false;

    for (form = "dd:dd", s++; *form; form++, s++)
        if (*form == 'd' ? !isdigit((unsigned char)*s) : *s != *form)
            return false;
    return !*s;
}

/* \d+(\.\d+)? (bps|Kbps|Mbps|Gbps|Tbps) */
bool nef_is_bit_rate(const char *s)
{
    static const char *const units[] =
        { " bps", " Kbps", " Mbps", " Gbps", " Tbps" };
    size_t len = strspn(s, "0123456789");
    int i;

    if (!len) return false;
    s += len;
    if (*s == '.') {
        len = strspn(++s, "0123456789");
        if (!len) return false;
        s += len;
    }
    for (i = 0; i < OGS_ARRAY_SIZE(units); i++)
        if (!strcmp(s, units[i])) return true;

    return false;
}

static bool is_bit_rate(const cJSON *json)
{
    return nef_is_bit_rate(json->valuestring);
}

/* With some content */
static bool is_base64(const cJSON *json)
{
    return ogs_base64_decoded_size(json->valuestring) > 0;
}

/* It can be a segment of a URI. */
static bool is_segment(const char *s)
{
    return *s && !s[strcspn(s, " /?#%\\\t\r\n")] &&
        strcmp(s, ".") != 0 && strcmp(s, "..") != 0;
}

/* Any string for TS 29.571, but the NEF asks the UDM for it in a URI */
static bool is_gpsi(const cJSON *json)
{
    return is_segment(json->valuestring);
}

/* extgroupid-<local identifier>@<domain>: TS 29.571 */
static bool is_external_group_id(const cJSON *json)
{
    const char *s = json->valuestring, *at = NULL;

    if (!is_segment(s) || strncmp(s, "extgroupid-", 11) != 0) return false;
    s += 11;
    at = strchr(s, '@');

    return at && at != s && at[1] && !strchr(at + 1, '@');
}

/* <local identifier>@<domain>: ExternalGroupId of TS 29.122 */
static bool is_external_group_identifier(const cJSON *json)
{
    const char *s = json->valuestring, *at = strchr(s, '@');

    return is_segment(s) && at && at != s && at[1] && !strchr(at + 1, '@');
}

/* MbsServArea of TS 29.522: MbsServiceArea or ExternalMbsServiceArea */
static bool is_one_kind_of_area(const cJSON *json)
{
    return !(cJSON_GetObjectItemCaseSensitive(json, "taiList") ||
            cJSON_GetObjectItemCaseSensitive(json, "ncgiList")) !=
        !(cJSON_GetObjectItemCaseSensitive(json, "geographicAreaList") ||
            cJSON_GetObjectItemCaseSensitive(json, "civicAddressList"));
}

static bool is_service_type(const cJSON *json)
{
    return !strcmp(json->valuestring, "MULTICAST") ||
        !strcmp(json->valuestring, "BROADCAST");
}

static bool is_callback_uri(const cJSON *json)
{
    return nef_is_callback_uri(json->valuestring);
}

/*
 * TS 29.122 V19.8.0 clause 5.2.4.3: “The callback URI shall be in the form of an absolute URI as defined in clause 4.3 of IETF RFC 3986 [7], including an authority, and excluding any query component, any fragment component and any userinfo subcomponent.”
 */
bool nef_is_callback_uri(const char *uri)
{
    const char *authority = NULL;
    size_t len;

    if (!ogs_strncasecmp(uri, "http://", 7))
        authority = uri + 7;
    else if (!ogs_strncasecmp(uri, "https://", 8))
        authority = uri + 8;
    else
        return false;

    len = strcspn(authority, "/");

    return len && authority[0] != ':' && !strpbrk(uri, "?# \t\r\n") &&
        !memchr(authority, '@', len);
}

/* === Data types =========================================================== */

#define ATTRIBUTES(...) .attributes = (const nef_attribute_t []) \
    { __VA_ARGS__, { NULL } }

#define M(name, schema) { name, &(schema), true }
#define O(name, schema) { name, &(schema), false }

static const nef_schema_t any = { .type = NEF_JSON_ANY, .nullable = true };
static const nef_schema_t string = { .type = NEF_JSON_STRING };
static const nef_schema_t boolean = { .type = NEF_JSON_BOOLEAN };
static const nef_schema_t object = { .type = NEF_JSON_OBJECT };

/* TS 29.571 */
static const nef_schema_t supported_features =
    { .type = NEF_JSON_STRING, .is_valid = is_features };
static const nef_schema_t nid = { .type = NEF_JSON_STRING, .is_valid = is_nid };
static const nef_schema_t mcc = { .type = NEF_JSON_STRING, .is_valid = is_mcc };
static const nef_schema_t mnc = { .type = NEF_JSON_STRING, .is_valid = is_mnc };
static const nef_schema_t plmn_id = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(M("mcc", mcc), M("mnc", mnc)) };

static const nef_schema_t mbs_service_id =
    { .type = NEF_JSON_STRING, .is_valid = is_hex6 };
static const nef_schema_t tmgi = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(M("mbsServiceId", mbs_service_id), M("plmnId", plmn_id)) };
static const nef_schema_t tmgi_list =
    { .type = NEF_JSON_ARRAY, .items = &tmgi, .min_items = 1 };

static const nef_schema_t tac = { .type = NEF_JSON_STRING, .is_valid = is_tac };
static const nef_schema_t tai = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(M("plmnId", plmn_id), M("tac", tac), O("nid", nid)) };
static const nef_schema_t tai_list =
    { .type = NEF_JSON_ARRAY, .items = &tai, .min_items = 1 };

static const nef_schema_t nr_cell_id =
    { .type = NEF_JSON_STRING, .is_valid = is_hex9 };
static const nef_schema_t ncgi = { .type = NEF_JSON_OBJECT, ATTRIBUTES(
        M("plmnId", plmn_id), M("nrCellId", nr_cell_id), O("nid", nid)) };
static const nef_schema_t ncgi_list =
    { .type = NEF_JSON_ARRAY, .items = &ncgi, .min_items = 1 };
static const nef_schema_t ncgi_tai = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(M("tai", tai), M("cellList", ncgi_list)) };
static const nef_schema_t ncgi_tai_list =
    { .type = NEF_JSON_ARRAY, .items = &ncgi_tai, .min_items = 1 };
static const nef_schema_t bytes =
    { .type = NEF_JSON_STRING, .is_valid = is_base64 };
static const nef_schema_t bytes_list =
    { .type = NEF_JSON_ARRAY, .items = &bytes, .min_items = 1 };
static const nef_schema_t mbs_service_area = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(O("ncgiList", ncgi_tai_list), O("taiList", tai_list),
            O("intendedServAreaList", bytes_list)),
    .any_of = { "ncgiList", "taiList" } };

/* TS 29.572 */
static const nef_schema_t latitude =
    { .type = NEF_JSON_NUMBER, .min = -90, .max = 90 };
static const nef_schema_t longitude =
    { .type = NEF_JSON_NUMBER, .min = -180, .max = 180 };
static const nef_schema_t coordinates = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(M("lat", latitude), M("lon", longitude)) };
static const nef_schema_t point_list = { .type = NEF_JSON_ARRAY,
    .items = &coordinates, .min_items = 3, .max_items = 15 };
static const nef_schema_t distance =
    { .type = NEF_JSON_NUMBER, .min = 0, .max = 1e9 };
static const nef_schema_t inner_radius =
    { .type = NEF_JSON_INTEGER, .min = 0, .max = 327675 };
static const nef_schema_t angle = { .type = NEF_JSON_INTEGER, .min = 0, .max = 360 };
static const nef_schema_t orientation =
    { .type = NEF_JSON_INTEGER, .min = 0, .max = 180 };
static const nef_schema_t confidence =
    { .type = NEF_JSON_INTEGER, .min = 0, .max = 100 };
static const nef_schema_t uncertainty_ellipse = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(M("semiMajor", distance), M("semiMinor", distance),
            M("orientationMajor", orientation)) };

/* The attributes that each shape needs, beyond the type of each one */
static bool is_geographic_area(const cJSON *json)
{
    static const struct {
        const char *shape;
        const char *attributes[7];
    } shapes[] = {
        { "POINT", { "point" } },
        { "POINT_UNCERTAINTY_CIRCLE", { "point", "uncertainty" } },
        { "POINT_UNCERTAINTY_ELLIPSE",
            { "point", "uncertaintyEllipse", "confidence" } },
        { "POLYGON", { "pointList" } },
        { "POINT_ALTITUDE", { "point", "altitude" } },
        { "POINT_ALTITUDE_UNCERTAINTY", { "point", "altitude",
            "uncertaintyEllipse", "uncertaintyAltitude", "confidence" } },
        { "ELLIPSOID_ARC", { "point", "innerRadius", "uncertaintyRadius",
            "offsetAngle", "includedAngle", "confidence" } },
    };
    const char *shape = nef_json_string(json, "shape");
    int i, j;

    for (i = 0; i < OGS_ARRAY_SIZE(shapes); i++) {
        if (strcmp(shape, shapes[i].shape) != 0)
            continue;
        for (j = 0; j < OGS_ARRAY_SIZE(shapes[i].attributes) &&
                shapes[i].attributes[j]; j++)
            if (!cJSON_GetObjectItemCaseSensitive(
                        json, shapes[i].attributes[j]))
                return false;
        return true;
    }

    return false;
}

static const nef_schema_t geographic_area = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(M("shape", string), O("point", coordinates),
            O("uncertainty", distance), O("pointList", point_list),
            O("uncertaintyEllipse", uncertainty_ellipse),
            O("confidence", confidence), O("innerRadius", inner_radius),
            O("uncertaintyRadius", distance), O("offsetAngle", angle),
            O("includedAngle", angle)),
    .is_valid = is_geographic_area };
static const nef_schema_t geographic_area_list =
    { .type = NEF_JSON_ARRAY, .items = &geographic_area, .min_items = 1 };

static const nef_schema_t civic_address =
    { .type = NEF_JSON_MAP, .items = &string, .min_items = 1 };
static const nef_schema_t civic_address_list =
    { .type = NEF_JSON_ARRAY, .items = &civic_address, .min_items = 1 };

/* TS 29.571 */
static const nef_schema_t external_mbs_service_area = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(O("geographicAreaList", geographic_area_list),
            O("civicAddressList", civic_address_list)),
    .one_of = { "geographicAreaList", "civicAddressList" } };

const nef_schema_t nef_schema_area_conf = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(M("mbsServiceArea", mbs_service_area),
            O("geographicArea", geographic_area),
            O("civicAddress", civic_address), O("isNtn", boolean)),
    .any_of = { "geographicArea", "civicAddress" } };

static const nef_schema_t date_time =
    { .type = NEF_JSON_STRING, .is_valid = is_date_time };
static const nef_schema_t bit_rate =
    { .type = NEF_JSON_STRING, .is_valid = is_bit_rate };
static const nef_schema_t integer = { .type = NEF_JSON_INTEGER };
static const nef_schema_t uint16 =
    { .type = NEF_JSON_INTEGER, .min = 0, .max = 65535 };

static const nef_schema_t ipv4 = { .type = NEF_JSON_STRING, .is_valid = is_ipv4 };
static const nef_schema_t ipv6 = { .type = NEF_JSON_STRING, .is_valid = is_ipv6 };
static const nef_schema_t ipv6_prefix =
    { .type = NEF_JSON_STRING, .is_valid = is_ipv6_prefix };
static const nef_schema_t ip_addr = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(O("ipv4Addr", ipv4), O("ipv6Addr", ipv6),
            O("ipv6Prefix", ipv6_prefix)),
    .one_of = { "ipv4Addr", "ipv6Addr", "ipv6Prefix" } };
static const nef_schema_t ssm = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(M("sourceIpAddr", ip_addr), M("destIpAddr", ip_addr)) };
static const nef_schema_t mbs_session_id = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(O("tmgi", tmgi), O("ssm", ssm), O("nid", nid)),
    .any_of = { "tmgi", "ssm" } };

static const nef_schema_t sst =
    { .type = NEF_JSON_INTEGER, .min = 0, .max = 255 };
static const nef_schema_t sd = { .type = NEF_JSON_STRING, .is_valid = is_hex6 };
static const nef_schema_t s_nssai =
    { .type = NEF_JSON_OBJECT, ATTRIBUTES(M("sst", sst), O("sd", sd)) };

static const nef_schema_t five_qi =
    { .type = NEF_JSON_INTEGER, .min = 0, .max = 255 };
static const nef_schema_t averaging_window =
    { .type = NEF_JSON_INTEGER, .min = 1, .max = 4095 };
static const nef_schema_t mbs_qos_req = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(M("5qi", five_qi), O("guarBitRate", bit_rate),
            O("maxBitRate", bit_rate), O("averWindow", averaging_window),
            O("reqMbsArp", object)) };
static const nef_schema_t mbs_media_info = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(O("mbsMedType", string), O("maxReqMbsBwDl", bit_rate),
            O("minReqMbsBwDl", bit_rate)) };
static const nef_schema_t string_list =
    { .type = NEF_JSON_ARRAY, .items = &string, .min_items = 1 };
static const nef_schema_t mbs_media_comp = { .type = NEF_JSON_OBJECT, .nullable = true,
    ATTRIBUTES(M("mbsMedCompNum", integer), O("mbsFlowDescs", string_list),
            O("mbsMediaInfo", mbs_media_info), O("qosRef", string),
            O("mbsQoSReq", mbs_qos_req)) };
static const nef_schema_t mbs_media_comps =
    { .type = NEF_JSON_MAP, .items = &mbs_media_comp, .min_items = 1 };
static const nef_schema_t mbs_service_info = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(M("mbsMediaComps", mbs_media_comps), O("afAppId", string),
            O("mbsSessionAmbr", bit_rate)) };

static const nef_schema_t mbs_fsa_id =
    { .type = NEF_JSON_STRING, .is_valid = is_hex6 };
static const nef_schema_t mbs_fsa_id_list =
    { .type = NEF_JSON_ARRAY, .items = &mbs_fsa_id, .min_items = 1 };

static const nef_schema_t mbs_session_event =
    { .type = NEF_JSON_OBJECT, ATTRIBUTES(M("eventType", string)) };
static const nef_schema_t mbs_session_event_list =
    { .type = NEF_JSON_ARRAY, .items = &mbs_session_event, .min_items = 1 };
static const nef_schema_t notify_uri =
    { .type = NEF_JSON_STRING, .is_valid = is_callback_uri };
static const nef_schema_t mbs_session_subscription = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(O("mbsSessionId", mbs_session_id), O("areaSessionId", uint16),
            M("eventList", mbs_session_event_list), M("notifyUri", notify_uri),
            O("notifyCorrelationId", string), O("expiryTime", date_time)) };

static const nef_schema_t service_type =
    { .type = NEF_JSON_STRING, .is_valid = is_service_type };
const nef_schema_t nef_schema_mbs_session = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(O("mbsSessionId", mbs_session_id), O("tmgiAllocReq", boolean),
            M("serviceType", service_type), O("locationDependent", boolean),
            O("ingressTunAddrReq", boolean), O("ssm", ssm),
            O("mbsServiceArea", mbs_service_area),
            O("extMbsServiceArea", external_mbs_service_area),
            O("dnn", string), O("snssai", s_nssai),
            O("activationTime", date_time), O("startTime", date_time),
            O("terminationTime", date_time),
            O("mbsServInfo", mbs_service_info),
            O("mbsSessionSubsc", mbs_session_subscription),
            O("activityStatus", string), O("anyUeInd", boolean),
            O("mbsFsaIdList", mbs_fsa_id_list),
            O("nrRedCapUeInfo", string)),
    .any_of = { "mbsSessionId", "tmgiAllocReq" },
    .not_both = { "mbsServiceArea", "extMbsServiceArea" } };

static const nef_schema_t patch_item = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(M("op", string), M("path", string), O("from", string)) };
const nef_schema_t nef_schema_patch_items =
    { .type = NEF_JSON_ARRAY, .items = &patch_item, .min_items = 1 };

/* TS 29.532 */
static const nef_schema_t tmgi_number =
    { .type = NEF_JSON_INTEGER, .min = 1, .max = 255 };
static const nef_schema_t tmgi_allocate = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(O("tmgiNumber", tmgi_number), O("tmgiList", tmgi_list)),
    .any_of = { "tmgiNumber", "tmgiList" } };

static const nef_schema_t mbs_session_event_report_list = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(M("eventReportList", mbs_session_event_list)) };
const nef_schema_t nef_schema_mbs_session_status_notify = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(M("eventList", mbs_session_event_report_list)) };

/* TS 29.522 */
const nef_schema_t nef_schema_tmgi_alloc_request = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(M("afId", string), M("tmgiParams", tmgi_allocate),
            O("notificationUri", notify_uri),
            O("mbsServiceArea", mbs_service_area),
            O("extMbsServiceArea", external_mbs_service_area),
            O("requestTestNotification", boolean),
            O("websockNotifConfig", object),
            O("suppFeat", supported_features)),
    .not_both = { "mbsServiceArea", "extMbsServiceArea" } };
const nef_schema_t nef_schema_tmgi_dealloc_request = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(M("afId", string), M("tmgis", tmgi_list)) };

const nef_schema_t nef_schema_mbs_session_create_req = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(M("afId", string), M("mbsSession", nef_schema_mbs_session),
            O("suppFeat", supported_features)) };
const nef_schema_t nef_schema_mbs_session_subsc = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(M("afId", string),
            M("subscription", mbs_session_subscription)) };


/* TS 29.522 clause 5.20.5, parameter provisioning */
static const nef_schema_t ext_group_id =
    { .type = NEF_JSON_STRING, .is_valid = is_external_group_id };
static const nef_schema_t gpsi = { .type = NEF_JSON_STRING, .is_valid = is_gpsi };
static const nef_schema_t gpsi_map =
    { .type = NEF_JSON_MAP, .items = &gpsi, .min_items = 1 };
static const nef_schema_t gpsi_list =
    { .type = NEF_JSON_ARRAY, .items = &gpsi, .min_items = 1 };
static const nef_schema_t mbs_session_ids =
    { .type = NEF_JSON_ARRAY, .items = &mbs_session_id, .min_items = 1 };
static const nef_schema_t mbs_authorization_info = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(M("5mbsSessionIds", mbs_session_ids)) };
static const nef_schema_t mbs_sess_auth_data = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(M("extGroupId", ext_group_id), O("gpsisList", gpsi_map),
            M("mbsSessionIdList", mbs_authorization_info)) };
static const nef_schema_t mbs_assistance_info = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(M("mbsSessionId", mbs_session_id),
            O("assistanceInfo", gpsi_list)) };
static const nef_schema_t mbs_assistance_infos =
    { .type = NEF_JSON_ARRAY, .items = &mbs_assistance_info, .min_items = 1 };
static const nef_schema_t mbs_sess_assist_info = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(M("mbsSessAssistData", mbs_assistance_infos)) };
const nef_schema_t nef_schema_mbs_pp_data = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(M("afId", string), O("mtcProviderId", string),
            O("mbsSessAuthData", mbs_sess_auth_data),
            O("mbsSessAssistInfo", mbs_sess_assist_info),
            O("suppFeat", supported_features)) };
const nef_schema_t nef_schema_mbs_pp_data_patch = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(O("mbsSessAuthData", any), O("mbsSessAssistInfo", any)) };

/* TS 29.580 */
static const nef_schema_t uri = { .type = NEF_JSON_STRING };
static const nef_schema_t uri_list =
    { .type = NEF_JSON_ARRAY, .items = &uri, .min_items = 1 };
static const nef_schema_t serv_name_desc = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(M("language", string), O("servName", string),
            O("servDescrip", string)),
    .any_of = { "servName", "servDescrip" } };
static const nef_schema_t serv_name_descs =
    { .type = NEF_JSON_ARRAY, .items = &serv_name_desc, .min_items = 1 };
const nef_schema_t nef_schema_user_service = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(M("extServiceIds", uri_list), M("servType", service_type),
            M("servClass", uri), M("servAnnModes", string_list),
            M("servNameDescs", serv_name_descs), O("mainServLang", string),
            O("suppFeat", supported_features)) };
const nef_schema_t nef_schema_user_service_patch = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(O("extServiceIds", any), O("servClass", any),
            O("servAnnModes", any), O("servNameDescs", any),
            O("mainServLang", any)) };

static const nef_schema_t time_window = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(M("startTime", date_time), M("stopTime", date_time)) };
static const nef_schema_t time_windows =
    { .type = NEF_JSON_ARRAY, .items = &time_window, .min_items = 1 };
static const nef_schema_t repetition_rule = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(M("startTime", date_time), M("duration", integer),
            M("repetitionInterval", integer)) };
static const nef_schema_t acq_ids = { .type = NEF_JSON_ARRAY, .items = &uri };
static const nef_schema_t obj_distr_info = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(M("operatingMode", string), M("objAcqMethod", string),
            M("objAcqIds", acq_ids), O("objIngUri", uri),
            O("objDistrUri", uri)) };
static const nef_schema_t pck_distr_info = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(M("operatingMode", string), M("pckIngMethod", string),
            M("ingEndpointAddrs", object)) };
static const nef_schema_t fec_config = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(M("fecScheme", uri), M("fecOverHead", integer)) };
static const nef_schema_t positive =
    { .type = NEF_JSON_INTEGER, .min = 1, .max = INT32_MAX };
static const nef_schema_t distribution_session = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(O("mbsSessionId", mbs_session_id),
            O("nrRedCapUeInfo", string), O("mbsServInfo", mbs_service_info),
            M("maxContBitRate", bit_rate), O("maxContDelay", positive),
            M("distrMethod", string), O("fecConfig", fec_config),
            O("objDistrInfo", obj_distr_info),
            O("pckDistrInfo", pck_distr_info),
            O("trafficMarkingInfo", string),
            O("tgtServAreas", mbs_service_area),
            O("extTgtServAreas", external_mbs_service_area),
            O("mbsFSAId", mbs_fsa_id), O("locationDependent", boolean),
            O("multiplexedServFlag", boolean),
            O("restrictedFlag", boolean)),
    .not_both = { "objDistrInfo", "pckDistrInfo" } };
static const nef_schema_t distribution_sessions =
    { .type = NEF_JSON_MAP, .items = &distribution_session, .min_items = 1 };
const nef_schema_t nef_schema_ingest_session = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(M("mbsUserServId", string),
            M("mbsDisSessInfos", distribution_sessions),
            O("actPeriods", time_windows),
            O("actPeriodsRepRule", repetition_rule),
            O("suppFeat", supported_features)),
    .not_both = { "actPeriods", "actPeriodsRepRule" } };
const nef_schema_t nef_schema_ingest_session_patch = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(O("mbsDisSessInfos", any), O("actPeriods", any),
            O("actPeriodsRepRule", any)) };

static const nef_schema_t subscribed_event = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(M("statusEvent", string), O("mbsDistSessionId", string)) };
static const nef_schema_t subscribed_events =
    { .type = NEF_JSON_ARRAY, .items = &subscribed_event, .min_items = 1 };
const nef_schema_t nef_schema_ingest_subscription = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(M("mbsIngSessionId", string),
            M("eventSubscs", subscribed_events), M("notifUri", notify_uri)) };
const nef_schema_t nef_schema_ingest_subscription_patch = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(O("eventSubscs", any), O("notifUri", any)) };

static const nef_schema_t event_notification = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(M("statusEvent", string), M("timeStamp", date_time)) };
static const nef_schema_t event_notifications =
    { .type = NEF_JSON_ARRAY, .items = &event_notification, .min_items = 1 };
const nef_schema_t nef_schema_ingest_notification = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(M("mbsIngSessionId", string),
            M("eventNotifs", event_notifications)) };

/* TS 29.522 clause 5.29.5 */
static const nef_schema_t any_mbs_service_area = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(O("ncgiList", ncgi_tai_list), O("taiList", tai_list),
            O("geographicAreaList", geographic_area_list),
            O("civicAddressList", civic_address_list)),
    .is_valid = is_one_kind_of_area };
const nef_schema_t nef_schema_group_msg_delivery = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(O("afId", string), M("extGroupId", ext_group_id),
            M("payload", bytes), M("mbsServArea", any_mbs_service_area),
            M("startTime", date_time), M("endTime", date_time),
            M("notifUri", notify_uri), O("nrRedCapUeInfo", string),
            O("suppFeat", supported_features)) };
const nef_schema_t nef_schema_group_msg_delivery_patch = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(O("payload", any), O("mbsServArea", any), O("startTime", any),
            O("endTime", any), O("notifUri", any),
            O("nrRedCapUeInfo", any)) };

/* TS 29.522 clause 5.9.2 */
static const nef_schema_t external_group_identifier =
    { .type = NEF_JSON_STRING, .is_valid = is_external_group_identifier };
static const nef_schema_t multicast_access_controls = { .type = NEF_JSON_MAP,
    .min_items = 1, .is_valid = ogs_sbi_multicast_access_controls_are_valid };
static const nef_schema_t multicast_access_controls_patch =
    { .type = NEF_JSON_MAP, .min_items = 1 };
const nef_schema_t nef_schema_iptv_configuration = { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(O("gpsi", gpsi), O("exterGroupId", external_group_identifier),
            M("afAppId", string), O("dnn", string), O("snssai", s_nssai),
            M("multiAccCtrls", multicast_access_controls),
            O("mtcProviderId", string), M("suppFeat", supported_features)),
    .one_of = { "gpsi", "exterGroupId" } };
const nef_schema_t nef_schema_iptv_configuration_patch =
    { .type = NEF_JSON_OBJECT,
    ATTRIBUTES(O("multiAccCtrls", multicast_access_controls_patch)) };
