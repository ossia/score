// A plug-in that defines its own global operator new/delete over the system
// malloc/free, while libc++.dylib allocates with the executable's: its
// delete gets memory it did not allocate.
#include <cstdlib>
#include <new>
#include <string>

void* operator new(std::size_t n)
{
  if(void* p = std::malloc(n ? n : 1))
    return p;
  throw std::bad_alloc{};
}
void* operator new[](std::size_t n)
{
  return ::operator new(n);
}
void operator delete(void* p) noexcept
{
  std::free(p);
}
void operator delete[](void* p) noexcept
{
  std::free(p);
}
void operator delete(void* p, std::size_t) noexcept
{
  std::free(p);
}
void operator delete[](void* p, std::size_t) noexcept
{
  std::free(p);
}

// The string grows in libc++.dylib (basic_string::__grow_by) and is
// destroyed here, with this image's operator delete.
extern "C" __attribute__((visibility("default"))) std::size_t fixture_own_new_string()
{
  std::string s;
  for(int i = 0; i < 64; i++)
    s.append("0123456789abcdef");
  return s.size();
}
