#include "RecordedValues.hpp"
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

std::optional<std::vector<double>> numbersOf(const ossia::value& v)
{
  switch(v.get_type())
  {
    case ossia::val_type::INT:
    case ossia::val_type::FLOAT:
    case ossia::val_type::BOOL:
      return std::vector<double>{ossia::convert<double>(v)};
    case ossia::val_type::VEC2F: {
      auto x = v.get<ossia::vec2f>();
      return std::vector<double>{x[0], x[1]};
    }
    case ossia::val_type::VEC3F: {
      auto x = v.get<ossia::vec3f>();
      return std::vector<double>{x[0], x[1], x[2]};
    }
    case ossia::val_type::VEC4F: {
      auto x = v.get<ossia::vec4f>();
      return std::vector<double>{x[0], x[1], x[2], x[3]};
    }
    case ossia::val_type::LIST: {
      std::vector<double> r;
      for(const auto& e : v.get<std::vector<ossia::value>>())
      {
        const auto t = e.get_type();
        if(t != ossia::val_type::INT && t != ossia::val_type::FLOAT
           && t != ossia::val_type::BOOL)
          return std::nullopt;
        r.push_back(ossia::convert<double>(e));
      }
      return r;
    }
    default:
      return std::nullopt;
  }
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
