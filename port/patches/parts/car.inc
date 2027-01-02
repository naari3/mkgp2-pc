/* PC port, included at the end of src/game/car.cpp: an item hit that the
 * kart's own cabinet reported is started on this cabinet's copy of the kart
 * (MKGP2PC_LINK_HITS=owner, "Hits decided by the kart's cabinet" in
 * port/platform/triforce/netlink.c). The item is made up from its id and the
 * kart's place, as the game itself does for an item it turns into another
 * (ItemEffectTable::SelectAndDispatch), and cleared first, as the game does
 * where it makes up a hit (clCarObject's kart-to-kart hits, the klaxon).
 *
 * The item's place and motion are not known here: the hit comes in a
 * little in front of the kart (8 units along its nose) and moves back
 * against it. Not at the kart's very place: clCarObject::ApplyImpact divides
 * by the distance, and ItemStateBlock's Projectile and Explosion normalize
 * the item's velocity; at distance 0, or with the stack's leftovers, the
 * kart's velocity and place became NaN (seen in a linked race of four on a
 * bad link: the host's frames then carried NaN, the others left them out and
 * one copy's race stood still). */
extern "C" int mkgp2pc_car_replay_hit(void *car, int id) {
    clCarObject *o = (clCarObject *)car;
    ItemObject msg;
    float *m = o->GetTransformMatrix();
    float nose[3] = {m[8], m[9], m[10]};
    float len = sqrtf(nose[0] * nose[0] + nose[1] * nose[1] + nose[2] * nose[2]);
    if (!(len > 1e-3f)) {
        nose[0] = 0.0f, nose[1] = 0.0f, nose[2] = 1.0f, len = 1.0f;
    }
    memset(&msg, 0, sizeof(msg));
    msg.kind = id;
    msg.position.x = m[12] + 8.0f * nose[0] / len;
    msg.position.y = m[13] + 8.0f * nose[1] / len;
    msg.position.z = m[14] + 8.0f * nose[2] / len;
    msg.velocity.x = -nose[0] / len;
    msg.velocity.y = -nose[1] / len;
    msg.velocity.z = -nose[2] / len;
    /* The kart's cabinet found the hit after its own refusals, the shields
     * among them (ItemEffectBus::MarkItemStruck): a shield that this copy
     * holds, where the kart may be drifting a little earlier or later, does
     * not stop it here (seen: a kart hit six times on its own screen and
     * five times and once shielded on the three others). */
    o->GetDriver()->itemBus->ClearMask(ITEMFX_SHIELD | ITEMFX_HANSYA_SHIELD);
    return o->ApplyIncomingItem(&msg, -1);
}

/* MKGP2PC_LINK_HITS=owner, a hit credited to the kart that threw the item,
 * said by the cabinet of the kart it hit ("Who threw it" in netlink.c): what
 * the game does where an item reaches a kart it can hit (ItemObject::
 * CheckCollision, ApplyEffectToTarget): the thrower's joy pose, its
 * CHARAVOICE_HIT_RIVAL for a voiced item, and the hit in clRankLog. Only the
 * categories clRankLog::OnItemHitKart tells apart go over the link; three
 * bits: the category (0 any other, 1 thrown, 2 kart gear, 3 hammer) and
 * whether the item is voiced. */
extern "C" int mkgp2pc_car_credit_code(int thrower, int category, int kind) {
    clCarObject *t = thrower >= 0 && thrower < 4 ? g_carObjects[thrower] : 0;
    int code = category == ITEMCAT_THROW ? 1 : category == ITEMCAT_KART_GEAR ? 2 : category == ITEMCAT_HAMMER ? 3 : 0;
    if (t != 0 && t->audio->IsVoicedItem(kind) != 0) {
        code |= 4;
    }
    return code;
}

extern "C" void mkgp2pc_car_credit(int thrower, int victim, int code) {
    static const int categories[4] = {ITEMCAT_NONE, ITEMCAT_THROW, ITEMCAT_KART_GEAR, ITEMCAT_HAMMER};
    clCarObject *t = thrower >= 0 && thrower < 4 ? g_carObjects[thrower] : 0;
    clCarObject *v = victim >= 0 && victim < 4 ? g_carObjects[victim] : 0;
    if (t == 0 || (v == 0 && victim >= 0)) {
        return;
    }
    if (thrower != victim) { /* (victim -1: a CPU kart; Cheer does not look at its argument) */
        t->GetDriver()->Cheer(v != 0 ? v->GetDriver()->raceSlot : 0);
        if (code & 4) {
            t->audio->PlayVoice(CHARAVOICE_HIT_RIVAL);
        }
    }
    clRankLog *log = teSingleton<clRankLog>::GetInstance();
    if (log != 0) {
        log->OnItemHitKart(thrower, categories[code & 3]);
    }
}

/* MKGP2PC_LINK_HITS=owner, host: an item box that the cabinet driving kart
 * `kart` said its kart took, as clCarObject::Respond starts the roulette
 * ("Item boxes" in netlink.c). 1: started, or never will be (no kart, past
 * the goal); 0: the kart is not free for a roulette here yet. */
extern "C" int mkgp2pc_car_box_roulette(int kart) {
    clCarObject *o = kart >= 0 && kart < 4 ? g_carObjects[kart] : 0;
    if (o == 0 || o->itemSelect == 0 || o->GetDriver()->goalReached == 1) {
        return 1;
    }
    if (o->itemSelect->StartRouletteSpin(o->GetDriver(), 1, 0) < 0) {
        return 0;
    }
    clRankLog *stats = teSingleton<clRankLog>::GetInstance();
    if (stats != 0) {
        stats->OnBoxItem(kart, 0);
    }
    return 1;
}

#include "game/types/KartAnimId.h"

/* MKGP2PC_LINK_HITS=owner: why clCarObject::UseItem would refuse kart
 * `kart`'s item here, for the log line of a use said by its cabinet and not
 * made here ("Item uses" in netlink.c): 0 nothing found, 1 in an auto-run
 * zone, 2 items sealed, 3 damaged, 4 the driver takes no item now, 5 in a
 * hop's pose, 6 holding no item in its hands, 7 no item sound slot; bits
 * 8 and up: the driver's item id (KartDriver::UseItem). */
extern "C" int mkgp2pc_car_use_refusal(int kart) {
    clCarObject *o = kart >= 0 && kart < 4 ? g_carObjects[kart] : 0;
    if (o == 0) {
        return 0;
    }
    if (o->autoRun->HasZone() == 1) {
        return 1;
    }
    if (o->GetDriver()->itemBus->HasFlag(ITEMFX_ITEM_FUUIN) == 1) {
        return 2;
    }
    if (o->stateBlock->damage->IsActive() == 1) {
        return 3;
    }
    KartDriver *d = o->GetDriver();
    int item = (int)(d->currentItemId & 0x3FF) << 8;
    if (!d->CanReceiveItem(1)) {
        return 4 | item;
    }
    if (d->currentState == KARTANIM_JUMP || d->currentState == KARTANIM_ITEM_JUMP || d->currentState == KARTANIM_FART_JUMP ||
        d->currentState == KARTANIM_PICK_JUMP) {
        return 5 | item;
    }
    if (d->holdPose == HOLDPOSE_EMPTY) {
        return 6 | item;
    }
    if (d->currentISESlot == -1) {
        return 7 | item;
    }
    return item;
}
