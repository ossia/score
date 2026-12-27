#include "TextEditor.hpp"

#include <Process/Style/GridStyle.hpp>

#include <score/graphics/TextInBox.hpp>
#include <score/model/Skin.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QCoreApplication>
#include <QCursor>
#include <QFontMetricsF>
#include <QGraphicsScene>
#include <QGraphicsSceneContextMenuEvent>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsView>
#include <QGuiApplication>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QStyleHints>
#include <QTextLayout>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <utility>

namespace Process
{
EditedText::EditedText()
    : font{score::Skin::instance().Medium8Pt}
    , color{score::Skin::instance().Light.color()}
    , ground{GridStyle::instance().header}
{
}

TextEditor::TextEditor(
    QGraphicsItem& over, QRectF where, const QString& text,
    std::function<void(QString)> done, const EditedText& look)
    : QGraphicsObject{&over}
    , m_line{std::make_unique<QLineEdit>(text)}
    , m_done{std::move(done)}
    , m_look{look}
    , m_place{where}
{
  setFlag(ItemIsFocusable);
  setFlag(ItemAcceptsInputMethod);
  setAcceptedMouseButtons(Qt::LeftButton | Qt::MiddleButton | Qt::RightButton);
  setCursor(Qt::IBeamCursor);
  setZValue(10.);
  m_line->selectAll();
  connect(m_line.get(), &QLineEdit::textChanged, this, [this] { changed(); });
  connect(m_line.get(), &QLineEdit::cursorPositionChanged, this, [this] { changed(); });
  connect(m_line.get(), &QLineEdit::selectionChanged, this, [this] { changed(); });
  connect(m_line.get(), &QLineEdit::returnPressed, this, [this] { finish(true); });
  if(auto s = over.scene())
    s->installEventFilter(this);
  setFocus(Qt::OtherFocusReason);
  changed();
}

TextEditor::~TextEditor() = default;

void TextEditor::setPlace(const QRectF& where)
{
  if(where == m_place)
    return;
  refresh();
  prepareGeometryChange();
  m_place = where;
  changed();
}

QRectF TextEditor::boundingRect() const
{
  return m_place;
}

void TextEditor::lay(QTextLayout& layout) const
{
  layout.setCacheEnabled(true);
  if(!m_preedit.isEmpty())
  {
    layout.setPreeditArea(m_line->cursorPosition(), m_preedit);
    QTextLayout::FormatRange typed;
    typed.start = m_line->cursorPosition();
    typed.length = int(m_preedit.size());
    typed.format.setFontUnderline(true);
    layout.setFormats({typed});
  }
  layout.beginLayout();
  auto line = layout.createLine();
  line.setNumColumns(int(layout.text().size() + m_preedit.size()) + 1);
  layout.endLayout();
}

double TextEditor::caretX(const QTextLayout& layout) const
{
  return layout.lineAt(0).cursorToX(m_line->cursorPosition() + m_preeditCaret);
}

void TextEditor::showCaret(const QTextLayout& layout, double width)
{
  const double caret = caretX(layout);
  const double room = std::max(1., width - 2.);
  const double whole = layout.lineAt(0).naturalTextWidth();
  m_scroll = std::clamp(m_scroll, caret - room, std::max(0., caret));
  m_scroll = std::round(std::clamp(m_scroll, 0., std::max(0., whole - room)));
}

void TextEditor::changed()
{
  QTextLayout layout{m_line->text(), m_look.font};
  lay(layout);
  showCaret(layout, m_place.width());

  m_caretShown = true;
  if(const int flash = QGuiApplication::styleHints()->cursorFlashTime();
     flash > 1 && hasFocus())
    m_blink.start(flash / 2, this);
  updateMicroFocus();
  refresh();
}

void TextEditor::refresh()
{
  if(m_look.drawnByItem)
    parentItem()->update(m_place.adjusted(-2., -2., 2., 2.));
  else
    update();
}

void TextEditor::draw(QPainter& p, const QRectF& where, const QColor& ink)
{
  QTextLayout layout{m_line->text(), m_look.font};
  lay(layout);
  if(where != m_place)
  {
    showCaret(layout, where.width());
    // Not while the scene paints
    QMetaObject::invokeMethod(
        this, [this, where] { setPlace(where); }, Qt::QueuedConnection);
  }
  const auto line = layout.lineAt(0);
  const auto toPixels = p.deviceTransform();
  // Where it is when it is not typed
  const auto at
      = score::textIn(m_look.font, toPixels, where, Qt::AlignLeft, m_line->text())
        - QPointF{m_scroll, 0.};
  const double capitals = score::capitalsIn(m_look.font, toPixels);
  const QRectF tall{
      where.x() - 1., at.y() - capitals - 3., where.width() + 1., capitals + 6.};

  p.save();
  p.setClipRect(tall & where.adjusted(-1., 0., 0., 0.), Qt::IntersectClip);
  p.setRenderHint(QPainter::Antialiasing, false);
  if(m_line->hasSelectedText())
  {
    const double from = at.x() + line.cursorToX(m_line->selectionStart());
    const double to = at.x() + line.cursorToX(m_line->selectionEnd());
    auto selection = GridStyle::instance().selection;
    selection.setAlphaF(0.55);
    p.fillRect(
        QRectF{
            std::floor(std::min(from, to)), tall.y(), std::ceil(std::abs(to - from)) + 1.,
            tall.height()},
        selection);
  }
  p.setPen(ink);
  if(m_preedit.isEmpty())
  {
    p.setFont(m_look.font);
    p.drawText(at, m_line->text());
  }
  else
  {
    layout.draw(&p, at - QPointF{0., line.ascent()});
  }
  if(m_caretShown && hasFocus() && !m_line->isReadOnly())
  {
    // On the pixels of the screen
    const double x = toPixels.map(QPointF{at.x() + caretX(layout), 0.}).x();
    const double left = toPixels.inverted().map(QPointF{std::round(x), 0.}).x();
    p.fillRect(QRectF{left, tall.y(), 1., tall.height()}, ink);
  }
  p.restore();
}

void TextEditor::paint(QPainter* p, const QStyleOptionGraphicsItem*, QWidget*)
{
  if(m_look.drawnByItem)
    return;
  p->fillRect(m_place, m_look.ground);
  draw(*p, m_place, m_look.color);
}

int TextEditor::positionAt(double x) const
{
  QTextLayout layout{m_line->text(), m_look.font};
  lay(layout);
  return layout.lineAt(0).xToCursor(x - m_place.x() + m_scroll);
}

void TextEditor::finish(bool validated)
{
  auto done = std::exchange(m_done, {});
  if(!done)
    return;
  m_blink.stop();
  refresh();
  // Not from the events of what is deleted
  QTimer::singleShot(
      0, this, [this, validated, text = m_line->text(), done = std::move(done)] {
    const auto over = parentItem();
    const bool focused = hasFocus();
    const auto f = std::move(done);
    const auto t = text;
    hide();
    refresh();
    deleteLater();
    if(focused && over->flags() & ItemIsFocusable)
      over->setFocus();
    if(validated)
      f(t);
  });
}

//! Not everything that is clicked takes the focus.
bool TextEditor::eventFilter(QObject* watched, QEvent* event)
{
  if(event->type() == QEvent::GraphicsSceneMousePress && watched == scene())
    if(const auto& press = static_cast<QGraphicsSceneMouseEvent&>(*event);
       !sceneBoundingRect().contains(press.scenePos()))
      finish(true);
  return QGraphicsObject::eventFilter(watched, event);
}

void TextEditor::timerEvent(QTimerEvent* event)
{
  if(event->timerId() != m_blink.timerId())
    return QGraphicsObject::timerEvent(event);
  m_caretShown = !m_caretShown;
  refresh();
}

void TextEditor::focusInEvent(QFocusEvent*)
{
  changed();
}

void TextEditor::focusOutEvent(QFocusEvent* event)
{
  m_blink.stop();
  refresh();
  if(event->reason() != Qt::PopupFocusReason
     && event->reason() != Qt::ActiveWindowFocusReason)
    finish(true);
}

//! Its keys are neither shortcuts nor for what is below.
bool TextEditor::sceneEvent(QEvent* event)
{
  if(event->type() == QEvent::ShortcutOverride)
  {
    event->accept();
    return true;
  }
  return QGraphicsObject::sceneEvent(event);
}

void TextEditor::keyPressEvent(QKeyEvent* event)
{
  if(event->key() == Qt::Key_Escape)
    finish(false);
  else if(event->key() != Qt::Key_Tab && event->key() != Qt::Key_Backtab)
    QCoreApplication::sendEvent(m_line.get(), event);
  event->accept();
}

void TextEditor::inputMethodEvent(QInputMethodEvent* event)
{
  m_preedit = event->preeditString();
  m_preeditCaret = int(m_preedit.size());
  for(const auto& a : event->attributes())
    if(a.type == QInputMethodEvent::Cursor)
      m_preeditCaret = std::clamp(a.start, 0, int(m_preedit.size()));
  QCoreApplication::sendEvent(m_line.get(), event);
  changed();
}

QVariant TextEditor::inputMethodQuery(Qt::InputMethodQuery query) const
{
  if(query != Qt::ImCursorRectangle)
    return m_line->inputMethodQuery(query);
  QTextLayout layout{m_line->text(), m_look.font};
  lay(layout);
  return QRectF{
      m_place.x() - m_scroll + caretX(layout), m_place.y(), 1., m_place.height()};
}

void TextEditor::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
  if(event->button() == Qt::LeftButton)
    m_line->cursorForward(
        event->modifiers() & Qt::ShiftModifier,
        positionAt(event->pos().x()) - m_line->cursorPosition());
}

void TextEditor::mouseMoveEvent(QGraphicsSceneMouseEvent* event)
{
  if(event->buttons() & Qt::LeftButton)
    m_line->cursorForward(true, positionAt(event->pos().x()) - m_line->cursorPosition());
}

void TextEditor::mouseReleaseEvent(QGraphicsSceneMouseEvent*) { }

void TextEditor::mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
  m_line->selectAll();
}

void TextEditor::contextMenuEvent(QGraphicsSceneContextMenuEvent* event)
{
  event->accept();
  const auto menu = m_line->createStandardContextMenu();
  if(const auto views = scene()->views(); !views.empty())
    menu->setParent(views.front()->window(), menu->windowFlags());
  menu->setAttribute(Qt::WA_DeleteOnClose);
  menu->popup(event->screenPos());
}

TextEditor* editText(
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
