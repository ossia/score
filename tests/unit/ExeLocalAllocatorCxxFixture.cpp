// A stand-in for a C++ plug-in built against the system's shared libstdc++:
// its strings grow out of line in libstdc++.so and are freed inline here,
// both with the system allocator, whatever C++ runtime the executable exports.
#include <cstddef>
#include <string>

extern "C" __attribute__((visibility("default"))) std::size_t fixture_string_grow()
{
  std::string s;
  for(int i = 0; i < 64; i++)
    s.append("0123456789abcdef");
  return s.size();
}
