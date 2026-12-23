#include "AllocatorABIMarker.hpp"

#include <score/tools/AllocatorABI.hpp>

#include <QFile>
#include <QString>

#include <array>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <type_traits>

namespace score
{
namespace
{
template <typename T>
bool read_at(QFile& f, std::uint64_t offset, T& out) noexcept
{
  static_assert(std::is_trivially_copyable_v<T>);
  if(!f.seek(qint64(offset)))
    return false;
  return f.read(reinterpret_cast<char*>(&out), sizeof(T)) == qint64(sizeof(T));
}

template <typename T>
T le(const unsigned char* p) noexcept
{
  T v{};
  for(std::size_t i = 0; i < sizeof(T); i++)
    v |= T(p[i]) << (8 * i);
  return v;
}

bool section_holds_marker(QFile& f, std::uint64_t offset, std::uint64_t size) noexcept
{
  constexpr std::string_view marker = SCORE_ALLOC_ABI_MARKER;
  std::array<char, marker.size()> buf{};
  if(size < marker.size() || !read_at(f, offset, buf))
    return false;
  return std::string_view{buf.data(), buf.size()} == marker;
}

// ELF64, little endian: x86-64 and aarch64 Linux.
bool elf_has_marker(QFile& f, const unsigned char* e) noexcept
{
  if(e[4] != 2 /* ELFCLASS64 */ || e[5] != 1 /* ELFDATA2LSB */)
    return false;
  const auto shoff = le<std::uint64_t>(e + 0x28);
  const auto shentsize = le<std::uint16_t>(e + 0x3A);
  const auto shnum = le<std::uint16_t>(e + 0x3C);
  const auto shstrndx = le<std::uint16_t>(e + 0x3E);
  if(shoff == 0 || shentsize < 64 || shnum == 0 || shstrndx >= shnum)
    return false;

  auto section = [&](unsigned i, std::array<unsigned char, 64>& sh) {
    return read_at(f, shoff + std::uint64_t(i) * shentsize, sh);
  };
  std::array<unsigned char, 64> strtab{};
  if(!section(shstrndx, strtab))
    return false;
  const auto str_off = le<std::uint64_t>(strtab.data() + 0x18);
  const auto str_size = le<std::uint64_t>(strtab.data() + 0x20);

  constexpr std::string_view name = SCORE_ALLOC_ABI_SECTION;
  for(unsigned i = 0; i < shnum; i++)
  {
    std::array<unsigned char, 64> sh{};
    if(!section(i, sh))
      return false;
    const auto name_off = le<std::uint32_t>(sh.data());
    if(name_off + name.size() + 1 > str_size)
      continue;
    std::array<char, name.size() + 1> n{};
    if(!read_at(f, str_off + name_off, n))
      return false;
    if(std::string_view{n.data(), name.size()} != name || n[name.size()] != 0)
      continue;
    return section_holds_marker(
        f, le<std::uint64_t>(sh.data() + 0x18), le<std::uint64_t>(sh.data() + 0x20));
  }
  return false;
}

// PE32+: the section name is at most 8 characters in an image.
bool pe_has_marker(QFile& f, const unsigned char* dos) noexcept
{
  const auto pe = le<std::uint32_t>(dos + 0x3C);
  std::array<unsigned char, 24> hdr{};
  if(!read_at(f, pe, hdr) || std::memcmp(hdr.data(), "PE\0\0", 4) != 0)
    return false;
  const auto nsections = le<std::uint16_t>(hdr.data() + 4 + 2);
  const auto optsize = le<std::uint16_t>(hdr.data() + 4 + 16);
  const std::uint64_t table = std::uint64_t(pe) + 24 + optsize;

  constexpr std::string_view name = SCORE_ALLOC_ABI_SECTION_PE;
  static_assert(name.size() <= 8);
  for(unsigned i = 0; i < nsections; i++)
  {
    std::array<unsigned char, 40> sh{};
    if(!read_at(f, table + 40ull * i, sh))
      return false;
    if(std::memcmp(sh.data(), name.data(), name.size()) != 0
       || (name.size() < 8 && sh[name.size()] != 0))
      continue;
    return section_holds_marker(
        f, le<std::uint32_t>(sh.data() + 20), le<std::uint32_t>(sh.data() + 16));
  }
  return false;
}
}

bool hasAllocatorABIMarker(const QString& path) noexcept
{
  QFile f{path};
  if(!f.open(QIODevice::ReadOnly))
    return false;
  std::array<unsigned char, 64> head{};
  if(!read_at(f, 0, head))
    return false;
  if(std::memcmp(head.data(), "\x7f" "ELF", 4) == 0)
    return elf_has_marker(f, head.data());
  if(head[0] == 'M' && head[1] == 'Z')
    return pe_has_marker(f, head.data());
  return false;
}
}
