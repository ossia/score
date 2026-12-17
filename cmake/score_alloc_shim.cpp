// Compiled into every binary add-on built with the score SDK
// (setup_score_plugin in ScoreExternalAddon.sdk.cmake).
//
// It defines the allocation entry points the add-on and its static
// libraries call, hidden so they bind here rather than to libc or
// libstdc++, and forwards each one to the score executable's table: an
// object allocated on one side can be freed or grown on the other. The
// add-on's own shared-library dependencies keep the system allocator.
//
// score refuses to load an add-on whose file lacks SCORE_ALLOC_ABI_MARKER.
#include <score/tools/AllocatorABI.hpp>

#if defined(__linux__) && defined(__GLIBC__)
#define SCORE_ALLOC_HIDDEN extern "C" __attribute__((visibility("hidden")))
#define SCORE_ALLOC_SYM(sym) __asm__(#sym)
using score_alloc_size = size_t;
#define T score_alloc_v1

SCORE_ALLOC_HIDDEN __attribute__((used, retain, section(SCORE_ALLOC_ABI_SECTION)))
const char score_alloc_abi_marker[] = SCORE_ALLOC_ABI_MARKER;

// GCC's built-in declarations of malloc, free, ... have default visibility,
// which wins over the attribute: set it at the object level as well, or the
// add-on would export its malloc to whatever it is loaded into.
__asm__(".hidden malloc\n.hidden free\n.hidden calloc\n.hidden realloc\n"
        ".hidden reallocarray\n.hidden aligned_alloc\n.hidden posix_memalign\n"
        ".hidden memalign\n.hidden valloc\n.hidden pvalloc\n"
        ".hidden malloc_usable_size\n.hidden free_sized\n.hidden free_aligned_sized");

extern "C" void* malloc(score_alloc_size n) { return T.malloc(n); }
extern "C" void free(void* p) { T.free(p); }
extern "C" void* calloc(score_alloc_size a, score_alloc_size b) { return T.calloc(a, b); }
extern "C" void* realloc(void* p, score_alloc_size n) { return T.realloc(p, n); }
extern "C" void* reallocarray(void* p, score_alloc_size a, score_alloc_size b) { return T.reallocarray(p, a, b); }
extern "C" void* aligned_alloc(score_alloc_size a, score_alloc_size n) { return T.aligned_alloc(a, n); }
extern "C" int posix_memalign(void** r, score_alloc_size a, score_alloc_size n) { return T.posix_memalign(r, a, n); }
extern "C" void* memalign(score_alloc_size a, score_alloc_size n) { return T.memalign(a, n); }
extern "C" void* valloc(score_alloc_size n) { return T.valloc(n); }
extern "C" void* pvalloc(score_alloc_size n) { return T.pvalloc(n); }
extern "C" score_alloc_size malloc_usable_size(void* p) { return T.malloc_usable_size(p); }
extern "C" void free_sized(void* p, score_alloc_size n) { T.free_sized(p, n); }
extern "C" void free_aligned_sized(void* p, score_alloc_size a, score_alloc_size n) { T.free_aligned_sized(p, a, n); }

// operator new / delete by mangled name: redeclaring <new> with another
// visibility is an error.
SCORE_ALLOC_HIDDEN void* score_nw(score_alloc_size) SCORE_ALLOC_SYM(_Znwm);
SCORE_ALLOC_HIDDEN void* score_na(score_alloc_size) SCORE_ALLOC_SYM(_Znam);
SCORE_ALLOC_HIDDEN void* score_nw_nt(score_alloc_size, const void*) SCORE_ALLOC_SYM(_ZnwmRKSt9nothrow_t);
SCORE_ALLOC_HIDDEN void* score_na_nt(score_alloc_size, const void*) SCORE_ALLOC_SYM(_ZnamRKSt9nothrow_t);
SCORE_ALLOC_HIDDEN void* score_nw_al(score_alloc_size, score_alloc_size) SCORE_ALLOC_SYM(_ZnwmSt11align_val_t);
SCORE_ALLOC_HIDDEN void* score_na_al(score_alloc_size, score_alloc_size) SCORE_ALLOC_SYM(_ZnamSt11align_val_t);
SCORE_ALLOC_HIDDEN void* score_nw_al_nt(score_alloc_size, score_alloc_size, const void*) SCORE_ALLOC_SYM(_ZnwmSt11align_val_tRKSt9nothrow_t);
SCORE_ALLOC_HIDDEN void* score_na_al_nt(score_alloc_size, score_alloc_size, const void*) SCORE_ALLOC_SYM(_ZnamSt11align_val_tRKSt9nothrow_t);
SCORE_ALLOC_HIDDEN void score_dl(void*) SCORE_ALLOC_SYM(_ZdlPv);
SCORE_ALLOC_HIDDEN void score_da(void*) SCORE_ALLOC_SYM(_ZdaPv);
SCORE_ALLOC_HIDDEN void score_dl_s(void*, score_alloc_size) SCORE_ALLOC_SYM(_ZdlPvm);
SCORE_ALLOC_HIDDEN void score_da_s(void*, score_alloc_size) SCORE_ALLOC_SYM(_ZdaPvm);
SCORE_ALLOC_HIDDEN void score_dl_nt(void*, const void*) SCORE_ALLOC_SYM(_ZdlPvRKSt9nothrow_t);
SCORE_ALLOC_HIDDEN void score_da_nt(void*, const void*) SCORE_ALLOC_SYM(_ZdaPvRKSt9nothrow_t);
SCORE_ALLOC_HIDDEN void score_dl_al(void*, score_alloc_size) SCORE_ALLOC_SYM(_ZdlPvSt11align_val_t);
SCORE_ALLOC_HIDDEN void score_da_al(void*, score_alloc_size) SCORE_ALLOC_SYM(_ZdaPvSt11align_val_t);
SCORE_ALLOC_HIDDEN void score_dl_s_al(void*, score_alloc_size, score_alloc_size) SCORE_ALLOC_SYM(_ZdlPvmSt11align_val_t);
SCORE_ALLOC_HIDDEN void score_da_s_al(void*, score_alloc_size, score_alloc_size) SCORE_ALLOC_SYM(_ZdaPvmSt11align_val_t);
SCORE_ALLOC_HIDDEN void score_dl_al_nt(void*, score_alloc_size, const void*) SCORE_ALLOC_SYM(_ZdlPvSt11align_val_tRKSt9nothrow_t);
SCORE_ALLOC_HIDDEN void score_da_al_nt(void*, score_alloc_size, const void*) SCORE_ALLOC_SYM(_ZdaPvSt11align_val_tRKSt9nothrow_t);

void* score_nw(score_alloc_size n) { return T.op_new(n); }
void* score_na(score_alloc_size n) { return T.op_new_array(n); }
void* score_nw_nt(score_alloc_size n, const void* t) { return T.op_new_nothrow(n, t); }
void* score_na_nt(score_alloc_size n, const void* t) { return T.op_new_array_nothrow(n, t); }
void* score_nw_al(score_alloc_size n, score_alloc_size a) { return T.op_new_aligned(n, a); }
void* score_na_al(score_alloc_size n, score_alloc_size a) { return T.op_new_array_aligned(n, a); }
void* score_nw_al_nt(score_alloc_size n, score_alloc_size a, const void* t) { return T.op_new_aligned_nothrow(n, a, t); }
void* score_na_al_nt(score_alloc_size n, score_alloc_size a, const void* t) { return T.op_new_array_aligned_nothrow(n, a, t); }
void score_dl(void* p) { T.op_delete(p); }
void score_da(void* p) { T.op_delete_array(p); }
void score_dl_s(void* p, score_alloc_size n) { T.op_delete_sized(p, n); }
void score_da_s(void* p, score_alloc_size n) { T.op_delete_array_sized(p, n); }
void score_dl_nt(void* p, const void* t) { T.op_delete_nothrow(p, t); }
void score_da_nt(void* p, const void* t) { T.op_delete_array_nothrow(p, t); }
void score_dl_al(void* p, score_alloc_size a) { T.op_delete_aligned(p, a); }
void score_da_al(void* p, score_alloc_size a) { T.op_delete_array_aligned(p, a); }
void score_dl_s_al(void* p, score_alloc_size n, score_alloc_size a) { T.op_delete_sized_aligned(p, n, a); }
void score_da_s_al(void* p, score_alloc_size n, score_alloc_size a) { T.op_delete_array_sized_aligned(p, n, a); }
void score_dl_al_nt(void* p, score_alloc_size a, const void* t) { T.op_delete_aligned_nothrow(p, a, t); }
void score_da_al_nt(void* p, score_alloc_size a, const void* t) { T.op_delete_array_aligned_nothrow(p, a, t); }
#endif
