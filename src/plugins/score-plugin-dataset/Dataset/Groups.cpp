#include "Groups.hpp"

#include <ossia/detail/hash_map.hpp>
#include <ossia/detail/small_vector.hpp>
#include <ossia/network/dataspace/dataspace_visitors.hpp>

#include <QCoreApplication>

#include <Dataset/Units.hpp>

#include <algorithm>
#include <array>
#include <initializer_list>
#include <limits>

namespace Dataset
{
namespace
{
std::string pretty(const ossia::unit_t& u)
{
  return std::string{ossia::get_pretty_unit_text(u)};
}

std::string lower(std::string_view s)
{
  std::string out{s};
  for(auto& c : out)
    if(c >= 'A' && c <= 'Z')
      c = char(c - 'A' + 'a');
  return out;
}

std::string_view trimmed(std::string_view s) noexcept
{
  while(!s.empty() && s.front() == ' ')
    s.remove_prefix(1);
  while(!s.empty() && s.back() == ' ')
    s.remove_suffix(1);
  return s;
}

enum class GroupKind
{
  Quaternion,
  Rgba,
  LatLonAlt,
  Euler,
  Xyz,
  Rgb,
  LatLon,
  Xy
};

struct Pattern
{
  GroupKind kind;
  const char* fallbackName;
  //! The names each member can have, in the order of the vector
  std::vector<std::vector<std::string_view>> keys;
};

const std::vector<Pattern>& patterns()
{
  static const std::vector<Pattern> p{
      {GroupKind::Quaternion, "orientation", {{"x"}, {"y"}, {"z"}, {"w"}}},
      {GroupKind::Rgba,
       "color",
       {{"r", "red"}, {"g", "green"}, {"b", "blue"}, {"a", "alpha"}}},
      {GroupKind::LatLonAlt,
       "coordinates",
       {{"lat", "latitude"},
        {"lon", "lng", "long", "longitude"},
        {"alt", "altitude", "elevation"}}},
      {GroupKind::Euler, "orientation", {{"yaw"}, {"pitch"}, {"roll"}}},
      {GroupKind::Xyz, "position", {{"x"}, {"y"}, {"z"}}},
      {GroupKind::Rgb, "color", {{"r", "red"}, {"g", "green"}, {"b", "blue"}}},
      {GroupKind::LatLon,
       "coordinates",
       {{"lat", "latitude"}, {"lon", "lng", "long", "longitude"}}},
      {GroupKind::Xy, "position", {{"x"}, {"y"}}},
  };
  return p;
}

bool isSeparator(char c) noexcept
{
  return c == '_' || c == '.' || c == ' ' || c == '-';
}

//! The dataspace a suggested group gets from the unit of its members.
std::string
unitFor(GroupKind k, std::span<const ColumnInfo> cols, std::span<const int> members)
{
  const std::string_view text = trimmed(cols[members[0]].unit);
  const auto u = unitFromText(text);
  float lo = std::numeric_limits<float>::max();
  float hi = std::numeric_limits<float>::lowest();
  for(int c : members)
  {
    lo = std::min(lo, cols[c].min);
    hi = std::max(hi, cols[c].max);
  }
  switch(k)
  {
    case GroupKind::Xyz:
      if(text.empty() || u == ossia::unit_t{ossia::meter_u{}})
        return pretty(ossia::cartesian_3d_u{});
      break;
    case GroupKind::Xy:
      if(text.empty() || u == ossia::unit_t{ossia::meter_u{}})
        return pretty(ossia::cartesian_2d_u{});
      break;
    case GroupKind::Euler:
      if(text.empty() || u == ossia::unit_t{ossia::degree_u{}})
        return pretty(ossia::euler_u{});
      break;
    case GroupKind::Quaternion:
      if(text.empty())
        return pretty(ossia::quaternion_u{});
      break;
    case GroupKind::Rgb:
      if(text.empty() && lo >= 0.f && hi <= 1.f)
        return pretty(ossia::rgb_u{});
      break;
    case GroupKind::Rgba:
      if(text.empty() && lo >= 0.f && hi <= 1.f)
        return pretty(ossia::rgba_u{});
      if(text.empty() && lo >= 0.f && hi <= 255.f)
        return pretty(ossia::rgba8_u{});
      break;
    case GroupKind::LatLonAlt:
    case GroupKind::LatLon:
      // No geographic dataspace in ossia
      break;
  }
  return {};
}
}

bool groupable(const ColumnInfo& c) noexcept
{
  return c.storage == Storage::Numeric && c.width == 1
         && (c.type == ossia::val_type::FLOAT || c.type == ossia::val_type::INT);
}

std::vector<int> groupColumns(const ColumnGroup& g, std::span<const ColumnInfo> columns)
{
  std::vector<int> out;
  if(g.members.size() < 2 || std::ssize(g.members) > maxGroupMembers)
    return out;
  out.reserve(g.members.size());
  for(const auto& name : g.members)
  {
    auto it = std::find_if(columns.begin(), columns.end(), [&](const ColumnInfo& c) {
      return c.name == name;
    });
    if(it == columns.end() || !groupable(*it))
      return {};
    const int c = int(it - columns.begin());
    if(std::find(out.begin(), out.end(), c) != out.end())
      return {};
    out.push_back(c);
  }
  return out;
}

ossia::unit_t groupUnit(const ColumnGroup& g)
{
  if(g.unit.empty())
    return {};
  auto u = ossia::parse_pretty_unit(g.unit);
  if(!u)
    return {};
  static constexpr ossia::val_type types[]{
      ossia::val_type::VEC2F, ossia::val_type::VEC3F, ossia::val_type::VEC4F};
  const auto n = g.members.size();
  if(n < 2 || n > 4 || ossia::matching_type(u) != types[n - 2])
    return {};
  return u;
}

std::vector<std::string> groupUnits(int size)
{
  switch(size)
  {
    case 2:
      return {{}, pretty(ossia::cartesian_2d_u{})};
    case 3:
      return {
          {}, pretty(ossia::cartesian_3d_u{}), pretty(ossia::rgb_u{}),
          pretty(ossia::euler_u{})};
    case 4:
      return {
          {}, pretty(ossia::rgba_u{}), pretty(ossia::rgba8_u{}),
          pretty(ossia::quaternion_u{})};
    default:
      // A list: no dataspace fits
      return size > maxVectorMembers && size <= maxGroupMembers
                 ? std::vector<std::string>{{}}
                 : std::vector<std::string>{};
  }
}

QString groupUnitName(std::string_view unit, int size)
{
  const auto tr = [](const char* s) { return QCoreApplication::translate("Dataset", s); };
  if(unit.empty())
    return size > maxVectorMembers ? tr("List of %1").arg(size)
                                   : QStringLiteral("vec%1").arg(size);
  const auto u = ossia::parse_pretty_unit(unit);
  if(u == ossia::unit_t{ossia::cartesian_3d_u{}})
    return tr("Position (x y z)");
  if(u == ossia::unit_t{ossia::cartesian_2d_u{}})
    return tr("Position (x y)");
  if(u == ossia::unit_t{ossia::rgb_u{}})
    return tr("Color (r g b)");
  if(u == ossia::unit_t{ossia::rgba_u{}})
    return tr("Color (r g b a)");
  if(u == ossia::unit_t{ossia::rgba8_u{}})
    return tr("Color (r g b a, 0 to 255)");
  if(u == ossia::unit_t{ossia::euler_u{}})
    return tr("Orientation (yaw pitch roll, degrees)");
  if(u == ossia::unit_t{ossia::quaternion_u{}})
    return tr("Orientation (quaternion x y z w)");
  return QString::fromUtf8(unit.data(), qsizetype(unit.size()));
}

std::string groupName(std::span<const std::string> members, std::string_view unit)
{
  std::string_view common;
  if(!members.empty())
  {
    common = members.front();
    for(const auto& m : members)
    {
      std::size_t k = 0;
      while(k < common.size() && k < m.size() && common[k] == m[k])
        k++;
      common = common.substr(0, k);
    }
    // A base ends where a separator or a capital letter starts each name:
    // "pos_x pos_y", "posX posY"; not the "l" of "lat lon"
    bool base = false;
    if(!common.empty() && isSeparator(common.back()))
      base = true;
    else if(!common.empty())
      base = std::ranges::all_of(members, [&](const std::string& m) {
        return m.size() > common.size() && m[common.size()] >= 'A'
               && m[common.size()] <= 'Z';
      });
    while(!common.empty() && isSeparator(common.back()))
      common.remove_suffix(1);
    if(!base)
      common = {};
  }
  if(!common.empty())
    return std::string{common};
  const auto u = ossia::parse_pretty_unit(unit);
  if(u)
  {
    const auto ds = ossia::get_dataspace_text(u);
    return std::string{ds};
  }
  return "group";
}

ColumnGroups suggestGroups(std::span<const ColumnInfo> columns)
{
  ColumnGroups groups;
  //! The first column of each group, in the same order
  std::vector<int> firsts;
  const int n = int(columns.size());
  std::vector<std::string> names(n);
  std::vector<bool> used(n);
  // The columns of each lowercase name, in their order
  ossia::hash_map<std::string, ossia::small_vector<int, 1>> byName;
  byName.reserve(n);
  for(int i = 0; i < n; i++)
  {
    names[i] = lower(columns[i].name);
    used[i] = !groupable(columns[i]);
    if(!used[i])
      byName[names[i]].push_back(i);
  }

  // The first unused column named prefix + one of the keys
  std::string key;
  const auto find = [&](std::string_view prefix, std::span<const std::string_view> keys) {
    int found = -1;
    for(std::string_view k : keys)
    {
      key.assign(prefix);
      key.append(k);
      auto it = byName.find(key);
      if(it == byName.end())
        continue;
      for(int j : it->second)
      {
        if(used[j])
          continue;
        if(found < 0 || j < found)
          found = j;
        break;
      }
    }
    return found;
  };

  for(const auto& p : patterns())
  {
    for(int i = 0; i < n; i++)
    {
      if(used[i])
        continue;
      for(std::string_view key : p.keys[0])
      {
        const auto& nm = names[i];
        if(!nm.ends_with(key))
          continue;
        const std::string_view prefix
            = std::string_view{nm}.substr(0, nm.size() - key.size());
        // "posx" and "pos_x", not "max" as m-a-x
        std::size_t baseLen = prefix.size();
        if(baseLen > 0 && isSeparator(prefix.back()))
          baseLen--;
        else if(baseLen > 1 && key.size() == 1)
        {
          // One letter glued to a longer base: only in camel case ("posX"),
          // so that "max" is not m-a-x, nor "Column AR" A-R. "qx", "ax" are
          // fine.
          const char c = columns[i].name[prefix.size()];
          const char before = columns[i].name[prefix.size() - 1];
          if(!(c >= 'A' && c <= 'Z') || !((before >= 'a' && before <= 'z') || (before >= '0' && before <= '9')))
            continue;
        }
        // The names a reader gives columns without one ("Column X", "col3")
        // say nothing of what they hold
        if(const auto base = prefix.substr(0, baseLen); base == "column" || base == "col")
          continue;

        std::vector<int> members{i};
        members.reserve(p.keys.size());
        used[i] = true;
        bool complete = true;
        for(std::size_t k = 1; k < p.keys.size(); k++)
        {
          const int j = find(prefix, p.keys[k]);
          if(j < 0)
          {
            complete = false;
            break;
          }
          used[j] = true;
          members.push_back(j);
        }
        // The same unit text for all
        if(complete)
          for(int c : members)
            if(trimmed(columns[c].unit) != trimmed(columns[members[0]].unit))
              complete = false;
        if(!complete)
        {
          for(int c : members)
            used[c] = false;
          continue;
        }

        ColumnGroup g;
        g.name = baseLen > 0 ? columns[i].name.substr(0, baseLen) : p.fallbackName;
        g.members.reserve(members.size());
        for(int c : members)
          g.members.push_back(columns[c].name);
        g.unit = unitFor(p.kind, columns, members);
        groups.push_back(std::move(g));
        firsts.push_back(*std::ranges::min_element(members));
        break;
      }
    }
  }

  // In the order of their first column
  std::vector<int> order(groups.size());
  for(std::size_t i = 0; i < order.size(); i++)
    order[i] = int(i);
  std::ranges::stable_sort(order, {}, [&](int i) { return firsts[i]; });
  ColumnGroups sorted;
  sorted.reserve(groups.size());
  for(int i : order)
    sorted.push_back(std::move(groups[i]));
  return sorted;
}
}
