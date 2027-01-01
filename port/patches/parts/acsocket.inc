/* Included by src/triforce/acsocket.c (its patch in port/patches). */
#include "triforce/amnet.h"

/* PC port: the socket with this number is gone without the game having
 * closed it (the port switched the link off, port/platform/triforce/
 * netlink.c). A request still open for it (an accept or connect whose owner
 * was deleted) keeps the number busy for ever: every call above answers -2
 * without reaching the board, and acPollResponse hands the old request's
 * answer to whoever gets the number next. Take that answer, which also
 * gives its channel back, and make the number usable again.
 *
 * The answer is usually not there yet: this runs in the frame the link goes
 * off, and the board answers the requests of the sockets it let go only on
 * its next retrace. The request's channel (one of the 64 of
 * src/triforce/amnet.c) is then given back here without it; the answer
 * that comes later finds no channel waiting for it and is dropped
 * (Net_HandleIrqImpl). Before, the channel stayed taken for ever: three
 * (the listener's accept, the connects to the cabinets that were not there)
 * each time a network game ended, and at the 21st entry in one run there
 * were none left for the link's select and receive (docs/port/soak.md). */
void mkgp2pc_acsock_forget(s32 s) {
    OSSemaphore* sem = &State.sem;
    AcSock* k = SOCK(s);

    if (k->id != 0) {
        acPollResponse(s);
    }
    if (k->id != 0) {
        NetChan_Free(k->id);
    }
    OSWaitSemaphore(sem);
    k->ready = 1;
    k->id = 0;
    k->cmd = 0;
    k->result = 0;
    memset(&k->addrOff, 0, 0x10);
    OSSignalSemaphore(sem);
}

/* PC port, for the control port's `slots` (port/platform/debug/control.c):
 * the socket numbers with a request still open, and the taken request
 * channels of the network library (src/triforce/amnet.c). Both must come back
 * to where they were at the title, however many network games were played
 * (port/tools/soak.py). */
extern u8 g_amNetChans[]; /* NetChan[64] of include/triforce/amnet_priv.h, which does not go with this file */
void mkgp2pc_acsock_busy(int* sockets, int* channels) {
    s32 i;
    *sockets = 0;
    *channels = 0;
    for (i = 0; i < 64; i++) {
        *sockets += State.sock[i].ready == 0 || State.sock[i].id != 0;
        const u8* c = g_amNetChans + i * 0x60; /* rx packet, tx packet (0x20 each), their flags at 2 */
        *channels += (c[2] | c[3] | c[0x22] | c[0x23]) != 0;
    }
}
