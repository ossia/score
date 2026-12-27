#pragma once
#include <score/model/ColorReference.hpp>

#include <QGraphicsSceneMouseEvent>
#include <QGraphicsTextItem>

#include <score_lib_base_export.h>

#include <optional>
#include <verdigris>
namespace score
{
class SCORE_LIB_BASE_EXPORT TextItem final : public QGraphicsTextItem
{
  W_OBJECT(TextItem)
public:
  TextItem(QString text, QGraphicsItem* parent);

public:
  void focusOut() E_SIGNAL(SCORE_LIB_BASE_EXPORT, focusOut)

protected:
  void focusOutEvent(QFocusEvent* event) override;
};

class SCORE_LIB_BASE_EXPORT SimpleTextItem
    : public QObject
    , public QGraphicsItem
{
  W_OBJECT(SimpleTextItem)
public:
  SimpleTextItem(const score::BrushSet& col, QGraphicsItem*);

  QRectF boundingRect() const final override;
  void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
      final override;

  //! @p f must outlive the item, which keeps a reference so it can re-render
  //! on a skin change. Always a score::Skin member in practice.
  void setFont(const QFont& f);
  void setText(const QString& s);
  void setText(std::string_view s);
  void setColor(const score::BrushSet& c);
  const QString& text() const noexcept;

  //! Wider text is drawn elided; text() stays whole. 0: no limit.
  void setMaximumWidth(qreal w);
  bool elided() const noexcept { return m_elided; }
  //! What it is drawn with, where other fonts can take the place of the one given
  const QFont& paintFont() const noexcept { return m_paintFont; }
  //! How low the letters stand, when they are drawn each time and not from an image
  std::optional<qreal> baseline() const noexcept;

private:
  SimpleTextItem() = delete;
  SimpleTextItem(const SimpleTextItem&) = delete;
  SimpleTextItem(SimpleTextItem&&) = delete;
  SimpleTextItem& operator=(const SimpleTextItem&) = delete;
  SimpleTextItem& operator=(SimpleTextItem&&) = delete;
  void updateImpl();

  QRectF m_rect;
  const score::BrushSet* m_color{};
  //! Owned by the skin.
  const QFont* m_font{};

  //! m_font with merging restored, rebuilt on change so painting costs no
  //! copy.
  QFont m_paintFont;
  QString m_string;
  QString m_shown;
  QImage m_line;
  qreal m_maximumWidth{};
  bool m_elided{};
};

class SCORE_LIB_BASE_EXPORT ClickableTextItem final : public score::SimpleTextItem
{
  W_OBJECT(ClickableTextItem)
public:
  ClickableTextItem(const score::BrushSet& brush, QGraphicsItem* parent);

  void clicked() E_SIGNAL(SCORE_LIB_BASE_EXPORT, clicked)
protected:
  void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;
};
}
