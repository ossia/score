#pragma once
#include <Process/Style/NumberedLabel.hpp>

#include <Scenario/Document/Interval/SceneFlag.hpp>

#include <score/widgets/ApplicationStyle.hpp>

#include <QColor>
#include <QRectF>
#include <QString>

#include <score_plugin_scenario_export.h>

class QPainter;
namespace Process
{
class TextEditor;
}
namespace Scenario
{
//! A scene in a row, which starts at its left: its name over a line in its color,
//! and what launches it. The triangle goes first when there is no room, then the
//! name, then the number.
struct SCORE_PLUGIN_SCENARIO_EXPORT SceneTag
{
  enum class Part : uint8_t
  {
    None,
    Launch,
    Name,
    //! When it is selected: what its launch waits for, and what removes it
    Quantization,
    Remove
  };

  struct Style
  {
    double height{};
    //! From the left to the triangle, or to the text when there is none
    double lead{};
    //! From the triangle to the text
    double launch{};
    //! After the text
    double margin{};
    //! How much of the color is behind what plays
    double playing{};
  };
  //! On the scene marker row, on `sceneBackground`
  static const Style row;
  //! A button, with a ground of its own
  static const Style button;

  int index{};
  QColor color;
  SceneLook look{};
  TriggerLook trigger{};
  bool selected{};
  //! The scenes are off
  bool muted{};

  //! Its name is being typed: it has the room for it, over what comes next, and it draws it.
  Process::TextEditor* editor{};

  //! `covered`: how much of its left is under something else. `quantization`: shown if it is
  //! selected.
  void
  layOut(const Style& style, QPointF topLeft, double room, const QString& name,
         double covered = 0., const QString& quantization = {});
  //! In the middle of this width, without a triangle
  void layOutPlain(const Style& style, const QRectF& rect, Process::NumberedLabel label);

  //! As wide as it is, with what it has of the color
  QRectF rect;
  //! Without a number when there is no room
  Process::NumberedLabel label;
  QString wait;
  //! Empty when there is no room for them
  QRectF launchRect;
  QRectF waitRect;
  QRectF removeRect;
  double textX{};
  //! Of the name that is typed. Empty when there is none, or no room
  QRectF typedRect;
  //! Of its left, under something else
  double reserved{};
  const Style* style{};

  Part hit(QPointF pos) const noexcept;
  //! `tile`: behind the part that is pointed at
  void paint(
      QPainter& p, const QColor& ground, Part hovered = Part::None,
      score::ButtonTile tile = score::ButtonTile::None) const;

  static double textWidth(const QString& text);
};

//! On and off, in 15 pixels
SCORE_PLUGIN_SCENARIO_EXPORT
void paintSceneLink(
    QPainter& p, QPointF center, bool on, const QColor& ground, score::ButtonTile tile);
//! Same, for whether the markers start the scenes
void paintSceneMarkers(
    QPainter& p, QPointF center, bool on, const QColor& ground, score::ButtonTile tile);
SCORE_PLUGIN_SCENARIO_EXPORT
void paintSceneAdd(
    QPainter& p, QPointF center, const QColor& ground, score::ButtonTile tile);
}
