/*
 * Copyright (C) 2026 by 5G-MAG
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

#include "nnef-area.h"
#include "relay.h"

/*
 * An entry of the table of the operator: the civic address elements and the box it stands for, and the MbsServiceArea (TAIs and
 * cells) it translates to.
 */
typedef struct nef_area_entry_s {
    ogs_lnode_t lnode;
    char *name;
    cJSON *civic;               /* object of string members named as CivicAddress names them, or NULL */
    bool has_box;
    double min_lat, max_lat, min_lon, max_lon;
    cJSON *area;                /* MbsServiceArea, with the NR NTN Intended Service Areas (intendedServAreaList) of the entry */
} nef_area_entry_t;

static ogs_list_t table;
static bool table_ready;

/* The members of CivicAddress that name a place (the others of the type tell how the address was got) */
static const char *const civic_names[] = {
    "country", "A1", "A2", "A3", "A4", "A5", "A6", "PRD", "POD", "STS", "HNO", "HNS", "LMK", "LOC", "NAM", "PC", "BLD", "UNIT",
    "FLR", "ROOM", "PLC", "PCN", "POBOX", "ADDCODE", "SEAT", "RD", "RDSEC", "RDBR", "RDSUBBR", "PRM", "POM", NULL
};

static cJSON *item(cJSON *doc, const char *name)
{
    return cJSON_GetObjectItemCaseSensitive(doc, name);
}

static void ensure_table(void)
{
    if (!table_ready) {
        ogs_list_init(&table);
        table_ready = true;
    }
}

nef_area_form_e nef_area_form(cJSON *area)
{
    bool internal = cJSON_IsArray(item(area, "ncgiList")) || cJSON_IsArray(item(area, "taiList"));
    bool geographic = cJSON_IsArray(item(area, "geographicAreaList")), civic = cJSON_IsArray(item(area, "civicAddressList"));

    if (!cJSON_IsObject(area) || internal == (geographic || civic) || (geographic && civic))
        return NEF_AREA_FORM_INVALID;

    return internal ? NEF_AREA_FORM_INTERNAL : NEF_AREA_FORM_EXTERNAL;
}

/* ---- the table ---- */

static void entry_free(nef_area_entry_t *e)
{
    if (e->name)
        ogs_free(e->name);
    cJSON_Delete(e->civic);
    cJSON_Delete(e->area);
    ogs_free(e);
}

void nef_area_table_clear(void)
{
    nef_area_entry_t *e = NULL, *next = NULL;

    ensure_table();
    ogs_list_for_each_safe(&table, next, e) {
        ogs_list_remove(&table, e);
        entry_free(e);
    }
}

int nef_area_table_count(void)
{
    nef_area_entry_t *e = NULL;
    int n = 0;

    ensure_table();
    ogs_list_for_each(&table, e)
        n++;

    return n;
}

static bool all_digits(const char *s, size_t min, size_t max, bool hex)
{
    size_t n = s ? strlen(s) : 0, i;

    if (n < min || n > max)
        return false;
    for (i = 0; i < n; i++) {
        if (hex ? !isxdigit((unsigned char)s[i]) : !isdigit((unsigned char)s[i]))
            return false;
    }

    return true;
}

static cJSON *plmn_json(const char *mcc, const char *mnc)
{
    cJSON *plmn = cJSON_CreateObject();

    ogs_assert(plmn);
    cJSON_AddStringToObject(plmn, "mcc", mcc);
    cJSON_AddStringToObject(plmn, "mnc", mnc);

    return plmn;
}

static cJSON *tai_json(const char *mcc, const char *mnc, unsigned long tac)
{
    cJSON *tai = cJSON_CreateObject();
    char text[8];

    ogs_assert(tai);
    cJSON_AddItemToObject(tai, "plmnId", plmn_json(mcc, mnc));
    snprintf(text, sizeof(text), "%06lx", tac);
    cJSON_AddStringToObject(tai, "tac", text);

    return tai;
}

/* One element of the tai or the ncgi list of an entry: the PLMN, the TAC and, for a cell, its identity */
static int parse_place(ogs_yaml_iter_t *place, bool cell, cJSON *area)
{
    ogs_yaml_iter_t iter, plmn;
    char mcc[8] = "", mnc[8] = "";
    const char *cell_id = NULL;
    unsigned long tac = 0;
    bool has_tac = false;

    ogs_yaml_iter_recurse(place, &iter);
    while (ogs_yaml_iter_next(&iter)) {
        const char *key = ogs_yaml_iter_key(&iter), *v = ogs_yaml_iter_has_value(&iter) ? ogs_yaml_iter_value(&iter) : NULL;

        if (!strcmp(key, "plmn_id")) {
            ogs_yaml_iter_recurse(&iter, &plmn);
            while (ogs_yaml_iter_next(&plmn)) {
                const char *k = ogs_yaml_iter_key(&plmn), *x = ogs_yaml_iter_has_value(&plmn) ? ogs_yaml_iter_value(&plmn) : NULL;

                if (!strcmp(k, "mcc") && x)
                    snprintf(mcc, sizeof(mcc), "%s", x);
                else if (!strcmp(k, "mnc") && x)
                    snprintf(mnc, sizeof(mnc), "%s", x);
                else
                    ogs_warn("unknown key `%s`", k);
            }
        } else if (!strcmp(key, "tac") && v) {
            char *end = NULL;

            tac = strtoul(v, &end, 10);
            has_tac = *v && !*end && tac >= 1 && tac <= 0xffffff;
        } else if (!strcmp(key, "nr_cell_id") && cell) {
            cell_id = v;
        } else {
            ogs_warn("unknown key `%s`", key);
        }
    }

    if (!all_digits(mcc, 3, 3, false) || !all_digits(mnc, 2, 3, false) || !has_tac ||
            (cell && !all_digits(cell_id, 9, 9, true))) {
        ogs_error("`nef.external_areas`: a `%s` has plmn_id (mcc of 3 digits, mnc of 2 or 3 digits), tac (1 to 16777215)%s",
                cell ? "ncgi" : "tai", cell ? " and nr_cell_id (9 hexadecimal digits)" : "");
        return OGS_ERROR;
    }

    if (!cell) {
        cJSON_AddItemToArray(item(area, "taiList"), tai_json(mcc, mnc, tac));
    } else {
        cJSON *list = item(area, "ncgiList"), *ncgi_tai = NULL, *want = tai_json(mcc, mnc, tac), *grouped = NULL, *c = NULL;

        cJSON_ArrayForEach(grouped, list) {
            if (ogs_sbi_json_is_equal(item(grouped, "tai"), want))
                ncgi_tai = grouped;
        }
        if (!ncgi_tai) {
            ncgi_tai = cJSON_CreateObject();
            ogs_assert(ncgi_tai);
            cJSON_AddItemToObject(ncgi_tai, "tai", cJSON_Duplicate(want, 1));
            cJSON_AddItemToObject(ncgi_tai, "cellList", cJSON_CreateArray());
            cJSON_AddItemToArray(list, ncgi_tai);
        }
        c = cJSON_CreateObject();
        ogs_assert(c);
        cJSON_AddItemToObject(c, "plmnId", plmn_json(mcc, mnc));
        cJSON_AddStringToObject(c, "nrCellId", cell_id);
        cJSON_AddItemToArray(item(ncgi_tai, "cellList"), c);
        cJSON_Delete(want);
    }

    return OGS_OK;
}

/* Whether \p text is Base64 as the Bytes type of the OpenAPI files is (a multiple of 4 characters, '=' only as the last one or two) */
static bool is_base64(const char *text)
{
    size_t len = text ? strlen(text) : 0, i;

    if (!len || len % 4)
        return false;
    for (i = 0; i < len; i++) {
        char c = text[i];

        if (isalnum((unsigned char)c) || c == '+' || c == '/')
            continue;
        if (c == '=' && i >= len - 2 && (i == len - 1 || text[len - 1] == '='))
            continue;
        return false;
    }

    return true;
}

static int parse_entry(ogs_yaml_iter_t *entry)
{
    ogs_yaml_iter_t iter, sub;
    nef_area_entry_t *e = ogs_calloc(1, sizeof(*e));
    int boxed = 0, rv = OGS_OK;

    ogs_assert(e);
    e->area = cJSON_CreateObject();
    ogs_assert(e->area);
    cJSON_AddItemToObject(e->area, "taiList", cJSON_CreateArray());
    cJSON_AddItemToObject(e->area, "ncgiList", cJSON_CreateArray());
    cJSON_AddItemToObject(e->area, "intendedServAreaList", cJSON_CreateArray());

    ogs_yaml_iter_recurse(entry, &iter);
    while (rv == OGS_OK && ogs_yaml_iter_next(&iter)) {
        const char *key = ogs_yaml_iter_key(&iter), *v = ogs_yaml_iter_has_value(&iter) ? ogs_yaml_iter_value(&iter) : NULL;

        if (!strcmp(key, "name") && v) {
            e->name = ogs_strdup(v);
        } else if (!strcmp(key, "civic")) {
            e->civic = cJSON_CreateObject();
            ogs_assert(e->civic);
            ogs_yaml_iter_recurse(&iter, &sub);
            while (ogs_yaml_iter_next(&sub)) {
                const char *k = ogs_yaml_iter_key(&sub), *x = ogs_yaml_iter_has_value(&sub) ? ogs_yaml_iter_value(&sub) : NULL;
                int i;

                for (i = 0; civic_names[i] && strcmp(civic_names[i], k); i++)
                    ;
                if (!civic_names[i] || !x || !*x) {
                    ogs_error("`nef.external_areas`: `%s` is not an element of a civic address with a value", k);
                    rv = OGS_ERROR;
                    break;
                }
                cJSON_AddStringToObject(e->civic, k, x);
            }
        } else if (!strcmp(key, "box")) {
            ogs_yaml_iter_recurse(&iter, &sub);
            while (ogs_yaml_iter_next(&sub)) {
                const char *k = ogs_yaml_iter_key(&sub), *x = ogs_yaml_iter_has_value(&sub) ? ogs_yaml_iter_value(&sub) : NULL;

                if (!x)
                    continue;
                if (!strcmp(k, "min_lat")) {
                    e->min_lat = atof(x);
                    boxed |= 1;
                } else if (!strcmp(k, "max_lat")) {
                    e->max_lat = atof(x);
                    boxed |= 2;
                } else if (!strcmp(k, "min_lon")) {
                    e->min_lon = atof(x);
                    boxed |= 4;
                } else if (!strcmp(k, "max_lon")) {
                    e->max_lon = atof(x);
                    boxed |= 8;
                } else {
                    ogs_warn("unknown key `%s`", k);
                }
            }
        } else if (!strcmp(key, "intended_service_area")) {
            ogs_yaml_iter_t isas;

            ogs_yaml_iter_recurse(&iter, &isas);
            while (ogs_yaml_iter_next(&isas)) {
                const char *x = ogs_yaml_iter_has_value(&isas) ? ogs_yaml_iter_value(&isas) : NULL;

                if (!is_base64(x)) {
                    ogs_error("`nef.external_areas`: `intended_service_area` is a list of NR NTN Intended Service Areas in Base64");
                    rv = OGS_ERROR;
                    break;
                }
                cJSON_AddItemToArray(item(e->area, "intendedServAreaList"), cJSON_CreateString(x));
            }
        } else if (!strcmp(key, "tai") || !strcmp(key, "ncgi")) {
            ogs_yaml_iter_t places;

            ogs_yaml_iter_recurse(&iter, &places);
            while (rv == OGS_OK && ogs_yaml_iter_next(&places))
                rv = parse_place(&places, !strcmp(key, "ncgi"), e->area);
        } else {
            ogs_warn("unknown key `%s`", key);
        }
    }

    if (boxed) {
        e->has_box = boxed == 15 && e->min_lat <= e->max_lat && e->min_lon <= e->max_lon &&
                e->min_lat >= -90 && e->max_lat <= 90 && e->min_lon >= -180 && e->max_lon <= 180;
        if (!e->has_box) {
            ogs_error("`nef.external_areas`: `box` has min_lat, max_lat, min_lon and max_lon in degrees, the minima not above the maxima");
            rv = OGS_ERROR;
        }
    }
    if (rv == OGS_OK && !e->has_box && (!e->civic || !cJSON_GetArraySize(e->civic))) {
        ogs_error("`nef.external_areas`: an entry has `civic` or `box` for the areas it stands for");
        rv = OGS_ERROR;
    }
    if (rv == OGS_OK && !cJSON_GetArraySize(item(e->area, "taiList")) && !cJSON_GetArraySize(item(e->area, "ncgiList"))) {
        ogs_error("`nef.external_areas`: an entry has `tai` or `ncgi` for the places it translates to");
        rv = OGS_ERROR;
    }
    if (rv != OGS_OK) {
        entry_free(e);
        return OGS_ERROR;
    }

    /* an empty list is not in the MbsServiceArea (both members have at least one item) */
    if (!cJSON_GetArraySize(item(e->area, "taiList")))
        cJSON_DeleteItemFromObjectCaseSensitive(e->area, "taiList");
    if (!cJSON_GetArraySize(item(e->area, "ncgiList")))
        cJSON_DeleteItemFromObjectCaseSensitive(e->area, "ncgiList");
    if (!cJSON_GetArraySize(item(e->area, "intendedServAreaList")))
        cJSON_DeleteItemFromObjectCaseSensitive(e->area, "intendedServAreaList");
    ogs_list_add(&table, e);

    return OGS_OK;
}

int nef_area_table_parse(ogs_yaml_iter_t *parent)
{
    ogs_yaml_iter_t entries;

    ensure_table();
    nef_area_table_clear();
    ogs_yaml_iter_recurse(parent, &entries);
    while (ogs_yaml_iter_next(&entries)) {
        if (parse_entry(&entries) != OGS_OK) {
            nef_area_table_clear();
            return OGS_ERROR;
        }
    }

    return OGS_OK;
}

/* ---- the translation ---- */

/* Whether the civic address \p address does not contradict \p entry in the elements both have, and has one of them */
static bool civic_matches(const nef_area_entry_t *entry, cJSON *address)
{
    cJSON *want = NULL;
    bool shared = false;

    if (!entry->civic || !cJSON_IsObject(address))
        return false;
    cJSON_ArrayForEach(want, entry->civic) {
        cJSON *got = item(address, want->string);

        if (!cJSON_IsString(got))
            continue;
        if (strcasecmp(got->valuestring, want->valuestring))
            return false;
        shared = true;
    }

    return shared;
}

/*
 * The cosine of the highest latitude of each band of 5 degrees: a degree of longitude is 111320 m times the cosine of the latitude, so
 * with the lowest cosine of the band the box is never smaller than the distance asks (the table saves the NEF a maths library).
 */
static const double band_cosine[18] = {
    0.9962, 0.9848, 0.9659, 0.9397, 0.9063, 0.8660, 0.8192, 0.7660, 0.7071,
    0.6428, 0.5736, 0.5000, 0.4226, 0.3420, 0.2588, 0.1736, 0.0872, 0.0100
};

static void extend(double *min_lat, double *max_lat, double *min_lon, double *max_lon, cJSON *point, double meters)
{
    cJSON *lat = item(point, "lat"), *lon = item(point, "lon");
    double dlat, dlon, a;
    int band;

    if (!cJSON_IsNumber(lat) || !cJSON_IsNumber(lon))
        return;
    a = lat->valuedouble < 0 ? -lat->valuedouble : lat->valuedouble;
    band = (int)(a / 5.0);
    if (band > 17)
        band = 17;
    dlat = meters / 111320.0;
    dlon = meters / (111320.0 * band_cosine[band]);
    if (lat->valuedouble - dlat < *min_lat) *min_lat = lat->valuedouble - dlat;
    if (lat->valuedouble + dlat > *max_lat) *max_lat = lat->valuedouble + dlat;
    if (lon->valuedouble - dlon < *min_lon) *min_lon = lon->valuedouble - dlon;
    if (lon->valuedouble + dlon > *max_lon) *max_lon = lon->valuedouble + dlon;
}

static double number(cJSON *doc, const char *name)
{
    cJSON *v = item(doc, name);

    return cJSON_IsNumber(v) ? v->valuedouble : 0;
}

/*
 * The box in degrees a GAD shape of TS 29.572 covers, the radius of its uncertainty added to it: the point or the points of a
 * polygon, widened by the uncertainty circle, the semi-major axis of the uncertainty ellipse, or the outer radius of an arc.
 * It is the smallest box that has the shape in it, so a table entry that overlaps the shape always overlaps the box.
 */
static bool shape_box(cJSON *shape, double *min_lat, double *max_lat, double *min_lon, double *max_lon)
{
    cJSON *kind = item(shape, "shape"), *point = NULL;
    const char *name = cJSON_IsString(kind) ? kind->valuestring : "";
    double meters = 0;

    *min_lat = 91; *max_lat = -91; *min_lon = 181; *max_lon = -181;

    if (!strcmp(name, "POLYGON")) {
        cJSON *list = item(shape, "pointList");

        if (!cJSON_IsArray(list))
            return false;
        cJSON_ArrayForEach(point, list)
            extend(min_lat, max_lat, min_lon, max_lon, point, 0);
    } else if (!strcmp(name, "POINT") || !strcmp(name, "POINT_ALTITUDE")) {
        extend(min_lat, max_lat, min_lon, max_lon, item(shape, "point"), 0);
    } else if (!strcmp(name, "POINT_UNCERTAINTY_CIRCLE")) {
        extend(min_lat, max_lat, min_lon, max_lon, item(shape, "point"), number(shape, "uncertainty"));
    } else if (!strcmp(name, "POINT_UNCERTAINTY_ELLIPSE") || !strcmp(name, "POINT_ALTITUDE_UNCERTAINTY")) {
        meters = number(item(shape, "uncertaintyEllipse"), "semiMajor");
        extend(min_lat, max_lat, min_lon, max_lon, item(shape, "point"), meters);
    } else if (!strcmp(name, "ELLIPSOID_ARC")) {
        meters = number(shape, "innerRadius") + number(shape, "uncertaintyRadius");
        extend(min_lat, max_lat, min_lon, max_lon, item(shape, "point"), meters);
    } else {
        return false;
    }

    return *min_lat <= *max_lat && *min_lon <= *max_lon;
}

static void add_unique(cJSON *list, cJSON *entry_item)
{
    cJSON *have = NULL;

    cJSON_ArrayForEach(have, list) {
        if (ogs_sbi_json_is_equal(have, entry_item))
            return;
    }
    cJSON_AddItemToArray(list, cJSON_Duplicate(entry_item, 1));
}

/* Put what \p from has of \p name (taiList, ncgiList or intendedServAreaList) into the array of that name of \p to */
static void merge_list(cJSON *to, cJSON *from, const char *name)
{
    cJSON *x = NULL, *list = item(to, name);

    if (!cJSON_IsArray(item(from, name)))
        return;
    if (!list) {
        list = cJSON_CreateArray();
        ogs_assert(list);
        cJSON_AddItemToObject(to, name, list);
    }
    cJSON_ArrayForEach(x, item(from, name))
        add_unique(list, x);
}

/*
 * What the NEF translates an element of an external area to, with what the specification leaves to the operator: the table of
 * nef.external_areas. A civic address is the entries whose elements it does not contradict, a geographical area the entries whose
 * box it overlaps; the NR NTN Intended Service Areas of an entry go with the translation of a geographical area only, as the
 * Intended Service Area is derived from geographical area information.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.7.2; 3GPP TS 23.247 V19.3.0, clause 7.1.1.2.
 */
cJSON *nef_area_translate_element(cJSON *element, bool geographic)
{
    nef_area_entry_t *e = NULL;
    double min_lat = 0, max_lat = 0, min_lon = 0, max_lon = 0;
    bool boxed = geographic && shape_box(element, &min_lat, &max_lat, &min_lon, &max_lon);
    cJSON *out = cJSON_CreateObject();

    ogs_assert(out);
    ensure_table();
    ogs_list_for_each(&table, e) {
        bool match = geographic ? (boxed && e->has_box && e->min_lat <= max_lat && e->max_lat >= min_lat &&
                                   e->min_lon <= max_lon && e->max_lon >= min_lon)
                                : civic_matches(e, element);

        if (!match)
            continue;
        merge_list(out, e->area, "taiList");
        merge_list(out, e->area, "ncgiList");
        if (geographic)
            merge_list(out, e->area, "intendedServAreaList");
    }
    if (!item(out, "taiList") && !item(out, "ncgiList")) {
        cJSON_Delete(out);
        return NULL;
    }

    return out;
}

cJSON *nef_area_internal(cJSON *area)
{
    nef_area_form_e form = nef_area_form(area);
    cJSON *out = NULL, *list = NULL, *element = NULL;
    bool geographic = false;

    if (form == NEF_AREA_FORM_INVALID)
        return NULL;
    if (form == NEF_AREA_FORM_INTERNAL)
        return cJSON_Duplicate(area, 1);

    geographic = cJSON_IsArray(item(area, "geographicAreaList"));
    list = item(area, geographic ? "geographicAreaList" : "civicAddressList");
    out = cJSON_CreateObject();
    ogs_assert(out);
    cJSON_ArrayForEach(element, list) {
        cJSON *part = nef_area_translate_element(element, geographic);

        if (!part) {
            cJSON_Delete(out);
            return NULL;
        }
        merge_list(out, part, "taiList");
        merge_list(out, part, "ncgiList");
        merge_list(out, part, "intendedServAreaList");
        cJSON_Delete(part);
    }
    if (!item(out, "taiList") && !item(out, "ncgiList")) {
        cJSON_Delete(out);
        return NULL;
    }

    return out;
}

/* ---- the choice of the MB-SMF ---- */

static bool tai_of(cJSON *tai, ogs_5gs_tai_t *out)
{
    cJSON *plmn = item(tai, "plmnId"), *mcc = item(plmn, "mcc"), *mnc = item(plmn, "mnc"), *tac = item(tai, "tac");
    unsigned long v;
    char *end = NULL;

    if (!cJSON_IsString(mcc) || !cJSON_IsString(mnc) || !cJSON_IsString(tac))
        return false;
    v = strtoul(tac->valuestring, &end, 16);
    if (!*tac->valuestring || *end || v > 0xffffff)
        return false;
    memset(out, 0, sizeof(*out));
    ogs_plmn_id_build(&out->plmn_id, atoi(mcc->valuestring), atoi(mnc->valuestring), strlen(mnc->valuestring));
    out->tac.v = v;

    return true;
}

/* A profile with no MbSmfInfo, or one with no TAI, restricts nothing; else the TAI has to be in a service area of the MB-SMF */
static bool serves_tai(ogs_sbi_nf_instance_t *instance, cJSON *tai)
{
    ogs_sbi_nf_info_t *info = NULL;
    ogs_5gs_tai_t t;
    bool restricts = false;

    if (!tai_of(tai, &t))
        return false;
    ogs_list_for_each(&instance->nf_info_list, info) {
        if (info->nf_type != OpenAPI_nf_type_MB_SMF)
            continue;
        restricts = true;
        if (ogs_sbi_check_smf_info_tai(&info->mb_smf.served, &t))
            return true;
    }

    return !restricts;
}

/* Whether \p instance serves every TAI of \p area (taiList, and the TAI of every item of ncgiList) */
static bool serves_area(ogs_sbi_nf_instance_t *instance, cJSON *area)
{
    cJSON *x = NULL;

    cJSON_ArrayForEach(x, item(area, "taiList")) {
        if (!serves_tai(instance, x))
            return false;
    }
    cJSON_ArrayForEach(x, item(area, "ncgiList")) {
        if (!serves_tai(instance, item(x, "tai")))
            return false;
    }

    return true;
}

/* Whether every TAI of \p area is served by at least one of the \p num candidates */
static bool area_is_served(cJSON *area, ogs_sbi_nf_instance_t *const *candidates, int num)
{
    cJSON *x = NULL, *probe = NULL;
    int i;
    bool any;

    cJSON_ArrayForEach(x, item(area, "taiList")) {
        for (i = 0, any = false; i < num && !any; i++)
            any = serves_tai(candidates[i], x);
        if (!any)
            return false;
    }
    cJSON_ArrayForEach(x, item(area, "ncgiList")) {
        probe = item(x, "tai");
        for (i = 0, any = false; i < num && !any; i++)
            any = serves_tai(candidates[i], probe);
        if (!any)
            return false;
    }

    return true;
}

/* The part of a request that is served or not served as one: an item of an internal area, an element of an external one */
typedef struct unit_s {
    cJSON *source;              /* the item of the request, not owned */
    cJSON *area;                /* the MbsServiceArea of the unit, owned */
} unit_t;

static int count_items(cJSON *area)
{
    return cJSON_GetArraySize(item(area, "taiList")) + cJSON_GetArraySize(item(area, "ncgiList")) +
           cJSON_GetArraySize(item(area, "geographicAreaList")) + cJSON_GetArraySize(item(area, "civicAddressList"));
}

static cJSON *unit_area_of_item(const char *list_name, cJSON *source)
{
    cJSON *area = cJSON_CreateObject(), *list = cJSON_CreateArray();

    ogs_assert(area && list);
    cJSON_AddItemToArray(list, cJSON_Duplicate(source, 1));
    cJSON_AddItemToObject(area, list_name, list);

    return area;
}

/* The units of \p area; false if an element of an external area cannot be translated */
static bool build_units(cJSON *area, nef_area_form_e form, unit_t *units, int *count)
{
    cJSON *x = NULL;
    bool geographic = cJSON_IsArray(item(area, "geographicAreaList"));
    int n = 0;

    if (form == NEF_AREA_FORM_INTERNAL) {
        cJSON_ArrayForEach(x, item(area, "taiList")) {
            units[n].source = x;
            units[n++].area = unit_area_of_item("taiList", x);
        }
        cJSON_ArrayForEach(x, item(area, "ncgiList")) {
            units[n].source = x;
            units[n++].area = unit_area_of_item("ncgiList", x);
        }
    } else {
        cJSON_ArrayForEach(x, item(area, geographic ? "geographicAreaList" : "civicAddressList")) {
            units[n].source = x;
            units[n].area = nef_area_translate_element(x, geographic);
            if (!units[n++].area) {
                *count = n;
                return false;
            }
        }
    }
    *count = n;

    return true;
}

/* One group of units, in the form of the request */
static cJSON *group_area(unit_t *units, const int *group, int number_of, int g, bool geographic, bool external)
{
    cJSON *out = cJSON_CreateObject(), *list = NULL;
    const char *name = NULL;
    int i;

    ogs_assert(out);
    for (i = 0; i < number_of; i++) {
        if (group[i] != g)
            continue;
        if (external) {
            name = geographic ? "geographicAreaList" : "civicAddressList";
            if (!item(out, name))
                cJSON_AddItemToObject(out, name, cJSON_CreateArray());
            cJSON_AddItemToArray(item(out, name), cJSON_Duplicate(units[i].source, 1));
        } else {
            name = item(units[i].area, "taiList") ? "taiList" : "ncgiList";
            list = item(out, name);
            if (!list) {
                list = cJSON_CreateArray();
                ogs_assert(list);
                cJSON_AddItemToObject(out, name, list);
            }
            cJSON_AddItemToArray(list, cJSON_Duplicate(units[i].source, 1));
        }
    }

    return out;
}

/*
 * The MB-SMF is the one whose service area covers the whole MBS Service Area; when none does, the area is too large if the MB-SMFs
 * together serve it and not supported if some of it no MB-SMF serves. The reduced area is built greedily: the MB-SMF that serves the
 * most of the request first, then the one that serves the most of the rest, each part one that a single MB-SMF can serve.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.2.2.
 */
nef_area_cover_e nef_area_select_mb_smf(cJSON *area, ogs_sbi_nf_instance_t *const *candidates, int num, int *selected,
        cJSON **reduced)
{
    nef_area_form_e form = nef_area_form(area);
    bool geographic = cJSON_IsArray(item(area, "geographicAreaList")), external = form == NEF_AREA_FORM_EXTERNAL;
    unit_t *units = NULL;
    int *group = NULL, total = 0, n = 0, i, c, groups = 0;
    nef_area_cover_e cover = NEF_AREA_NOT_SUPPORTED;
    bool translated;

    if (reduced)
        *reduced = NULL;
    if (form == NEF_AREA_FORM_INVALID)
        return NEF_AREA_NOT_SUPPORTED;

    total = count_items(area);
    units = ogs_calloc(total ? total : 1, sizeof(unit_t));
    group = ogs_calloc(total ? total : 1, sizeof(int));
    ogs_assert(units && group);
    translated = build_units(area, form, units, &n);

    if (translated) {
        bool all_served = true;

        for (i = 0; i < n && all_served; i++)
            all_served = area_is_served(units[i].area, candidates, num);
        if (!all_served || num < 1) {
            cover = NEF_AREA_NOT_SUPPORTED;
        } else {
            cover = NEF_AREA_TOO_LARGE;
            for (c = 0; c < num && cover != NEF_AREA_COVERED; c++) {
                bool all = true;

                for (i = 0; i < n && all; i++)
                    all = serves_area(candidates[c], units[i].area);
                if (all) {
                    cover = NEF_AREA_COVERED;
                    if (selected)
                        *selected = c;
                }
            }
        }
    }

    if (cover == NEF_AREA_TOO_LARGE && reduced) {
        for (;;) {
            int best = -1, best_n = 0;

            for (c = 0; c < num; c++) {
                int served = 0;

                for (i = 0; i < n; i++) {
                    if (!group[i] && serves_area(candidates[c], units[i].area))
                        served++;
                }
                if (served > best_n) {
                    best = c;
                    best_n = served;
                }
            }
            if (best < 0)
                break;
            groups++;
            for (i = 0; i < n; i++) {
                if (!group[i] && serves_area(candidates[best], units[i].area))
                    group[i] = groups;
            }
        }
        if (groups) {
            cJSON *out = cJSON_CreateObject(), *more = NULL;
            int g;

            ogs_assert(out);
            for (g = 1; g <= groups; g++) {
                cJSON *part = group_area(units, group, n, g, geographic, external);

                if (g == 1) {
                    cJSON_AddItemToObject(out, external ? "reducedExtMbsServArea" : "reducedMbsServArea", part);
                } else {
                    const char *name = external ? "reducedExtMbsServAreas" : "reducedMbsServAreas";

                    more = item(out, name);
                    if (!more) {
                        more = cJSON_CreateArray();
                        ogs_assert(more);
                        cJSON_AddItemToObject(out, name, more);
                    }
                    cJSON_AddItemToArray(more, part);
                }
            }
            *reduced = out;
        }
    }

    for (i = 0; i < n; i++)
        cJSON_Delete(units[i].area);
    ogs_free(units);
    ogs_free(group);

    return cover;
}

const char *nef_area_cause(nef_area_cover_e cover)
{
    switch (cover) {
    case NEF_AREA_TOO_LARGE:
        return "MBS_SERVICE_AREA_TOO_LARGE";
    case NEF_AREA_NOT_SUPPORTED:
        return "MBS_SERVICE_AREA_NOT_SUPPORTED";
    default:
        return NULL;
    }
}

char *nef_area_problem(nef_area_cover_e cover, cJSON *reduced)
{
    cJSON *doc = cJSON_IsObject(reduced) ? cJSON_Duplicate(reduced, 1) : cJSON_CreateObject();
    const char *cause = nef_area_cause(cover);
    char *text = NULL;

    ogs_assert(doc);
    if (!cause) {
        cJSON_Delete(doc);
        return NULL;
    }
    cJSON_AddStringToObject(doc, "title", cover == NEF_AREA_TOO_LARGE ? "MBS service area too large" : "MBS service area not supported");
    cJSON_AddNumberToObject(doc, "status", OGS_SBI_HTTP_STATUS_FORBIDDEN);
    cJSON_AddStringToObject(doc, "cause", cause);
    text = cJSON_PrintUnformatted(doc);
    ogs_assert(text);
    cJSON_Delete(doc);

    return text;
}

/* Whether \p list (an array, or NULL) has an item that is the same as \p entry */
static bool list_has(cJSON *list, cJSON *entry)
{
    cJSON *have = NULL;

    cJSON_ArrayForEach(have, list) {
        if (ogs_sbi_json_is_equal(have, entry))
            return true;
    }

    return false;
}

/* Whether \p retained has the \p cell of the tracking area \p tai (in a list of cells of it, or as the tracking area itself) */
static bool cell_retained(cJSON *retained, cJSON *tai, cJSON *cell)
{
    cJSON *have = NULL;

    if (list_has(item(retained, "taiList"), tai))
        return true;
    cJSON_ArrayForEach(have, item(retained, "ncgiList")) {
        if (ogs_sbi_json_is_equal(item(have, "tai"), tai) && list_has(item(have, "cellList"), cell))
            return true;
    }

    return false;
}

cJSON *nef_area_subtract(cJSON *area, cJSON *retained)
{
    cJSON *out = cJSON_CreateObject(), *tais = NULL, *cells = NULL, *entry = NULL, *cell = NULL;

    ogs_assert(out);
    cJSON_ArrayForEach(entry, item(area, "taiList")) {
        if (list_has(item(retained, "taiList"), entry))
            continue;
        if (!tais) {
            tais = cJSON_CreateArray();
            ogs_assert(tais);
            cJSON_AddItemToObject(out, "taiList", tais);
        }
        cJSON_AddItemToArray(tais, cJSON_Duplicate(entry, 1));
    }
    cJSON_ArrayForEach(entry, item(area, "ncgiList")) {
        cJSON *tai = item(entry, "tai"), *left = NULL;

        cJSON_ArrayForEach(cell, item(entry, "cellList")) {
            if (cell_retained(retained, tai, cell))
                continue;
            if (!left) {
                left = cJSON_CreateObject();
                ogs_assert(left);
                cJSON_AddItemToObject(left, "tai", cJSON_Duplicate(tai, 1));
                cJSON_AddItemToObject(left, "cellList", cJSON_CreateArray());
            }
            cJSON_AddItemToArray(item(left, "cellList"), cJSON_Duplicate(cell, 1));
        }
        if (left) {
            if (!cells) {
                cells = cJSON_CreateArray();
                ogs_assert(cells);
                cJSON_AddItemToObject(out, "ncgiList", cells);
            }
            cJSON_AddItemToArray(cells, left);
        }
    }
    if (!tais && !cells) {
        cJSON_Delete(out);
        return NULL;
    }

    return out;
}

/* The element of the external form that the part of it that lies in the tile \p e of the table is: a geographical area whose box is in
 * the box of the tile is itself; one that reaches out of it is the rectangle of the box it has in the tile (nothing when that is a line
 * or a point); a civic address is the elements of both (the address and the tile do not contradict each other) */
static cJSON *part_in_entry(cJSON *element, const nef_area_entry_t *e, bool geographic)
{
    cJSON *out = NULL, *want = NULL, *polygon = NULL;
    double min_lat, max_lat, min_lon, max_lon, lat0, lat1, lon0, lon1;
    int i;

    if (!geographic) {
        out = cJSON_Duplicate(element, 1);
        ogs_assert(out);
        cJSON_ArrayForEach(want, e->civic) {
            if (!item(out, want->string))
                cJSON_AddStringToObject(out, want->string, want->valuestring);
        }
        return out;
    }

    if (!shape_box(element, &min_lat, &max_lat, &min_lon, &max_lon))
        return NULL;
    if (e->min_lat <= min_lat && e->max_lat >= max_lat && e->min_lon <= min_lon && e->max_lon >= max_lon)
        return cJSON_Duplicate(element, 1);

    lat0 = e->min_lat > min_lat ? e->min_lat : min_lat;
    lat1 = e->max_lat < max_lat ? e->max_lat : max_lat;
    lon0 = e->min_lon > min_lon ? e->min_lon : min_lon;
    lon1 = e->max_lon < max_lon ? e->max_lon : max_lon;
    if (lat0 >= lat1 || lon0 >= lon1)
        return NULL;

    out = cJSON_CreateObject();
    ogs_assert(out);
    cJSON_AddStringToObject(out, "shape", "POLYGON");
    polygon = cJSON_AddArrayToObject(out, "pointList");
    ogs_assert(polygon);
    for (i = 0; i < 4; i++) {
        cJSON *point = cJSON_CreateObject();

        ogs_assert(point);
        cJSON_AddNumberToObject(point, "lon", (i == 0 || i == 3) ? lon0 : lon1);
        cJSON_AddNumberToObject(point, "lat", (i < 2) ? lat0 : lat1);
        cJSON_AddItemToArray(polygon, point);
    }

    return out;
}

static void add_part(cJSON **out, const char *name, cJSON *part)
{
    cJSON *have = NULL;

    if (!*out) {
        *out = cJSON_CreateObject();
        ogs_assert(*out);
        cJSON_AddItemToObject(*out, name, cJSON_CreateArray());
    }
    cJSON_ArrayForEach(have, item(*out, name)) {
        if (ogs_sbi_json_is_equal(have, part)) {
            cJSON_Delete(part);
            return;
        }
    }
    cJSON_AddItemToArray(item(*out, name), part);
}

/*
 * Why: the reduced area goes to an AF that gave its area as geographical areas or civic addresses in the form it gave it in: an element
 * that the reduced area holds whole as it is, and of an element that it holds a part of the part that lies in the tiles of the table
 * (the translation of the operator) that it holds whole; what lies in a tile that it holds only a part of cannot be told in that form.
 * Basis: 3GPP TS 29.571 V19.8.0, clause 5.9.4.6.
 */
cJSON *nef_area_reduced_external(cJSON *requested, cJSON *reduced)
{
    cJSON *out = NULL, *element = NULL;
    bool geographic = cJSON_IsArray(item(requested, "geographicAreaList"));
    const char *name = geographic ? "geographicAreaList" : "civicAddressList";

    if (nef_area_form(requested) != NEF_AREA_FORM_EXTERNAL || !cJSON_IsObject(reduced))
        return NULL;

    ensure_table();
    cJSON_ArrayForEach(element, item(requested, name)) {
        cJSON *whole = nef_area_translate_element(element, geographic), *left = NULL;
        nef_area_entry_t *e = NULL;
        double min_lat = 0, max_lat = 0, min_lon = 0, max_lon = 0;
        bool kept = false, boxed = geographic && shape_box(element, &min_lat, &max_lat, &min_lon, &max_lon);

        if (whole) {
            left = nef_area_subtract(whole, reduced);
            kept = left == NULL;
            cJSON_Delete(left);
            cJSON_Delete(whole);
        }
        if (kept) {
            add_part(&out, name, cJSON_Duplicate(element, 1));
            continue;
        }

        /* the tiles that the element has a part in, and the reduced area holds whole */
        ogs_list_for_each(&table, e) {
            bool match = geographic ? (boxed && e->has_box && e->min_lat <= max_lat && e->max_lat >= min_lat &&
                                       e->min_lon <= max_lon && e->max_lon >= min_lon)
                                    : civic_matches(e, element);
            cJSON *part = NULL;

            if (!match)
                continue;
            left = nef_area_subtract(e->area, reduced);
            if (left) {
                cJSON_Delete(left);
                continue;
            }
            part = part_in_entry(element, e, geographic);
            if (part)
                add_part(&out, name, part);
        }
    }

    return out;
}

bool nef_area_first_tai(cJSON *area, ogs_5gs_tai_t *tai)
{
    cJSON *internal = NULL, *x = NULL;
    bool found = false;

    if (nef_area_form(area) == NEF_AREA_FORM_EXTERNAL) {
        internal = nef_area_internal(area);
        if (!internal)
            return false;
        area = internal;
    }
    x = cJSON_GetArrayItem(item(area, "taiList"), 0);
    if (x)
        found = tai_of(x, tai);
    else if ((x = cJSON_GetArrayItem(item(area, "ncgiList"), 0)) != NULL)
        found = tai_of(item(x, "tai"), tai);
    cJSON_Delete(internal);

    return found;
}

/* The 403 of an MBS service area that the MB-SMFs do not serve as one: ProblemDetailsTmgiAlloc, with the reduced area when there is one */
void nef_area_send_refusal(ogs_sbi_stream_t *stream, nef_area_cover_e cover, cJSON *reduced)
{
    char *text = nef_area_problem(cover, reduced);

    ogs_error("The MBS service area of the request is refused [%s]", nef_area_cause(cover));
    ogs_assert(text);
    nef_relay_send(stream, OGS_SBI_HTTP_STATUS_FORBIDDEN, OGS_SBI_CONTENT_PROBLEM_TYPE, NULL, text);
    cJSON_free(text);
}
