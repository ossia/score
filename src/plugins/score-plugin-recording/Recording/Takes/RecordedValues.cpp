#include "RecordedValues.hpp"

#include <ossia/math/safe_math.hpp>
#include <Process/TakeFiles.hpp>
#include <Process/ValueTakeFile.hpp>

#include <ossia/detail/flicks.hpp>
#include <ossia/network/value/value_conversion.hpp>


#include <algorithm>
#include <cmath>
#include <optional>

namespace Recording
{
namespace
{
//! The events of a take, as frames from `start`
std::vector<Process::ValueTakeEvent>
fileEvents(const std::vector<ValueTake::Event>& events, int64_t start, int rate)
{
  constexpr double flicks_per_second = ossia::flicks_per_second<double>;
  std::vector<Process::ValueTakeEvent> r;
  r.reserve(events.size());
  for(const auto& e : events)
    r.push_back(
        {std::max<int64_t>(
             0, std::llround(double(e.date - start) / flicks_per_second * rate)),
         &e.value});
  return r;
}
}

std::optional<std::size_t> numberCount(const ossia::value& v)
{
  switch(v.get_type())
  {
    case ossia::val_type::INT:
    case ossia::val_type::FLOAT:
    case ossia::val_type::BOOL:
      return 1;
    case ossia::val_type::VEC2F:
      return 2;
    case ossia::val_type::VEC3F:
      return 3;
    case ossia::val_type::VEC4F:
      return 4;
    case ossia::val_type::LIST: {
      // A list of numbers only
      const auto& l = v.get<std::vector<ossia::value>>();
      for(const auto& e : l)
      {
        const auto t = e.get_type();
        if(t != ossia::val_type::INT && t != ossia::val_type::FLOAT
           && t != ossia::val_type::BOOL)
          return std::nullopt;
      }
      return l.size();
    }
    default:
      return std::nullopt;
  }
}

namespace
{
//! The number c of a value numberCount counts more than c numbers of
double numberAt(const ossia::value& v, std::size_t c)
{
  switch(v.get_type())
  {
    case ossia::val_type::VEC2F:
      return v.get<ossia::vec2f>()[c];
    case ossia::val_type::VEC3F:
      return v.get<ossia::vec3f>()[c];
    case ossia::val_type::VEC4F:
      return v.get<ossia::vec4f>()[c];
    case ossia::val_type::LIST:
      return ossia::convert<double>(v.get<std::vector<ossia::value>>()[c]);
    default:
      return ossia::convert<double>(v);
  }
}
}

std::optional<std::vector<double>> numbersOf(const ossia::value& v)
{
  const auto n = numberCount(v);
  if(!n)
    return std::nullopt;
  std::vector<double> r;
  r.reserve(*n);
  for(std::size_t c = 0; c < *n; c++)
    r.push_back(numberAt(v, c));
  return r;
}

std::optional<double> numberOf(const ossia::value& v, int component)
{
  const auto n = numberCount(v);
  return n ? numberOf(v, component, *n) : std::nullopt;
}

std::optional<double> numberOf(const ossia::value& v, int component, std::size_t count)
{
  if(component < 0 || std::size_t(component) >= count)
    return std::nullopt;
  const double r = numberAt(v, std::size_t(component));
  if(!ossia::safe_isfinite(r))
    return std::nullopt;
  return r;
}

std::vector<std::size_t> numberCounts(const std::vector<ValueTake::Event>& events)
{
  std::vector<std::size_t> r;
  r.reserve(events.size());
  for(const auto& e : events)
    r.push_back(numberCount(e.value).value_or(0));
  return r;
}

int numericComponents(const std::vector<ValueTake::Event>& events)
{
  return Process::valueTakeComponents(fileEvents(events, 0, 1));
}

QByteArray valueTakeJson(
    const std::vector<ValueTake::Event>& events, int64_t start, int64_t end, int rate,
    double tempo, int meterNumerator, int meterDenominator)
{
  constexpr double flicks_per_second = ossia::flicks_per_second<double>;
  const int64_t frames = std::max<int64_t>(
      1, std::llround(double(end - start) / flicks_per_second * rate));
  // The frames count score's time, where a quarter lasts half a second: the
  // tempo that reads them so is the root tempo, whatever the box played at.
  const auto json = Process::valueTakeJson(
      {.rate = double(rate),
       .frames = frames,
       .tempo = ossia::root_tempo,
       .recordedTempo = tempo,
       .meterNumerator = meterNumerator,
       .meterDenominator = meterDenominator},
      fileEvents(events, start, rate));
  return QByteArray::fromStdString(json);
}
}
