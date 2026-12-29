#ifndef MULTICASTROUTER
#define MULTICASTROUTER

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Returned by multicastrouter_join() when the kernel has no multicast routing for the address family. */
#define MULTICASTROUTER_UNSUPPORTED (-2)

int multicastrouter_init(const char *interface_input, const char *interface_output);
void multicastrouter_final(void);

/*
 * Receives the group (IPv4: AF_INET, 4 octets; IPv6: AF_INET6, 16 octets, network order) on the input interface
 * and routes it to the output interface: joins the source specific channel (source, group), or the group for any
 * source if source is NULL, and adds the multicast route. Joining an already joined channel counts a user: the
 * channel is left when the same number of multicastrouter_leave() calls were made.
 * Returns OGS_OK, OGS_ERROR, or MULTICASTROUTER_UNSUPPORTED.
 */
int multicastrouter_join(int family, const void *source, const void *group);
void multicastrouter_leave(int family, const void *source, const void *group);

/*
 * The input interfaces. The interface of multicastrouter_init() is the first one, and the one of multicastrouter_join(); an interface that
 * a router receives from by its multicast routing protocol (PIM) is added with multicastrouter_input_add(), which returns its
 * identifier (-1 on error; the one of an interface that is known already comes back). The routes of such an interface are added with
 * multicastrouter_route(): the multicast route of the channel from that input to the output interface, without joining the group on the
 * link as a host does, as many users as calls of multicastrouter_unroute() leave it again.
 */
int multicastrouter_input_add(const char *interface);
bool multicastrouter_ready(void);
int multicastrouter_route(int input, int family, const void *source, const void *group);
void multicastrouter_unroute(int input, int family, const void *source, const void *group);

#ifdef __cplusplus
}
#endif

#endif /* MULTICASTROUTER */
