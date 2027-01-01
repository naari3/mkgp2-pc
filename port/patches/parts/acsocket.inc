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
