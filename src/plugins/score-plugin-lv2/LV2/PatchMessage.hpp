#pragma once
#include <LV2/Context.hpp>
#include <LV2/UiChannel.hpp>

#include <ossia/detail/hash.hpp>
#include <ossia/math/safe_math.hpp>

#include <cmath>

#include <algorithm>
#include <cstring>
#include <memory>
#include <optional>

namespace LV2
{
//! What setting a parameter did: nothing when the value is not one for it or
//! has no room in the port
enum class patch_change : uint8_t
{
  none,
  same,
  changed
};

//! The patch:Set that gives a parameter its current value, kept as the bytes
//! the plug-in reads: changing it allocates nothing, and every instance that
//! has not had this version yet is sent the same ones.
class patch_message
{
public:
  //! [main thread]
  patch_message(const HostContext& h, const PatchParameter& p, uint32_t room)
      : m_bytes{std::make_unique<uint8_t[]>(UiChannel::patch_set_header + room)}
      , m_room{room}
      , m_key{p.key}
      , m_type{p.type}
  {
    const LV2_Atom_Object_Body object{0, h.patch_Set_id};
    const LV2_Atom_Property_Body property{
        h.patch_property_id, 0, {sizeof(LV2_URID), h.atom_URID_id}};
    const LV2_Atom_Property_Body value{h.patch_value_id, 0, {0, p.atom_type}};
    auto* at = m_bytes.get();
    std::memcpy(at, &object, sizeof(object));
    at += sizeof(object);
    std::memcpy(at, &property, sizeof(property));
    at += sizeof(property);
    std::memcpy(at, &p.key, sizeof(p.key));
    at += sizeof(uint64_t);
    std::memcpy(at, &value, sizeof(value));
  }

  LV2_URID key() const noexcept { return m_key; }
  bool is_text() const noexcept
  {
    return m_type == patch_type::Path || m_type == patch_type::String;
  }

  //! 0 until it has a value
  uint32_t version() const noexcept { return m_version; }

  //! The body of the atom:Object
  const uint8_t* data() const noexcept { return m_bytes.get(); }
  uint32_t size() const noexcept { return UiChannel::patch_set_header + m_size; }

  const uint8_t* value() const noexcept
  {
    return m_bytes.get() + UiChannel::patch_set_header;
  }
  uint32_t value_size() const noexcept { return m_size; }

  //! A text is cut at its first null character
  patch_change set(const ossia::value& v) noexcept
  {
    if(is_text())
    {
      auto* s = v.target<std::string>();
      return s ? set_text(s->data(), s->size()) : patch_change::none;
    }

    if(auto* f = v.target<float>())
      return set_number(*f);
    if(auto* i = v.target<int>())
      return set_number(*i);
    if(auto* b = v.target<bool>())
      return set_number(int(*b));
    return patch_change::none;
  }

  //! The same from an atom of a plug-in
  patch_change set(const HostContext& h, const LV2_Atom& atom) noexcept
  {
    if(!accepts(h, atom))
      return patch_change::none;
    const auto* body = reinterpret_cast<const char*>(&atom + 1);
    return is_text() ? set_text(body, atom.size) : set_bytes(body, atom.size);
  }

  //! To compare the value with what plug-ins say, 0 for none
  uint64_t hash() const noexcept
  {
    return m_version > 0 ? hash(value(), is_text() ? m_size - 1 : m_size) : 0;
  }
  uint64_t hash(const HostContext& h, const LV2_Atom& atom) const noexcept
  {
    if(!accepts(h, atom))
      return 0;
    const auto* body = reinterpret_cast<const char*>(&atom + 1);
    return hash(body, is_text() ? text_length(body, atom.size) : atom.size);
  }

private:
  uint32_t number_size() const noexcept
  {
    return m_type == patch_type::Double || m_type == patch_type::Long ? 8 : 4;
  }

  bool accepts(const HostContext& h, const LV2_Atom& atom) const noexcept
  {
    if(is_text())
      return atom.type == h.atom_Path_id || atom.type == h.atom_String_id;

    LV2_Atom mine;
    std::memcpy(&mine, value() - sizeof(LV2_Atom), sizeof(mine));
    return atom.type == mine.type && atom.size == number_size();
  }

  static uint64_t hash(const void* bytes, std::size_t n) noexcept
  {
    return std::max<uint64_t>(ossia::hash_bytes(bytes, n), 1);
  }

  static std::size_t text_length(const char* str, std::size_t n) noexcept
  {
    auto* end = static_cast<const char*>(n ? std::memchr(str, 0, n) : nullptr);
    return end ? end - str : n;
  }

  bool has_text(const char* str, std::size_t n) const noexcept
  {
    return m_version > 0 && m_size == n + 1 && !std::memcmp(value(), str, n);
  }

  bool has_bytes(const void* body, uint32_t n) const noexcept
  {
    return m_version > 0 && m_size == n && !std::memcmp(value(), body, n);
  }

  patch_change set_text(const char* str, std::size_t n) noexcept
  {
    n = text_length(str, n);
    if(n + 1 > m_room)
      return patch_change::none;
    if(has_text(str, n))
      return patch_change::same;
    auto* dst = m_bytes.get() + UiChannel::patch_set_header;
    std::memcpy(dst, str, n);
    dst[n] = 0;
    changed(uint32_t(n + 1));
    return patch_change::changed;
  }

  template <typename T>
  patch_change set_number(T v) noexcept
  {
    if(ossia::safe_isnan(double(v)))
      return patch_change::none;
    const auto as = [this](auto num) { return set_bytes(&num, sizeof(num)); };
    switch(m_type)
    {
      case patch_type::Float:
        return as(float(v));
      case patch_type::Double:
        return as(double(v));
      case patch_type::Int:
        return as(
            int32_t(std::clamp<double>(std::round(double(v)), INT32_MIN, INT32_MAX)));
      case patch_type::Long:
        return as(
            int64_t(std::clamp<double>(std::round(double(v)), INT32_MIN, INT32_MAX)));
      case patch_type::Bool:
        return as(int32_t(v != T{}));
      default:
        return patch_change::none;
    }
  }

  patch_change set_bytes(const void* body, uint32_t n) noexcept
  {
    if(n > m_room)
      return patch_change::none;
    if(has_bytes(body, n))
      return patch_change::same;
    std::memcpy(m_bytes.get() + UiChannel::patch_set_header, body, n);
    changed(n);
    return patch_change::changed;
  }

  void changed(uint32_t size) noexcept
  {
    m_size = size;
    std::memcpy(
        m_bytes.get() + UiChannel::patch_set_header - sizeof(LV2_Atom)
            + offsetof(LV2_Atom, size),
        &size, sizeof(size));
    if(++m_version == 0)
      m_version = 1;
  }

  std::unique_ptr<uint8_t[]> m_bytes;
  uint32_t m_room{};
  uint32_t m_size{};
  uint32_t m_version{};
  LV2_URID m_key{};
  patch_type m_type{};
};

//! A patch:Set that a plug-in wrote
struct patch_set
{
  LV2_URID key{};
  const LV2_Atom* value{};

  static std::optional<patch_set>
  read(const HostContext& h, const LV2_Atom& atom) noexcept
  {
    if((atom.type != h.atom_object_id && atom.type != h.atom_Blank_id)
       || atom.size < sizeof(LV2_Atom_Object_Body))
      return std::nullopt;
    auto* object = reinterpret_cast<const LV2_Atom_Object_Body*>(&atom + 1);
    if(object->otype != h.patch_Set_id)
      return std::nullopt;

    patch_set res;
    auto* it = reinterpret_cast<const uint8_t*>(object + 1);
    auto* end = reinterpret_cast<const uint8_t*>(object) + atom.size;
    constexpr std::ptrdiff_t head = sizeof(LV2_Atom_Property_Body);
    while(end - it >= head)
    {
      auto& p = *reinterpret_cast<const LV2_Atom_Property_Body*>(it);
      const auto room = uint64_t(end - it - head);
      if(p.value.size > room)
        return std::nullopt;
      if(p.key == h.patch_property_id && p.value.type == h.atom_URID_id
         && p.value.size >= sizeof(LV2_URID))
        std::memcpy(&res.key, it + head, sizeof(LV2_URID));
      else if(p.key == h.patch_value_id)
        res.value = &p.value;
      const auto padded = (uint64_t(p.value.size) + 7) & ~uint64_t(7);
      if(padded >= room)
        break;
      it += head + padded;
    }
    if(!res.key || !res.value)
      return std::nullopt;
    return res;
  }
};
}
