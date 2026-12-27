#pragma once
#include <Process/StepGrid/StepGrid.hpp>

#include <score/model/Identifier.hpp>

#include <QString>

#include <score_plugin_nodal_export.h>

#include <cstdint>
#include <vector>

namespace Process
{
class ProcessModel;
}
namespace EffectSequencer
{
//! Where a lane is cut while its steps are off. As ossia::lane_cut. Saved by name.
enum class CutMode : uint8_t
{
  //! It hears nothing and is not heard.
  Both,
  //! It hears nothing more, and rings.
  Input,
  //! It keeps hearing, and is not heard.
  Output
};

//! Saved by name.
enum class Routing : uint8_t
{
  //! Each lane takes what the one above made.
  Series,
  //! Each lane takes the input, and the results are combined.
  Parallel
};

//! An effect the steps open. Its place in the list is its place in the signal,
//! in every pattern.
struct Lane
{
  //! What the patterns know it by.
  int32_t id{};
  float mix{1.f};
  float pan{0.f};
  float volume{1.f};
  //! The process the signal goes through, among the children of the sequencer.
  Id<Process::ProcessModel> graph{};
  QString name;
  CutMode cut{CutMode::Both};
  bool bypassed{};
  bool solo{};
  //! Of one that hears notes and gives none: those held when its steps start are
  //! played again there, and end with them.
  bool heldNotes{true};

  bool operator==(const Lane&) const noexcept = default;
};

using Pattern = Process::StepGrid;

SCORE_PLUGIN_NODAL_EXPORT void normalize(Lane& l) noexcept;

//! Used: neither bypassed, nor put aside by the solo of another.
SCORE_PLUGIN_NODAL_EXPORT
bool isEnabled(const std::vector<Lane>& lanes, const Lane& l) noexcept;
}
