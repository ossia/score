#include "TrackLayer.hpp"

#include <Process/LiveTake.hpp>
#include <Process/Style/Blink.hpp>
#include <Process/Style/Pixmaps.hpp>
#include <Process/Style/ScenarioStyle.hpp>
#include <Process/TextEditor.hpp>

#include <Scenario/Commands/Metadata/ChangeElementName.hpp>

#include <Clips/Commands/ClipCommands.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/graphics/widgets/QGraphicsPixmapToggle.hpp>
#include <score/model/Skin.hpp>
#include <score/tools/Bind.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QFontMetricsF>
#include <QPainter>

#include <algorithm>
#include <utility>

namespace Clips::Track
{
HeaderDelegate::HeaderDelegate(
    const Process::ProcessModel& proc, const Process::Context& ctx)
    : DefaultHeaderDelegate{proc, ctx}
{
  const auto& track = safe_cast<const Model&>(proc);

  m_arm = new score::QGraphicsPixmapToggle{{}, {}, this};
  m_portGap = Process::headerIconPitch;
  m_blinking.setInterval(Process::blink_period);
  connect(&m_blinking, &QTimer::timeout, this, &HeaderDelegate::showArm);
  showRecording();
  addButton(*m_arm);
  m_arm->setToolTip(QObject::tr("Record takes in this track"));
  m_arm->setState(track.armed());
  layout();

  connect(
      m_arm, &score::QGraphicsPixmapToggle::toggled, this, [this, &track](bool armed) {
    if(armed != track.armed())
      CommandDispatcher<>{m_context.commandStack}.submit(
          new SetTrackArmed{track, armed});
  });
  con(track, &Model::armedChanged, this, [this](bool b) { m_arm->setState(b); });
  con(score::Skin::instance(), &score::Skin::changed, this,
      &HeaderDelegate::showRecording);
  auto& live = Process::LiveTakes::instance();
  const auto follow = [this](Process::LiveTake* take) {
    if(take->host != &m_model)
      return;
    connect(
        take, &Process::LiveTake::changed, this, &HeaderDelegate::showRecording,
        Qt::UniqueConnection);
    showRecording();
  };
  con(live, &Process::LiveTakes::added, this, follow);
  con(live, &Process::LiveTakes::removed, this, &HeaderDelegate::showRecording);
  std::ranges::for_each(live.takes(), follow);
  con(track, &Model::clipsChanged, this, [this] { updateText(); });
  con(track, &Model::contentsChanged, this, [this] { updateText(); });
  con(track.metadata(), &score::ModelMetadata::NameChanged, this,
      [this] { updateText(); });
  updateText();
}

HeaderDelegate::~HeaderDelegate() = default;

void HeaderDelegate::showRecording()
{
  const bool records = ossia::any_of(
      Process::LiveTakes::instance().takes(),
      [this](const auto* take) { return take->host == &m_model && take->recording; });
  if(!records)
    m_blinking.stop();
  else if(!m_blinking.isActive())
    m_blinking.start();
  showArm();
}

void HeaderDelegate::showArm()
{
  const auto& pixmaps = Process::Pixmaps::instance();
  const auto& on = !m_blinking.isActive() ? pixmaps.record_on
                   : Process::blink()     ? pixmaps.recording
                                          : pixmaps.record_off;
  if(std::exchange(m_armIcon, on.cacheKey()) != on.cacheKey())
    m_arm->setPixmaps(on, pixmaps.record_off);
}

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
  layout();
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
