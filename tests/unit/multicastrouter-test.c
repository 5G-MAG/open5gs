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
 * The multicast routes and memberships of the UPF in N6, in a network namespace of the test with two TUN interfaces. It is skipped
 * where the namespace cannot be created.
 */

#define _GNU_SOURCE
#include <fcntl.h>
#include <sched.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <net/if.h>
#include <linux/if_tun.h>

#include "ogs-core.h"
#include "multicastrouter/multicastrouter.h"

#define SKIPPED 77
#define NUM_OF_CHANNEL 40       /* more than igmp_max_memberships, 20 */

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

static int open_tun(const char *name, const char *addr)
{
    int fd = open("/dev/net/tun", O_RDWR | O_NONBLOCK), control = socket(AF_INET, SOCK_DGRAM, 0);
    struct ifreq ifr;
    struct sockaddr_in *sin = (struct sockaddr_in *)&ifr.ifr_addr;

    memset(&ifr, 0, sizeof(ifr));
    ogs_cpystrn(ifr.ifr_name, name, sizeof(ifr.ifr_name));
    ifr.ifr_flags = IFF_TUN | IFF_NO_PI;
    if (fd < 0 || ioctl(fd, TUNSETIFF, &ifr) < 0)
        return -1;
    memset(sin, 0, sizeof(*sin));
    sin->sin_family = AF_INET;
    sin->sin_addr.s_addr = inet_addr(addr);
    ogs_assert(ioctl(control, SIOCSIFADDR, &ifr) == 0);
    sin->sin_addr.s_addr = inet_addr("255.255.255.0");
    ogs_assert(ioctl(control, SIOCSIFNETMASK, &ifr) == 0);
    ifr.ifr_flags = IFF_UP | IFF_RUNNING | IFF_MULTICAST;
    ogs_assert(ioctl(control, SIOCSIFFLAGS, &ifr) == 0);
    close(control);
    return fd;
}

static uint16_t checksum(const uint8_t *p, int len)
{
    uint32_t sum = 0;
    int i;

    for (i = 0; i < len; i += 2)
        sum += p[i] << 8 | p[i + 1];
    while (sum >> 16)
        sum = (sum & 0xffff) + (sum >> 16);
    return ~sum;
}

/* A UDP packet to \p group comes by the input interface: whether it goes out by the other one, once */
static bool is_routed(int input, int output, const char *source, in_addr_t group)
{
    uint8_t packet[28] = { 0x45, 0, 0, 28, 0, 0, 0, 0, 8, IPPROTO_UDP }, received[2000];
    in_addr_t from = inet_addr(source);
    int count = 0;
    ssize_t n;

    memcpy(packet + 12, &from, 4);
    memcpy(packet + 16, &group, 4);
    packet[25] = 8;
    *(uint16_t *)(packet + 10) = htobe16(checksum(packet, 20));
    ogs_assert(write(input, packet, sizeof(packet)) == sizeof(packet));
    ogs_msleep(5);
    while ((n = read(output, received, sizeof(received))) > 0)
        if (n == sizeof(packet) && !memcmp(received + 12, packet + 12, 8))
            count++;
    return count == 1;
}

static void test_many_channels(int input, int output)
{
    in_addr_t source = inet_addr("10.9.0.1"), group;
    int i, joined = 0, routed = 0;

    for (i = 0; i < NUM_OF_CHANNEL; i++) {
        group = htobe32(0xe8010100 + i);
        joined += multicastrouter_join(AF_INET, &source, &group) == OGS_OK;
    }
    CHECK(joined == NUM_OF_CHANNEL);
    for (i = 0; i < NUM_OF_CHANNEL; i++)
        routed += is_routed(input, output, "10.9.0.1", htobe32(0xe8010100 + i));
    CHECK(routed == NUM_OF_CHANNEL);
    CHECK(!is_routed(input, output, "10.9.0.3", htobe32(0xe8010100)));
    for (i = 0; i < NUM_OF_CHANNEL; i++) {
        group = htobe32(0xe8010100 + i);
        multicastrouter_leave(AF_INET, &source, &group);
    }
    CHECK(!is_routed(input, output, "10.9.0.1", htobe32(0xe8010100)));
}

/* A group from one source and from any, each with its users */
static void test_source_and_any_source(int input, int output)
{
    in_addr_t source = inet_addr("10.9.0.1"), group = inet_addr("239.1.1.1");

    CHECK(multicastrouter_join(AF_INET, NULL, &group) == OGS_OK);
    CHECK(multicastrouter_join(AF_INET, &source, &group) == OGS_OK);
    CHECK(multicastrouter_join(AF_INET, &source, &group) == OGS_OK);
    CHECK(is_routed(input, output, "10.9.0.1", group));
    CHECK(is_routed(input, output, "10.9.0.3", group));
    multicastrouter_leave(AF_INET, NULL, &group);
    multicastrouter_leave(AF_INET, &source, &group);
    CHECK(is_routed(input, output, "10.9.0.1", group));
    multicastrouter_leave(AF_INET, &source, &group);
    CHECK(!is_routed(input, output, "10.9.0.1", group));
}

int main(void)
{
    int input, output;

    if (unshare(CLONE_NEWUSER | CLONE_NEWNET) != 0 && unshare(CLONE_NEWNET) != 0)
        return SKIPPED;
    input = open_tun("mcin", "10.9.0.2");
    output = open_tun("mcout", "10.10.0.2");
    if (input < 0 || output < 0)
        return SKIPPED;

    ogs_core_initialize();
    ogs_log_set_domain_level(OGS_LOG_DOMAIN, OGS_LOG_FATAL);
    if (multicastrouter_init("mcin", "mcout") != OGS_OK)
        return SKIPPED;

    test_many_channels(input, output);
    test_source_and_any_source(input, output);

    multicastrouter_final();
    ogs_core_terminate();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
