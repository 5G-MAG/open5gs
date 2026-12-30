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

#include "intended-area.h"

#include <math.h>

/* A polygon of 15 points is the longest one */
#define MAX_POLYGON_LEN 91
#define ELLIPSOID_POINT_LEN 6

typedef struct bit_string_s {
    uint8_t octets[MAX_POLYGON_LEN + 2];
    int num_of_bit;
} bit_string_t;

static void put_bits(bit_string_t *s, uint32_t value, int num_of_bit);
static void put_octet_string(bit_string_t *s, const bit_string_t *content);
static void put_ellipsoid_point(bit_string_t *s, const cJSON *point);
static double number(const cJSON *json, const char *name);

/*
 * TS 38.413 V19.4.0 clause 9.3.1.273: “Includes the areaCoordinates contained in the IntendedServiceAreaInfo IE as defined in TS 38.331 [18]”
 *
 * TS 38.331 V19.5.0 clause 6.3.1 has a polygon, or a circle with a radius in steps of 50 m, in the unaligned PER:
 *
 *   areaCoordinates-r19 CHOICE {
 *       polygonArea-r19 OCTET STRING,
 *       circleArea-r19 SEQUENCE { center-r19 ReferenceLocation-r17, radius-r19 INTEGER (0..65535) }
 *   }
 *
 * The octet strings have a Polygon and an Ellipsoid-Point of TS 37.355.
 *
 * [Implementation-defined] Jaime (UPV): the other shapes of an AF are the circle that has them inside: an ellipse, that of its
 * semi-major axis, and an arc, that of its outer radius. The radius is rounded up, and a point has the smallest one.
 */
cJSON *nef_intended_area_from_geographic(const cJSON *area)
{
#define RADIUS_STEP 50
#define MAX_RADIUS 65535
    const cJSON *points = cJSON_GetObjectItemCaseSensitive(area, "pointList");
    const cJSON *point = NULL;
    bit_string_t s, content;
    char encoded[2 * sizeof(s.octets)];
    double radius;

    memset(&s, 0, sizeof(s));
    memset(&content, 0, sizeof(content));

    if (points) {
        put_bits(&s, 0, 1);
        /* SEQUENCE (SIZE (3..15)) */
        put_bits(&content, cJSON_GetArraySize(points) - 3, 4);
        cJSON_ArrayForEach(point, points)
            put_ellipsoid_point(&content, point);
        put_octet_string(&s, &content);
    } else {
        radius = number(area, "uncertainty") +
            number(cJSON_GetObjectItemCaseSensitive(
                        area, "uncertaintyEllipse"), "semiMajor") +
            number(area, "innerRadius") + number(area, "uncertaintyRadius");
        radius = ogs_max(1.0, ogs_min(MAX_RADIUS, ceil(radius / RADIUS_STEP)));
        put_bits(&s, 1, 1);
        put_ellipsoid_point(&content,
                cJSON_GetObjectItemCaseSensitive(area, "point"));
        put_octet_string(&s, &content);
        put_bits(&s, radius, 16);
    }

    ogs_assert(ogs_base64_encode_from_buffer(encoded, sizeof(encoded),
                s.octets, (s.num_of_bit + 7) / 8) > 0);

    return cJSON_CreateString(encoded);
}

static void put_bits(bit_string_t *s, uint32_t value, int num_of_bit)
{
    int i;

    ogs_assert(s->num_of_bit + num_of_bit <= (int)sizeof(s->octets) * 8);
    for (i = num_of_bit - 1; i >= 0; i--, s->num_of_bit++)
        if ((value >> i) & 1)
            s->octets[s->num_of_bit / 8] |= 0x80 >> (s->num_of_bit % 8);
}

/* Shorter than 128 octets: one octet with the length */
static void put_octet_string(bit_string_t *s, const bit_string_t *content)
{
    int i, len = (content->num_of_bit + 7) / 8;

    ogs_assert(len < 128);
    put_bits(s, len, 8);
    for (i = 0; i < len; i++)
        put_bits(s, content->octets[i], 8);
}

/*
 * TS 23.032 V19.0.0 clause 6.1: “The latitude is coded with 24 bits: 1 bit of sign and a number between 0 and 223-1 coded in binary on 23 bits.” (2^23-1). 90 degrees, and the 180 of the longitude, are 2^23.
 * TS 37.355 V19.3.0 clause 6.4.1: “degreesLongitude INTEGER (-8388608..8388607) -- 24 bit field”
 * The PER writes the difference with the lower bound of an INTEGER, that is, not in 2's complement.
 */
static void put_ellipsoid_point(bit_string_t *s, const cJSON *point)
{
#define SCALE (1 << 23)
    double lat = number(point, "lat"), lon = number(point, "lon");
    double n = ogs_min(SCALE - 1, floor(fabs(lat) / 90 * SCALE));
    double e = ogs_min(SCALE - 1, floor(lon / 180 * SCALE));

    put_bits(s, lat < 0, 1);
    put_bits(s, n, 23);
    put_bits(s, (int32_t)e + SCALE, 24);
}

static double number(const cJSON *json, const char *name)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(json, name);

    return cJSON_IsNumber(item) ? item->valuedouble : 0;
}
