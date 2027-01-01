/*
 * What a drawing function sends to the graphics library, for both sides of
 * the lockstep build (lockstep.c): one entry for each GX call, with what its
 * pointers point to, and one for each value stored to the write-gather pipe
 * (vertex data; port/tools/mwcc_fifo.py makes calls of those stores).
 *
 * An entry is a word (number in GX_CALLS, words that follow) and its words.
 * The arguments, a letter each: i a word (also a pointer), h a halfword, b a
 * byte, f a float; mN a pointer to N floats, N one to a 3x4 matrix of which
 * the 3x3 part counts, M one to a texture matrix (its third argument: 3x4 or
 * 2x4), kN to N halfwords, BN to N bytes, tN to N words of an object GXInit*
 * filled; C a GXColor and S a GXColorS10 by value (an address on the
 * console's side), a word for each member; V, W the lists of GXSetVtxDescv and GXSetVtxAttrFmtv.
 * G instead of X: the port's call goes on to a function that does something
 * in this build (port/nogfx, or gx_log.c for GXInit*).
 */
#define GX_CALLS(X, G) \
  X(GXAbortFrame, "") X(GXBegin, "iih") X(GXCallDisplayList, "ii") X(GXClearBoundingBox, "") X(GXClearVtxDesc, "") \
  X(GXCopyDisp, "ib") X(GXCopyTex, "ib") G(GXDrawDone, "") G(GXWaitDrawDone, "") X(GXPixModeSync, "") X(GXTexModeSync, "") \
  X(GXInvalidateTexAll, "") X(GXInvalidateVtxCache, "") \
  G(GXInitTexObj, "iihhiiib") G(GXInitTexObjCI, "iihhiiibi") G(GXInitTexObjLOD, "iiifffbbi") G(GXInitTlutObj, "iiih") \
  G(GXInitLightAttn, "iffffff") G(GXInitLightColor, "iC") G(GXInitLightDir, "ifff") G(GXInitLightDistAttn, "iffi") \
  G(GXInitLightPos, "ifff") G(GXInitLightSpot, "ifi") \
  X(GXLoadLightObjImm, "t16i") X(GXLoadNrmMtxImm, "Ni") X(GXLoadPosMtxImm, "m12i") X(GXLoadTexMtxImm, "Mii") \
  X(GXLoadTexObj, "t8i") X(GXLoadTlut, "t3i") \
  X(GXSetAlphaCompare, "ibiib") X(GXSetAlphaUpdate, "b") X(GXSetArray, "iib") X(GXSetBlendMode, "iiii") \
  X(GXSetChanAmbColor, "iC") X(GXSetChanCtrl, "ibiiiii") X(GXSetChanMatColor, "iC") X(GXSetColorUpdate, "b") \
  X(GXSetCopyClamp, "i") X(GXSetCopyClear, "Ci") X(GXSetCopyFilter, "bB24bB7") X(GXSetCullMode, "i") X(GXSetCurrentMtx, "i") \
  X(GXSetDispCopyDst, "hh") X(GXSetDispCopyGamma, "i") X(GXSetDispCopySrc, "hhhh") X(GXSetDither, "b") X(GXSetDstAlpha, "bb") \
  X(GXSetFieldMode, "bb") X(GXSetFog, "iffffC") X(GXSetFogRangeAdj, "bhk10") X(GXSetNumChans, "b") X(GXSetNumTevStages, "b") \
  X(GXSetNumTexGens, "b") X(GXSetPixelFmt, "ii") X(GXSetScissor, "iiii") \
  X(GXSetTevAlphaIn, "iiiii") X(GXSetTevAlphaOp, "iiiibi") X(GXSetTevColor, "iC") X(GXSetTevColorIn, "iiiii") \
  X(GXSetTevColorOp, "iiiibi") X(GXSetTevColorS10, "iS") X(GXSetTevKAlphaSel, "ii") X(GXSetTevKColor, "iC") \
  X(GXSetTevKColorSel, "ii") X(GXSetTevOp, "ii") X(GXSetTevOrder, "iiii") X(GXSetTevSwapMode, "iii") \
  X(GXSetTevSwapModeTable, "iiiii") X(GXSetTexCoordGen2, "iiiibi") X(GXSetTexCopyDst, "hhib") X(GXSetTexCopySrc, "hhhh") \
  X(GXSetVtxAttrFmt, "iiiib") X(GXSetVtxAttrFmtv, "iW") X(GXSetVtxDesc, "ii") X(GXSetVtxDescv, "V") X(GXSetZCompLoc, "b") \
  X(GXSetZMode, "bib") \
  X(GXParam1u8, "b") X(GXParam1u16, "h") X(GXParam1u32, "i") X(GXParam1f32, "f") \
  G(GXSetProjection, "m16i") G(GXSetProjectionv, "m7") G(GXSetViewport, "ffffff") G(GXSetViewportJitter, "ffffffi") \
  SND_CALLS(X, G)
/* the sound library's, compared the same way (sound.c answers them) */
#define SND_CALLS(X, G) \
  G(sndFXStartEx, "hbbb") G(sndFXCheck, "i") G(sndFXKeyOff, "i") X(sndFXCtrl, "ibb") X(sndFXCtrl14, "ibh") \
  X(sndStreamMixParameter, "ibbbb") X(sndStreamFrq, "ii") X(sndStreamADPCMParameter, "ik16") X(sndStreamARAMUpdate, "iiiii") \
  X(sndStreamActivate, "i") X(sndStreamDeactivate, "i") X(sndStreamFree, "i")

#define GX_UNSET 0x100u /* a byte of a colour the console never gave a value */

typedef struct { unsigned int* w; int n, room; } GxLog;
static inline void gx_put(GxLog* l, unsigned int v) {
  if (l->n == l->room) l->w = (unsigned int*)realloc(l->w, (l->room = l->room ? 2 * l->room : 4096) * sizeof *l->w);
  l->w[l->n++] = v;
}
