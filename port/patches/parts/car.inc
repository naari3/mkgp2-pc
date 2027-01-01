/* PC port, included at the end of src/game/car.cpp: an item hit that the
 * kart's own cabinet reported is started on this cabinet's copy of the kart
 * (MKGP2PC_LINK_HITS=owner, "Hits decided by the kart's cabinet" in
 * port/platform/triforce/netlink.c). The item is made up from its id and the
 * kart's place, as the game itself does for an item it turns into another
 * (ItemEffectTable::SelectAndDispatch). */
extern "C" int mkgp2pc_car_replay_hit(void *car, int id) {
    clCarObject *o = (clCarObject *)car;
    ItemObject msg;
    float *m = o->GetTransformMatrix();
    msg.kind = id;
    msg.position.x = m[12];
    msg.position.y = m[13];
    msg.position.z = m[14];
    return o->ApplyIncomingItem(&msg, -1);
}
