// Compiled into every binary add-on built with the score SDK
// (setup_score_plugin in ScoreExternalAddon.sdk.cmake), and on Windows into
// score.exe itself.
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
#elif defined(_WIN32) && defined(__MINGW32__)
#include <score/tools/AllocatorABIWindows.hpp>
// Windows (llvm-mingw): nothing to do for operator new/delete, which the SDK's
// libc++.dll forwards to score_alloc.dll. The module's C malloc family goes to
// the same heap, through the table of the loaded score_alloc.dll. A host
// without score_alloc.dll (a stock llvm-mingw runtime) keeps UCRT's: the
// family then binds to ucrtbase.dll, as it would without the shim.
//
// Nothing here is noexcept: a module may link no C++ runtime, and a noexcept
// function that calls through a pointer needs its terminate handler.
//
// A definition in an object wins over the UCRT import thunk. UCRT's headers
// declare _msize, _aligned_* and _strdup dllimport: their callers load
// __imp_<name>, which must be defined here too, or lld pulls the import member
// and reports a duplicate. No CRT header may be included for the same reason.
extern "C" {
__attribute__((used, retain, section(SCORE_ALLOC_ABI_SECTION_PE)))
const char score_alloc_abi_marker[] = SCORE_ALLOC_ABI_MARKER;

__declspec(dllimport) void* __stdcall GetModuleHandleW(const wchar_t*);
__declspec(dllimport) void* __stdcall GetProcAddress(void*, const char*);
}

namespace
{
template <typename F>
F ucrt_function(const char* name)
{
  void* ucrt = GetModuleHandleW(L"ucrtbase.dll");
  void* f = ucrt ? GetProcAddress(ucrt, name) : nullptr;
  if(!f)
    __builtin_trap();
  return reinterpret_cast<F>(f);
}

int ucrt_owns(const void*) { return 0; }

score_alloc_table g_ucrt_table{};
int g_ucrt_table_state = 0; // 0: empty, 1: being filled, 2: ready

const score_alloc_table* ucrt_table()
{
  int expected = 0;
  if(__atomic_compare_exchange_n(
         &g_ucrt_table_state, &expected, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
  {
    auto& t = g_ucrt_table;
    t.abi_version = SCORE_ALLOC_TABLE_VERSION;
    t.struct_size = sizeof(score_alloc_table);
    t.malloc = ucrt_function<decltype(t.malloc)>("malloc");
    t.calloc = ucrt_function<decltype(t.calloc)>("calloc");
    t.realloc = ucrt_function<decltype(t.realloc)>("realloc");
    t.free = ucrt_function<decltype(t.free)>("free");
    t.msize = ucrt_function<decltype(t.msize)>("_msize");
    t.recalloc = ucrt_function<decltype(t.recalloc)>("_recalloc");
    t.expand = ucrt_function<decltype(t.expand)>("_expand");
    t.aligned_malloc = ucrt_function<decltype(t.aligned_malloc)>("_aligned_malloc");
    t.aligned_realloc = ucrt_function<decltype(t.aligned_realloc)>("_aligned_realloc");
    t.aligned_recalloc = ucrt_function<decltype(t.aligned_recalloc)>("_aligned_recalloc");
    t.aligned_free = ucrt_function<decltype(t.aligned_free)>("_aligned_free");
    t.aligned_msize = ucrt_function<decltype(t.aligned_msize)>("_aligned_msize");
    t.owns = &ucrt_owns;
    t.aligned_offset_malloc
        = ucrt_function<decltype(t.aligned_offset_malloc)>("_aligned_offset_malloc");
    t.aligned_offset_realloc
        = ucrt_function<decltype(t.aligned_offset_realloc)>("_aligned_offset_realloc");
    t.aligned_offset_recalloc
        = ucrt_function<decltype(t.aligned_offset_recalloc)>("_aligned_offset_recalloc");
    __atomic_store_n(&g_ucrt_table_state, 2, __ATOMIC_RELEASE);
  }
  else
  {
    while(__atomic_load_n(&g_ucrt_table_state, __ATOMIC_ACQUIRE) != 2)
    {
#if defined(__x86_64__)
      __builtin_ia32_pause();
#elif defined(__aarch64__)
      __builtin_arm_yield();
#endif
    }
  }
  return &g_ucrt_table;
}
}

// score_alloc.dll, when present, is loaded before any module that allocates
// with it: it is an import of the SDK's libc++.dll.
static const score_alloc_table& score_alloc_shim()
{
  static const score_alloc_table* table = nullptr;
  const score_alloc_table* t = __atomic_load_n(&table, __ATOMIC_ACQUIRE);
  if(__builtin_expect(t == nullptr, 0))
  {
    using get_table = const score_alloc_table* (*)();
    void* dll = GetModuleHandleW(L"score_alloc.dll");
    if(dll)
    {
      auto get = reinterpret_cast<get_table>(GetProcAddress(dll, "score_alloc_get_table"));
      t = get ? get() : nullptr;
      if(!t || t->abi_version != SCORE_ALLOC_TABLE_VERSION
         || t->struct_size < sizeof(score_alloc_table))
        __builtin_trap();
    }
    else
    {
      t = ucrt_table();
    }
    __atomic_store_n(&table, t, __ATOMIC_RELEASE);
  }
  return *t;
}
#define T score_alloc_shim()

extern "C" {
void* malloc(size_t n) { return T.malloc(n); }
void* calloc(size_t n, size_t s) { return T.calloc(n, s); }
void* realloc(void* p, size_t n) { return T.realloc(p, n); }
void free(void* p) { T.free(p); }
size_t _msize(void* p) { return T.msize(p); }
void* _recalloc(void* p, size_t n, size_t s) { return T.recalloc(p, n, s); }
void* _expand(void* p, size_t n) { return T.expand(p, n); }
void* _aligned_malloc(size_t n, size_t a) { return T.aligned_malloc(n, a); }
void* _aligned_realloc(void* p, size_t n, size_t a) { return T.aligned_realloc(p, n, a); }
void* _aligned_recalloc(void* p, size_t c, size_t n, size_t a)
{
  return T.aligned_recalloc(p, c, n, a);
}
void _aligned_free(void* p) { T.aligned_free(p); }
size_t _aligned_msize(void* p, size_t a, size_t o) { return T.aligned_msize(p, a, o); }
void* _aligned_offset_malloc(size_t n, size_t a, size_t o)
{
  return T.aligned_offset_malloc(n, a, o);
}
void* _aligned_offset_realloc(void* p, size_t n, size_t a, size_t o)
{
  return T.aligned_offset_realloc(p, n, a, o);
}
void* _aligned_offset_recalloc(void* p, size_t c, size_t n, size_t a, size_t o)
{
  return T.aligned_offset_recalloc(p, c, n, a, o);
}

char* _strdup(const char* s)
{
  if(!s)
    return nullptr;
  const size_t n = __builtin_strlen(s) + 1;
  auto* r = static_cast<char*>(T.malloc(n));
  return r ? static_cast<char*>(__builtin_memcpy(r, s, n)) : nullptr;
}
wchar_t* _wcsdup(const wchar_t* s)
{
  if(!s)
    return nullptr;
  size_t n = 0;
  while(s[n])
    ++n;
  n = (n + 1) * sizeof(wchar_t);
  auto* r = static_cast<wchar_t*>(T.malloc(n));
  return r ? static_cast<wchar_t*>(__builtin_memcpy(r, s, n)) : nullptr;
}
char* strdup(const char* s) { return _strdup(s); }
wchar_t* wcsdup(const wchar_t* s) { return _wcsdup(s); }

// libc++abi (in libc++.dll) grows a caller's buffer with UCRT realloc: a
// buffer from this module's malloc is demangled into a fresh UCRT one, then
// copied back and grown here.
char* __cxa_demangle(const char* mangled, char* buf, size_t* n, int* status)
{
  using demangle_fn = char* (*)(const char*, char*, size_t*, int*);
  static demangle_fn real = nullptr;
  demangle_fn d = __atomic_load_n(&real, __ATOMIC_ACQUIRE);
  if(!d)
  {
    void* cxx = GetModuleHandleW(L"libc++.dll");
    d = cxx ? reinterpret_cast<demangle_fn>(GetProcAddress(cxx, "__cxa_demangle"))
            : nullptr;
    if(!d)
    {
      if(status)
        *status = -1;
      return nullptr;
    }
    __atomic_store_n(&real, d, __ATOMIC_RELEASE);
  }
  if(!buf)
    return d(mangled, nullptr, n, status); // UCRT's: free() hands it back
  if(!n)
  {
    if(status)
      *status = -3;
    return nullptr;
  }
  char* r = d(mangled, nullptr, nullptr, status);
  if(!r)
    return nullptr;
  const size_t len = __builtin_strlen(r) + 1;
  if(*n < len)
  {
    auto* grown = static_cast<char*>(T.realloc(buf, len));
    if(!grown)
    {
      ucrt_table()->free(r);
      if(status)
        *status = -1;
      return nullptr;
    }
    buf = grown;
    *n = len;
  }
  __builtin_memcpy(buf, r, len);
  ucrt_table()->free(r);
  return buf;
}

// x86_64 / aarch64: no leading underscore, the import pointer is __imp_<name>.
#define SCORE_ALLOC_IMP(name) void* __imp_##name = reinterpret_cast<void*>(&name)
SCORE_ALLOC_IMP(malloc);
SCORE_ALLOC_IMP(calloc);
SCORE_ALLOC_IMP(realloc);
SCORE_ALLOC_IMP(free);
SCORE_ALLOC_IMP(_msize);
SCORE_ALLOC_IMP(_recalloc);
SCORE_ALLOC_IMP(_expand);
SCORE_ALLOC_IMP(_aligned_malloc);
SCORE_ALLOC_IMP(_aligned_realloc);
SCORE_ALLOC_IMP(_aligned_recalloc);
SCORE_ALLOC_IMP(_aligned_free);
SCORE_ALLOC_IMP(_aligned_msize);
SCORE_ALLOC_IMP(_aligned_offset_malloc);
SCORE_ALLOC_IMP(_aligned_offset_realloc);
SCORE_ALLOC_IMP(_aligned_offset_recalloc);
SCORE_ALLOC_IMP(_strdup);
SCORE_ALLOC_IMP(_wcsdup);
SCORE_ALLOC_IMP(strdup);
SCORE_ALLOC_IMP(wcsdup);
SCORE_ALLOC_IMP(__cxa_demangle);
}
#undef T
#endif
