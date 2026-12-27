#pragma once
#include <Scenario/Document/Interval/SceneFlag.hpp>

#include <QColor>
#include <QRectF>
#include <QString>

#include <score_plugin_scenario_export.h>

class QPainter;
class QPoint;
class QWidget;
namespace Scenario
{
class IntervalModel;

//! What the scenes of an interval do, in one line: the one that plays, with a sign if
//! no marker started it, the one that waits, and the next marker. In the header of a
//! box and in that of the document.
class SCORE_PLUGIN_SCENARIO_EXPORT SceneReadout
{
public:
  static constexpr double Height = 17.;

  enum class Part : uint8_t
  {
    None,
    //! Opens the menu of the scenes
    Playing,
    Waiting,
    //! Goes back to the markers, when something else plays or they are held
    Timeline
  };

  explicit SceneReadout(const IntervalModel& interval)
      : m_interval{&interval}
  {
  }

  //! In this room at most: the names are cut, then left out, then the last parts.
  //! Returns whether anything is shown differently.
  bool refresh(double room);
  //! The interval has gone past a marker since
  bool isLate() const noexcept { return markersPassed() != m_passed; }

  //! 0 when there is nothing to tell
  double width() const noexcept { return m_width; }
  bool blinks() const noexcept { return m_waiting.scene >= 0; }
  //! -1: none
  int playing() const noexcept { return m_playing.scene; }
  int waiting() const noexcept { return m_waiting.scene; }
  QString text() const;
  //! Whether something else than the markers has a say
  bool displaced() const noexcept { return m_displaced; }

  Part hit(QPointF pos) const noexcept;
  QRectF rect(Part part) const noexcept;
  QString help(Part part) const;
  //! With its top left corner at 0, 0
  void paint(QPainter& p, Part hovered, score::ButtonTile tile) const;
  void click(Part part, QPoint screenPos, QWidget* widget) const;

private:
  struct Chip
  {
    QRectF rect;
    Process::NumberedLabel label;
    //! The beats left
    QString wait;
    QColor color;
    int scene{-1};
    //! Launched by hand, or from outside
    enum Sign : uint8_t
    {
      Marker,
      Hand,
      Outside
    } sign{};

    friend bool operator==(const Chip&, const Chip&) = default;
  };
  //! -1: not playing, or none
  int markersPassed() const noexcept;
  static double margins(const Chip& c) noexcept;
  void paint(QPainter& p, const Chip& c, bool waits, score::ButtonTile tile) const;

  const IntervalModel* m_interval{};
  Chip m_playing, m_waiting;
  QRectF m_timeline;
  QString m_next;
  double m_width{};
  int m_passed{-1};
  bool m_held{};
  bool m_displaced{};
};
}
