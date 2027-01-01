/* Included by src/game/clFlowTitle.cpp (its patch in port/patches). */

/* PC port: network versus on demand (port/platform/triforce/linkflow.c). */
#include "game/Backup.h"
#include "game/types/BackupData.h"
#include "game/TCPConn.h"
extern int g_globalTimer;
/* What the link objects of the last network game left behind. The port
 * switches the link off in the attract loop, which takes every socket away
 * under them; the arcade program never loses its sockets that way. Two
 * things then survive PCBComm_Shutdown and reach the new objects:
 *  - the listener's socket number. Its destructor leaves the socket open for
 *    the next listener when it was waiting for a connection (the number goes
 *    through the backup record, PcbListener's constructor takes it from
 *    there). Here that socket is gone, and the number is soon given to a new
 *    socket, which the new listener then closes as its own;
 *  - requests that were never answered for (the listener's accept): the
 *    socket library keeps such a socket number busy, so every call for a new
 *    socket with that number fails unseen, and a connection reads the old
 *    request's answer as the answer to its connect.
 * Seen as: one cabinet connects, the other never tries again, and the entry
 * screen ends in the arcade program's link error screen. */
void mkgp2pc_link_forget_old(void) {
    int s;
    if (g_backupData.listenSocket != -1 && !mkgp2pc_netlink_socket_open(g_backupData.listenSocket)) {
        g_backupData.listenSocket = -1;
        Backup_PublishShadowCopy_Inline();
    }
    for (s = 1; s < 64; s++) {
        if (!mkgp2pc_netlink_socket_open(s)) mkgp2pc_acsock_forget(s);
    }
}
/* The PCB ID the test menu set, while a network game runs under the number
 * the port took for it; 0 when none does. */
static signed char s_ownCabinet;

/* The game's link objects start again as they do around the test menu
 * (ServiceMenu), with the cabinet number now in the settings. */
static void PortRestartLinkObjects(void) {
    PCBComm_Shutdown();
    mkgp2pc_link_forget_old();
    {
        /* The parts of the network board's buffer were dealt out at power-on,
         * by the number this cabinet had then: with a new number one other
         * cabinet has none, its messages lie at the buffer's start, and the
         * camera's pictures come in over them. Dealt out anew; the time in
         * which a connection may fail at power-on does not start again. */
        int timer = g_globalTimer;
        FreeMediaBuffers();
        TCPConn_InitBuffers();
        g_globalTimer = timer;
    }
    PCBComm_Init();
}

/* The link is switched on, a free cabinet number goes where the test menu
 * keeps the PCB ID, and the game's link objects start again. 0: no number
 * was free; -1: the number is still being claimed (linkflow.c), ask again
 * next frame. The number is for this game only: PortEndNetwork puts the
 * test menu's back. */
static int PortStartNetwork(void) {
    int id = mkgp2pc_linkflow_begin(0);
    if (id < 0) return -1;
    if (id != 0 && s_ownCabinet == 0) s_ownCabinet = g_backupData.options.cabinet;
    while (id > 0) {
        g_backupData.options.cabinet = (signed char)id;
        PcbIdToIpAndModify(0);
        if (mkgp2pc_netlink_address_ok()) break;
        id = mkgp2pc_linkflow_begin(id);
    }
    if (id <= 0) return 0;
    PortRestartLinkObjects();
    return 1;
}

/* Back in the attract loop after a network game, the link asleep again
 * (port/tools/settings_check.py netcab, vsbonus):
 *  - the PCB ID of the test menu again, in the board's address and in the
 *    saved settings. Without this the number of the network game stayed,
 *    was saved with the next record and read at the next start: GAME
 *    OPTIONS then showed that PCB ID and left VS BONUS out;
 *  - the game's link objects start again, as at power-on with the link
 *    asleep. Without this they kept what they last heard from the other
 *    cabinets: when the winner of a versus race played on with VS BONUS,
 *    the other copy saw it still entering a versus game (PcbSync_AnyPeerConfirmed),
 *    went to its versus screen (FLOW_FIGURE_BT) and, the link being off,
 *    into the link error screen, which waits for the test button. */
static void PortEndNetwork(void) {
    if (s_ownCabinet == 0) return;
    if (g_backupData.options.cabinet != s_ownCabinet) {
        g_backupData.options.cabinet = s_ownCabinet;
        PcbIdToIpAndModify(0);
        Backup_PublishShadowCopy_Inline();
    }
    s_ownCabinet = 0;
    PortRestartLinkObjects();
}
/* 1: on alone, as the arcade program does with no cabinet connected.
 * 2: network versus, the entry screen. 0: not decided yet. */
static void PortApplyChoice(clFlowTitle *self, int choice) {
    int network = choice == 2 ? PortStartNetwork() : 0;
    if (network < 0) return; /* still claiming: mkgp2pc_linkflow_choosing() brings us back */
    if (network) {
        SetSyncTarget(7);
        SetLocalPcbRole(1);
        self->next = 7;
    } else if (choice != 0) {
        g_gameMode = 0;
        SetTimerModeEnabled(0);
        self->next = 9;
    }
}
