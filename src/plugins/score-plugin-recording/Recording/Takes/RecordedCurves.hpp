#pragma once
#include <Curve/Segment/PointArray/PointArraySegment.hpp>
#include <Curve/Segment/CurveSegmentData.hpp>

#include <Recording/Engine/ValueRecorder.hpp>

#include <score_plugin_recording_export.h>

#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace Automation
{
class ProcessModel;
}
namespace Curve::Settings
{
class Model;
}
namespace Recording
{
//! An automation's curve: its segments from 0 to 1, between min and max
struct RecordedCurve
{
  double min{};
  double max{};
  std::vector<Curve::SegmentData> segments;
};

struct CurveOptions
{
  //! Each value holds until the next (a parameter); else the curve goes
  //! from one value to the next (messages)
  bool stepped{true};
  //! Fewer points, as the Pen tool does, with the Recording settings' ratio
  bool simplify{true};
  double simplificationRatio{10.};
  //! Above this many points, a curve is one sampled segment, as an imported
  //! file's is
  std::size_t editableMax{Curve::editableSegmentsMax};

  //! As the settings say curves are recorded
  SCORE_PLUGIN_RECORDING_EXPORT
  static CurveOptions from(const Curve::Settings::Model& settings);
};

/**
 * The curve that one number of recorded values draws over [start, end] of a
 * box (dates in flicks): the first value holds from the start up to it, the
 * last one up to the end. Nothing when no value has that number.
 */
SCORE_PLUGIN_RECORDING_EXPORT
std::optional<RecordedCurve> curveOf(
    const std::vector<ValueTake::Event>& events, int component, int64_t start,
    int64_t end, CurveOptions options);

//! The same, `counts` being numberCounts(events): for the curves of each
//! number of the values, which are then gone through once and not once per
//! number.
SCORE_PLUGIN_RECORDING_EXPORT
std::optional<RecordedCurve> curveOf(
    const std::vector<ValueTake::Event>& events, std::span<const std::size_t> counts,
    int component, int64_t start, int64_t end, CurveOptions options);

/**
 * Values recorded into an existing automation of the box (dates in the box,
 * flicks), over [start, end): its curve is kept outside the span and is the
 * values' inside it, in the automation's time (the box's moved by its start
 * offset, round its loop). The range grows to hold the values. `component`
 * picks the number of a vector the automation plays.
 */
SCORE_PLUGIN_RECORDING_EXPORT
std::optional<RecordedCurve> spliceCurve(
    const Automation::ProcessModel& into, const std::vector<ValueTake::Event>& events,
    int component, int64_t start, int64_t end, CurveOptions options);

//! The same over several spans of the box: the curve is kept outside them
SCORE_PLUGIN_RECORDING_EXPORT
std::optional<RecordedCurve> spliceCurve(
    const Automation::ProcessModel& into, const std::vector<ValueTake::Event>& events,
    int component, std::vector<std::pair<int64_t, int64_t>> spans, CurveOptions options);

/**
 * Touch: the spans of [start, end] where values came, each lasting `release`
 * after its last value (flicks); spans closer than that are one.
 */
SCORE_PLUGIN_RECORDING_EXPORT
std::vector<std::pair<int64_t, int64_t>> touchedSpans(
    const std::vector<ValueTake::Event>& events, int64_t start, int64_t end,
    int64_t release);
}
