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

/* PC port: the receive side cuts a connection that brought nothing for 180
 * polls, one a frame: 3 seconds on the cabinet. A copy at full speed (F10/Tab,
 * hundreds of frames a second) gave the other cabinet less than half a second
 * to answer, less than a new connection takes to be made. With two copies
 * that started a few seconds apart (card readers, fixed numbers) the two
 * then cut each other's new connections in turn and never linked. So the
 * 180 polls must also have lasted 3 seconds: at 60 frames a second nothing
 * changes. The time the quiet began is kept by socket number. */
extern "C" unsigned mkgp2pc_netlink_ms(void);
static unsigned s_portQuietSince[256];
static int TCPConn_QuietTooLong(TCPConn *conn)
{
    unsigned now = mkgp2pc_netlink_ms();
    unsigned *since = &s_portQuietSince[(unsigned)conn->socket & 255];
    if (++conn->recvRetries <= 0) { /* the first poll without data */
        *since = now;
    }
    return conn->recvRetries >= 180 && now - *since >= 3000 - 100;
}
