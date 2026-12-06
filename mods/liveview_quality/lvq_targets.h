/* Target address overrides for lvqguard (default ILCE-6400 FW 2.00 stays in lvqguard.c). */
#if defined(TARGET_ILCE7C_203)
#undef ORIL_DATA_VA_EXP
#undef ORIL_DATA_SZ_EXP
#undef OBJ_PA
#undef OBJ_VTBL_EXP
#define ORIL_DATA_VA_EXP  0x64588400u
#define ORIL_DATA_SZ_EXP  0x000CA5C4u
#define OBJ_PA            0x0444FF58u
#define OBJ_VTBL_EXP      0x645B6178u
#elif defined(TARGET_ILCE7M3_404)
#undef ORIL_DATA_VA_EXP
#undef ORIL_DATA_SZ_EXP
#undef OBJ_PA
#undef OBJ_VTBL_EXP
#define ORIL_DATA_VA_EXP  0x64696C80u
#define ORIL_DATA_SZ_EXP  0x000BCC34u
#define OBJ_PA            0x043A43DCu
#define OBJ_VTBL_EXP      0x646C00C0u
#endif
