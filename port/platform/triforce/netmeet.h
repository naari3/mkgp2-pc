/* Finding the other cabinets by a room name (netmeet.c), for netlink.c. */
#ifndef MKGP2PC_NETMEET_H
#define MKGP2PC_NETMEET_H

#include <stdint.h>

/* 1: MKGP2PC_LINK_ROOM and MKGP2PC_LINK_SERVER are set. */
int mkgp2pc_meet_on(void);
/* At boot: the cabinet number the room's server gives, 0 none. `wanted`
 * (1-4, 0 any) is given when nobody in the room has it, else the first
 * free one. Waits for the answer, five seconds at most (twice). */
int mkgp2pc_meet_boot_id(int wanted);
/* The number it gave last, 0 none. */
int mkgp2pc_meet_given(void);
/* Every retrace. `socket_` is this cabinet's UDP socket, `index` its number
 * minus one or -1 while it has none. Asks the STUN server through the
 * socket and hands the room's members to mkgp2pc_netlink_room_peer(). */
void mkgp2pc_meet_tick(uintptr_t socket_, int index, uint64_t now);
/* A datagram that arrived at the socket: 1 when it was a STUN answer or
 * the relay's own. A peer's datagram that came through the relay is
 * unwrapped in place (d, *n, the sender in *from: a struct sockaddr_in)
 * and gives 0, as every other one. */
int mkgp2pc_meet_datagram(uint8_t* d, int* n, void* from);
/* Instead of sendto() to another cabinet: 1 when the relay took the
 * datagram, 0 when it must go directly. */
int mkgp2pc_meet_send(uintptr_t socket_, const uint8_t* d, int n, const void* to);
/* With a room: 0 for a sender (address in network order) that is neither a
 * member of the room nor on this PC or LAN. Without a room always 1. */
int mkgp2pc_meet_allows(uint32_t host);
/* A datagram from a member of the room came (netlink.c, after meet_allows). */
void mkgp2pc_meet_heard(uint32_t host, uint64_t now);

/* What the room looks like, for the game's screens; *others: the other
 * members the server listed last. */
enum { MEET_OFF, MEET_ASKING, MEET_OK, MEET_NO_SERVER, MEET_FULL, MEET_REFUSED, MEET_NO_STUN };
int mkgp2pc_meet_state(int* others);

/* In netlink.c: cabinet `index` is at this address (network order). */
void mkgp2pc_netlink_room_peer(int index, uint32_t host, uint16_t port);

#endif
