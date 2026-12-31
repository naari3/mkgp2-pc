/* Included by src/triforce/acsocket.c (its patch in port/patches). */

/* PC port: the socket with this number is gone without the game having
 * closed it (the port switched the link off, port/platform/triforce/
 * netlink.c). A request still open for it (an accept or connect whose owner
 * was deleted) keeps the number busy for ever: every call above answers -2
 * without reaching the board, and acPollResponse hands the old request's
 * answer to whoever gets the number next. Take that answer, which also
 * gives its channel back, and make the number usable again. */
void mkgp2pc_acsock_forget(s32 s) {
    OSSemaphore* sem = &State.sem;
    AcSock* k = SOCK(s);

    if (k->id != 0) {
        acPollResponse(s);
    }
    OSWaitSemaphore(sem);
    k->ready = 1;
    k->id = 0;
    k->cmd = 0;
    k->result = 0;
    memset(&k->addrOff, 0, 0x10);
    OSSignalSemaphore(sem);
}
