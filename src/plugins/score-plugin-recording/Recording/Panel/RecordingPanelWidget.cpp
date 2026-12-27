#include "RecordingPanelWidget.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/Execution/PortTap.hpp>
#include <Process/LiveTake.hpp>
#include <Process/Process.hpp>

#include <Scenario/Application/TakeHost.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <Execution/DocumentPlugin.hpp>
#include <Recording/ApplicationPlugin.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/ModelMetadata.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/SetIcons.hpp>

#include <core/document/Document.hpp>

#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QMouseEvent>
#include <score/model/Skin.hpp>

#include <QPainter>
#include <QScrollArea>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <span>

namespace Recording
{
namespace
{
//! A level for sound, a light for notes and values
class Meter final : public QWidget
{
public:
  Meter(Process::PortType t, const float& level, QWidget* parent)
      : QWidget{parent}
      , m_type{t}
      , m_level{level}
  {
    setFixedSize(m_type == Process::PortType::Audio ? 60 : 12, 12);
  }

  void paintEvent(QPaintEvent*) override
  {
    QPainter p{this};
    p.setRenderHint(QPainter::Antialiasing, true);
    const QRectF r = QRectF{rect()}.adjusted(0.5, 2.5, -0.5, -2.5);
    const auto& skin = score::Skin::instance();
    const QColor off = skin.Emphasis2.main.brush.color();
    const QColor ok = skin.Pulse1.main.brush.color();
    if(m_type == Process::PortType::Audio)
    {
      p.fillRect(r, off);
      const double l = std::clamp(double(m_level), 0., 1.);
      // Red from -3 dB
      const QColor on = l > 0.7 ? skin.Tender1.main.brush.color() : ok;
      p.fillRect(QRectF{r.left(), r.top(), r.width() * l, r.height()}, on);
    }
    else
    {
      QColor on = ok;
      on.setAlphaF(std::clamp(m_level, 0.f, 1.f));
      const QRectF dot{rect().center().x() - 4., rect().center().y() - 4., 8., 8.};
      p.setPen(Qt::NoPen);
      p.setBrush(off);
      p.drawEllipse(dot);
      p.setBrush(on);
      p.drawEllipse(dot);
    }
  }

private:
  Process::PortType m_type;
  const float& m_level;
};


//! A label that selects its process when clicked
class NameLabel final : public QLabel
{
public:
  NameLabel(const QString& s, std::function<void()> f, QWidget* parent)
      : QLabel{s, parent}
      , m_clicked{std::move(f)}
  {
    setCursor(Qt::PointingHandCursor);
  }
  void mousePressEvent(QMouseEvent* e) override
  {
    if(e->button() == Qt::LeftButton)
      m_clicked();
  }

private:
  std::function<void()> m_clicked;
};
}

RecordingPanelWidget::RecordingPanelWidget(const score::GUIApplicationContext& ctx)
    : m_ctx{ctx}
{
  auto lay = new QVBoxLayout{this};
  lay->setContentsMargins(6, 6, 6, 6);
  lay->setSpacing(6);

  // The transport's buttons, sharing their state
  auto& plug = ctx.guiApplicationPlugin<ApplicationPlugin>();
  {
    auto buttons = new QHBoxLayout;
    for(QAction* a : {plug.recordAction(), plug.captureAction()})
    {
      if(!a)
        continue;
      auto b = new QToolButton{this};
      b->setDefaultAction(a);
      b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
      b->setAutoRaise(true);
      buttons->addWidget(b);
    }
    buttons->addStretch(1);
    lay->addLayout(buttons);
  }

  m_empty = new QLabel{
      tr("No process is armed for recording. Arm one from the Record menu of its "
         "output, or from its node, or a track with its tape."),
      this};
  m_empty->setWordWrap(true);
  m_empty->setEnabled(false);
  lay->addWidget(m_empty);

  auto scroll = new QScrollArea{this};
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  auto inner = new QWidget{scroll};
  m_list = new QVBoxLayout{inner};
  m_list->setContentsMargins(0, 0, 0, 0);
  m_list->setSpacing(2);
  m_list->addStretch(1);
  scroll->setWidget(inner);
  lay->addWidget(scroll, 1);

  // Later: the arm button of a row is what disarms it, from its own signal
  connect(
      &Process::RecordArm::instance(), &Process::RecordArm::armedChanged, this,
      [this](const Process::Port*, bool) { rebuild(); }, Qt::QueuedConnection);
  connect(
      &Process::RecordArm::instance(), &Process::RecordArm::hostsChanged, this,
      [this] { rebuild(); }, Qt::QueuedConnection);

  // What they play, while the panel shows
  m_timer.setInterval(40);
  connect(&m_timer, &QTimer::timeout, this, &RecordingPanelWidget::refreshLevels);
  m_timer.start();
  rebuild();
}

RecordingPanelWidget::~RecordingPanelWidget() = default;

void RecordingPanelWidget::setDocument(const score::DocumentContext* doc)
{
  m_doc = doc;
  m_document = doc ? &doc->document : nullptr;
  rebuild();
}

void RecordingPanelWidget::select(const Process::ProcessModel& p)
{
  if(!m_doc || !m_document)
    return;
  // A selection holds the objects to edit: not const
  score::SelectionDispatcher{m_doc->selectionStack}.select(
      Selection{const_cast<Process::ProcessModel*>(&p)});
}

void RecordingPanelWidget::rebuild()
{
  for(auto& r : m_rows)
    delete r->widget;
  m_rows.clear();

  std::vector<const Process::ProcessModel*> hosts;
  std::vector<const Process::Port*> armed;
  if(m_doc && m_document)
  {
    hosts = Process::RecordArm::instance().hostsIn(m_doc->document);
    armed = Process::RecordArm::instance().armedIn(m_doc->document);
  }
  m_empty->setVisible(armed.empty() && hosts.empty());

  for(const auto* host : hosts)
  {
    auto& row = addRow(*host, nullptr);
    row.arm->setToolTip(tr("Takes are recorded in it: click to disarm"));
    connect(
        row.arm, &QToolButton::toggled, this,
        [doc = m_doc, alive = m_document, host = QPointer{host}](bool b) {
      if(!alive || !host)
        return;
      if(auto* of = doc->app.interfaces<Scenario::TakeHostList>().of(*host))
        of->arm(*host, b, *doc);
    });
  }
  for(const auto* port : armed)
  {
    const auto* p = Process::parentProcess(port);
    if(!p)
      continue;
    auto& row = addRow(*p, port);
    row.arm->setToolTip(tr("Armed for recording: click to disarm"));
    connect(
        row.arm, &QToolButton::toggled, this,
        [port = QPointer<const Process::Port>{port}](bool b) {
      if(port)
        Process::RecordArm::instance().setArmed(*port, b);
    });
  }
}

RecordingPanelWidget::Row&
RecordingPanelWidget::addRow(const Process::ProcessModel& p, const Process::Port* port)
{
  auto& row = *m_rows.emplace_back(std::make_unique<Row>());
  row.process = &p;
  row.port = port;
  row.widget = new QWidget;
  // Renamed: the row says the new name
  connect(
      &p.metadata(), &score::ModelMetadata::NameChanged, row.widget,
      [this] { rebuild(); }, Qt::QueuedConnection);
  auto h = new QHBoxLayout{row.widget};
  h->setContentsMargins(2, 2, 2, 2);
  h->setSpacing(6);

  row.arm = new QToolButton{row.widget};
  row.arm->setCheckable(true);
  row.arm->setChecked(true);
  row.arm->setAutoRaise(true);
  row.arm->setIcon(makeIcons(
      QStringLiteral(":/icons/process_record_on.png"),
      QStringLiteral(":/icons/process_record_off.png"),
      QStringLiteral(":/icons/process_record_off.png")));
  h->addWidget(row.arm);

  // The process, and the port armed in it
  const auto& meta = p.metadata();
  auto name = new NameLabel{
      port ? tr("%1: %2").arg(p.prettyName(), Process::displayName(*port))
      : meta.touchedName() ? meta.getName()
                           : p.prettyName(),
      [this, proc = row.process] {
    if(proc)
      select(*proc);
  }, row.widget};
  name->setToolTip(tr("Select it"));
  h->addWidget(name, 1);

  if(port)
  {
    row.meter = new Meter{port->type(), row.level, row.widget};
    h->addWidget(row.meter);
  }

  // Where the Record button puts its take: the box it is in. A track gets those
  // of its box.
  QString where;
  if(auto* box = Scenario::closestParentInterval(p.parent()))
    where = (port ? tr("Into %1") : tr("Takes of %1")).arg(box->metadata().getName());
  row.where = new QLabel{where, row.widget};
  row.where->setEnabled(false);
  h->addWidget(row.where);

  m_list->insertWidget(m_list->count() - 1, row.widget);
  return row;
}

void RecordingPanelWidget::refreshLevels()
{
  if(!isVisible() || m_rows.empty())
    return;
  Execution::DocumentPlugin* exec{};
  if(m_doc && m_document)
    exec = m_doc->findPlugin<Execution::DocumentPlugin>();
  const bool playing = exec && exec->isPlaying();

  for(auto& r : m_rows)
  {
    float now = 0.f;
    if(!playing || !r->process || !r->port)
    {
      r->tap.reset();
    }
    else
    {
      // Not in what plays yet (added while playing): asked again a second later
      if(!r->tap || (!r->tap->monitor() && r->tapAsked.elapsed() > 1000))
      {
        r->tap = std::make_unique<Execution::PortTap>(*r->port, exec->context());
        r->tapAsked.start();
      }
      if(auto* mon = r->tap->monitor())
      {
        switch(r->port->type())
        {
          case Process::PortType::Audio:
          {
            mon->samples.provision();
            float buf[1024];
            uint64_t first{};
            for(int c = 0; c < mon->samples.channels(); c++)
              if(mon->samples.read_latest(c, std::span<float>{buf}, first))
                for(float s : buf)
                  now = std::max(now, std::abs(s));
            break;
          }
          case Process::PortType::Midi:
            if(mon->midi.drain([](const auto&) {}) > 0)
              now = 1.f;
            break;
          default:
          {
            ossia::value v;
            while(mon->values.try_dequeue(v))
              now = 1.f;
            break;
          }
        }
      }
    }
    // Falls back slowly, as a meter does
    const float level = std::max(now, r->level * 0.82f);
    if(std::abs(level - r->level) > 0.002f)
    {
      r->level = level < 0.01f ? 0.f : level;
      if(r->meter)
        r->meter->update();
    }
  }
}
}
