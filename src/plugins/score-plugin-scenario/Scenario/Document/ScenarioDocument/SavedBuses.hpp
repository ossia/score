#pragma once
#include <score/model/path/Path.hpp>
#include <score/serialization/DataStreamVisitor.hpp>

#include <QObjectList>

#include <score_plugin_scenario_export.h>

#include <vector>

namespace score
{
struct DocumentContext;
}
namespace Scenario
{
class IntervalModel;
class ScenarioDocumentModel;

struct SavedBus
{
  Path<IntervalModel> path;
  //! The command removes it.
  bool removed{};
  //! Another bus was soloed: it must come back silent.
  bool silenced{};
};

//! The buses of the document in their order.
using SavedBuses = std::vector<SavedBus>;

//! The buses in these objects, for a command that removes them.
SCORE_PLUGIN_SCENARIO_EXPORT SavedBuses
saveBuses(const QObjectList& objs, const score::DocumentContext& ctx);
//! Once the objects are back.
SCORE_PLUGIN_SCENARIO_EXPORT void
restoreBuses(const SavedBuses& buses, const score::DocumentContext& ctx);

//! For an undo that destroys and recreates intervals: the solo mutes are only
//! computed again when the outermost scope ends, and the buses of `restored`
//! that were silenced are silent as soon as they play again.
class SCORE_PLUGIN_SCENARIO_EXPORT SoloMuteScope
{
public:
  //! `restored` must outlive the scope.
  explicit SoloMuteScope(
      const score::DocumentContext& ctx, const SavedBuses* restored = nullptr);
  ~SoloMuteScope();

  SoloMuteScope(const SoloMuteScope&) = delete;
  SoloMuteScope(SoloMuteScope&&) = delete;
  SoloMuteScope& operator=(const SoloMuteScope&) = delete;
  SoloMuteScope& operator=(SoloMuteScope&&) = delete;

private:
  ScenarioDocumentModel& m_doc;
  const SavedBuses* m_outer{};
};
}

template <>
struct is_custom_serialized<Scenario::SavedBus> : std::true_type
{
};

template <>
struct TSerializer<DataStream, Scenario::SavedBus>
{
  static void readFrom(DataStream::Serializer& s, const Scenario::SavedBus& b)
  {
    s.readFrom(b.path.unsafePath());
    s.stream() << b.removed << b.silenced;
  }

  static void writeTo(DataStream::Deserializer& s, Scenario::SavedBus& b)
  {
    s.writeTo(b.path.unsafePath());
    s.stream() >> b.removed >> b.silenced;
  }
};
