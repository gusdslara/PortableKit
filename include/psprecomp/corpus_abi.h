/* The corpus ABI for recompiled code written in C (psp_recomp --lang c).
 *
 * corpus_abi.hpp is what C++ corpora see of the runtime. A C corpus sees the
 * same objects through the plain structs below, which mirror the C++ layouts
 * field for field (src/corpus_c_services.cpp checks every offset), plus one
 * table of services, PsprecompCServices, for everything C cannot do inline:
 * chaining, imports, the VFPU operations that depend on run-time prefixes,
 * and maths. C code therefore references no symbol of the program at all, and
 * needs no C library: a compiler that knows nothing but this header, TinyCC on
 * a phone or a watch included, can build it.
 *
 * This header is freestanding. It includes nothing in C, and only <cstdint>
 * when C++ reads it to check the layouts.
 *
 * Change it with the same care as corpus_abi.hpp. Bump PSPRECOMP_C_ABI_VERSION
 * whenever a layout or the services table changes; a corpus compiled for
 * another version is refused.
 */
#ifndef PSPRECOMP_CORPUS_ABI_H
#define PSPRECOMP_CORPUS_ABI_H

#define PSPRECOMP_C_ABI_VERSION 1u

#if defined(__cplusplus)
#include <cstdint>
#define PSPRECOMP_C_BOOL bool
extern "C" {
#else
/* The widths every target PortableKit runs on agrees on (ILP32, LP64, LLP64). */
typedef unsigned char uint8_t;
typedef signed char int8_t;
typedef unsigned short uint16_t;
typedef short int16_t;
typedef unsigned int uint32_t;
typedef int int32_t;
typedef unsigned long long uint64_t;
typedef long long int64_t;
#define PSPRECOMP_C_BOOL _Bool
#if !defined(true)
#define bool _Bool
#define true 1
#define false 0
#endif
#endif

/* AllegrexContext (allegrex_context.hpp), 16-byte aligned there. */
typedef struct PsprecompCContext {
    uint32_t gpr[32];
    uint32_t hi;
    uint32_t lo;
    uint32_t pc;
    float fpr[32];
    uint32_t fcr31;
    float vfpu[128];
    uint32_t vfpu_ctrl[16];
} PsprecompCContext;

struct PsprecompCRuntime;
struct PsprecompCFastView;

/* AotSlowPaths: guest memory accesses the fast path does not handle. */
typedef struct PsprecompCSlowPaths {
    uint8_t (*load8)(const void *memory, uint32_t address);
    uint16_t (*load16)(const void *memory, uint32_t address);
    uint32_t (*load32)(const void *memory, uint32_t address);
    void (*store8)(void *memory, uint32_t address, uint8_t value);
    void (*store16)(void *memory, uint32_t address, uint16_t value);
    void (*store32)(void *memory, uint32_t address, uint32_t value);
} PsprecompCSlowPaths;

/* AotFastView: RAM pointer and limits, copied once per unit entry. */
typedef struct PsprecompCFastView {
    void *owner;
    const PsprecompCSlowPaths *slow;
    uint8_t *ram_data;
    uint32_t ram_limit8;
    uint32_t ram_limit16;
    uint32_t ram_limit32;
    PSPRECOMP_C_BOOL write_watch_enabled;
} PsprecompCFastView;

/* The leading members of CorpusRuntime: C code needs no more of it. */
typedef struct PsprecompCRuntime {
    const void *api;
    const void *process;
    PsprecompCFastView fast_view;
} PsprecompCRuntime;

typedef void (*PsprecompCFunction)(PsprecompCRuntime *, PsprecompCContext *);
typedef void (*PsprecompCEntryFunction)(PsprecompCRuntime *, PsprecompCContext *, uint16_t,
                                        PsprecompCFastView *);

/* Everything a C corpus calls (psprecomp::corpus_c_services()). */
typedef struct PsprecompCServices {
    uint32_t abi_version;
    uint32_t size; /* sizeof(PsprecompCServices) */

    /* Chaining (CorpusRuntime::invoke_chained_call and invoke_chained_direct). */
    PSPRECOMP_C_BOOL (*chained_call)(PsprecompCRuntime *, PsprecompCContext *, PsprecompCFastView *);
    PSPRECOMP_C_BOOL (*chained_direct)(PsprecompCRuntime *, PsprecompCContext *, uint32_t unit_index,
                                       uint16_t entry_id, uint32_t target_pc, PsprecompCFastView *);
    /* Stopping and the instructions the recompiler lowers to a call. */
    void (*unsupported)(PsprecompCRuntime *, uint32_t pc, uint32_t instruction, const char *reason);
    void (*arithmetic_overflow)(PsprecompCRuntime *, uint32_t pc, uint32_t instruction);
    void (*execute_extra_instruction)(PsprecompCRuntime *, PsprecompCContext *, uint32_t pc, uint32_t word);
    /* A whole import wrapper: call the HLE, then return to $ra if the same
     * PSP thread is still at the stub. */
    void (*invoke_import)(PsprecompCRuntime *, PsprecompCContext *, uint32_t slot, const char *library,
                          uint32_t nid);
    /* Guest memory: unaligned words, and the slow half of the fast path. */
    uint32_t (*load_word_left)(PsprecompCRuntime *, uint32_t address, uint32_t existing);
    uint32_t (*load_word_right)(PsprecompCRuntime *, uint32_t address, uint32_t existing);
    void (*store_word_left)(PsprecompCRuntime *, uint32_t address, uint32_t value);
    void (*store_word_right)(PsprecompCRuntime *, uint32_t address, uint32_t value);
    uint8_t (*slow_load8)(const PsprecompCFastView *, uint32_t address);
    uint16_t (*slow_load16)(const PsprecompCFastView *, uint32_t address);
    uint32_t (*slow_load32)(const PsprecompCFastView *, uint32_t address);
    void (*slow_store8)(const PsprecompCFastView *, uint32_t address, uint8_t value);
    void (*slow_store16)(const PsprecompCFastView *, uint32_t address, uint16_t value);
    void (*slow_store32)(const PsprecompCFastView *, uint32_t address, uint32_t value);
    void (*fence)(void);
    /* Registration, once when the corpus is installed. */
    void (*register_function)(PsprecompCRuntime *, uint32_t address, PsprecompCFunction, const char *name);
    void (*register_unit)(PsprecompCRuntime *, uint32_t unit_index, uint32_t unit_address, uint32_t unit_span,
                          PsprecompCFunction, PsprecompCEntryFunction);

    /* AllegrexContext members, under their C++ names. */
    PSPRECOMP_C_BOOL (*execute_signed_add)(PsprecompCContext *, uint32_t destination, uint32_t a, uint32_t b);
    PSPRECOMP_C_BOOL (*execute_signed_sub)(PsprecompCContext *, uint32_t destination, uint32_t a, uint32_t b);
    uint32_t (*fpu_float_to_word)(PsprecompCContext *, float value, uint32_t mode);
    uint32_t (*vfpu_scalar_bits)(PsprecompCContext *, uint32_t scalar_register);
    void (*set_vfpu_scalar_bits)(PsprecompCContext *, uint32_t scalar_register, uint32_t value);
    void (*read_vfpu_vector)(PsprecompCContext *, float *destination, uint32_t vector_register, uint32_t length);
    void (*apply_vfpu_source_prefix)(PsprecompCContext *, float *value, uint32_t length, uint32_t control_index);
    void (*read_vfpu_vector_with_source_prefix)(PsprecompCContext *, float *destination, uint32_t vector_register,
                                                uint32_t length, uint32_t control_index);
    void (*write_vfpu_vector)(PsprecompCContext *, const float *source, uint32_t vector_register, uint32_t length);
    void (*write_vfpu_vector_with_destination_prefix)(PsprecompCContext *, const float *source,
                                                      uint32_t vector_register, uint32_t length);
    void (*read_vfpu_matrix)(PsprecompCContext *, float *destination, uint32_t matrix_register, uint32_t side);
    void (*write_vfpu_matrix)(PsprecompCContext *, const float *source, uint32_t matrix_register, uint32_t side);
    void (*execute_vfpu_vf2h)(PsprecompCContext *, uint32_t destination, uint32_t source, uint32_t length);
    void (*execute_vfpu_vh2f)(PsprecompCContext *, uint32_t destination, uint32_t source, uint32_t length);
    void (*execute_vfpu_vx2i)(PsprecompCContext *, uint32_t destination, uint32_t source, uint32_t length,
                              uint32_t operation);
    void (*execute_vfpu_vi2uc)(PsprecompCContext *, uint32_t destination, uint32_t source, uint32_t length);
    void (*execute_vfpu_vi2s)(PsprecompCContext *, uint32_t destination, uint32_t source, uint32_t length);
    void (*execute_vfpu_vt5650)(PsprecompCContext *, uint32_t destination, uint32_t source, uint32_t length);
    void (*execute_vfpu_vrnd)(PsprecompCContext *, uint32_t destination, uint32_t length, uint32_t mode);
    void (*execute_vfpu_vdot)(PsprecompCContext *, uint32_t destination, uint32_t source, uint32_t target,
                              uint32_t length);
    void (*execute_vfpu_vhdp)(PsprecompCContext *, uint32_t destination, uint32_t source, uint32_t target,
                              uint32_t length);
    void (*execute_vfpu_horizontal)(PsprecompCContext *, uint32_t destination, uint32_t source, uint32_t length,
                                    PSPRECOMP_C_BOOL average);
    void (*execute_vfpu_cross_quat)(PsprecompCContext *, uint32_t destination, uint32_t source, uint32_t target,
                                    uint32_t length);
    void (*execute_vfpu_vminmax)(PsprecompCContext *, uint32_t destination, uint32_t source, uint32_t target,
                                 uint32_t length, PSPRECOMP_C_BOOL maximum);
    void (*execute_vfpu_compare3)(PsprecompCContext *, uint32_t destination, uint32_t source, uint32_t target,
                                  uint32_t length, uint32_t operation);
    void (*execute_vfpu_vcmp)(PsprecompCContext *, uint32_t source, uint32_t target, uint32_t length,
                              uint32_t condition);
    void (*execute_vfpu_vcmov)(PsprecompCContext *, uint32_t destination, uint32_t source, uint32_t length,
                               uint32_t condition_index, PSPRECOMP_C_BOOL move_if_false);
    void (*execute_vfpu_vscl)(PsprecompCContext *, uint32_t destination, uint32_t source, uint32_t target,
                              uint32_t length);
    void (*execute_vfpu_vrot)(PsprecompCContext *, uint32_t destination, uint32_t source, uint32_t length,
                              uint32_t immediate);
    void (*execute_vfpu_vocp)(PsprecompCContext *, uint32_t destination, uint32_t source, uint32_t length);
    void (*execute_vfpu_vmscl)(PsprecompCContext *, uint32_t destination, uint32_t source, uint32_t target,
                               uint32_t side);
    void (*execute_vfpu_vmmov)(PsprecompCContext *, uint32_t destination, uint32_t source, uint32_t side);
    void (*execute_vfpu_matrix_init)(PsprecompCContext *, uint32_t destination, uint32_t side,
                                     uint32_t operation);

    /* Maths, with the C++ standard library's float and double overloads. */
    float (*sqrtf)(float);
    float (*sinf)(float);
    float (*cosf)(float);
    float (*asinf)(float);
    float (*exp2f)(float);
    float (*log2f)(float);
    float (*ldexpf)(float, int);
    double (*trunc)(double);
    double (*floor)(double);
    double (*ceil)(double);
    double (*round_ties_to_even)(double);
    uint32_t (*count_leading_zeros)(uint32_t);
    uint32_t (*bit_reverse)(uint32_t);
    /* Integer division for a target whose compiler calls a run-time helper
     * (TinyCC on 32-bit ARM): quotient in the low word, remainder in the high. */
    uint64_t (*divide_signed)(int32_t dividend, int32_t divisor);
    uint64_t (*divide_unsigned)(uint32_t dividend, uint32_t divisor);
} PsprecompCServices;

#if defined(__cplusplus)
} /* extern "C" */
#else

/* What the lowered code uses inline. Arguments are evaluated once. */
union psprecomp_c_bits {
    uint32_t u;
    float f;
};
#define PSPRECOMP_C_F32(value) (((union psprecomp_c_bits){.u = (uint32_t)(value)}).f)
#define PSPRECOMP_C_U32(value) (((union psprecomp_c_bits){.f = (float)(value)}).u)
#define PSPRECOMP_C_ISNAN(value) ((value) != (value))
#define PSPRECOMP_C_ISINF(value) ((PSPRECOMP_C_U32(value) & 0x7FFFFFFFu) == 0x7F800000u)
#define PSPRECOMP_C_FABSF(value) PSPRECOMP_C_F32(PSPRECOMP_C_U32(value) & 0x7FFFFFFFu)
#define PSPRECOMP_C_ROTR(value, shift) \
    ({ uint32_t psprecomp_v_ = (value), psprecomp_s_ = (uint32_t)(shift) & 31u; \
       psprecomp_s_ == 0u ? psprecomp_v_ : (psprecomp_v_ >> psprecomp_s_) | (psprecomp_v_ << (32u - psprecomp_s_)); })
#define PSPRECOMP_C_INT32_MAX 2147483647
#define PSPRECOMP_C_INT32_MIN (-2147483647 - 1)

#define PSPRECOMP_C_FPU_CONDITION(ctx) (((ctx)->fcr31 & 0x00800000u) != 0u)
#define PSPRECOMP_C_SET_FPU_CONDITION(ctx, value) \
    ((value) ? ((ctx)->fcr31 |= 0x00800000u) : ((ctx)->fcr31 &= ~0x00800000u))
#define PSPRECOMP_C_EAT_VFPU_PREFIXES(ctx) \
    ((ctx)->vfpu_ctrl[0] = 0xE4u, (ctx)->vfpu_ctrl[1] = 0xE4u, (ctx)->vfpu_ctrl[2] = 0u)
/* AllegrexContext::vfpu_vector_lane_index. */
#define PSPRECOMP_C_VFPU_SCALAR_INDEX(reg) ((((reg) >> 2u) & 7u) * 16u + ((reg) & 3u) * 4u + (((reg) >> 5u) & 3u))
#define PSPRECOMP_C_VFPU_LANE_INDEX(reg, length, lane) \
    ((length) == 1u ? PSPRECOMP_C_VFPU_SCALAR_INDEX((reg) & 0x7Fu) \
     : ((((reg) >> 5u) & 1u) != 0u \
            ? (((reg) << 2u) & 0x70u) + ((reg) & 3u) + \
                  ((((length) == 3u ? (((reg) >> 6u) & 1u) : (((reg) >> 5u) & 2u)) + (lane)) & 3u) * 4u \
            : (((reg) << 2u) & 0x70u) + ((reg) & 3u) * 4u + \
                  ((((length) == 3u ? (((reg) >> 6u) & 1u) : (((reg) >> 5u) & 2u)) + (lane)) & 3u)))

/* AotFastView: RAM offset of a guest address, wrapping below the RAM base.
 * The accesses read the view's fields from locals every unit entry declares
 * (pk_ram, pk_limit8/16/32, pk_watch), and leave the fast path through the
 * unit's own pk_slow_* functions, so each access stays a few instructions
 * under a compiler that keeps nothing in registers. */
#define PSPRECOMP_C_RAM_OFFSET(address) (((address) & 0x1FFFFFFFu) - 0x08000000u)
#if defined(PSPRECOMP_AOT_ASSUME_NO_WRITE_WATCH)
#define PSPRECOMP_C_NO_WATCH 1
#else
#define PSPRECOMP_C_NO_WATCH (!pk_watch)
#endif
#define PSPRECOMP_C_LOAD8(view, address) \
    ({ uint32_t psprecomp_a_ = (address), psprecomp_o_ = PSPRECOMP_C_RAM_OFFSET(psprecomp_a_); \
       psprecomp_o_ <= pk_limit8 ? pk_ram[psprecomp_o_] : pk_slow_load8((view), psprecomp_a_); })
#define PSPRECOMP_C_LOAD16(view, address) \
    ({ uint32_t psprecomp_a_ = (address), psprecomp_o_ = PSPRECOMP_C_RAM_OFFSET(psprecomp_a_); \
       psprecomp_o_ <= pk_limit16 ? *(const uint16_t *)(pk_ram + psprecomp_o_) \
                                  : pk_slow_load16((view), psprecomp_a_); })
#define PSPRECOMP_C_LOAD32(view, address) \
    ({ uint32_t psprecomp_a_ = (address), psprecomp_o_ = PSPRECOMP_C_RAM_OFFSET(psprecomp_a_); \
       psprecomp_o_ <= pk_limit32 ? *(const uint32_t *)(pk_ram + psprecomp_o_) \
                                  : pk_slow_load32((view), psprecomp_a_); })
#define PSPRECOMP_C_STORE8(view, address, value) \
    do { uint32_t psprecomp_a_ = (address), psprecomp_o_ = PSPRECOMP_C_RAM_OFFSET(psprecomp_a_); \
         uint8_t psprecomp_x_ = (uint8_t)(value); \
         if (PSPRECOMP_C_NO_WATCH && psprecomp_o_ <= pk_limit8) pk_ram[psprecomp_o_] = psprecomp_x_; \
         else pk_slow_store8((view), psprecomp_a_, psprecomp_x_); } while (0)
#define PSPRECOMP_C_STORE16(view, address, value) \
    do { uint32_t psprecomp_a_ = (address), psprecomp_o_ = PSPRECOMP_C_RAM_OFFSET(psprecomp_a_); \
         uint16_t psprecomp_x_ = (uint16_t)(value); \
         if (PSPRECOMP_C_NO_WATCH && psprecomp_o_ <= pk_limit16) *(uint16_t *)(pk_ram + psprecomp_o_) = psprecomp_x_; \
         else pk_slow_store16((view), psprecomp_a_, psprecomp_x_); } while (0)
#define PSPRECOMP_C_STORE32(view, address, value) \
    do { uint32_t psprecomp_a_ = (address), psprecomp_o_ = PSPRECOMP_C_RAM_OFFSET(psprecomp_a_); \
         uint32_t psprecomp_x_ = (uint32_t)(value); \
         if (PSPRECOMP_C_NO_WATCH && psprecomp_o_ <= pk_limit32) *(uint32_t *)(pk_ram + psprecomp_o_) = psprecomp_x_; \
         else pk_slow_store32((view), psprecomp_a_, psprecomp_x_); } while (0)

/* Every unit defines these once, after its pk_svc: a direct call within the
 * unit is shorter than reaching the services table at each access. */
#define PSPRECOMP_C_UNIT_HELPERS \
    static uint8_t pk_slow_load8(const PsprecompCFastView *v, uint32_t a) { return pk_svc->slow_load8(v, a); } \
    static uint16_t pk_slow_load16(const PsprecompCFastView *v, uint32_t a) { return pk_svc->slow_load16(v, a); } \
    static uint32_t pk_slow_load32(const PsprecompCFastView *v, uint32_t a) { return pk_svc->slow_load32(v, a); } \
    static void pk_slow_store8(const PsprecompCFastView *v, uint32_t a, uint8_t x) { pk_svc->slow_store8(v, a, x); } \
    static void pk_slow_store16(const PsprecompCFastView *v, uint32_t a, uint16_t x) { pk_svc->slow_store16(v, a, x); } \
    static void pk_slow_store32(const PsprecompCFastView *v, uint32_t a, uint32_t x) { pk_svc->slow_store32(v, a, x); } \
    PSPRECOMP_C_COMPILER_HELPERS

/* TinyCC calls a few helpers by name: block copies and clears, and on 32-bit
 * ARM integer division. Each unit defines them itself, statically, so its
 * object references nothing outside it and can be relocated anywhere: no
 * branch to the program, whatever the distance. */
#if defined(__TINYC__) && defined(__arm__)
#define PSPRECOMP_C_COMPILER_HELPERS \
    static void __aeabi_memset(void *d, unsigned n, int c) { \
        unsigned char *p = (unsigned char *)d; while (n--) *p++ = (unsigned char)c; } \
    static void __aeabi_memmove4(void *d, const void *s, unsigned n) { \
        unsigned char *p = (unsigned char *)d; const unsigned char *q = (const unsigned char *)s; \
        if (p < q) { while (n--) *p++ = *q++; } else { p += n; q += n; while (n--) *--p = *--q; } } \
    static int __aeabi_idiv(int a, int b) { return (int)(uint32_t)pk_svc->divide_signed(a, b); } \
    static uint64_t __aeabi_idivmod(int a, int b) { return pk_svc->divide_signed(a, b); } \
    static unsigned __aeabi_uidiv(unsigned a, unsigned b) { return (uint32_t)pk_svc->divide_unsigned(a, b); } \
    static uint64_t __aeabi_uidivmod(unsigned a, unsigned b) { return pk_svc->divide_unsigned(a, b); }
#elif defined(__TINYC__)
#define PSPRECOMP_C_COMPILER_HELPERS \
    static void *memset(void *d, int c, unsigned long n) { \
        unsigned char *p = (unsigned char *)d; while (n--) *p++ = (unsigned char)c; return d; } \
    static void *memmove(void *d, const void *s, unsigned long n) { \
        unsigned char *p = (unsigned char *)d; const unsigned char *q = (const unsigned char *)s; \
        if (p < q) { while (n--) *p++ = *q++; } else { p += n; q += n; while (n--) *--p = *--q; } return d; }
#else
#define PSPRECOMP_C_COMPILER_HELPERS
#endif

#endif /* __cplusplus */

#endif /* PSPRECOMP_CORPUS_ABI_H */
