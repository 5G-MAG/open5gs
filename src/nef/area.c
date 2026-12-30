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

#include "area.h"
#include "intended-area.h"
#include "schema.h"

#include <math.h>

static cJSON *area_from_conf(const cJSON *conf);
static cJSON *geographic_area_from_conf(const cJSON *conf);
static cJSON *coordinates_from_conf(const cJSON *conf);
static bool number_from_conf(
        const cJSON *conf, const char *name, double *value);

/* === Configuration ======================================================== */

cJSON *nef_area_list_from_conf(const cJSON *conf)
{
    cJSON *list = cJSON_CreateArray();
    const cJSON *entry = NULL;

    ogs_assert(list);

    cJSON_ArrayForEach(entry, conf) {
        const cJSON *geographic = cJSON_GetObjectItemCaseSensitive(
                entry, "geographic_area");
        const cJSON *civic = cJSON_GetObjectItemCaseSensitive(
                entry, "civic_address");
        const char *ntn = nef_json_string(entry, "ntn");
        nef_schema_error_t error;
        cJSON *item = cJSON_CreateObject();

        ogs_assert(item);
        cJSON_AddItemToArray(list, item);

        cJSON_AddItemToObject(item, "mbsServiceArea", area_from_conf(entry));
        if (geographic)
            cJSON_AddItemToObject(item, "geographicArea",
                    geographic_area_from_conf(geographic));
        if (civic)
            cJSON_AddItemToObject(item, "civicAddress",
                    cJSON_Duplicate(civic, true));
        if (ntn && !ogs_strcasecmp(ntn, "true"))
            cJSON_AddTrueToObject(item, "isNtn");
        else if (ntn && ogs_strcasecmp(ntn, "false") != 0)
            cJSON_AddStringToObject(item, "isNtn", ntn);

        if (!nef_schema_check(&nef_schema_area_conf, item, &error)) {
            ogs_error("The `area` [%d] of the NEF is not correct: %s %s",
                    cJSON_GetArraySize(list) - 1, error.pointer, error.reason);
            cJSON_Delete(list);
            return NULL;
        }
    }

    return list;
}

/* tai: { plmn_id: { mcc, mnc }, tac }, and nr_cell_id if only some cells of it are there */
static cJSON *area_from_conf(const cJSON *conf)
{
    const cJSON *conf_tai = cJSON_GetObjectItemCaseSensitive(conf, "tai");
    const cJSON *plmn_id =
        cJSON_GetObjectItemCaseSensitive(conf_tai, "plmn_id");
    const cJSON *cells = cJSON_GetObjectItemCaseSensitive(conf, "nr_cell_id");
    const char *tac = nef_json_string(conf_tai, "tac");
    cJSON *area = cJSON_CreateObject(), *tai = cJSON_CreateObject();
    cJSON *list = NULL, *item = NULL;
    const cJSON *cell = NULL;
    char buf[16];

    ogs_assert(area && tai);
    if (plmn_id)
        cJSON_AddItemToObject(tai, "plmnId", cJSON_Duplicate(plmn_id, true));
    if (tac) {
        ogs_snprintf(buf, sizeof(buf), "%06x",
                (unsigned)strtoul(tac, NULL, 10));
        cJSON_AddStringToObject(tai, "tac", buf);
    }

    if (!cells) {
        cJSON_AddItemToArray(cJSON_AddArrayToObject(area, "taiList"), tai);
        return area;
    }

    item = cJSON_CreateObject();
    cJSON_AddItemToObject(item, "tai", tai);
    list = cJSON_AddArrayToObject(item, "cellList");
    for (cell = cJSON_IsArray(cells) ? cells->child : cells; cell;
            cell = cJSON_IsArray(cells) ? cell->next : NULL) {
        cJSON *ncgi = cJSON_CreateObject();

        if (plmn_id)
            cJSON_AddItemToObject(ncgi, "plmnId",
                    cJSON_Duplicate(plmn_id, true));
        cJSON_AddItemToObject(ncgi, "nrCellId", cJSON_Duplicate(cell, true));
        cJSON_AddItemToArray(list, ncgi);
    }
    cJSON_AddItemToArray(cJSON_AddArrayToObject(area, "ncgiList"), item);

    return area;
}

/* circle: { lat, lon, radius } or polygon: [ { lat, lon }, … ] */
static cJSON *geographic_area_from_conf(const cJSON *conf)
{
    const cJSON *circle = cJSON_GetObjectItemCaseSensitive(conf, "circle");
    const cJSON *polygon = cJSON_GetObjectItemCaseSensitive(conf, "polygon");
    const cJSON *point = NULL;
    cJSON *area = cJSON_CreateObject(), *list = NULL;
    double radius;

    ogs_assert(area);
    if (circle) {
        cJSON_AddStringToObject(area, "shape", "POINT_UNCERTAINTY_CIRCLE");
        cJSON_AddItemToObject(area, "point", coordinates_from_conf(circle));
        if (number_from_conf(circle, "radius", &radius))
            cJSON_AddNumberToObject(area, "uncertainty", radius);
    } else if (polygon) {
        cJSON_AddStringToObject(area, "shape", "POLYGON");
        list = cJSON_AddArrayToObject(area, "pointList");
        cJSON_ArrayForEach(point, polygon)
            cJSON_AddItemToArray(list, coordinates_from_conf(point));
    }

    return area;
}

static cJSON *coordinates_from_conf(const cJSON *conf)
{
    cJSON *point = cJSON_CreateObject();
    double value;

    ogs_assert(point);
    if (number_from_conf(conf, "lat", &value))
        cJSON_AddNumberToObject(point, "lat", value);
    if (number_from_conf(conf, "lon", &value))
        cJSON_AddNumberToObject(point, "lon", value);

    return point;
}

static bool number_from_conf(
        const cJSON *conf, const char *name, double *value)
{
    const char *s = nef_json_string(conf, name);
    char *end = NULL;

    if (!s || !*s) return false;
    *value = strtod(s, &end);

    return !*end;
}

/* === Places =============================================================== */

/*
 * [Implementation-defined] Jaime (UPV): a tracking area is in a geographic area if any point of both is the same, and
 * in a civic address if the elements that both have are equal and there is at least one. The place is never smaller than
 * what the AF asks for: an ellipse is the circle of its semi-major axis, and an arc the circle of its outer radius.
 */
#define MAX_POINTS 15           /* of a polygon, TS 29.572 PointList */
typedef struct shape_s {
    int num_of_point;           /* 0: a circle */
    double x[MAX_POINTS], y[MAX_POINTS];    /* metres from the reference */
    double radius;
} shape_t;

static bool entry_matches(const cJSON *entry, const cJSON *external);
static bool civic_address_matches(const cJSON *entry, const cJSON *address);
static bool geographic_area_matches(const cJSON *entry, const cJSON *area);
static void shape_from_json(
        shape_t *shape, const cJSON *area, const cJSON *reference);
static const cJSON *first_point(const cJSON *area);
static bool shapes_meet(const shape_t *a, const shape_t *b);
static bool entry_is_in(const cJSON *entry, const cJSON *area);
static void add_place_once(cJSON *list, cJSON *place);
static cJSON *common_civic_address(const cJSON *entry, const cJSON *address);
static cJSON *common_geographic_area(const cJSON *entry, const cJSON *area);
static bool inner_shape_from_json(shape_t *shape, const cJSON *area);
static bool shape_contains(const shape_t *shape, const shape_t *other);
static void shape_to_polygon(shape_t *shape);
static bool intersect_polygons(
        shape_t *common, const shape_t *a, const shape_t *b);
static cJSON *polygon_to_json(const shape_t *shape, const cJSON *reference);
static bool polygon_contains(const shape_t *polygon, double x, double y);
static double distance_to_segment(double px, double py,
        double ax, double ay, double bx, double by);
static bool segments_cross(const shape_t *a, int i, const shape_t *b, int j);
static void append_unique(cJSON *area, const char *name, const cJSON *from);
static cJSON *without_empty_lists(cJSON *area);

cJSON *nef_area_from_external(const cJSON *external)
{
    cJSON *area = cJSON_CreateObject();
    const cJSON *entry = NULL;

    ogs_assert(area);
    cJSON_AddArrayToObject(area, "ncgiList");
    cJSON_AddArrayToObject(area, "taiList");

    cJSON_ArrayForEach(entry, nef_self()->area_list) {
        const cJSON *from =
            cJSON_GetObjectItemCaseSensitive(entry, "mbsServiceArea");

        if (!entry_matches(entry, external))
            continue;
        append_unique(area, "ncgiList", from);
        append_unique(area, "taiList", from);
    }

    return without_empty_lists(area);
}

/*
 * TS 23.247 V19.3.0 clause 6.21: “Based on local configuration (e.g. related to the received geographical area from an AF), the NEF may determine that an MBS session is targeting a NR NTN network and may be configured to include the NR NTN Intended Service Area derived from the geographical area information in an MBS service area, and to provide this information to the MB-SMF as part of the MBS session creation procedure (see clause 7.1.1.2)”
 */
cJSON *nef_area_for_broadcast(const cJSON *external)
{
    cJSON *area = nef_area_from_external(external), *list = NULL;
    const cJSON *item = NULL, *entry = NULL;

    if (!area) return NULL;

    list = cJSON_CreateArray();
    ogs_assert(list);
    cJSON_ArrayForEach(item, cJSON_GetObjectItemCaseSensitive(
                external, "geographicAreaList")) {
        bool is_ntn = false;

        cJSON_ArrayForEach(entry, nef_self()->area_list)
            if (nef_json_is_true(entry, "isNtn") &&
                geographic_area_matches(cJSON_GetObjectItemCaseSensitive(
                        entry, "geographicArea"), item))
                is_ntn = true;
        if (is_ntn)
            cJSON_AddItemToArray(list, nef_intended_area_from_geographic(item));
    }
    if (list->child)
        cJSON_AddItemToObject(area, "intendedServAreaList", list);
    else
        cJSON_Delete(list);

    return area;
}

/*
 * TS 29.571 V19.8.0 clause 5.9.4.6: “When present, it shall contain the reduced MBS Service Area in which the MBS session has been created, which shall either be geographical area information or civic address information.”
 *
 * [Implementation-defined] Jaime (UPV): it is what each place of the AF and that of the operator have in common, so that it is
 * never out of what the AF asked for: the smaller one if the other has it inside, a polygon if none has, and the elements of
 * both civic addresses.
 */
cJSON *nef_area_to_external(const cJSON *external, const cJSON *area)
{
    static const char *const names[] =
        { "geographicAreaList", "civicAddressList" };
    cJSON *result = cJSON_CreateObject(), *list = NULL;
    const cJSON *entry = NULL, *item = NULL;
    int i;

    ogs_assert(result);
    for (i = 0; i < OGS_ARRAY_SIZE(names); i++) {
        list = cJSON_AddArrayToObject(result, names[i]);
        cJSON_ArrayForEach(entry, nef_self()->area_list) {
            if (!entry_is_in(entry, area))
                continue;
            cJSON_ArrayForEach(item,
                    cJSON_GetObjectItemCaseSensitive(external, names[i]))
                add_place_once(list, i ?
                        common_civic_address(cJSON_GetObjectItemCaseSensitive(
                                entry, "civicAddress"), item) :
                        common_geographic_area(
                            cJSON_GetObjectItemCaseSensitive(
                                entry, "geographicArea"), item));
        }
    }

    return without_empty_lists(result);
}

static bool entry_is_in(const cJSON *entry, const cJSON *area)
{
    const cJSON *own =
        cJSON_GetObjectItemCaseSensitive(entry, "mbsServiceArea");
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(own, "taiList");
    const cJSON *tai = item ? cJSON_GetArrayItem(item, 0) :
        cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(
                cJSON_GetObjectItemCaseSensitive(own, "ncgiList"), 0), "tai");

    cJSON_ArrayForEach(item, cJSON_GetObjectItemCaseSensitive(area, "taiList"))
        if (nef_tai_is_equal(item, tai)) return true;
    cJSON_ArrayForEach(item, cJSON_GetObjectItemCaseSensitive(area, "ncgiList"))
        if (nef_tai_is_equal(
                    cJSON_GetObjectItemCaseSensitive(item, "tai"), tai))
            return true;

    return false;
}

static void add_place_once(cJSON *list, cJSON *place)
{
    const cJSON *other = NULL;

    if (!place) return;

    cJSON_ArrayForEach(other, list)
        if (ogs_sbi_json_is_equal(other, place)) {
            cJSON_Delete(place);
            return;
        }
    cJSON_AddItemToArray(list, place);
}

/* NULL if they do not match */
static cJSON *common_civic_address(const cJSON *entry, const cJSON *address)
{
    const cJSON *element = NULL;
    cJSON *common = NULL;

    if (!civic_address_matches(entry, address))
        return NULL;

    common = cJSON_Duplicate(entry, true);
    ogs_assert(common);
    cJSON_ArrayForEach(element, address)
        if (!cJSON_GetObjectItemCaseSensitive(entry, element->string))
            cJSON_AddItemToObject(common, element->string,
                    cJSON_Duplicate(element, true));

    return common;
}

/* NULL if they have nothing in common */
static cJSON *common_geographic_area(const cJSON *entry, const cJSON *area)
{
    shape_t own, asked, inner, common;

    if (!geographic_area_matches(entry, area))
        return NULL;

    shape_from_json(&own, entry, first_point(area));
    shape_from_json(&asked, area, first_point(area));
    if (shape_contains(&own, &asked) || ogs_sbi_json_is_equal(entry, area))
        return cJSON_Duplicate(area, true);

    if (inner_shape_from_json(&inner, area)) {
        if (shape_contains(&inner, &own))
            return cJSON_Duplicate(entry, true);
        shape_to_polygon(&own);
        shape_to_polygon(&inner);
        if (intersect_polygons(&common, &inner, &own))
            return common.num_of_point ?
                polygon_to_json(&common, first_point(area)) : NULL;
    }

    /* two polygons that are not convex, or an arc too thin */
    return cJSON_Duplicate(area, true);
}

cJSON *nef_area_unknown_places(const cJSON *external)
{
    static const char *const names[] =
        { "geographicAreaList", "civicAddressList" };
    cJSON *result = cJSON_CreateObject(), *list = NULL;
    const cJSON *item = NULL, *entry = NULL;
    int i;

    ogs_assert(result);
    for (i = 0; i < OGS_ARRAY_SIZE(names); i++) {
        list = cJSON_AddArrayToObject(result, names[i]);
        cJSON_ArrayForEach(item,
                cJSON_GetObjectItemCaseSensitive(external, names[i])) {
            bool is_known = false;

            cJSON_ArrayForEach(entry, nef_self()->area_list)
                if (i ? civic_address_matches(cJSON_GetObjectItemCaseSensitive(
                                entry, "civicAddress"), item) :
                        geographic_area_matches(
                            cJSON_GetObjectItemCaseSensitive(
                                entry, "geographicArea"), item))
                    is_known = true;
            if (!is_known)
                cJSON_AddItemToArray(list, cJSON_Duplicate(item, true));
        }
    }

    return without_empty_lists(result);
}

static bool entry_matches(const cJSON *entry, const cJSON *external)
{
    const cJSON *item = NULL;

    cJSON_ArrayForEach(item, cJSON_GetObjectItemCaseSensitive(
                external, "geographicAreaList"))
        if (geographic_area_matches(cJSON_GetObjectItemCaseSensitive(
                        entry, "geographicArea"), item))
            return true;
    cJSON_ArrayForEach(item, cJSON_GetObjectItemCaseSensitive(
                external, "civicAddressList"))
        if (civic_address_matches(cJSON_GetObjectItemCaseSensitive(
                        entry, "civicAddress"), item))
            return true;

    return false;
}

static bool civic_address_matches(const cJSON *entry, const cJSON *address)
{
    const cJSON *element = NULL;
    int common = 0;

    cJSON_ArrayForEach(element, address) {
        const char *own = nef_json_string(entry, element->string);

        if (!own) continue;
        if (ogs_strcasecmp(own, element->valuestring) != 0) return false;
        common++;
    }

    return common > 0;
}

static bool geographic_area_matches(const cJSON *entry, const cJSON *area)
{
    shape_t a, b;

    if (!entry) return false;

    shape_from_json(&a, entry, first_point(area));
    shape_from_json(&b, area, first_point(area));

    return shapes_meet(&a, &b);
}

static const cJSON *first_point(const cJSON *area)
{
    const cJSON *point = cJSON_GetObjectItemCaseSensitive(area, "point");

    return point ? point : cJSON_GetArrayItem(
            cJSON_GetObjectItemCaseSensitive(area, "pointList"), 0);
}

static double number(const cJSON *json, const char *name)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(json, name);

    return cJSON_IsNumber(item) ? item->valuedouble : 0;
}

#define METRES_PER_DEGREE 111319.5

/* On the plane that touches the Earth at the reference */
static void shape_from_json(
        shape_t *shape, const cJSON *area, const cJSON *reference)
{
    double lat = number(reference, "lat"), lon = number(reference, "lon");
    const cJSON *points = cJSON_GetObjectItemCaseSensitive(area, "pointList");
    const cJSON *point = points ? points->child : first_point(area);
    int i = 0;

    memset(shape, 0, sizeof(*shape));

    for (; point && i < OGS_ARRAY_SIZE(shape->x);
            point = points ? point->next : NULL) {
        double east = number(point, "lon") - lon;

        if (east > 180) east -= 360;
        if (east < -180) east += 360;
        shape->x[i] = east * METRES_PER_DEGREE * cos(lat * M_PI / 180);
        shape->y[i] = (number(point, "lat") - lat) * METRES_PER_DEGREE;
        i++;
    }
    if (points) {
        shape->num_of_point = i;
        return;
    }

    shape->radius = number(area, "uncertainty") +
        number(cJSON_GetObjectItemCaseSensitive(
                    area, "uncertaintyEllipse"), "semiMajor") +
        number(area, "innerRadius") + number(area, "uncertaintyRadius");
}

static bool shapes_meet(const shape_t *a, const shape_t *b)
{
    int i, j;

    if (!a->num_of_point && !b->num_of_point)
        return hypot(a->x[0] - b->x[0], a->y[0] - b->y[0]) <=
            a->radius + b->radius;

    if (!a->num_of_point)
        return shapes_meet(b, a);

    /* a is a polygon */
    if (polygon_contains(a, b->x[0], b->y[0]))
        return true;

    for (i = 0; i < a->num_of_point; i++) {
        int next = (i + 1) % a->num_of_point;

        if (!b->num_of_point) {
            if (distance_to_segment(b->x[0], b->y[0], a->x[i], a->y[i],
                        a->x[next], a->y[next]) <= b->radius)
                return true;
            continue;
        }
        for (j = 0; j < b->num_of_point; j++)
            if (segments_cross(a, i, b, j))
                return true;
    }

    return b->num_of_point && polygon_contains(b, a->x[0], a->y[0]);
}

static bool polygon_contains(const shape_t *polygon, double x, double y)
{
    bool is_in = false;
    int i, j;

    for (i = 0, j = polygon->num_of_point - 1;
            i < polygon->num_of_point; j = i++) {
        const double *px = polygon->x, *py = polygon->y;

        if ((py[i] > y) != (py[j] > y) &&
            x < (px[j] - px[i]) * (y - py[i]) / (py[j] - py[i]) + px[i])
            is_in = !is_in;
    }

    return is_in;
}

static double distance_to_segment(double px, double py,
        double ax, double ay, double bx, double by)
{
    double dx = bx - ax, dy = by - ay, length2 = dx * dx + dy * dy;
    double t = length2 > 0 ?
        ((px - ax) * dx + (py - ay) * dy) / length2 : 0;

    t = ogs_max(0.0, ogs_min(1.0, t));
    return hypot(px - (ax + t * dx), py - (ay + t * dy));
}

static double side(double ax, double ay, double bx, double by,
        double px, double py)
{
    return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
}

static bool segments_cross(const shape_t *a, int i, const shape_t *b, int j)
{
    double ax = a->x[i], ay = a->y[i];
    double bx = a->x[(i + 1) % a->num_of_point];
    double by = a->y[(i + 1) % a->num_of_point];
    double cx = b->x[j], cy = b->y[j];
    double dx = b->x[(j + 1) % b->num_of_point];
    double dy = b->y[(j + 1) % b->num_of_point];

    return side(ax, ay, bx, by, cx, cy) * side(ax, ay, bx, by, dx, dy) <= 0 &&
        side(cx, cy, dx, dy, ax, ay) * side(cx, cy, dx, dy, bx, by) <= 0 &&
        ogs_max(ax, bx) >= ogs_min(cx, dx) &&
        ogs_max(cx, dx) >= ogs_min(ax, bx) &&
        ogs_max(ay, by) >= ogs_min(cy, dy) &&
        ogs_max(cy, dy) >= ogs_min(ay, by);
}

/* === What two places have in common ======================================= */

/*
 * The shape with its first point as the reference; a polygon inside it for an
 * ellipse or an arc. False if an arc is too thin for one.
 */
static bool inner_shape_from_json(shape_t *shape, const cJSON *area)
{
#define SIDES 14
#define ARC_POINTS (SIDES / 2)
    const cJSON *ellipse =
        cJSON_GetObjectItemCaseSensitive(area, "uncertaintyEllipse");
    double major = number(ellipse, "semiMajor");
    double minor = number(ellipse, "semiMinor");
    double axis = number(ellipse, "orientationMajor") * M_PI / 180;
    double from = number(area, "offsetAngle") * M_PI / 180;
    double step = number(area, "includedAngle") * M_PI / 180 / (ARC_POINTS - 1);
    double outer = number(area, "innerRadius") +
        number(area, "uncertaintyRadius");
    /* the chords of the inner arc are out of its circle */
    double inner = number(area, "innerRadius") / cos(step / 2);
    int i;

    shape_from_json(shape, area, first_point(area));
    if (major > minor) {
        shape->num_of_point = SIDES;
        for (i = 0; i < SIDES; i++) {
            double u = major * cos(2 * M_PI * i / SIDES);
            double v = minor * sin(2 * M_PI * i / SIDES);

            /* clockwise from the north */
            shape->x[i] = u * sin(axis) + v * cos(axis);
            shape->y[i] = u * cos(axis) - v * sin(axis);
        }
    } else if (cJSON_GetObjectItemCaseSensitive(area, "innerRadius")) {
        if (step <= 0 || inner >= outer * cos(step / 2))
            return false;
        shape->num_of_point = SIDES;
        for (i = 0; i < ARC_POINTS; i++) {
            double angle = from + step * i;

            shape->x[i] = outer * sin(angle);
            shape->y[i] = outer * cos(angle);
            shape->x[SIDES - 1 - i] = inner * sin(angle);
            shape->y[SIDES - 1 - i] = inner * cos(angle);
        }
    }

    return true;
}

static bool shape_contains(const shape_t *shape, const shape_t *other)
{
    int i, j;

    if (!shape->num_of_point) {
        for (i = 0; i < ogs_max(other->num_of_point, 1); i++)
            if (hypot(other->x[i] - shape->x[0], other->y[i] - shape->y[0]) +
                    other->radius > shape->radius)
                return false;
        return true;
    }

    for (i = 0; i < ogs_max(other->num_of_point, 1); i++)
        if (!polygon_contains(shape, other->x[i], other->y[i]))
            return false;
    for (i = 0; i < shape->num_of_point; i++) {
        int next = (i + 1) % shape->num_of_point;

        if (!other->num_of_point &&
            distance_to_segment(other->x[0], other->y[0], shape->x[i],
                shape->y[i], shape->x[next], shape->y[next]) < other->radius)
            return false;
        for (j = 0; j < other->num_of_point; j++)
            if (segments_cross(shape, i, other, j))
                return false;
    }

    return true;
}

/* A circle is the polygon inside it */
static void shape_to_polygon(shape_t *shape)
{
    double x = shape->x[0], y = shape->y[0];
    int i;

    if (shape->num_of_point) return;

    for (i = 0; i < SIDES; i++) {
        shape->x[i] = x + shape->radius * sin(2 * M_PI * i / SIDES);
        shape->y[i] = y + shape->radius * cos(2 * M_PI * i / SIDES);
    }
    shape->num_of_point = SIDES;
    shape->radius = 0;
}

/* 1 or -1, the sense in which its points turn; 0 if it is not convex */
static int turn_of_convex(const shape_t *shape)
{
    int i, n = shape->num_of_point, turn = 0;

    for (i = 0; i < n; i++) {
        double s = side(shape->x[i], shape->y[i],
                shape->x[(i + 1) % n], shape->y[(i + 1) % n],
                shape->x[(i + 2) % n], shape->y[(i + 2) % n]);

        if (fabs(s) < 1e-6) continue;
        if (turn && turn != (s > 0 ? 1 : -1)) return 0;
        turn = s > 0 ? 1 : -1;
    }

    return turn;
}

/*
 * Cuts one of them with each side of the other, a convex one. The result has no points if nothing is left. False if none is
 * convex, or the result has too many points and cannot lose any.
 */
static bool intersect_polygons(
        shape_t *common, const shape_t *a, const shape_t *b)
{
#define MAX_CUT_POINTS (4 * MAX_POINTS)
    double x[2][MAX_CUT_POINTS], y[2][MAX_CUT_POINTS];
    int turn = turn_of_convex(b), from = 0, to = 1, n, i, j, count;

    if (!turn) {
        const shape_t *other = a;

        a = b;
        b = other;
        turn = turn_of_convex(b);
        if (!turn) return false;
    }

    n = a->num_of_point;
    memcpy(x[0], a->x, sizeof(a->x));
    memcpy(y[0], a->y, sizeof(a->y));
    for (i = 0; i < b->num_of_point; i++) {
        double ax = b->x[i], ay = b->y[i];
        double bx = b->x[(i + 1) % b->num_of_point];
        double by = b->y[(i + 1) % b->num_of_point];

        for (j = 0, count = 0; j < n; j++) {
            int next = (j + 1) % n;
            double s = turn * side(ax, ay, bx, by, x[from][j], y[from][j]);
            double t = turn *
                side(ax, ay, bx, by, x[from][next], y[from][next]);

            if (count + 2 > MAX_CUT_POINTS) return false;
            if (s >= 0) {
                x[to][count] = x[from][j];
                y[to][count++] = y[from][j];
            }
            if ((s > 0 && t < 0) || (s < 0 && t > 0)) {
                double part = s / (s - t);

                x[to][count] =
                    x[from][j] + part * (x[from][next] - x[from][j]);
                y[to][count++] =
                    y[from][j] + part * (y[from][next] - y[from][j]);
            }
        }
        n = count;
        from = to;
        to = !to;
    }

    memset(common, 0, sizeof(*common));
    if (n < 3) return true;
    if (n > MAX_POINTS && !turn_of_convex(a)) return false;

    /* a convex one without some of its points is inside itself */
    common->num_of_point = ogs_min(n, MAX_POINTS);
    for (i = 0; i < common->num_of_point; i++) {
        j = i * n / common->num_of_point;
        common->x[i] = x[from][j];
        common->y[i] = y[from][j];
    }

    return true;
}

static cJSON *polygon_to_json(const shape_t *shape, const cJSON *reference)
{
    double lat = number(reference, "lat"), lon = number(reference, "lon");
    cJSON *area = cJSON_CreateObject(), *list = NULL;
    int i;

    ogs_assert(area);
    cJSON_AddStringToObject(area, "shape", "POLYGON");
    list = cJSON_AddArrayToObject(area, "pointList");
    for (i = 0; i < shape->num_of_point; i++) {
        cJSON *point = cJSON_CreateObject();
        double east = lon +
            shape->x[i] / (METRES_PER_DEGREE * cos(lat * M_PI / 180));

        ogs_assert(point);
        if (east > 180) east -= 360;
        if (east < -180) east += 360;
        cJSON_AddNumberToObject(point, "lat",
                lat + shape->y[i] / METRES_PER_DEGREE);
        cJSON_AddNumberToObject(point, "lon", east);
        cJSON_AddItemToArray(list, point);
    }

    return area;
}

/* === MbsServiceArea ======================================================= */

static void append_unique(cJSON *area, const char *name, const cJSON *from)
{
    cJSON *list = cJSON_GetObjectItemCaseSensitive(area, name);
    const cJSON *item = NULL, *other = NULL;

    cJSON_ArrayForEach(item, cJSON_GetObjectItemCaseSensitive(from, name)) {
        bool is_there = false;

        cJSON_ArrayForEach(other, list)
            if (ogs_sbi_json_is_equal(other, item)) is_there = true;
        if (!is_there)
            cJSON_AddItemToArray(list, cJSON_Duplicate(item, true));
    }
}

static cJSON *without_empty_lists(cJSON *area)
{
    cJSON *list = area->child;

    while (list) {
        cJSON *next = list->next;

        if (!cJSON_GetArraySize(list))
            cJSON_Delete(cJSON_DetachItemViaPointer(area, list));
        list = next;
    }

    if (!area->child) {
        cJSON_Delete(area);
        return NULL;
    }

    return area;
}

cJSON *nef_area_filter(
        const cJSON *area, nef_area_accept_f accept, const void *data)
{
    cJSON *result = cJSON_CreateObject();
    cJSON *cells = NULL, *tais = NULL;
    const cJSON *item = NULL;

    ogs_assert(result);
    cells = cJSON_AddArrayToObject(result, "ncgiList");
    tais = cJSON_AddArrayToObject(result, "taiList");

    cJSON_ArrayForEach(item,
            cJSON_GetObjectItemCaseSensitive(area, "ncgiList"))
        if (accept(cJSON_GetObjectItemCaseSensitive(item, "tai"), data))
            cJSON_AddItemToArray(cells, cJSON_Duplicate(item, true));
    cJSON_ArrayForEach(item, cJSON_GetObjectItemCaseSensitive(area, "taiList"))
        if (accept(item, data))
            cJSON_AddItemToArray(tais, cJSON_Duplicate(item, true));

    return without_empty_lists(result);
}

static bool cell_is_in(const cJSON *ncgi, const cJSON *area);
static bool tai_is_in(const cJSON *tai, const cJSON *area, bool any_cell);

cJSON *nef_area_subtract(const cJSON *area, const cJSON *part)
{
    cJSON *result = cJSON_CreateObject();
    cJSON *cells = NULL, *tais = NULL;
    const cJSON *item = NULL, *ncgi = NULL;

    ogs_assert(result);
    cells = cJSON_AddArrayToObject(result, "ncgiList");
    tais = cJSON_AddArrayToObject(result, "taiList");

    cJSON_ArrayForEach(item,
            cJSON_GetObjectItemCaseSensitive(area, "ncgiList")) {
        const cJSON *tai = cJSON_GetObjectItemCaseSensitive(item, "tai");
        cJSON *left = NULL, *list = NULL;

        if (tai_is_in(tai, part, false)) continue;
        left = cJSON_CreateObject();
        ogs_assert(left);
        cJSON_AddItemToObject(left, "tai", cJSON_Duplicate(tai, true));
        list = cJSON_AddArrayToObject(left, "cellList");
        cJSON_ArrayForEach(ncgi,
                cJSON_GetObjectItemCaseSensitive(item, "cellList"))
            if (!cell_is_in(ncgi, part))
                cJSON_AddItemToArray(list, cJSON_Duplicate(ncgi, true));
        if (list->child)
            cJSON_AddItemToArray(cells, left);
        else
            cJSON_Delete(left);
    }
    /* of a tracking area of which only some cells are left out there is no list */
    cJSON_ArrayForEach(item, cJSON_GetObjectItemCaseSensitive(area, "taiList"))
        if (!tai_is_in(item, part, true))
            cJSON_AddItemToArray(tais, cJSON_Duplicate(item, true));

    return without_empty_lists(result);
}

static bool cell_is_in(const cJSON *ncgi, const cJSON *area)
{
    const char *id = nef_json_string(ncgi, "nrCellId");
    const cJSON *item = NULL, *cell = NULL;

    cJSON_ArrayForEach(item, cJSON_GetObjectItemCaseSensitive(area, "ncgiList"))
        cJSON_ArrayForEach(cell,
                cJSON_GetObjectItemCaseSensitive(item, "cellList")) {
            const char *other = nef_json_string(cell, "nrCellId");

            if (id && other && !ogs_strcasecmp(id, other) && ogs_sbi_json_is_equal(
                        cJSON_GetObjectItemCaseSensitive(ncgi, "plmnId"),
                        cJSON_GetObjectItemCaseSensitive(cell, "plmnId")))
                return true;
        }

    return false;
}

/* any_cell: also if only cells of it are there */
static bool tai_is_in(const cJSON *tai, const cJSON *area, bool any_cell)
{
    const cJSON *item = NULL;

    cJSON_ArrayForEach(item, cJSON_GetObjectItemCaseSensitive(area, "taiList"))
        if (nef_tai_is_equal(item, tai)) return true;
    if (any_cell)
        cJSON_ArrayForEach(item,
                cJSON_GetObjectItemCaseSensitive(area, "ncgiList"))
            if (nef_tai_is_equal(cJSON_GetObjectItemCaseSensitive(
                            item, "tai"), tai)) return true;

    return false;
}

int nef_area_count(const cJSON *area)
{
    return cJSON_GetArraySize(
                cJSON_GetObjectItemCaseSensitive(area, "ncgiList")) +
        cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(area, "taiList"));
}

/* The hexadecimal digits may be in upper or lower case. */
bool nef_tai_is_equal(const cJSON *a, const cJSON *b)
{
    const cJSON *plmn_a = cJSON_GetObjectItemCaseSensitive(a, "plmnId");
    const cJSON *plmn_b = cJSON_GetObjectItemCaseSensitive(b, "plmnId");
    const char *nid_a = nef_json_string(a, "nid");
    const char *nid_b = nef_json_string(b, "nid");
    const char *tac_a = nef_json_string(a, "tac");
    const char *tac_b = nef_json_string(b, "tac");

    return tac_a && tac_b && ogs_sbi_json_is_equal(plmn_a, plmn_b) &&
        !ogs_strcasecmp(nid_a ? nid_a : "", nid_b ? nid_b : "") &&
        !ogs_strcasecmp(tac_a, tac_b);
}
