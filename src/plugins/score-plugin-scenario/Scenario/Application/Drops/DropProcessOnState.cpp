#include <Scenario/Application/Drops/DropProcessOnState.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Metadata/ChangeElementName.hpp>
#include <Scenario/Process/ScenarioModel.hpp>
#include <Scenario/Process/ScenarioPresenter.hpp>

#include <Process/Drop/DeferredFileDrop.hpp>
#include <Process/Preset.hpp>
#include <Process/ProcessList.hpp>
#include <Process/ProcessMimeSerialization.hpp>

#include <score/application/GUIApplicationContext.hpp>

#include <QApplication>
#include <QFile>
#include <QFileInfo>
#include <QMimeData>
#include <QUrl>

namespace Scenario
{

class DropProcessOnStateHelper
{
public:
  DropProcessOnStateHelper(
      const StateModel& sourceState, const Scenario::ProcessModel& scenar,
      const score::DocumentContext& ctx, TimeVal maxdur, bool sequence)
      : m_sequence{sequence}
      , m_scenar{scenar}
      , m_macro{new Command::AddProcessInNewBoxMacro, ctx}
  {
    auto& m = m_macro;

    const auto& parent_ev = Scenario::parentEvent(sourceState, scenar);
    const auto& date = parent_ev.date();
    m_currentDate = date;
    if(!m_sequence)
    {
      if(!sourceState.nextInterval())
      {
        m_intervalY = sourceState.heightPercentage();
        // Everything will go in a single interval
        m_itv = &m.createIntervalAfter(
            scenar, sourceState.id(), Scenario::Point{date + maxdur, m_intervalY});
      }
      else
      {
        m_intervalY = sourceState.heightPercentage() + 0.1;
        m_createdState = m.createState(scenar, parent_ev.id(), m_intervalY).id();
        m_itv = &m.createIntervalAfter(
            scenar, m_createdState, Scenario::Point{date + maxdur, m_intervalY});
      }
    }
    else
    {
      if(!sourceState.nextInterval())
      {
        m_intervalY = sourceState.heightPercentage();
        m_createdState = sourceState.id();
      }
      else
      {
        m_intervalY = sourceState.heightPercentage() + 0.1;
        m_createdState = m.createState(scenar, parent_ev.id(), m_intervalY).id();
      }
    }
  }

  template <typename F>
  Process::ProcessModel* addProcess(F&& fun, TimeVal duration)
  {
    // sequence : processes are put all one after the other
    if(m_sequence)
    {
      {
        // We create the first interval / process
        m_currentDate += duration;
        m_itv = &m_macro.createIntervalAfter(
            m_scenar, m_createdState, Scenario::Point{m_currentDate, m_intervalY});
        m_createdState = m_itv->endState();
        decltype(auto) proc = fun(m_macro, *m_itv);
        m_macro.showRack(*m_itv);
        return proc;
      }
    }
    else
    {
      SCORE_ASSERT(m_itv);
      return fun(m_macro, *m_itv);
    }
  }

  void commit()
  {
    if(!m_sequence)
    {
      SCORE_ASSERT(m_itv);
      m_macro.showRack(*m_itv);
    }

    m_macro.commit();
  }

  Scenario::IntervalModel& interval() { return *m_itv; }
  Scenario::Command::Macro& macro() { return m_macro; }

private:
  const bool m_sequence{};
  double m_intervalY{};
  TimeVal m_currentDate{};
  const Scenario::ProcessModel& m_scenar;
  QPointF m_pos;
  Scenario::Command::Macro m_macro;
  Scenario::IntervalModel* m_itv{};
  Id<StateModel> m_createdState;
};

static std::shared_ptr<Process::Preset>
droppedPreset(const QMimeData& mime, const Process::ProcessFactoryList& factories)
{
  if(mime.hasFormat(score::mime::processpreset()))
    return Process::Preset::fromJson(factories, mime.data(score::mime::processpreset()));

  for(const QUrl& u : mime.urls())
    if(const QString file = u.toLocalFile(); QFileInfo{file}.suffix() == "scp")
      if(auto p = Process::Preset::fromFile(factories, file))
        return p;
  return {};
}

static bool dropOnState(
    const StateModel& st, const ProcessModel& scenar, const QMimeData& mime,
    const score::DocumentContext& ctx, bool shift)
{
  const auto& handlers = ctx.app.interfaces<Process::ProcessDropHandlerList>();
  const auto& factories = ctx.app.interfaces<Process::ProcessFactoryList>();

  if(auto preset = droppedPreset(mime, factories))
  {
    const auto t = TimeVal::fromMsecs(5000);
    DropProcessOnStateHelper dropper(st, scenar, ctx, t, shift);
    dropper.addProcess(
        [&](Scenario::Command::Macro& m, const IntervalModel& itv) {
      return m.loadProcessFromPreset(itv, *preset);
    }, t);
    dropper.macro().submit(
        new Scenario::Command::ChangeElementName{dropper.interval(), preset->name});
    dropper.commit();
    return true;
  }

  if(auto res = handlers.getDrop(mime, ctx); !res.empty())
  {
    bool in_state = true;
    if(res.size() != 1)
      in_state = false;
    if(!shift)
      in_state = false;
    auto proc_factory = factories.get(res[0].creation.key);
    if(!(proc_factory->flags() & Process::ProcessFlags::SupportsState))
      in_state = false;

    if(in_state)
    {
      // Create the process in the state if possible
      Scenario::Command::Macro m{new Command::DropProcessInStateMacro, ctx};
      score::Dispatcher_T disp{m};
      for(const auto& proc : res)
      {
        auto p = m.createProcess(st, proc.creation.key, proc.creation.customData);
        if(p && proc.setup)
          proc.setup(*p, disp);
      }
      m.commit();
    }
    else
    {
      auto t = handlers.getMaxDuration(res).value_or(TimeVal::fromMsecs(10000.));

      DropProcessOnStateHelper dropper(st, scenar, ctx, t, shift);

      score::Dispatcher_T disp{dropper.macro()};
      for(const auto& proc : res)
      {
        Process::ProcessModel* p = dropper.addProcess(
            [&](Scenario::Command::Macro& m,
                const IntervalModel& itv) -> Process::ProcessModel* {
              return m.createProcessInNewSlot(itv, proc.creation);
            },
            proc.duration ? *proc.duration : t);
        if(p && proc.setup)
        {
          proc.setup(*p, disp);
        }
      }

      if(res.size() == 1)
      {
        const auto& name = res.front().creation.prettyName;
        auto& itv = dropper.interval();
        if(!name.isEmpty())
        {
          dropper.macro().submit(new Scenario::Command::ChangeElementName{itv, name});
        }
      }
      dropper.commit();
    }
    return true;
  }
  return true;
}

bool DropProcessOnState::drop(
    const StateModel& st, const ProcessModel& scenar, const QMimeData& mime,
    const score::DocumentContext& ctx)
{
  const bool shift = qApp->keyboardModifiers().testFlag(Qt::ShiftModifier);
  if(const auto suffix = Process::deferredFileDropSuffix(mime); !suffix.isEmpty())
  {
    if(!IntervalDropHandlerList::acceptsFile(ctx, suffix))
      return false;
    return Process::commitDeferredFileDrop(
        mime, st, ctx, [&st, &scenar, shift](const QMimeData& local) {
      dropOnState(st, scenar, local, score::IDocument::documentContext(st), shift);
    });
  }
  return dropOnState(st, scenar, mime, ctx, shift);
}

}
