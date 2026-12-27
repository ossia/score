#pragma once
#include <Process/TakeFiles.hpp>

#include <ossia/network/value/value.hpp>

#include <score_lib_process_export.h>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Process
{
/**
 * A value take, as the loopers and the recordings write it and the Automation
 * process reads it back: a small JSON file.
 *
 *   {
 *     "format": "score-value-take",
 *     "version": 1,
 *     "rate": 48000,            // frames a second
 *     "frames": 96000,          // its length
 *     "tempo": 120,             // the tempo its frames are read at
 *     "recordedTempo": 90,      // optional: the tempo it was played at
 *     "meter": [4, 4],
 *     "components": 1,          // what an automation can play of it: the
 *                               // most numbers a value has, or 0 when the
 *                               // values are not all numbers, vectors and
 *                               // lists of numbers, or have more than
 *                               // valueTakeMaxComponents
 *     "min": [0.1], "max": [0.9],   // of each component, when there are
 *     "events": [
 *       [0, "float", 0.25],     // [frame, type, value], by frame: a value
 *       [12000, "impulse"],     // held until the next one, an impulse
 *       [24000, "vec3f", [1, 2, 3]],                 // fired on its frame
 *       [36000, "list", [["int", 1], ["string", "a"]]],
 *       [48000, "map", {"x": ["bool", true]}]
 *     ]
 *   }
 *
 * The types are those of ossia: impulse, int, float, bool, string, vec2f,
 * vec3f, vec4f, list, map; a list or a map holds [type, value] pairs.
 */
struct ValueTakeEvent
{
  int64_t frame{};
  //! Null, or an impulse: an impulse
  const ossia::value* value{};
};

struct ValueTakeHeader
{
  double rate{48000.};
  int64_t frames{};
  double tempo{120.};
  //! Written when above 0
  double recordedTempo{};
  int meterNumerator{4};
  int meterDenominator{4};
};

//! The numbers of a value an automation plays: 1 for a number, n for a vector
//! or a list of n numbers, 0 for a list of none, -1 for anything else
SCORE_LIB_PROCESS_EXPORT int valueTakeNumbers(const ossia::value& v) noexcept;

//! Number `component` of a value, which it has
SCORE_LIB_PROCESS_EXPORT double valueTakeNumber(const ossia::value& v, int component) noexcept;

//! What an automation can play of the events: their "components"
SCORE_LIB_PROCESS_EXPORT int
valueTakeComponents(std::span<const ValueTakeEvent> events) noexcept;

//! The file of the events, sorted by frame
SCORE_LIB_PROCESS_EXPORT std::string
valueTakeJson(const ValueTakeHeader& h, std::span<const ValueTakeEvent> events);

//! A file read back, with values of any type
struct ValueTakeContent
{
  ValueTakeHeader header;
  //! By frame
  std::vector<std::pair<int64_t, ossia::value>> events;
};

//! Nothing when the text is not a value take
SCORE_LIB_PROCESS_EXPORT std::optional<ValueTakeContent>
readValueTake(std::string_view json);
}
