#pragma once
#include <QColor>
#include <QRectF>
#include <QString>

#include <score/widgets/ApplicationStyle.hpp>

#include <cstdint>
#include <score_lib_process_export.h>

namespace score
{
class Skin;
}
namespace Process
{
//! a + (b - a) * t
[[nodiscard]] SCORE_LIB_PROCESS_EXPORT QColor
mix(const QColor& a, const QColor& b, double t) noexcept;

//! What an empty place says
enum class Place : uint8_t
{
  Rest,
  //! What there is to put it in is not there yet: close to the background
  RestLater,
  Hovered,
  //! What is dragged can go there,
  Fits,
  //! and what is not there yet is made for it,
  FitsLater,
  //! and would if it was dropped now.
  Lands,
  //! On a filled cell, next to places drawn directly on the canvas
  RestCell,
  FitsCell
};

/**
 * @brief What the processes drawn as grids share: sequencers, launcher, tracks.
 *
 * Beats alternate between two close tones, headers are cards. The notes and the
 * bars have the accent of the theme, the buttons that are on the color of the icons.
 */
struct SCORE_LIB_PROCESS_EXPORT GridStyle
{
  //! For the theme in use
  static const GridStyle& instance();

  QColor background;
  QColor cell[2];
  //! Where a cell with nothing in it is silence, and what is heard as it came.
  QColor quiet[2];
  QColor input[2];
  QColor hover;
  //! A button under the mouse
  QColor hoveredButton;
  QColor header;
  QColor selectedHeader;
  QColor accent;
  //! A button that is on
  QColor on;
  QColor light;
  //! Text which steps back, in dark themes as in light ones
  QColor label;
  QColor selection;
  //! Of the bars of a setting of the steps: behind them, their origin when it
  //! is not the bottom, and the bar of a step that is off
  QColor fieldBackground;
  QColor fieldOrigin;
  QColor offBar;

  //! The one border of what is selected, inside its rectangle, for everything that is
  //! drawn by hand: a pixel of the screen at any zoom. `radius`: of its corners
  static void
  selected(QPainter& p, const QRectF& r, double radius = 0.);
  //! Of the one that the keys and the fields are about, when it is not what is selected
  //! in the document: the same line, in gray
  static void
  current(QPainter& p, const QRectF& r, double radius = 0.);
  //! Of what plays among others like it: the same line, in the color of playback
  static void
  played(QPainter& p, const QRectF& r, double radius = 0.);
  //! Around what goes away for what is dropped on it: dashes, which stand for
  //! nothing else
  void replaced(QPainter& p, const QRectF& r) const;

  //! A cell among the selected ones
  [[nodiscard]] QColor selectedCell(const QColor& c) const noexcept;
  //! What is lit in it: it hides most of the cell
  [[nodiscard]] QColor selectedStep(const QColor& c) const noexcept;

  //! What has a color of its own, tinted so that its content and text read
  struct Tint
  {
    QColor body;
    QColor title;
    QColor border;
    QColor content;
  };
  [[nodiscard]] Tint tint(const QColor& color, bool lit = false) const noexcept;

  //! `right`: what the text leaves for something else at the right
  void button(
      QPainter& p, const QRectF& r, const QString& text, bool on, const QColor& onColor,
      bool hovered, double right = 0.) const;
  //! A setting that is on or off, a tab that is shown or not
  void toggle(
      QPainter& p, const QRectF& r, const QString& text, bool on, bool hovered,
      double right = 0.) const
  {
    button(p, r, text, on, this->on, hovered, right);
  }
  //! Of the text of a button
  [[nodiscard]] QColor buttonText(bool on) const noexcept;
  //! What plays, on a ground
  [[nodiscard]] QColor playing(const QColor& ground) const noexcept;
  //! On the tab of what plays, or, broken, of what plays next
  void playingMark(QPainter& p, const QRectF& tab, bool shown, bool next) const;
  //! The text of a button which shows a value, dimmed when it is that of another
  void value(
      QPainter& p, const QRectF& r, const QString& text, bool hovered,
      bool own = true) const;
  //! The value of a step over its bar, on fieldBackground or a selected one: no
  //! bar goes under it.
  void stepValue(QPainter& p, const QRectF& r, const QString& text) const;
  //! The height of a step while it is dragged, at the top left of what it lasts.
  //! Without room for it, only over the others when it is the one under the mouse.
  void heightValue(
      QPainter& p, const QRectF& block, const QString& text, bool pressed) const;
  //! As the sliders of the controls, filled between two positions in [0; 1]
  void slider(QPainter& p, const QRectF& r, double from, double to) const;
  //! The + of what can be added, centered in r
  void add(QPainter& p, const QRectF& r, score::ButtonTile tile) const;
  //! Something can be put there: four corners, in the middle of r if it is large,
  //! with the + under the mouse if there is room for it
  void emptyPlace(
      QPainter& p, const QRectF& r, Place place,
      score::ButtonTile tile = score::ButtonTile::None) const;
  //! A whole area where something can be put: the same around all of it, with the
  //! + and what it adds in the middle
  void emptyArea(QPainter& p, const QRectF& r, const QString& text, Place place) const;
  //! Where the corners are
  [[nodiscard]] static QRectF emptyPlaceRect(const QRectF& r) noexcept;
  //! What is clicked to add something: the + and a margin, or all of a place that is
  //! too small to have one
  [[nodiscard]] static QRectF emptyPlaceSign(const QRectF& r) noexcept;

private:
  QColor frame(QPainter& p, const QRectF& r, Place place) const;
  void reload(const score::Skin& skin);
  QColor m_restCell;
  QColor m_fitsCell;
  QColor m_fitsLater;
  int m_loadIndex{-1};
};
}
