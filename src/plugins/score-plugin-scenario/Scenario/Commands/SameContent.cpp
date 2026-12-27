#include "SameContent.hpp"

#include <ossia/detail/algorithms.hpp>

#include <algorithm>
#include <array>
#include <string_view>
#include <vector>

namespace Scenario
{
namespace
{
using namespace std::literals;
// Written by the views, by processes and by intervals
constexpr std::array shown{
    "Size"sv,          "Height"sv,         "FoldMode"sv,
    "Zoom"sv,          "Center"sv,         "NodalCenter"sv,
    "NodalOffset"sv,   "NodalScale"sv,     "NodalFullViewHeight"sv,
    "ViewMode"sv,      "ViewModeSettled"sv, "SmallViewShown"sv,
    "SmallViewRack"sv, "FullViewRack"sv,   "ScriptEditorPlacement"sv,
    "ProcessUIPlacement"sv};

// In hash maps: their order means nothing
constexpr std::array unordered{
    "Intervals"sv, "Constraints"sv, "Events"sv,
    "States"sv,    "TimeNodes"sv,   "Comments"sv};

void write(JSONReader& r, const rapidjson::Value& v);

void writeById(JSONReader& r, const rapidjson::Value& v)
{
  const auto id = [](const rapidjson::Value* e) {
    const auto it = e->IsObject() ? e->FindMember("id") : rapidjson::Value::ConstMemberIterator{};
    return e->IsObject() && it != e->MemberEnd() && it->value.IsInt()
               ? it->value.GetInt()
               : -1;
  };
  std::vector<const rapidjson::Value*> sorted;
  sorted.reserve(v.Size());
  for(const auto& e : v.GetArray())
    sorted.push_back(&e);
  std::ranges::stable_sort(sorted, {}, id);
  r.stream.StartArray();
  for(const auto e : sorted)
    write(r, *e);
  r.stream.EndArray();
}

void write(JSONReader& r, const rapidjson::Value& v)
{
  if(v.IsArray())
  {
    r.stream.StartArray();
    for(const auto& e : v.GetArray())
      write(r, e);
    r.stream.EndArray();
  }
  else if(v.IsObject())
  {
    r.stream.StartObject();
    for(const auto& m : v.GetObject())
    {
      const std::string_view key{m.name.GetString(), m.name.GetStringLength()};
      if(ossia::contains(shown, key))
        continue;
      r.stream.Key(key.data(), key.size());
      if(m.value.IsArray() && ossia::contains(unordered, key))
        writeById(r, m.value);
      else
        write(r, m.value);
    }
    r.stream.EndObject();
  }
  else
  {
    v.Accept(r.stream);
  }
}
}

void copyMetadata(score::ModelMetadata& to, const score::ModelMetadata& from)
{
  to.restoreName(from.getName(), from.touchedName());
  to.setLabel(from.getLabel());
  to.setComment(from.getComment());
  to.setColor(from.getColor());
  to.setTags(from.getTags());
}

QByteArray playedContent(const rapidjson::Value& saved)
{
  JSONReader r;
  write(r, saved);
  return r.toByteArray();
}
}
