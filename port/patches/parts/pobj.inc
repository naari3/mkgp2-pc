/* Included by src/sysdolphin/baselib/pobj.c (its patch in port/patches). */

/* mkgp2-pc: the vertex arrays stay big-endian for the GX layer, and the
 * shape blend is the one place that reads them on the CPU: hand the readers
 * below a copy of the entry in the host's order. */
static void* shape_entry_native(const void* src, u32 comp_type, int count,
                                f32* copy)
{
    int i;
    switch (comp_type) {
    case GX_F32:
        for (i = 0; i < count; i++) {
            copy[i] = GXDATA_F32((const u8*) src + i * 4);
        }
        return copy;
    case GX_U16:
    case GX_S16:
        for (i = 0; i < count; i++) {
            ((u16*) copy)[i] = GXDATA_U16((const u8*) src + i * 2);
        }
        return copy;
    default:
        return (void*) src;
    }
}
