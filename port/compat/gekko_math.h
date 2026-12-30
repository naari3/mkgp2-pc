/* The game's calls of the SDK's matrix functions and of the C library's maths
 * go to the port's own (gekko_math.c, and src/MSL_C/math compiled for the
 * host), which give the console's results to the last bit. */
#ifndef MKGP2PC_GEKKO_MATH_H
#define MKGP2PC_GEKKO_MATH_H
#define PSMTXIdentity mkgp2pc_PSMTXIdentity
#define PSMTXCopy mkgp2pc_PSMTXCopy
#define PSMTXConcat mkgp2pc_PSMTXConcat
#define PSMTXTranspose mkgp2pc_PSMTXTranspose
#define PSMTXInverse mkgp2pc_PSMTXInverse
#define PSMTXInvXpose mkgp2pc_PSMTXInvXpose
#define PSMTXRotRad mkgp2pc_PSMTXRotRad
#define PSMTXRotTrig mkgp2pc_PSMTXRotTrig
#define PSMTXRotAxisRad mkgp2pc_PSMTXRotAxisRad
#define PSMTXTrans mkgp2pc_PSMTXTrans
#define PSMTXTransApply mkgp2pc_PSMTXTransApply
#define PSMTXScale mkgp2pc_PSMTXScale
#define PSMTXQuat mkgp2pc_PSMTXQuat
#define PSMTXMultVec mkgp2pc_PSMTXMultVec
#define PSMTXMultVecSR mkgp2pc_PSMTXMultVecSR
#define PSMTX44Identity mkgp2pc_PSMTX44Identity
#define PSMTX44Copy mkgp2pc_PSMTX44Copy
#define PSVECAdd mkgp2pc_PSVECAdd
#define PSVECSubtract mkgp2pc_PSVECSubtract
#define PSVECScale mkgp2pc_PSVECScale
#define PSVECNormalize mkgp2pc_PSVECNormalize
#define PSVECSquareMag mkgp2pc_PSVECSquareMag
#define PSVECMag mkgp2pc_PSVECMag
#define PSVECDotProduct mkgp2pc_PSVECDotProduct
#define PSVECCrossProduct mkgp2pc_PSVECCrossProduct
#define PSVECSquareDistance mkgp2pc_PSVECSquareDistance
#define PSVECDistance mkgp2pc_PSVECDistance
#define PSQUATAdd mkgp2pc_PSQUATAdd
#define PSQUATSubtract mkgp2pc_PSQUATSubtract
#define PSQUATDotProduct mkgp2pc_PSQUATDotProduct
#define C_QUATLerp mkgp2pc_C_QUATLerp
#define C_MTXTrans mkgp2pc_C_MTXTrans
#define C_MTXConcat mkgp2pc_C_MTXConcat
#define C_MTXMultVec mkgp2pc_C_MTXMultVec
#define C_MTXLookAt mkgp2pc_C_MTXLookAt
#define C_MTXFrustum mkgp2pc_C_MTXFrustum
#define C_MTXPerspective mkgp2pc_C_MTXPerspective
#define C_MTXOrtho mkgp2pc_C_MTXOrtho
#define C_MTXLightFrustum mkgp2pc_C_MTXLightFrustum
#define C_MTXLightPerspective mkgp2pc_C_MTXLightPerspective
#define C_MTXLightOrtho mkgp2pc_C_MTXLightOrtho
#define sin mkgp2pc_sin
#define cos mkgp2pc_cos
#define tan mkgp2pc_tan
#define asin mkgp2pc_asin
#define acos mkgp2pc_acos
#define atan mkgp2pc_atan
#define atan2 mkgp2pc_atan2
#define fmod mkgp2pc_fmod
#define pow mkgp2pc_pow
#define exp mkgp2pc_exp
#define log mkgp2pc_log
#define sinf mkgp2pc_sinf
#define cosf mkgp2pc_cosf
#define tanf mkgp2pc_tanf
#define acosf mkgp2pc_acosf

/* MSL's inlined sqrtf (include/game/MathInline.h, include/libc/math.h) */
#ifdef __cplusplus
extern "C"
#endif
float mkgp2pc_sqrtf(float x);
#endif
