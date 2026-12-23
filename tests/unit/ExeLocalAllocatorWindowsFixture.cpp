// A stand-in for a plug-in DLL built without score's allocator shim: its C
// malloc family is UCRT's, its operator new/delete are libc++.dll's.
#include <cstdlib>
#include <malloc.h>
#include <cstdint>
#include <new>
#include <string>

#define FIXTURE extern "C" __declspec(dllexport)

FIXTURE void* fixture_malloc(size_t n)
{
  return std::malloc(n);
}
FIXTURE void fixture_free(void* p)
{
  std::free(p);
}
FIXTURE void* fixture_aligned_malloc(size_t n, size_t a)
{
  return _aligned_malloc(n, a);
}
FIXTURE char* fixture_new(size_t n)
{
  return new char[n];
}
FIXTURE void fixture_delete(char* p)
{
  delete[] p;
}
// Grows in libc++.dll and is destroyed here.
FIXTURE size_t fixture_string()
{
  std::string s;
  for(int i = 0; i < 64; i++)
    s.append("0123456789abcdef");
  return s.size();
}

// A DLL with its own aligned operator new and unsized aligned delete, around
// _aligned_malloc / _aligned_free. Its sized aligned delete is libc++.dll's,
// i.e. score_alloc.dll's: it must hand the block to _aligned_free too.
void* operator new(size_t n, std::align_val_t a)
{
  if(void* p = _aligned_malloc(n, size_t(a)))
    return p;
  throw std::bad_alloc{};
}
void operator delete(void* p, std::align_val_t) noexcept
{
  _aligned_free(p);
}
// Declared by <new> only with -fsized-deallocation.
void operator delete(void* p, std::size_t n, std::align_val_t a) noexcept;

FIXTURE int fixture_own_aligned_new_sized_delete()
{
  void* p = ::operator new(128, std::align_val_t{64});
  if(reinterpret_cast<uintptr_t>(p) & 63)
    return 1;
  ::operator delete(p, 128, std::align_val_t{64});
  return 0;
}
