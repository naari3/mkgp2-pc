/* The TURN relay of the cabinet link (netrelay.c), for netmeet.c. Game's
 * thread only. Addresses and ports in network order. */
#ifndef MKGP2PC_NETRELAY_H
#define MKGP2PC_NETRELAY_H

#include <stdint.h>

struct sockaddr_in;

/* The relay server and its credentials; new ones start over. */
void mkgp2pc_relay_offer(const struct sockaddr_in* server, const char* user, const char* pass);
/* Every retrace while the link has its socket. `wanted`: this cabinet
 * should be reached through the relay. */
void mkgp2pc_relay_tick(uintptr_t socket_, int wanted, uint64_t now);
/* 1 and the address the others should aim at, once the relay gave one. */
int mkgp2pc_relay_address(uint32_t* host, uint16_t* port);
/* 1 while the server refused or did not answer (retried every 30 s). */
int mkgp2pc_relay_failed(void);
/* Another socket: everything known is void. */
void mkgp2pc_relay_reset(void);
/* 1 when the datagram went through the relay (or is held back until the
 * relay knows the destination), 0 when it must be sent directly. */
int mkgp2pc_relay_send(uintptr_t socket_, const uint8_t* d, int n, const struct sockaddr_in* to);
/* A datagram that arrived at the socket. 0: not the relay's; 1: the
 * relay's own; 2: a peer's datagram that came through the relay, now in
 * d[0..*n) with its sender in *from. */
int mkgp2pc_relay_input(uint8_t* d, int* n, struct sockaddr_in* from, uint64_t now);
/* Bytes sent to and received from the relay so far, framing included. */
void mkgp2pc_relay_traffic(uint64_t* out, uint64_t* in);

#endif
