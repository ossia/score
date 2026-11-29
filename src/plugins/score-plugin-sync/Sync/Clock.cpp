#include "Clock.hpp"

#include <score/model/Skin.hpp>
#include <Process/Commands/EditPort.hpp>
#include <Process/Commands/Properties.hpp>
#include <Process/Commands/SetControlValue.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <Sync/Commands.hpp>
#include <Sync/DocumentPlugin.hpp>
#include <Sync/EndpointFactory.hpp>
#include <Sync/ProjectSettings.hpp>
#include <Sync/TimelineSync/Model.hpp>

#include <score/actions/ActionManager.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/document/DocumentInterface.hpp>

#include <core/document/Document.hpp>
#include <core/presenter/CoreActions.hpp>

#include <QActionGroup>
#include <QMenu>
#include <QTimerEvent>

namespace Sync
{
SetClock::~SetClock() = default;

namespace
{
Scenario::IntervalModel* root(const score::DocumentContext& ctx)
{
  auto doc = score::IDocument::try_get<Scenario::ScenarioDocumentModel>(ctx.document);
  return doc && !doc->closing() ? &doc->baseInterval() : nullptr;
}
}

std::vector<ClockSource> clockSources(const score::DocumentContext& ctx)
{
  std::vector<ClockSource> res;
  auto plug = ctx.findPlugin<DocumentPlugin>();
  if(!plug)
    return res;
  for(const auto& e : plug->endpoints())
  {
    if(!e->factory->isClock() || !e->settings.receive)
      continue;
    res.push_back(
        {e->device + ' ' + e->factory->shortName(),
         State::Address{QStringLiteral("score"), {QStringLiteral("sync"), e->device, e->kind}},
         {}});
  }
  for(auto proc : ctx.document.model().findChildren<Process::ProcessModel*>())
  {
    if(!(proc->flags() & Process::ProcessFlags::ClockSource))
      continue;
    QString label = proc->metadata().getName();
    if(auto itv = qobject_cast<Scenario::IntervalModel*>(proc->parent()))
      label += QStringLiteral(" (") + itv->metadata().getName() + ')';
    res.push_back({label, {}, *proc});
  }
  return res;
}

namespace
{
bool follows(const TimelineSync::Model& ts, const ClockSource& src)
{
  if(src.process.valid())
    return ts.clockProcess() == src.process;
  return !ts.clockProcess().valid() && ts.endpointAddress() == src.address;
}
}

TimelineSync::Model* rootClock(const score::DocumentContext& ctx)
{
  auto itv = root(ctx);
  if(!itv)
    return nullptr;
  for(auto& p : itv->processes)
    if(auto ts = qobject_cast<TimelineSync::Model*>(&p);
       ts && ts->role() == TimelineSync::Role::Follow)
      return ts;
  return nullptr;
}

void setClock(const score::DocumentContext& ctx, const ClockSource* source)
{
  auto itv = root(ctx);
  if(!itv)
    return;
  auto current = rootClock(ctx);
  if(!source)
  {
    if(!current)
      return;
    Scenario::Command::Macro m{new SetClock, ctx};
    m.removeProcess(*itv, current->id());
    m.commit();
    return;
  }
  if(current && follows(*current, *source))
    return;

  Scenario::Command::Macro m{new SetClock, ctx};
  if(!current)
  {
    current = qobject_cast<TimelineSync::Model*>(m.createProcessInNewSlot(
        *itv, Metadata<ConcreteKey_k, TimelineSync::Model>::get(), {}));
    if(!current)
      return;
    if(auto settings = ctx.findPlugin<ProjectSettings::Model>())
    {
      if(const double start = settings->startOffset(); start != 0.)
      {
        auto f = current->followSettings();
        f.offset = -start;
        m.submit(new Process::SetFollowSettings{*current, f});
      }
    }
  }
  if(current->clockProcess() != source->process)
    m.submit(new SetClockProcess{*current, source->process});
  if(!source->process.valid())
    m.submit(new Process::ChangePortAddress{
        *current->endpoint, State::AddressAccessor{source->address}});
  m.commit();
}

ClockButton::ClockButton(QWidget* parent)
    : QPushButton{tr("Internal"), parent}
    , m_menu{new QMenu{this}}
{
  setToolTip(tr("Clock"));
  setMenu(m_menu);
  connect(m_menu, &QMenu::aboutToShow, this, &ClockButton::fillMenu);
  startTimer(100);
}

void ClockButton::fillMenu()
{
  m_menu->clear();
  auto doc = score::GUIAppContext().currentDocument();
  if(!doc)
    return;
  const auto& ctx = *doc;
  auto current = rootClock(ctx);

  auto group = new QActionGroup{m_menu};
  auto internal = m_menu->addAction(tr("Internal"));
  internal->setCheckable(true);
  internal->setChecked(!current);
  group->addAction(internal);
  connect(internal, &QAction::triggered, this, [this] {
    if(auto doc = score::GUIAppContext().currentDocument())
      setClock(*doc, nullptr);
    refresh();
  });

  for(const auto& src : clockSources(ctx))
  {
    auto act = m_menu->addAction(src.label);
    act->setCheckable(true);
    act->setChecked(current && follows(*current, src));
    group->addAction(act);
    connect(act, &QAction::triggered, this, [src, this] {
      if(auto doc = score::GUIAppContext().currentDocument())
        setClock(*doc, &src);
      refresh();
    });
  }

  m_menu->addSeparator();
  auto settings = m_menu->addAction(tr("Project timecode…"));
  connect(settings, &QAction::triggered, this, [] {
    auto& actions = score::GUIAppContext().actions.get();
    if(auto it = actions.find(score::MetaAction<Actions::OpenProjectSettings>::key());
       it != actions.end())
      it->second.action()->trigger();
  });
}

void ClockButton::refresh()
{
  QString text = tr("Internal");
  const char* state = "";
  if(auto doc = score::GUIAppContext().currentDocument())
  {
    const auto& ctx = *doc;
    if(auto ts = rootClock(ctx))
    {
      text = ts->endpointAddress().toString();
      for(const auto& src : clockSources(ctx))
        if(follows(*ts, src))
          text = src.label;
      if(auto plug = ctx.findPlugin<DocumentPlugin>())
      {
        switch(plug->clockState())
        {
          case ossia::sync::chase_state::locked:
            state = "locked";
            break;
          case ossia::sync::chase_state::freewheel:
            state = "freewheel";
            break;
          case ossia::sync::chase_state::conflict:
            state = "conflict";
            break;
          default:
            state = "waiting";
            break;
        }
      }
    }
  }
  if(this->text() != text)
    setText(text);
  if(property("clockState").toString() != state)
  {
    setProperty("clockState", state);
    QPalette p = palette();
    const auto role = foregroundRole();
    if(qstrcmp(state, "waiting") == 0)
      p.setColor(role, palette().color(QPalette::Disabled, role));
    else if(qstrcmp(state, "freewheel") == 0)
      p.setColor(role, score::Skin::instance().Warn2.color());
    else if(qstrcmp(state, "conflict") == 0)
      p.setColor(role, score::Skin::instance().Warn3.color());
    else
      p = QPalette{};
    setPalette(p);
  }
}

void ClockButton::timerEvent(QTimerEvent*)
{
  if(isVisible())
    refresh();
}
}
