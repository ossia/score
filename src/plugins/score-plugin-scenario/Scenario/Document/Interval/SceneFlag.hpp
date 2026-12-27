#pragma once
#include <Process/Style/NumberedLabel.hpp>

#include <Scenario/Document/Interval/TriggerMark.hpp>

#include <score/widgets/ApplicationStyle.hpp>

#include <QColor>
#include <QRectF>
#include <QString>

#include <score_plugin_scenario_export.h>

class QPainter;
namespace Scenario
{
enum class SceneLook : uint8_t
{
  None,
  //! The next one is counted from it, and nothing plays
  Current,
  Playing,
  Waiting
};

//! What waits blinks, filled and hollow: whether it is filled now
SCORE_PLUGIN_SCENARIO_EXPORT
bool sceneBlink();
inline constexpr int scene_blink_period = 250;

//! Behind the scenes
SCORE_PLUGIN_SCENARIO_EXPORT
QColor sceneBackground();

//! A scene over the place it has in a grid: the number and the name on
//! its color, and what launches it. They are left out when there is no room.
struct SCORE_PLUGIN_SCENARIO_EXPORT SceneFlag
{
  enum class Part : uint8_t
  {
    None,
    //! Launches the scene
    Launch,
    //! All of it when there is no room for what launches it: `launches` is false
    Name,
    //! What is left of its place
    Band
  };

  //! `wait`: how long until it starts, shown if it waits. `onPlay`: it starts with its
  //! interval.
  SceneFlag(
      const QRectF& place, int index, const QString& name, const QColor& color,
      SceneLook look = SceneLook::None, TriggerLook trigger = TriggerLook::None,
      const QString& wait = {}, bool onPlay = false);

  Part hit(QPointF pos) const noexcept;
  //! Without the rest of its place
  QRectF nameRect() const noexcept;
  //! Empty if there is no room for it
  QRectF launchRect() const noexcept;
  //! What the text is on
  QColor ground() const;
  //! Of what is written in it
  QRectF line() const noexcept;
  //! Where a name is typed, after the number
  QRectF editRect() const;
  //! `tile`: of what launches it. `typed`: without its name, which is being typed.
  void paint(QPainter& p, score::ButtonTile tile, bool typed = false) const;

  QRectF place;
  //! Without a number when there is no room
  Process::NumberedLabel label;
  //! Empty when there is no room for it
  QString wait;
  double width{};
  QColor color;
  int index{};
  SceneLook look{};
  TriggerLook trigger{};
  bool launches{};
  bool onPlay{};
};

//! From the left of what launches a scene to its text, and what is left after the text
inline constexpr double scene_launch_width = 17.;
inline constexpr double scene_text_margin = 4.;
//! Its capitals are in the middle of the rectangle, to the pixel
SCORE_PLUGIN_SCENARIO_EXPORT
void drawSceneText(
    QPainter& p, const QRectF& in, const QString& text, bool centred = false);

//! What says that a scene starts with its interval, before the triangle: an A as on a
//! sync that triggers by itself. `left`: the middle of its left side.
inline constexpr double scene_on_play_width = 8.;
SCORE_PLUGIN_SCENARIO_EXPORT
void paintOnPlay(QPainter& p, QPointF left, const QColor& ink);
//! What launches it
SCORE_PLUGIN_SCENARIO_EXPORT
void paintSceneLaunch(
    QPainter& p, QPointF center, const QColor& over, SceneLook look, score::ButtonTile tile);
//! Same, of this color: where what is on cannot be blue
SCORE_PLUGIN_SCENARIO_EXPORT
void paintLaunchSign(
    QPainter& p, QPointF center, const QColor& sign, SceneLook look,
    score::ButtonTile tile);
}
