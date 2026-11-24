#include "RecordPortMenu.hpp"
#include "RecordMenus.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/ProcessContext.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <Automation/AutomationModel.hpp>
#include <Midi/MidiProcess.hpp>
#include <Process/LiveTake.hpp>
#include <Process/Process.hpp>
#include <Recording/ApplicationPlugin.hpp>
#include <Recording/Takes/PlaceAddressTakes.hpp>
#if SCORE_RECORDING_TEXTURES
#include <Recording/Video/TextureRecorder.hpp>
#endif

#include <score/application/GUIApplicationContext.hpp>

#include <QHBoxLayout>
#include <QMenu>
#include <QPointF>
#include <QPushButton>
#include <QSpinBox>
#include <QWidgetAction>

namespace Recording
{
void RecordPortMenu::setupMenu(
    QMenu& menu, const Process::Port& port, const Process::Context& ctx)
{
  const auto type = port.type();
  bool texture = false;
#if SCORE_RECORDING_TEXTURES
  texture = type == Process::PortType::Texture && TextureRecorder::canRecord(port);
#endif
  if(type != Process::PortType::Audio && type != Process::PortType::Midi
     && type != Process::PortType::Message && !texture)
    return;
  auto* plug = ctx.app.findGuiApplicationPlugin<Recording::ApplicationPlugin>();
  if(!plug)
    return;

  if(!menu.actions().empty())
    menu.addSeparator();

  if(plug->recording(ctx))
  {
    auto stop = menu.addAction(QObject::tr("Stop recording"));
    QObject::connect(stop, &QAction::triggered, plug, [plug] { plug->stopSession(); });
    return;
  }
  // One recording at a time, in the whole application
  if(plug->session())
  {
    auto busy = menu.addAction(QObject::tr("Recording in another document"));
    busy->setEnabled(false);
    return;
  }

  // The take's node goes next to the process in the node view, where no node
  // is: before it for an inlet, which it then feeds, under it for an outlet
  std::optional<QPointF> pos;
  if(auto* proc = Process::parentProcess(&port))
  {
    if(qobject_cast<const Process::Inlet*>(&port))
      pos = proc->position() - QPointF{takeNodeSize.width() + 40., 0.};
    else
      pos = proc->position() + QPointF{0., proc->size().height() + 40.};
  }

  const QPointer<const Process::Port> p = &port;
  const auto record = [plug, p, &ctx, pos](RecordOptions opt) {
    opt.nodePosition = pos;
    if(p)
      plug->startSession(ctx, {p.data()}, opt);
  };

  // What the take can go into: a new process, or a piano roll or an
  // automation of the box, timed as the others
  struct Target
  {
    QPointer<const Process::ProcessModel> into;
    bool replace{};
    bool touch{};
  };
  std::vector<RecordInto> intos;
  std::vector<Target> targets;
  if(!texture)
  {
    intos.push_back({QObject::tr("New"), QObject::tr("A new process in the box")});
    targets.push_back({});
  }
  if(auto* box = Scenario::closestParentInterval(Process::parentProcess(&port)); box && !texture)
  {
    for(const auto& proc : box->processes)
    {
      if(type == Process::PortType::Midi)
        if(auto* midi = qobject_cast<const Midi::ProcessModel*>(&proc))
        {
          const QString name = midi->prettyName();
          intos.push_back({name, QObject::tr("Its notes added to those of %1").arg(name), false});
          targets.push_back({midi, false, false});
          intos.push_back(
              {QObject::tr("%1, replacing").arg(name),
               QObject::tr("The notes of %1 over the span recorded replaced").arg(name),
               false});
          targets.push_back({midi, true, false});
        }
      if(type == Process::PortType::Message)
        if(auto* autom = qobject_cast<const Automation::ProcessModel*>(&proc))
        {
          const QString name = autom->prettyName();
          intos.push_back(
              {name, QObject::tr("Its curve becomes the values from the first one to the "
                                 "end of the take; it is silent meanwhile"),
               false});
          targets.push_back({autom, true, false});
          intos.push_back(
              {QObject::tr("%1, touch").arg(name),
               QObject::tr("Its curve becomes the values only where they come, until the "
                           "touch release after the last one; it plays meanwhile"),
               false});
          targets.push_back({autom, true, true});
        }
    }
  }
  // Values into the automations of its box, replacing their curve where
  // recorded; they are silent while the take records
  if(type == Process::PortType::Message)
  {
    intos.clear();
    targets.clear();
  }

  auto sub = menu.addMenu(QObject::tr("Record"));
  sub->setToolTipsVisible(true);
  // A texture is recorded as a video: one file, placed as it was recorded
  addRecordChoices(
      *sub, menu, *plug,
      [record, targets](RecordOptions opt, int which) {
    if(which > 0 && which < int(targets.size()))
    {
      for(const auto& proc : box->processes)
      {
        auto* autom = qobject_cast<const Automation::ProcessModel*>(&proc);
        if(!autom)
          continue;
        const QPointer<const Process::ProcessModel> into = autom;
        auto act = sub->addAction(QObject::tr("Record into %1").arg(autom->prettyName()));
        QObject::connect(act, &QAction::triggered, plug, [=] {
          auto opt = plug->defaultOptions();
          opt.target = RecordOptions::Target::Into;
          opt.into = into;
          opt.replace = true;
          record(opt);
        });
      }
    }
    record(opt);
  },
      {.events = !texture && type != Process::PortType::Audio,
       .notes = type == Process::PortType::Midi,
       .passes = !texture,
       .loops = !texture},
      std::move(intos));
  if(texture)
    return;
  // Arming: what this port carries is kept while playing, for Capture
  if(Process::RecordArm::canArm(port))
  {
    sub->addSeparator();
    auto& arm = Process::RecordArm::instance();
    auto act = sub->addAction(QObject::tr("Armed for recording"));
    act->setCheckable(true);
    act->setChecked(arm.armed(port));
    act->setToolTip(QObject::tr(
        "What %1 carries is kept while playing: Capture places its last bars, and "
        "Record records it when nothing is selected")
                        .arg(Process::displayName(port)));
    const QPointer<const Process::Port> pp = &port;
    QObject::connect(act, &QAction::toggled, plug, [pp](bool b) {
      if(pp)
        Process::RecordArm::instance().setArmed(*pp, b);
    });
    if(plug->captureSession())
    {
      auto cap = sub->addAction(QObject::tr("Capture the last bars played"));
      QObject::connect(cap, &QAction::triggered, plug, [plug] { plug->capture(); });
    }
  }
}
}
