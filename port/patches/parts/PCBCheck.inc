/* Included by src/game/PCBCheck.cpp (its patch in port/patches). */

/* A float a peer's state or race frame may hold: a number, and not one so
 * large that the code converting it to an index or a fixed-point value
 * goes past its tables (courses are a few thousand units across). */
static int PCBCheck_FloatOk(float v)
{
    return v == v && v > -1.0e6f && v < 1.0e6f;
}

static int PCBCheck_ItemOk(int item)
{
    return item >= -1 && item < ITEM_COUNT;
}

/* The numbers in a message that the game uses as indexes or that its own
 * senders keep within a range: a value no copy of the game sends is not
 * taken (it went past a table, voice, grid slot or vote count). */
static int PCBCheck_ValuesOk(unsigned short type, const unsigned char *payload)
{
    switch (type) {
    case PCBMSG_BROADCAST: {
        PcbBroadcast b;
        memcpy(&b, payload, sizeof(b));
        /* Its character, course and class are checked where they are
         * counted: before a cabinet chooses, its course is 127. */
        return PCBCheck_FloatOk(b.info.value) && PCBCheck_FloatOk(b.steering) && PCBCheck_FloatOk(b.accelerator) &&
               PCBCheck_FloatOk(b.brake);
    }
    case PCBMSG_RACE_FRAME: {
        CommRingEntry e;
        memcpy(&e, payload, sizeof(e));
        for (int k = 0; k < 4; ++k) {
            CommKartSlot *kart = &e.karts[k];
            if (!PCBCheck_FloatOk(kart->steer) || !PCBCheck_FloatOk(kart->accel) || !PCBCheck_FloatOk(kart->brake) ||
                !PCBCheck_FloatOk(kart->pos[0]) || !PCBCheck_FloatOk(kart->pos[1]) || !PCBCheck_FloatOk(kart->pos[2]) ||
                !PCBCheck_FloatOk(kart->yaw)) {
                /* The roulette slot and result are checked in ItemSelect: in
                 * some karts' entries the game sends other bytes there. */
                return 0;
            }
        }
        for (int k = 0; k < 2; ++k) {
            CommCpuSlot *cpu = &e.cpus[k];
            if (!PCBCheck_FloatOk(cpu->pos[0]) || !PCBCheck_FloatOk(cpu->pos[1]) || !PCBCheck_FloatOk(cpu->pos[2]) ||
                !PCBCheck_FloatOk(cpu->yaw) || !PCBCheck_FloatOk(cpu->matrixYaw) || !PCBCheck_ItemOk(cpu->grantedItem)) {
                return 0;
            }
        }
        return PCBCheck_FloatOk(e.timeRemaining);
    }
    case PCBMSG_HOST_SNAPSHOT: {
        PcbSyncSnapshot n;
        memcpy(&n, payload, sizeof(n));
        if (n.choice.bytes.cc >= CCCLASS_COUNT || !PCBCheck_ItemOk(n.commonItem) || n.voiceId < -1 || n.voiceId >= 642) {
            return 0;
        }
        for (int k = 0; k < LINK_PCBS; ++k) {
            if (n.position[k] < 0 || n.position[k] >= LINK_PCBS) return 0;
        }
        for (int k = 0; k < 2; ++k) {
            if (n.randomCharacter[k] < 0 || n.randomCharacter[k] >= CHARA_COUNT) return 0;
        }
        return 1;
    }
    case PCBMSG_SYNC_TABLE: {
        PcbSyncTable t;
        memcpy(&t, payload, sizeof(t));
        for (int k = 0; k < LINK_PCBS; ++k) {
            if (!PCBCheck_FloatOk(t.timers[k])) return 0;
        }
        return 1;
    }
    default:
        return 1;
    }
}

/* PC port: the console trusted the other cabinets, on their own cable. Over
 * the internet a message may come from a broken or foreign program: each
 * kind is taken only with the length the game sends it with (the copies
 * below take that many bytes whatever came), a display block only for a
 * place inside the display context, and the numbers PCBCheck_ValuesOk
 * knows only within what the game sends. A message that is not right is left
 * out, and logged (mkgp2pc_netlink_bad_message, docs/port/census.md 88). */
static int PCBCheck_MessageOk(int i, unsigned short type, unsigned short length, const unsigned char *payload)
{
    unsigned int want;
    int why = 0;
    switch (type) {
    case PCBMSG_BROADCAST: want = sizeof(PcbBroadcast); break;
    case PCBMSG_RACE_FRAME: want = sizeof(CommRingEntry); break;
    case PCBMSG_DISPLAY_BLOCK: want = sizeof(PcbBlockMessage); break;
    case PCBMSG_HOST_SNAPSHOT: want = sizeof(PcbSyncSnapshot); break;
    case PCBMSG_SYNC_TABLE: want = sizeof(PcbSyncTable); break;
    case PCBMSG_CARD: want = sizeof(CardRow); break;
    default: return 1; /* the loop below does nothing with it */
    }
    if (length != want) {
        why = 1;
    } else if (type == PCBMSG_DISPLAY_BLOCK) {
        int index;
        memcpy(&index, payload, sizeof(index));
        if (index < 0 || index >= 0x8000 / 0x200) {
            why = 2;
        }
    } else if (!PCBCheck_ValuesOk(type, payload)) {
        why = 3;
    }
    if (why == 0) {
        return 1;
    }
    mkgp2pc_netlink_bad_message(i + 1, type, length, why);
    return 0;
}

/* MKGP2PC_LINK_STAY=1: cabinet i left the play (netlink.c, "a cabinet that
 * leaves"). Both its connections are shut and nothing is sent to it or
 * taken from it any more; its slot keeps what it last said (its role, its
 * choices), so that its kart stays in the play and is counted as before.
 * The link's end (PCBComm_Shutdown, the reset after a link error) finds
 * nothing of it left to close. */
static void PCBCheck_PortGone(int i)
{
    PcbLinkSlot *slot = &g_pcbLinkSlots[i];
    if (slot->primary != 0) slot->primary->Close();
    if (slot->secondary != 0) slot->secondary->Close();
    slot->primary = 0;
    slot->secondary = 0;
    slot->flags.byte.recvUp = 0;
    slot->flags.byte.sendUp = 0;
    slot->timeout = 0;
    slot->flags.byte.received = 1;
}
