#pragma once
#include <QGraphicsItem>
#include <QPointF>
#include <QPointer>
#include <QRectF>
#include <QString>
#include <QTransform>

#include <functional>
#include <optional>
#include <score_lib_process_export.h>

class QFont;
namespace score
{
class QGraphicsPixmapButton;
}
namespace Process
{
//! The text of a title, where it is drawn
struct TitleLine
{
  //! At the left of its first letter, over the ascent of the font
  QPointF corner;
  const QFont* font{};
  QString text;
  //! What the icon does not go past
  double right{};
  //! It was drawn before, in an image for the screen: see makeGlyphs
  bool image{};
  //! The middle of the other icons of the line, where there are some: the icon is on
  //! theirs, and not on that of the letters.
  std::optional<double> icons{};
  //! What score::drawTextIn draws it in, from its left: that gives the corner
  std::optional<QRectF> box{};
};

//! A text that score::drawTextIn draws in \p where, from its left
[[nodiscard]] SCORE_LIB_PROCESS_EXPORT TitleLine
titleLine(const QFont& font, const QRectF& where, const QString& text);

//! The place of the icon after a title
struct TitleIcon
{
  //! Of its corner
  QPointF pos;
  //! What is left for the text, where all of it does not fit
  std::optional<double> text;

  bool operator==(const TitleIcon&) const noexcept = default;
};

//! What an icon after a title takes, with the gap before it
inline constexpr double titleIconWidth = 15.;

//! The same distance from what is drawn of all titles, centred on their capitals, on
//! whole pixels of the screen. None when there is no room for it.
[[nodiscard]] SCORE_LIB_PROCESS_EXPORT std::optional<TitleIcon>
placeTitleIcon(const TitleLine& line, const QTransform& toPixels);

//! Tells when a title is pointed at, where the other items of what it is the title of
//! take the mouse. It has the coordinates of its parent, and leaves it the clicks.
class SCORE_LIB_PROCESS_EXPORT TitleZone final : public QGraphicsItem
{
public:
  TitleZone(QGraphicsItem* parent, std::function<void()> changed);

  void setRect(const QRectF& r);
  [[nodiscard]] bool pointed() const noexcept { return m_pointed; }

  [[nodiscard]] QRectF boundingRect() const override { return m_rect; }
  void paint(QPainter*, const QStyleOptionGraphicsItem*, QWidget*) override { }

private:
  void hoverEnterEvent(QGraphicsSceneHoverEvent* event) override;
  void hoverLeaveEvent(QGraphicsSceneHoverEvent* event) override;

  QRectF m_rect;
  std::function<void()> m_changed;
  bool m_pointed{};
};

/**
 * @brief Opens something in full view, at the right of its title.
 *
 * It is there while the title is pointed at.
 */
class SCORE_LIB_PROCESS_EXPORT FullViewIcon
{
public:
  //! \p title: the one that is pointed at, if what it names has a full view. Without
  //! any room for the icon, a double click still does what it does.
  FullViewIcon(
      QGraphicsItem& over, std::function<std::optional<TitleLine>()> title,
      std::function<void()> open);
  ~FullViewIcon();
  FullViewIcon(const FullViewIcon&) = delete;
  FullViewIcon& operator=(const FullViewIcon&) = delete;

  //! What is pointed at may be another title.
  void refresh();
  //! From where the title is painted: it moves with it.
  void painted() const;

  //! What there is for the text of the title, while the icon does not leave it all
  [[nodiscard]] std::optional<double> textWidth() const noexcept;
  [[nodiscard]] score::QGraphicsPixmapButton* button() const noexcept;

private:
  [[nodiscard]] std::optional<TitleIcon> place() const;

  QPointer<score::QGraphicsPixmapButton> m_button;
  std::function<std::optional<TitleLine>()> m_title;
  std::optional<TitleIcon> m_place;
};
}
