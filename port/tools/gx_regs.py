"""Field decoding of the GX registers that port/tools/gx_fifo.py lists.

Each decoder takes the register's value (BP: the low 24 bits; XF and CP: the
whole word) and returns a short text such as "z test lequal, z write on".
Layouts are those of the console's graphics chip as public documentation
(YAGCD, the SDK's GX headers) describes them; names follow the SDK's GX
enums where it has one (GX_LEQUAL, GX_BL_SRCALPHA, ...), shortened.
"""

CMP = ["never", "less", "equal", "lequal", "greater", "nequal", "gequal", "always"]
SRC = ["zero", "one", "dstclr", "1-dstclr", "srcalpha", "1-srcalpha", "dstalpha", "1-dstalpha"]
DST = ["zero", "one", "srcclr", "1-srcclr", "srcalpha", "1-srcalpha", "dstalpha", "1-dstalpha"]
LOGIC = ["clear", "and", "revand", "copy", "invand", "noop", "xor", "or", "nor", "equiv", "inv", "revor", "invcopy",
         "invor", "nand", "set"]
CULL = ["none", "back", "front", "all"]           # the hardware's order (GXSetCullMode swaps front and back)
CARG = ["cprev", "aprev", "c0", "a0", "c1", "a1", "c2", "a2", "texc", "texa", "rasc", "rasa", "one", "half", "konst", "zero"]
AARG = ["aprev", "a0", "a1", "a2", "texa", "rasa", "konst", "zero"]
BIAS = ["", "+0.5", "-0.5", "compare"]
SCALE = ["", "*2", "*4", "*0.5"]
DEST = ["prev", "reg0", "reg1", "reg2"]
CMP_OP = ["r8 >", "r8 ==", "gr16 >", "gr16 ==", "bgr24 >", "bgr24 ==", "rgb8 >", "rgb8 =="]
RAS = {0: "color0", 1: "color1", 5: "alphabump", 6: "alphabumpn", 7: "zero"}
WRAP = ["clamp", "repeat", "mirror", "wrap3"]
MINF = ["near", "near_mip_near", "near_mip_lin", "minf3", "lin", "lin_mip_near", "lin_mip_lin", "minf7"]
TEXFMT = {0: "I4", 1: "I8", 2: "IA4", 3: "IA8", 4: "RGB565", 5: "RGB5A3", 6: "RGBA8", 8: "C4", 9: "C8", 10: "C14X2",
          14: "CMPR"}
TLUTFMT = ["IA8", "RGB565", "RGB5A3", "tlut3"]
PIXFMT = ["RGB8_Z24", "RGBA6_Z24", "RGB565_Z16", "Z24", "Y8", "U8", "V8", "YUV420"]
ZFMT = ["linear", "near", "mid", "far", "z4", "z5", "z6", "z7"]
AOP = ["and", "or", "xor", "xnor"]
KCSEL = {0: "1", 1: "7/8", 2: "3/4", 3: "5/8", 4: "1/2", 5: "3/8", 6: "1/4", 7: "1/8",
         12: "k0", 13: "k1", 14: "k2", 15: "k3", 16: "k0.r", 17: "k1.r", 18: "k2.r", 19: "k3.r",
         20: "k0.g", 21: "k1.g", 22: "k2.g", 23: "k3.g", 24: "k0.b", 25: "k1.b", 26: "k2.b", 27: "k3.b",
         28: "k0.a", 29: "k1.a", 30: "k2.a", 31: "k3.a"}
FOG = ["off", "fog1", "linear", "fog3", "exp", "exp2", "revexp", "revexp2"]
TG_TYPE = ["mtx3x4", "mtx2x4", "bump0", "bump1", "bump2", "bump3", "bump4", "bump5", "bump6", "bump7", "srtg"]
TG_TYPE_HW = {0: "regular", 1: "emboss", 2: "color0", 3: "color1"}
TG_SRC = ["pos", "nrm", "color", "binrm", "tangent", "tex0", "tex1", "tex2", "tex3", "tex4", "tex5", "tex6", "tex7"]
DIFF = ["off", "sign", "clamp", "diff3"]
IND_FMT = ["8", "5", "4", "3"]
IND_BIAS = ["none", "s", "t", "st", "u", "su", "tu", "stu"]
IND_WRAP = ["off", "256", "128", "64", "32", "16", "0"]


def bits(v, lo, n):
    return (v >> lo) & ((1 << n) - 1)


def on(v, lo):
    return "on" if bits(v, lo, 1) else "off"


def s11(v):
    return v - 2048 if v & 1024 else v


def gen_mode(v):
    return "texgens %d, colours %d, tev stages %d, cull %s, ind stages %d%s" % (
        bits(v, 0, 4), bits(v, 4, 3), bits(v, 10, 4) + 1, CULL[bits(v, 14, 2)], bits(v, 16, 3),
        ", multisample" if bits(v, 9, 1) else "")


def z_mode(v):
    if not bits(v, 0, 1):
        return "z test off, z write %s" % on(v, 4)
    return "z test %s, z write %s" % (CMP[bits(v, 1, 3)], on(v, 4))


def blend_mode(v):
    out = []
    if bits(v, 0, 1):
        out.append("%s %s, %s" % ("subtract" if bits(v, 11, 1) else "blend", SRC[bits(v, 8, 3)], DST[bits(v, 5, 3)]))
    elif bits(v, 1, 1):
        out.append("logic %s" % LOGIC[bits(v, 12, 4)])
    else:
        out.append("no blend")
    out.append("colour write %s, alpha write %s" % (on(v, 3), on(v, 4)))
    if bits(v, 2, 1):
        out.append("dither")
    return ", ".join(out)


def alpha_compare(v):
    return "alpha %s %d %s alpha %s %d" % (CMP[bits(v, 16, 3)], bits(v, 0, 8), AOP[bits(v, 22, 2)], CMP[bits(v, 19, 3)],
                                          bits(v, 8, 8))


def pe_control(v):
    return "pixels %s, z %s, z %s texturing" % (PIXFMT[bits(v, 0, 3)], ZFMT[bits(v, 3, 3)],
                                               "before" if bits(v, 6, 1) else "after")


def dst_alpha(v):
    return "constant alpha %s %d" % (on(v, 8), bits(v, 0, 8))


def tev_color(v):
    a, b, c, d = CARG[bits(v, 12, 4)], CARG[bits(v, 8, 4)], CARG[bits(v, 4, 4)], CARG[bits(v, 0, 4)]
    bias, scale = bits(v, 16, 2), bits(v, 20, 2)
    if bias == 3:
        op = CMP_OP[(scale << 1) | bits(v, 18, 1)]
        return "%s = %s + (%s %s %s ? %s : 0)" % (DEST[bits(v, 22, 2)], d, a, op, b, c)
    expr = "%s %s lerp(%s, %s, %s)%s%s" % (d, "-" if bits(v, 18, 1) else "+", a, b, c, BIAS[bias], SCALE[scale])
    return "%s = %s%s" % (DEST[bits(v, 22, 2)], expr, "" if bits(v, 19, 1) else " (no clamp)")


def tev_alpha(v):
    a, b, c, d = AARG[bits(v, 13, 3)], AARG[bits(v, 10, 3)], AARG[bits(v, 7, 3)], AARG[bits(v, 4, 3)]
    bias, scale = bits(v, 16, 2), bits(v, 20, 2)
    swap = "" if not (bits(v, 0, 2) or bits(v, 2, 2)) else ", swap ras %d tex %d" % (bits(v, 0, 2), bits(v, 2, 2))
    if bias == 3:
        op = CMP_OP[(scale << 1) | bits(v, 18, 1)]
        return "%s.a = %s + (%s %s %s ? %s : 0)%s" % (DEST[bits(v, 22, 2)], d, a, op, b, c, swap)
    expr = "%s %s lerp(%s, %s, %s)%s%s" % (d, "-" if bits(v, 18, 1) else "+", a, b, c, BIAS[bias], SCALE[scale])
    return "%s.a = %s%s%s" % (DEST[bits(v, 22, 2)], expr, "" if bits(v, 19, 1) else " (no clamp)", swap)


def tref(v):
    out = []
    for lo in (0, 12):
        tex = ("map%d coord%d" % (bits(v, lo, 3), bits(v, lo + 3, 3))) if bits(v, lo + 6, 1) else "no texture"
        out.append("%s, %s" % (tex, RAS.get(bits(v, lo + 7, 3), "ras%d" % bits(v, lo + 7, 3))))
    return "even stage: %s; odd stage: %s" % tuple(out)


def iref(v):
    return "; ".join("ind%d map%d coord%d" % (i, bits(v, i * 6, 3), bits(v, i * 6 + 3, 3)) for i in range(4))


def ind_cmd(v):
    if v == 0:
        return "no indirect"
    return "ind stage %d, format %s, bias %s, matrix %d, wrap s %s t %s%s%s" % (
        bits(v, 0, 2), IND_FMT[bits(v, 2, 2)], IND_BIAS[bits(v, 4, 3)], bits(v, 9, 4),
        IND_WRAP[min(bits(v, 13, 3), 6)], IND_WRAP[min(bits(v, 16, 3), 6)],
        ", add previous" if bits(v, 20, 1) else "", ", unmodified lod" if bits(v, 19, 1) else "")


def tex_mode0(v):
    lod = bits(v, 9, 8)
    lod = (lod - 256 if lod & 128 else lod) / 32.0
    return "wrap s %s t %s, mag %s, min %s, lod bias %g%s" % (
        WRAP[bits(v, 0, 2)], WRAP[bits(v, 2, 2)], "lin" if bits(v, 4, 1) else "near", MINF[bits(v, 5, 3)], lod,
        ", aniso %d" % (1 << bits(v, 19, 2)) if bits(v, 19, 2) else "")


def tex_mode1(v):
    return "lod %g..%g" % (bits(v, 0, 8) / 16.0, bits(v, 8, 8) / 16.0)


def tex_image0(v):
    f = bits(v, 20, 4)
    return "%dx%d %s" % (bits(v, 0, 10) + 1, bits(v, 10, 10) + 1, TEXFMT.get(f, "fmt%d" % f))


def tex_image3(v):
    return "address %08x" % (bits(v, 0, 24) << 5)


def tex_tlut(v):
    return "tmem %05x %s" % (bits(v, 0, 10) << 9, TLUTFMT[bits(v, 10, 2)])


def scissor(v):
    return "x %d y %d" % (bits(v, 12, 11) - 342, bits(v, 0, 11) - 342)


def scissor_offset(v):
    return "x %d y %d" % ((bits(v, 0, 10) << 1) - 342, (bits(v, 10, 10) << 1) - 342)


def tev_reg_ra(v):
    return "%s r %d a %d" % ("konst" if bits(v, 23, 1) else "reg", s11(bits(v, 0, 11)), s11(bits(v, 12, 11)))


def tev_reg_bg(v):
    return "%s b %d g %d" % ("konst" if bits(v, 23, 1) else "reg", s11(bits(v, 0, 11)), s11(bits(v, 12, 11)))


def tev_ksel(v):
    return "swap %d %d, even stage konst %s alpha %s, odd stage konst %s alpha %s" % (
        bits(v, 0, 2), bits(v, 2, 2), KCSEL.get(bits(v, 4, 5), "?"), KCSEL.get(bits(v, 9, 5), "?"),
        KCSEL.get(bits(v, 14, 5), "?"), KCSEL.get(bits(v, 19, 5), "?"))


def fog_param3(v):
    return "fog %s%s" % (FOG[bits(v, 21, 3)], ", orthographic" if bits(v, 20, 1) else "")


def rgb(v):
    return "#%06x" % (v & 0xFFFFFF)


def efb_xy(v):
    return "%d,%d" % (bits(v, 0, 10), bits(v, 10, 10))


def efb_size(v):
    return "%dx%d" % (bits(v, 0, 10) + 1, bits(v, 10, 10) + 1)


def copy_trigger(v):
    out = ["to %s" % ("the display" if bits(v, 14, 1) else "a texture")]
    if bits(v, 11, 1):
        out.append("then clear")
    if bits(v, 9, 1):
        out.append("half size")
    if bits(v, 10, 1):
        out.append("y scale")
    if bits(v, 12, 2):
        out.append("interlace %d" % bits(v, 12, 2))
    return ", ".join(out)


def clear_ar(v):
    return "a %d r %d" % (bits(v, 8, 8), bits(v, 0, 8))


def clear_gb(v):
    return "g %d b %d" % (bits(v, 8, 8), bits(v, 0, 8))


def ras1_ss(v):
    return "ind0 %dx%d ind1 %dx%d" % (1 << bits(v, 0, 4), 1 << bits(v, 4, 4), 1 << bits(v, 8, 4), 1 << bits(v, 12, 4))


BP = {0x00: gen_mode, 0x20: scissor, 0x21: scissor, 0x25: ras1_ss, 0x26: ras1_ss, 0x27: iref, 0x40: z_mode,
      0x41: blend_mode, 0x42: dst_alpha, 0x43: pe_control, 0x49: efb_xy, 0x4A: efb_size, 0x4F: clear_ar,
      0x50: clear_gb, 0x52: copy_trigger, 0x59: scissor_offset, 0xF1: fog_param3, 0xF2: rgb, 0xF3: alpha_compare}
for _i in range(16):
    BP[0x10 + _i] = ind_cmd
    BP[0xC0 + _i * 2] = tev_color
    BP[0xC1 + _i * 2] = tev_alpha
for _i in range(8):
    BP[0x28 + _i] = tref
    BP[0xF6 + _i] = tev_ksel
for _i in range(4):
    BP[0xE0 + _i * 2] = tev_reg_ra
    BP[0xE1 + _i * 2] = tev_reg_bg
for _base in (0x80, 0xA0):
    for _i in range(4):
        BP[_base + _i] = tex_mode0
        BP[_base + 4 + _i] = tex_mode1
        BP[_base + 8 + _i] = tex_image0
        BP[_base + 20 + _i] = tex_image3
        BP[_base + 24 + _i] = tex_tlut


def chan_ctrl(v):
    lights = bits(v, 2, 4) | (bits(v, 11, 4) << 4)
    text = "material from %s" % ("vertex" if bits(v, 0, 1) else "register")
    if bits(v, 1, 1):
        text += ", lights %s (mask %02x), ambient from %s, diffuse %s, attenuation %s" % (
            "on", lights, "vertex" if bits(v, 6, 1) else "register", DIFF[bits(v, 7, 2)],
            ("spot" if bits(v, 10, 1) else "specular") if bits(v, 9, 1) else "none")
    else:
        text += ", lights off"
    return text


def tex_gen(v):
    kind = bits(v, 4, 3)
    src = bits(v, 7, 5)
    srcname = TG_SRC[src] if src < len(TG_SRC) else "row%d" % src
    text = "%s from %s, %s" % (TG_TYPE_HW.get(kind, "type%d" % kind), srcname, "3x4 (stq)" if bits(v, 1, 1) else "2x4 (st)")
    if kind == 1:
        text += ", emboss source %d light %d" % (bits(v, 12, 3), bits(v, 15, 3))
    return text


def dual_tex(v):
    i = bits(v, 0, 6)
    return "post matrix %s%s" % ("identity" if i == 61 else "%d" % (i // 3), ", normalize" if bits(v, 8, 1) else "")


def in_vtx_spec(v):
    return "colours %d, normals %d, texcoords %d" % (bits(v, 0, 2), bits(v, 2, 2), bits(v, 4, 4))


def pos_mtx(i):
    return "pnmtx%d" % (i // 3) if i % 3 == 0 and i < 30 else "row %d" % i


def tex_mtx(i):
    if i == 60:
        return "identity"
    return "texmtx%d" % ((i - 30) // 3) if 30 <= i < 60 and i % 3 == 0 else pos_mtx(i)


def matrix_index_a(v):
    return "pos %s, tex0 %s, tex1 %s, tex2 %s, tex3 %s" % ((pos_mtx(bits(v, 0, 6)),) + tuple(tex_mtx(bits(v, i * 6, 6)) for i in range(1, 5)))


def matrix_index_b(v):
    return "tex4 %s, tex5 %s, tex6 %s, tex7 %s" % tuple(tex_mtx(bits(v, i * 6, 6)) for i in range(4))


def rgba(v):
    return "#%08x" % v


def count(v):
    return str(v)


def proj_type(v):
    return "orthographic" if v & 1 else "perspective"


XF = {0x1008: in_vtx_spec, 0x1009: count, 0x100A: rgba, 0x100B: rgba, 0x100C: rgba, 0x100D: rgba,
      0x100E: chan_ctrl, 0x100F: chan_ctrl, 0x1010: chan_ctrl, 0x1011: chan_ctrl, 0x1012: lambda v: on(v, 0),
      0x1018: matrix_index_a, 0x1019: matrix_index_b, 0x1026: proj_type, 0x103F: count}
for _i in range(8):
    XF[0x1040 + _i] = tex_gen
    XF[0x1050 + _i] = dual_tex

CP = {0x30: matrix_index_a, 0x40: matrix_index_b}


def bp(reg, v):
    fn = BP.get(reg)
    return fn(v & 0xFFFFFF) if fn else ""


def xf(addr, v):
    fn = XF.get(addr)
    return fn(v) if fn else ""


def cp(addr, v):
    fn = CP.get(addr)
    return fn(v) if fn else ""
