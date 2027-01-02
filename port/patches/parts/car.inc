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
    return o->ApplyIncomingItem(&msg, -1);
}
