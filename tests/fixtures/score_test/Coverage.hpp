#pragma once

// _exit() and a fatal signal skip the atexit hooks that save coverage: call
// flush_coverage() before leaving a process that way. It covers the executable
// and every library it loaded with --coverage, and the calling module with
// -fprofile-instr-generate. A no-op without instrumentation.

#if defined(__APPLE__)
// Mach-O has no ELF-style weak undefined externals: the static link requires
// the symbol.
#include <dlfcn.h>
#elif (defined(__clang__) || defined(__GNUC__)) && !defined(_WIN32)
extern "C" int __llvm_profile_write_file(void) __attribute__((weak));
extern "C" void __gcov_dump(void) __attribute__((weak));
#endif

namespace score::test
{
//! Built with --coverage: flush_coverage() writes one file per object.
inline bool has_gcov()
{
#if defined(__APPLE__)
  return ::dlsym(RTLD_DEFAULT, "__gcov_dump") != nullptr;
#elif (defined(__clang__) || defined(__GNUC__)) && !defined(_WIN32)
  return &__gcov_dump != nullptr;
#else
  return false;
#endif
}

inline void flush_coverage()
{
#if defined(__APPLE__)
  if(auto f = reinterpret_cast<int (*)()>(
         ::dlsym(RTLD_DEFAULT, "__llvm_profile_write_file")))
    f();
  if(auto f = reinterpret_cast<void (*)()>(::dlsym(RTLD_DEFAULT, "__gcov_dump")))
    f();
#elif (defined(__clang__) || defined(__GNUC__)) && !defined(_WIN32)
  if(&__llvm_profile_write_file)
    __llvm_profile_write_file();
  if(&__gcov_dump)
    __gcov_dump();
#endif
}
}
