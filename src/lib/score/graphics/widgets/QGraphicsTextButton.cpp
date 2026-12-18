#include <score/graphics/widgets/Constants.hpp>
#include <score/graphics/widgets/QGraphicsTextButton.hpp>
#include <score/model/Skin.hpp>
#include <score/tools/FileDrag.hpp>

#include <QFileInfo>
#include <QFontMetricsF>
#include <QGraphicsSceneMouseEvent>
#include <QMimeData>
#include <QUrl>
#include <QPainter>
#include <QTextLayout>
#include <QTimer>

#include <wobjectimpl.h>

W_OBJECT_IMPL(score::QGraphicsTextButton);
namespace score
{

QGraphicsTextButton::QGraphicsTextButton(QString text, QGraphicsItem* parent)
    : QGraphicsItem{parent}
{
  setAcceptDrops(true);
  m_string = std::move(text);
  auto& skin = score::Skin::instance();
  updateBounds();
  setCursor(skin.CursorPointingHand);
}

void QGraphicsTextButton::bang()
{
  m_pressed = true;
  QTimer::singleShot(32, this, [this] {
    m_pressed = false;
    update();
  });
  update();
}

void QGraphicsTextButton::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
  m_pressed = true;
  pressed();
  update();
  event->accept();
}

void QGraphicsTextButton::mouseMoveEvent(QGraphicsSceneMouseEvent* event)
{
  m_pressed = true;
  pressed();
  update();
  event->accept();
}

void QGraphicsTextButton::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
  m_pressed = false;
  pressed();
  update();
  event->accept();
}

void QGraphicsTextButton::dragEnterEvent(QGraphicsSceneDragDropEvent* event)
{
  // Taken even when refused, which the move that follows shows
  event->accept();
}

void QGraphicsTextButton::dragMoveEvent(QGraphicsSceneDragDropEvent* event)
{
  event->setAccepted(!refusesFileDrag(*this, *event->mimeData()));
}

void QGraphicsTextButton::dragLeaveEvent(QGraphicsSceneDragDropEvent* event)
{
  event->accept();
}

void QGraphicsTextButton::dropEvent(QGraphicsSceneDragDropEvent* event)
{
  auto m = event->mimeData();
  if(refusesFileDrag(*this, *m))
  {
    event->ignore();
    return;
  }
  // score's own data, even with files, is for dropUnhandled
  if(isPlainFileDrag(*m))
  {
    const auto& urls = m->urls();
    auto url = urls.front().toLocalFile();
    if(QFileInfo::exists(url))
    {
      dropped(url);
    }
  }
  else
  {
    dropUnhandled(m);
  }

  update();
  event->accept();
}

void QGraphicsTextButton::paint(
    QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
{
  auto& skin = score::Skin::instance();

  const QRectF brect = boundingRect().adjusted(1, 1, -1, -1);

  painter->setPen(skin.NoPen);
  painter->setBrush(skin.Emphasis2.main.brush);
  painter->drawRoundedRect(brect, 1, 1);

  if(!m_string.isEmpty())
  {
    painter->setPen(skin.Base4.main.pen2);
    painter->setRenderHint(QPainter::Antialiasing, false);
    painter->setFont(skin.Medium10Pt);
    const QRectF inner = brect.adjusted(3, 0, -3, 0);
    const QString text = QFontMetricsF{skin.Medium10Pt}.elidedText(
        m_string, Qt::ElideRight, inner.width());
    painter->drawText(inner, text, QTextOption(Qt::AlignCenter));
  }
}

void QGraphicsTextButton::updateBounds()
{
  auto& skin = score::Skin::instance();
  if(m_string.isEmpty())
    m_string = "Open File";
  QTextLayout layout(m_string, skin.Medium12Pt);
  layout.beginLayout();
  auto line = layout.createLine();
  layout.endLayout();

  // As tall as a combobox, its text on the same line: the file and folder
  // choosers sit in rows of controls
  m_rect = line.naturalTextRect();
  m_rect.setHeight(defaultSliderSize.height());
  m_rect.moveTopLeft({0., 0.});
}

QRectF QGraphicsTextButton::boundingRect() const
{
  return m_rect;
}

}
