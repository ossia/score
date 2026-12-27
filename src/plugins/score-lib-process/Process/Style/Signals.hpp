#pragma once
#include <Process/Dataflow/PortType.hpp>

#include <QPointF>
#include <QRectF>
#include <QString>

#include <array>
#include <cstdint>
#include <optional>
#include <score_lib_process_export.h>

class QPainter;
namespace Process
{
//! What goes through a lane or a pad, in the order in which it is shown
inline constexpr std::array<PortType, 5> signalTypes{
    PortType::Audio, PortType::Midi, PortType::Message, PortType::Texture,
    PortType::Geometry};

//! The place of a type in signalTypes.
constexpr std::size_t signalIndex(PortType t) noexcept
{
  std::size_t i = 0;
  while(i < signalTypes.size() - 1 && signalTypes[i] != t)
    i++;
  return i;
}

//! One bit for each of signalTypes: an effect hears and gives a type, a source only
//! gives it.
struct Signals
{
  uint8_t hears{};
  uint8_t gives{};

  bool hasIn(PortType t) const noexcept { return hears >> signalIndex(t) & 1; }
  bool hasOut(PortType t) const noexcept { return gives >> signalIndex(t) & 1; }
  void addIn(PortType t) noexcept { hears |= uint8_t(1 << signalIndex(t)); }
  void addOut(PortType t) noexcept { gives |= uint8_t(1 << signalIndex(t)); }
  //! It hears notes and gives none.
  bool isPlayed() const noexcept
  {
    return hasIn(PortType::Midi) && !hasOut(PortType::Midi);
  }
  bool operator==(const Signals&) const noexcept = default;
};

/**
 * @brief The inputs and outputs of a lane in its header, the same in all of them.
 *
 * A circle for each type, in the color of its ports, around an arrow.
 */
[[nodiscard]] SCORE_LIB_PROCESS_EXPORT double signalsWidth(Signals s) noexcept;
//! From \p left, which is in the middle of its height. \p rings: what it gives that is
//! shown as a ring, as Signals::gives.
SCORE_LIB_PROCESS_EXPORT void
drawSignals(QPainter& p, QPointF left, Signals s, uint8_t rings = 0);
//! At the right of the line of a name, unless it takes some of the \p name, the width
//! of it all. What it takes of the line.
SCORE_LIB_PROCESS_EXPORT double
paintSignals(QPainter& p, const QRectF& line, double name, Signals s);
//! Whether paintSignals() draws them
[[nodiscard]] SCORE_LIB_PROCESS_EXPORT bool
hasRoomForSignals(const QRectF& line, double name, Signals s) noexcept;
struct Signal
{
  PortType type{};
  bool input{};
};
//! The circle that paintSignals() draws there, with the same arguments
[[nodiscard]] SCORE_LIB_PROCESS_EXPORT std::optional<Signal>
signalAt(QPointF pos, const QRectF& line, double name, Signals s) noexcept;
//! "Hears: Audio. Gives: Audio, MIDI". Empty without signals.
[[nodiscard]] SCORE_LIB_PROCESS_EXPORT QString signalsText(Signals s);
}
