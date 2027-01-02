#pragma once
#include <QString>
#include <Qt>

#include <score_lib_process_export.h>

#include <limits>

class QColor;
class QPainter;
class QRectF;
namespace Process
{
//! What is called by a number and a name, as the interface says it in plain text, in menus
//! and lists: "0 - Verse". The number alone without a name.
SCORE_LIB_PROCESS_EXPORT QString numberedText(int number, const QString& name);

/**
 * The same where it is painted: the number first, bold and in a color of its own, then the
 * name. Without room for some letters of the name, the number alone. In the font of the
 * skin for small texts, whatever the painter has.
 */
struct SCORE_LIB_PROCESS_EXPORT NumberedLabel
{
  NumberedLabel() noexcept = default;
  NumberedLabel(
      int number, const QString& name,
      double room = std::numeric_limits<double>::infinity());

  //! The width of the number alone
  [[nodiscard]] static double numberWidth(int number);
  //! Where the name starts after a number, from the left of it
  [[nodiscard]] static double nameLeft(int number);

  //! `color`: of the number, made readable on `ground`; `ink`: of the name
  void paint(
      QPainter& p, const QRectF& in, const QColor& ground, const QColor& color,
      const QColor& ink, Qt::Alignment align = Qt::AlignLeft) const;

  //! At the left of `in`, one and the other
  void paintNumber(
      QPainter& p, const QRectF& in, const QColor& ground, const QColor& color) const;
  void paintName(QPainter& p, const QRectF& in, const QColor& ink) const;

  QString number;
  //! Shortened if it has to be
  QString name;
  //! Of all of it, in whole pixels. It can be more than the room for the number alone.
  double width{};

  friend bool operator==(const NumberedLabel&, const NumberedLabel&) noexcept = default;
};
}
