#pragma once
#include <score/model/ColorReference.hpp>
#include <score/model/Identifier.hpp>

#include <ossia/network/value/value.hpp>

#include <QString>

#include <score_plugin_nodal_export.h>

#include <algorithm>
#include <cstdint>
#include <optional>
#include <vector>

namespace Process
{
class ProcessModel;
}
namespace NoteRack
{
//! How long a pad plays. Saved by name.
enum class Gate : uint8_t
{
  //! While a note is held.
  Hold,
  //! From a hit to the next one.
  Toggle
};

//! A graph that a note starts. Its place in the list is only where it is shown.
struct Pad
{
  //! Stays the same for as long as the pad is there, whatever it has: from 1 on.
  int32_t id{};
  float pan{0.f};
  float volume{1.f};
  //! Among the children of the rack. A pad without one can still cut others.
  OptionalId<Process::ProcessModel> graph;
  //! What makes the sound, among the children of the graph.
  OptionalId<Process::ProcessModel> source;
  //! The pads that a hit of this one cuts.
  std::vector<int32_t> cuts;
  QString name;
  //! None: that of the theme.
  score::ColorRef color{};
  //! What the values go back to when the pad closes; without one, they stay.
  ossia::value backTo;
  //! The note it answers to, or the lowest of them.
  uint8_t note{36};
  //! How many it answers to over that one: they go with it wherever it goes.
  uint8_t notesAbove{};
  //! The one its graph receives for the lowest note; without one, the same. The
  //! others are as far from it as their keys are.
  std::optional<uint8_t> sends;
  //! Without one, that of the rack.
  std::optional<Gate> gate;
  bool mute{};
  bool solo{};
  bool cutsItself{};
  //! Its images have the time of the score, and not that since the last hit.
  bool runsFreely{};

  uint8_t sentNote() const noexcept { return sends.value_or(note); }
  uint8_t lastNote() const noexcept
  {
    return uint8_t(std::min(note + notesAbove, 127));
  }
  bool operator==(const Pad&) const noexcept = default;
};

//! The pads are shown by banks of 16 notes. The first one has the note 4, so that
//! one of them has those of the usual controllers, from 36 on. The last one ends
//! with the four lowest notes.
inline constexpr int banks = 8;
constexpr int bankOf(int note) noexcept
{
  return ((note + 124) & 0x7F) / 16;
}
constexpr int noteOf(int bank, int place) noexcept
{
  return (bank * 16 + place + 4) & 0x7F;
}

//! Middle C, 60, is C4.
[[nodiscard]] SCORE_PLUGIN_NODAL_EXPORT QString noteName(int note);

//! "C2", or "C2 - B3" for several
[[nodiscard]] SCORE_PLUGIN_NODAL_EXPORT QString notesName(const Pad& p);

[[nodiscard]] SCORE_PLUGIN_NODAL_EXPORT QString gateName(Gate g);

SCORE_PLUGIN_NODAL_EXPORT void normalize(Pad& p) noexcept;

//! With this pad and all those that it cuts cutting each other
[[nodiscard]] SCORE_PLUGIN_NODAL_EXPORT std::vector<Pad>
cutEachOther(std::vector<Pad> pads, int32_t pad);

//! Neither muted, nor put aside by the solo of another.
SCORE_PLUGIN_NODAL_EXPORT
bool isEnabled(const std::vector<Pad>& pads, const Pad& p) noexcept;
}
