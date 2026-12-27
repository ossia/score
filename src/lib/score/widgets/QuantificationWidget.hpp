#pragma once
#include <ossia/editor/scenario/time_signature.hpp>

#include <QComboBox>
#include <QIcon>
#include <QLineEdit>

#include <score_lib_base_export.h>

#include <functional>
#include <utility>
#include <vector>
#include <verdigris>

class QPainter;
namespace score
{
//! An arrow which waits at a line: a short one for a part of a bar, a double one for
//! bars, none for a rate of 0, which does not wait. 16 pixels wide and high.
SCORE_LIB_BASE_EXPORT void
paintQuantization(QPainter& p, QPointF topLeft, double rate, const QColor& color);
//! Empty below 0: that of something else
[[nodiscard]] SCORE_LIB_BASE_EXPORT QIcon quantizationIcon(double rate);
//! What it draws in 16 x 16, for the menus and the lists
[[nodiscard]] SCORE_LIB_BASE_EXPORT QIcon
glyphIcon(const std::function<void(QPainter&, const QColor&)>& paint);

class SCORE_LIB_BASE_EXPORT QuantificationWidget : public QComboBox
{
  W_OBJECT(QuantificationWidget)
public:
  explicit QuantificationWidget(QWidget* parent = nullptr);

  //! In the order of the items: their name and their rate, -1 for the first one
  //! which leaves it to something else.
  [[nodiscard]] static std::vector<std::pair<QString, double>> choices();

  double quantification() const noexcept;
  void setQuantification(double d);

  void quantificationChanged(double d)
      E_SIGNAL(SCORE_LIB_BASE_EXPORT, quantificationChanged, d)
};

class SCORE_LIB_BASE_EXPORT TimeSignatureWidget : public QLineEdit
{
public:
  explicit TimeSignatureWidget();

  void setSignature(std::optional<ossia::time_signature> t);

  std::optional<ossia::time_signature> signature() const;
};

}
