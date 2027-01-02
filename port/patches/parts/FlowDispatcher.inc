/* Included by src/game/FlowDispatcher.cpp (its patch in port/patches). */

#include "game/clGame.h"
#include "game/CreditMgr.h"
#include "game/sprite/Sprite.h"
#include "dolphin/dvd.h"
/* PC port: the developers' set-up page also offers courses that have no
 * data: stage 0 ("TEST") names no collision file, and DN stadium long at
 * the fourth time zone names one that is not on the disc. The course loader
 * does not look at the result and Collision_RegisterSpecialFaces reads
 * through the null pointer. Such a race is not started either
 * (PortRaceFlow). */
static const char *MissingCourseFile()
{
    const char *names[2];
    names[0] = GetCollisionFilename();
    names[1] = GetCourseModelFilename();
    for (int i = 0; i < 2; ++i) {
        if (names[i] == 0 || names[i][0] == 0) {
            return i == 0 ? "(no collision file named)" : "(no model file named)";
        }
        if (DVDConvertPathToEntrynum(names[i]) < 0) {
            return names[i];
        }
    }
    return 0;
}

/* PC port: the test menu ends by starting the machine anew, so it leaves
 * the cabinet link shut down and its buffers freed. Here the menu of the
 * port and the control port also lead out of it; without the buffers the
 * next network game would connect and never send or take a byte. */
static void PortTestMenuLink(int currentIndex, int index) {
    if (currentIndex == MKGP2PC_FLOW_TEST) {
        mkgp2pc_link_forget_old();
        TCPConn_InitBuffers();
        PCBComm_Init();
        /* The menu's destructor also starts a sprite preload list
         * (SpriteSystem_EnsureInit, for the start that follows on the
         * cabinet) and its constructor stops the counting of coins
         * (g_testModeActive). With the list kept no sprite gives its
         * resources back: the attract loop after it filled the game's heap
         * within a minute, and TEXLoadPalette_Retry waited for room for
         * ever (parts-sales screen, 2027-01-02). Nothing is on the list
         * yet: the menu's sprite was deleted before it began. */
        SpriteSystem_ReleaseResources();
        g_testModeActive = 0;
    }
    if (index == MKGP2PC_FLOW_TEST) {
        /* it makes its own */
        PCBComm_Shutdown();
        FreeMediaBuffers();
        mkgp2pc_link_forget_old();
    }
}

/* PC port: a race flow (entry 4) needs the player's kart slot and class set
 * up. The selection-screen flow clears them when it begins, and the
 * developers' scene list offers "GameMain" all the same (an entry hidden on
 * the cabinet): the kart's constructor then reads a table with index -1.
 * Asked here, after the flow that is left has been deleted: the developers'
 * set-up page writes the race's settings in its destructor. The normal flow
 * (entry 3) is started instead. */
static int PortRaceFlow(int currentIndex, int index) {
    if (index == MKGP2PC_FLOW_RACE) {
        mkgp2pc_nav_play_linked(g_gameMode == 2);
        int character = GetKartSlotCharId(GetKartStartSlot(GetMyCabinetIndex()));
        /* VSMode_Init builds the kart slots from the peer records after the
         * selection flow has finished. A developer jump has no such grid. */
        bool versusGridPending = currentIndex == MKGP2PC_FLOW_MENU &&
                                 g_gameMode == 2 && mkgp2pc_nav_current_scene() == MKGP2PC_SCENE_DONE;
        if ((!versusGridPending && (character < 0 || character >= 13)) || g_ccClass < 0 || g_ccClass >= 3) {
            mkgp2pc_nav_refused(index, character, g_ccClass);
            index = 3;
        }
        if (index == MKGP2PC_FLOW_RACE) {
            const char *missing = MissingCourseFile();
            if (missing) {
                mkgp2pc_nav_refused_course(index, g_cupId, missing);
                index = 3;
            }
        }
    }
    return index;
}

/* PC port: the port's menu goes from the results to a selection screen. The
 * game's own way there is the continue screen, which counts the race and
 * forgets its title when the player says yes (RsContinue00.cpp). Without that
 * the next race's title was taken as decided already, and the titles for
 * races in a row and the computer karts of a later race (g_raceCounter) saw the next
 * race as the first. Once the continue is chosen, the game has done it. */
#include "game/RankLogInline.h"
static void PortFinishRound(int currentIndex, int entry) {
    if (currentIndex == MKGP2PC_FLOW_RESULT && entry > MKGP2PC_ENTRY_TITLE && !g_continueChosen) {
        if (g_gameMode == GAMEMODE_GP) {
            ++g_raceCounter;
        }
        RankLog_FinishRound();
    }
}
