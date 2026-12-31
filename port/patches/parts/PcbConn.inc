/* Included by src/game/PcbConn.cpp (its patch in port/patches). */

/* PC port: a length the game's messages never have (less than the 4-byte
 * header, which made the reader take the same message forever, or more than
 * the receive buffer holds, which it never gets to) means the stream has
 * lost its thread: from a broken or foreign peer over the internet. The
 * connection is cut as one that went silent (the game resets the link),
 * and what is left unread is dropped. */
static int TCPConn_FrameOk(TCPConn *conn, unsigned short *msgPtr)
{
    if (msgPtr[0] == 0 || (msgPtr[1] >= 4 && msgPtr[1] <= conn->bufferSize - 4)) {
        return 1;
    }
    mkgp2pc_netlink_bad_message(conn->channel, msgPtr[0], msgPtr[1], 0);
    conn->readPosition = conn->recvWritePosition;
    conn->state = PCBCONN_CUTTING;
    return 0;
}
