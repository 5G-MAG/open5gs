/*
 * Unit test of the Create URR check of the MB-UPF on N4mb (src/upf/mbs-charging.c): the entry point is
 * upf_mbs_urr_check_create(), which the PFCP Session Establishment and Modification handlers call with the Create URR IEs of the request.
 * Self-contained (its own main): it runs on its own with `meson test upf-urr-rows`.
 *
 * Row of board 84 (card 857): the id is in the name of the test.
 */

#include <stdio.h>
#include <string.h>

#include "ogs-core.h"
#include "ogs-pfcp.h"
#include "context.h"
#include "mbs-charging.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

#define CHECK_INT(expected, actual) do { \
    long e_ = (long)(expected), a_ = (long)(actual); \
    checks++; \
    if (e_ != a_) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: expected %ld got %ld\n", __FILE__, __LINE__, e_, a_); \
    } \
} while (0)

/* A Create URR for volume measurement with the given reporting triggers (the three octets of the IE) and, for periodic reporting, a period */
static void create_urr(ogs_pfcp_tlv_create_urr_t *c, uint32_t triggers, uint32_t period)
{
    memset(c, 0, sizeof(*c));
    c->presence = 1;
    c->urr_id.presence = 1;
    c->urr_id.u32 = 1;
    c->measurement_method.presence = 1;
    c->measurement_method.u8 = OGS_PFCP_MEASUREMENT_METHOD_VOLUME;
    c->reporting_triggers.presence = 1;
    c->reporting_triggers.u24 = triggers;
    if (period) {
        c->measurement_period.presence = 1;
        c->measurement_period.u32 = period;
    }
}

static uint8_t check(uint32_t triggers, uint32_t period, uint16_t *off)
{
    static upf_mbs_sess_t sess;
    ogs_pfcp_tlv_create_urr_t c;

    memset(&sess, 0, sizeof(sess));
    create_urr(&c, triggers, period);
    *off = 0;
    return upf_mbs_urr_check_create(&sess, &c, 1, NULL, 0, off);
}

/*
 * TS 29.244 V19.6.0 clause 5.2.2.3.1: “An usage report triggered only due to the Dropped DL Traffic Threshold (DROTH) or Start of Traffic (START), or MAC Address Reporting (MACAR), or IP Multicast Join/Leave (IPMJL) shall not contain any measurement information, i.e. either the Volume/Duration Measurement set to zero or Volume/Duration Measurement IE is not present.”
 * TS 29.244 V19.6.0 Table 8.2.1-1: “Rejection in a response | 76 | Service not supported | This cause shall be returned when a PFCP entity receives a message requesting a feature or service that is not supported.”
 *
 * The MB-UPF never arms the triggers DROTH, START, MACAR and IPMJL on N4mb, so it never produces a usage report that only they trigger,
 * which is the way that the sentence about such a report holds for it: a Create URR that asks for any of them is refused with the cause
 * Service not supported, with the Reporting Triggers IE as the offending IE (the cause value is an implementation choice, the specification
 * is silent on the N4mb handling of these triggers), whereas the triggers that N4mb supports are accepted.
 */
static void test_150827b83cbe_the_triggers_of_a_report_without_measurement_are_not_armed(void)
{
    ogs_pfcp_reporting_triggers_t t;
    uint16_t off;
    int i;
    struct { const char *name; uint32_t triggers; } unsupported[4];

    memset(&t, 0, sizeof(t));
    t.dropped_dl_traffic_threshold = 1;
    unsupported[0].name = "DROTH";
    unsupported[0].triggers = (t.reptri_5 << 16) | (t.reptri_6 << 8) | t.reptri_7;
    memset(&t, 0, sizeof(t));
    t.start_of_traffic = 1;
    unsupported[1].name = "START";
    unsupported[1].triggers = (t.reptri_5 << 16) | (t.reptri_6 << 8) | t.reptri_7;
    memset(&t, 0, sizeof(t));
    t.mac_addresses_reporting = 1;
    unsupported[2].name = "MACAR";
    unsupported[2].triggers = (t.reptri_5 << 16) | (t.reptri_6 << 8) | t.reptri_7;
    memset(&t, 0, sizeof(t));
    t.ip_multicast_join_leave = 1;
    unsupported[3].name = "IPMJL";
    unsupported[3].triggers = (t.reptri_5 << 16) | (t.reptri_6 << 8) | t.reptri_7;

    for (i = 0; i < 4; i++) {
        /* the trigger alone, and next to periodic reporting (a usage report that is also due to another trigger is then not "only" due to it) */
        CHECK(unsupported[i].triggers != 0);
        CHECK_INT(OGS_PFCP_CAUSE_SERVICE_NOT_SUPPORTED, check(unsupported[i].triggers, 0, &off));
        CHECK_INT(OGS_PFCP_REPORTING_TRIGGERS_TYPE, off);
        CHECK_INT(OGS_PFCP_CAUSE_SERVICE_NOT_SUPPORTED, check(unsupported[i].triggers | 0x01 << 16, 60, &off));
        CHECK_INT(OGS_PFCP_REPORTING_TRIGGERS_TYPE, off);
    }

    /* the triggers that N4mb supports are accepted: periodic reporting with its period */
    memset(&t, 0, sizeof(t));
    t.periodic_reporting = 1;
    CHECK_INT(OGS_PFCP_CAUSE_REQUEST_ACCEPTED, check((t.reptri_5 << 16) | (t.reptri_6 << 8) | t.reptri_7, 60, &off));
}

int main(void)
{
    test_150827b83cbe_the_triggers_of_a_report_without_measurement_are_not_armed();

    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
