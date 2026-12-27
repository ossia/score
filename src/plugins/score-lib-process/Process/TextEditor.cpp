#include "TextEditor.hpp"

#include <Process/Style/GridStyle.hpp>

#include <score/model/Skin.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QFocusEvent>
#include <QFontMetricsF>
#include <QGraphicsProxyWidget>
#include <QGraphicsScene>
#include <QGraphicsSceneMouseEvent>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPainter>
#include <QStyle>
#include <QStyleOptionFrame>
#include <QTimer>

#include <cmath>
#include <utility>

namespace Process
{
namespace
{
class Line final : public QLineEdit
{
public:
  using QLineEdit::QLineEdit;
  //! Where the style puts the text, before the margins
  QRect contents() const
  {
    QStyleOptionFrame opt;
    initStyleOption(&opt);
    return style()->subElementRect(QStyle::SE_LineEditContents, &opt, this);
  }
};

//! Its keys are neither shortcuts nor for what is below.
class TextEditor final : public QGraphicsProxyWidget
{
public:
  TextEditor(
      QGraphicsItem& over, QRectF where, const QString& text,
      std::function<void(QString)> done, const EditedText& look)
      : QGraphicsProxyWidget{&over}
      , m_line{new Line{text}}
      , m_done{std::move(done)}
      , m_ground{look.ground}
  {
    m_line->setFont(look.font);
    m_line->setFrame(false);
    m_line->setMinimumSize(1, 1);
    m_line->setAttribute(Qt::WA_TranslucentBackground);
    auto palette = m_line->palette();
    palette.setColor(QPalette::Base, Qt::transparent);
    palette.setColor(QPalette::Text, look.color);
    m_line->setPalette(palette);
    setWidget(m_line);
    setGeometry(where);
    setZValue(10.);
    m_line->selectAll();
    setFocus(Qt::OtherFocusReason);
    m_line->setFocus();
    if(auto s = over.scene())
      s->installEventFilter(this);
    connect(m_line, &QLineEdit::editingFinished, this, [this] { close(true); });
  }

private:
  void paint(
      QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget) override
  {
    painter->fillRect(rect(), m_ground());
    QGraphicsProxyWidget::paint(painter, option, widget);
  }

  void resizeEvent(QGraphicsSceneResizeEvent* event) override
  {
    // The text stays where the item draws it, without the margins of a line edit
    const QFontMetrics metrics{m_line->font()};
    const double capitals = std::round(QFontMetricsF{m_line->font()}.capHeight());
    QGraphicsProxyWidget::resizeEvent(event);
    const int top = int(std::round((m_line->height() - capitals) / 2.) + capitals)
                    - metrics.ascent();
    const auto in = m_line->contents();
    m_line->setTextMargins(
        -in.left() - 2, top - in.top(), 0, in.bottom() + 1 - top - metrics.height());
  }

  //! Not everything that is clicked takes the focus.
  bool eventFilter(QObject* watched, QEvent* event) override
  {
    if(event->type() == QEvent::GraphicsSceneMousePress && watched == scene())
      if(auto& press = static_cast<QGraphicsSceneMouseEvent&>(*event);
         !sceneBoundingRect().contains(press.scenePos()))
        close(true);
    return QGraphicsProxyWidget::eventFilter(watched, event);
  }

  //! The line only says that it is finished when its text changed.
  void focusOutEvent(QFocusEvent* event) override
  {
    QGraphicsProxyWidget::focusOutEvent(event);
    if(event->reason() != Qt::PopupFocusReason
       && event->reason() != Qt::ActiveWindowFocusReason)
      close(true);
  }

  void close(bool validated)
  {
    auto done = std::exchange(m_done, {});
    if(!done)
      return;
    // Not from the events of what is deleted
    QTimer::singleShot(
        0, this, [this, validated, text = m_line->text(), done = std::move(done)] {
      const auto over = parentItem();
      const bool focused = hasFocus();
      const auto f = std::move(done);
      const auto t = text;
      hide();
      deleteLater();
      if(focused && over->flags() & ItemIsFocusable)
        over->setFocus();
      if(validated)
        f(t);
    });
  }

  bool sceneEvent(QEvent* event) override
  {
    if(event->type() == QEvent::ShortcutOverride)
    {
      event->accept();
      return true;
    }
    return QGraphicsProxyWidget::sceneEvent(event);
  }

  void keyPressEvent(QKeyEvent* event) override
  {
    if(event->key() == Qt::Key_Escape)
      close(false);
    else
      QGraphicsProxyWidget::keyPressEvent(event);
    event->accept();
  }

  Line* m_line{};
  std::function<void(QString)> m_done;
  std::function<QColor()> m_ground;
};
}

EditedText::EditedText()
    : EditedText{[] { return GridStyle::instance().header; }}
{
}

EditedText::EditedText(std::function<QColor()> ground)
    : font{score::Skin::instance().Medium8Pt}
    , color{score::Skin::instance().Light.color()}
    , ground{std::move(ground)}
{
}

QGraphicsProxyWidget* editText(
    QGraphicsItem& over, QRectF where, const QString& text,
    std::function<void(QString)> done, const EditedText& look)
{
  return new TextEditor{over, where, text, std::move(done), look};
}

bool isTextEdited(const QGraphicsScene& scene, const QRectF& where)
{
  return ossia::any_of(scene.items(where), [](const QGraphicsItem* item) {
    return item->isVisible() && dynamic_cast<const TextEditor*>(item);
  });
}
}
