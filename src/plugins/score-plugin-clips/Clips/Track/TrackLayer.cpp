#include "TrackLayer.hpp"

#include <Process/Style/ScenarioStyle.hpp>
#include <Process/TextEditor.hpp>

#include <Scenario/Commands/Metadata/ChangeElementName.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/model/Skin.hpp>
#include <score/tools/Bind.hpp>

#include <QFontMetricsF>
#include <QPainter>

#include <algorithm>

namespace Clips::Track
{
HeaderDelegate::HeaderDelegate(
    const Process::ProcessModel& proc, const Process::Context& ctx)
    : DefaultHeaderDelegate{proc, ctx}
{
  const auto& track = safe_cast<const Model&>(proc);
  con(track, &Model::clipsChanged, this, [this] { updateText(); });
  con(track, &Model::contentsChanged, this, [this] { updateText(); });
  con(track.metadata(), &score::ModelMetadata::NameChanged, this,
      [this] { updateText(); });
  updateText();
}

HeaderDelegate::~HeaderDelegate() = default;

void HeaderDelegate::paint(
    QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
{
  if(m_editor && m_editor->isVisible() && m_lastPen)
    m_editor->draw(*painter, m_editor->place(), m_lastPen->color());
  else
    DefaultHeaderDelegate::paint(painter, option, widget);
}

void HeaderDelegate::updateText()
{
  const auto& meta = m_model.metadata();
  auto text = meta.touchedName() ? meta.getName() : m_model.prettyName();
  if(const auto kind = safe_cast<const Model&>(m_model).kind(); !kind.isEmpty())
    text += QStringLiteral(" (%1)").arg(kind);
  auto& style = Process::Style::instance();
  const QPen& pen = m_sel ? style.IntervalHeaderTextPen() : textPen(style, m_model);
  if(&pen == m_lastPen && text == m_lastText)
    return;
  m_line = Process::makeGlyphs(text, pen);
  m_lastPen = &pen;
  m_lastText = text;
}

QRectF HeaderDelegate::nameRect() const
{
  // As DefaultHeaderDelegate draws it
  const double x = 4. + m_portEndX;
  const auto r = boundingRect();
  const double w = m_line.width() / m_line.devicePixelRatio();
  return QRectF{x, r.y(), std::max(w, 40.), r.height()} & r;
}

void HeaderDelegate::editName()
{
  delete m_editor.data();
  // On the line of the text that is there
  const auto& font = score::Skin::instance().Medium8Pt;
  const QFontMetricsF metrics{font};
  const double middle = 2. + metrics.ascent() - metrics.capHeight() / 2.;
  const auto name = nameRect();
  const double width
      = std::min(std::max(name.width(), 120.), boundingRect().right() - name.x());
  Process::EditedText look;
  look.drawnByItem = true;
  m_editor = Process::editText(
      *this, QRectF{name.x(), middle - 8., width, 16.}, m_model.metadata().getName(),
      [track = QPointer{&m_model}, &ctx = m_context.commandStack](const QString& name) {
    if(track && !name.isEmpty() && name != track->metadata().getName())
      CommandDispatcher<>{ctx}.submit(
          new Scenario::Command::ChangeElementName<Process::ProcessModel>{*track, name});
  }, look);
}
}
