/* Included by src/game/clFlow.cpp (its patch in port/patches). */
#include "game/CardRwResult.h"
#include "game/RankLog.h"
#include "game/RoundResult.h"
#include "game/types/clRankLog.h"
extern "C" {
extern unsigned char g_cardInReader, g_cardInsertBusy, g_cardFaceSkipHeader;
extern unsigned char g_resultsPrintPending, g_namePrintPending, g_namePrintWaitWrite;
extern int g_cardUnpackStatus, g_cardRwSubState, g_resultsPrintStep, g_namePrintStep, g_cardFacePartAtSave;
}

/* PC port: on the cabinet every play ends in the game over screen, and
 * clGameOver's destructor makes the machine ready for the next player. The
 * port's menu goes to the title from anywhere. What was left behind then:
 *  - the card session and the reader's "still waiting for a card": the next
 *    player's card was never asked for. The reset keeps that flag while a card
 *    is in the unit, so it is cleared here;
 *  - the card itself: the result screens give it back, a play that is left
 *    did not, and the next play went on with it unasked, as the same player.
 *    The unit lets go of it here, and the printing still to be done on it
 *    is forgotten. It holds what was last written on it;
 *  - the races played in a row and the results before: the next play's first
 *    race was taken for a later one by the titles and by the 150cc coin bonus.
 * After a play that came to its end all of this is so already. */
static void PortForgetPlay() {
    CardSession_Reset();
    g_cardInsertWaiting = 0;
    g_cardInsertBusy = 0;
    if (g_cardInReader) {
        mkgp2pc_card_give_back();
        g_cardInReader = 0;
        g_cardUnpackStatus = CARDREAD_NONE;
        g_cardRwSubState = CARDRWSUB_EJECTED;
    }
    g_resultsPrintPending = 0;
    g_resultsPrintStep = -1;
    g_namePrintPending = 0;
    g_namePrintStep = -1;
    g_namePrintWaitWrite = 0;
    g_cardFaceSkipHeader = 0;
    g_cardFacePartAtSave = CARDFACE_FULL;
    bool mine = teSingleton<clRankLog>::GetInstance() == 0;
    TitleTracker_GetOrCreateSingleton()->Reset();
    if (mine) {
        teSingleton<clRankLog>::DeleteInstance();
    }
    g_pendingEnding = -1;
    g_cc150RaceCount = 0;
    SetKartVariant(0);
    g_gameMode = GAMEMODE_GP;
}
