#pragma once

#include <Process/Commands/EditPort.hpp>
#include <Process/Commands/LoadPresetCommandFactory.hpp>
#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/CableItem.hpp>
#include <Process/Dataflow/NodeItem.hpp>
#include <Process/Drop/ProcessDropHandler.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessContext.hpp>
#include <Process/ProcessHost.hpp>
#include <Process/Dataflow/PortItem.hpp>

#include <Library/Snippet.hpp>
#include <Scenario/Application/Drops/DropLayerInInterval.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Commands/Scenario/PasteAnchors.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ProcessCreation.hpp>
#include <Scenario/Library/Snippets.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/command/Dispatchers/RuntimeDispatcher.hpp>
#include <score/document/DocumentContext.hpp>

#include <QFileInfo>
#include <QMimeData>
#include <QUrl>

namespace Dataflow
{
void replaceCable(
    const score::DocumentContext& ctx, const Process::Cable& currentCable,
    const Process::Port& newPort);
}
namespace Scenario
{
class DropOnCable : public QObject
{
  // Only things that make sense to drop: processes and presets (maybe layers?)
  // Find in which interval we wish to drop.
  // If both ends are in the same hierarchy level we drop the process in the interval

public:
  const ScenarioDocumentModel& sm;
  const Process::Context& m_context;
  const Dataflow::CableItem& item;
  const Process::Cable& cable = item.model();
  const Process::Port& source = cable.source().find(m_context);
  const Process::Port& sink = cable.sink().find(m_context);

  Scenario::IntervalModel* m_interval{};

  DropOnCable(
      const Dataflow::CableItem& item, const ScenarioDocumentModel& sm,
      const Process::Context& m_context)
      : sm{sm}
      , m_context{m_context}
      , item{item}
  {
  }

  void createPreset(QPointF pos, const QByteArray& presetData)
  {
    auto& procs = m_context.app.interfaces<Process::ProcessFactoryList>();
    if(auto preset = Process::Preset::fromJson(procs, presetData))
    {
      Scenario::loadPresetInCable(m_context, sm, *preset, cable);
    }
  }

  //! A copy of the process a layer drag comes from, in the cable, when that
  //! process has an inlet or an outlet for what the cable carries
  void insertCopy(const rapidjson::Document& json)
  {
    if(!m_interval || !json.IsObject() || !json.HasMember("Path"))
      return;
    // The path is only meaningful in the document it was dragged from
    if(!Scenario::copiedFromHere(json, m_context))
      return;
    ObjectPath path;
    path <<= JsonValue{json["Path"]};
    auto* src = path.try_find<Process::ProcessModel>(m_context);
    if(!src)
      return;
    const auto type = source.type();
    if(!Scenario::firstInletOfType(*src, type) && !Scenario::firstOutletOfType(*src, type))
      return;

    Scenario::Command::Macro m{
        new Scenario::Command::DropProcessInIntervalMacro, m_context};
    auto& p = m.duplicateProcess(*m_interval, *src);

    // After the process the cable comes from, when it is in this interval
    auto* before = qobject_cast<Process::ProcessModel*>(source.parent());
    m.setProperty<Process::ProcessModel::p_position>(
        p, before && before->parent() == m_interval
               ? Scenario::newProcessPositionAfter(*m_interval, *before)
               : Scenario::newProcessPosition(*m_interval));

    score::Dispatcher_T<Scenario::Command::Macro> disp{m};
    Scenario::insertProcessInCable(disp, m_context, sm, p, cable);
    m_context.selectionStack.pushNewSelection({&p});
    m.commit();
  }

  void createProcess(QPointF pos, const Process::ProcessDropHandler::ProcessDrop& proc)
  {
    Scenario::createProcessInCable(
        m_context, sm, proc.creation, proc.duration, proc.setup, cable);
  }

  void drop(const QPointF& pos, const QMimeData& mime)
  {
    // FIXME put it closer to the source or sink depending on drop position
    auto source_itv = Scenario::closestParentInterval(&source);
    //auto sink_itv = Scenario::closestParentInterval(&sink);
    if(!source_itv)
      return;

    m_interval = source_itv;

    // Something tricky here is that we have to separate mime data processing and command execution:
    // mime data processing has to happen synchronously as it gets deleted after the CableItem::dropEvent function returns.
    // On the other hand, we cannot run the command synchronously as it may delete the cable, which causes
    // the cableitem to be deleted too and thus it cannot finish the dropEvent without crashing.
    const auto& handlers = m_context.app.interfaces<Process::ProcessDropHandlerList>();

    const Process::ProcessModel* moved{};
    if(mime.hasFormat(score::mime::layerdata()))
      moved = draggedFromHere(readJson(mime.data(score::mime::layerdata())), m_context);

    if(moved)
    {
      // A slot or node of this document: it moves into the cable.
      QMetaObject::invokeMethod(this, [path = Path<Process::ProcessModel>{*moved}, this]() {
        if(auto proc = path.try_find(m_context))
          Scenario::moveProcessInCable(m_context, sm, *proc, cable);
      }, Qt::QueuedConnection);
    }
    else if(mime.hasUrls() && mime.urls().size() == 1
       && QFileInfo{mime.urls().first().toLocalFile()}.suffix()
              == QLatin1String(Library::snippetSuffix()))
    {
      // A snippet: its processes in between the two ends.
      const QString path = mime.urls().first().toLocalFile();
      QMetaObject::invokeMethod(this, [path, this]() {
        Scenario::insertSnippetInCable(this->m_context, cable, path);
      }, Qt::QueuedConnection);
    }
    else if(mime.hasFormat(score::mime::layerdata()))
    {
      // A process dragged by its preset button: a copy of it goes in the
      // cable. The mime data is gone once the drop returns: read now, done
      // after
      auto json = std::make_shared<rapidjson::Document>(
          readJson(mime.data(score::mime::layerdata())));
      QMetaObject::invokeMethod(this, [json, this]() { insertCopy(*json); },
          Qt::QueuedConnection);
    }
    else if(mime.hasFormat(score::mime::processpreset()))
    {
      const auto presetData = mime.data(score::mime::processpreset());

      QMetaObject::invokeMethod(this, [pos, presetData, this]() {
        createPreset(pos, presetData);
      }, Qt::QueuedConnection);
    }
    else if(auto res = handlers.getDrop(mime, m_context, Process::dropChooserMenu(m_context)); !res.empty())
    {
      if(res.size() >= 1)
      {
        QMetaObject::invokeMethod(this, [pos, proc = res.front(), this]() {
          createProcess(pos, proc);
        }, Qt::QueuedConnection);
      }
    }
    else if(mime.hasFormat(score::mime::port()))
    {
      // A drag that is moving cable ends has its own drop handling: it must not
      // relink the cable it happens to pass over.
      auto base_port = Dataflow::portDragMovedCables().empty()
                           ? Dataflow::PortItem::clickedPort
                           : nullptr;
      if(base_port)
      {
        auto& new_port = base_port->port();
        QMetaObject::invokeMethod(this, [&new_port, this]() {
          Dataflow::replaceCable(this->m_context, cable, new_port);
        }, Qt::QueuedConnection);
      }
    }
    else if(mime.hasUrls())
    {
      // TODO
    }
    else
    {
      qDebug()<<mime.formats();
    }
  }
};

class DropOnNode : public QObject
{
public:
  const ScenarioDocumentModel& sm;
  const Process::Context& m_context;
  QPointer<const Process::NodeItem> item;

  //! Either of them
  Scenario::IntervalModel* m_interval{};
  const Process::ProcessModel* m_host{};

  DropOnNode(
      const Process::NodeItem& item, const ScenarioDocumentModel& sm,
      const Process::Context& m_context)
      : sm{sm}
      , m_context{m_context}
      , item{&item}
  {
  }

  //! The box or the host of the node: what is replaced is taken out of it, what
  //! replaces it put in
  bool prepare()
  {
    if(!item)
      return false;
    auto& old = item->model();
    m_interval = qobject_cast<Scenario::IntervalModel*>(old.parent());
    if(m_interval)
      return true;
    if(auto host = Process::asHost(old.parent()))
      m_host = &host->hostProcess();
    return m_host != nullptr;
  }

  //! What took the place of the old one gets its cables, which goes away
  void replaceBy(Process::ProcessModel& p, Scenario::Command::Macro& m)
  {
    auto& old = item->model();
    linkNewProcess(&p, m);
    keepUnfolded(&p, m);
    if(m_interval)
      m.removeProcess(*m_interval, old.id());
    else
      m.submit(new Scenario::Command::RemoveChildProcess{*m_host, old});
    m.commit();
  }

  void createPreset(const QByteArray& presetData)
  {
    auto& procs = m_context.app.interfaces<Process::ProcessFactoryList>();
    if(auto preset = Process::Preset::fromJson(procs, presetData))
      createPreset(*preset);
  }

  void createPreset(const Process::Preset& preset)
  {
    if(!item)
      return;
    auto& old = item->model();
    if(preset.key.key == old.concreteKey() && old.effect() == preset.data)
    {
      // Fast path for loading the preset for e.g. same VSTs, JS, shaders etc.
      auto& load_preset_ifaces
          = m_context.app.interfaces<Process::LoadPresetCommandFactoryList>();

      auto cmd = load_preset_ifaces.make(
          &Process::LoadPresetCommandFactory::make, old, preset, m_context);
      CommandDispatcher<> disp{m_context.commandStack};
      disp.submit(cmd);
      return;
    }
    Scenario::Command::Macro m{
        new Scenario::Command::DropProcessInIntervalMacro, m_context};
    score::Dispatcher_T<Scenario::Command::Macro> disp{m};
    if(auto p = m_interval
                    ? m.loadProcessFromPreset(*m_interval, preset, old.position())
                    : m.loadChildProcessFromPreset(*m_host, preset, old.position()))
      replaceBy(*p, m);
  }

  // A node the user had open stays open, however many ports the replacement
  // brings: the port-count heuristic is only meant to decide for a node nobody
  // has an opinion about yet. One-directional -- a folded node does not force
  // the replacement folded, that is still left to the heuristic.
  //! A node dragged by its folder icon onto this one: a copy of it takes its
  //! place, with its cables
  void replaceWithCopy(const rapidjson::Document& json)
  {
    if(!item || !json.IsObject() || !json.HasMember("Path"))
      return;
    // The path is only meaningful in the document it was dragged from
    if(!Scenario::copiedFromHere(json, m_context))
      return;
    ObjectPath path;
    path <<= JsonValue{json["Path"]};
    auto* src = path.try_find<Process::ProcessModel>(m_context);
    auto& old = item->model();
    if(!src || src == &old)
      return;
    Scenario::Command::Macro m{
        new Scenario::Command::DropProcessInIntervalMacro, m_context};
    if(m_interval)
    {
      auto& p = m.duplicateProcess(*m_interval, *src);
      m.setProperty<Process::ProcessModel::p_position>(p, old.position());
      replaceBy(p, m);
      return;
    }
    auto copy = Scenario::draggedAsCopy(json);
    if(!copy.IsObject())
      return;
    auto paste = std::make_unique<Scenario::Command::PasteChildProcesses>(
        copy, *m_host, QPointF{});
    if(paste->processIds().size() != 1)
      return;
    const auto id = paste->processIds().front();
    m.submit(paste.release());
    auto& p = const_cast<Process::ProcessModel&>(
        Process::asHost(m_host)->childProcesses().at(id));
    m.setProperty<Process::ProcessModel::p_position>(p, old.position());
    replaceBy(p, m);
  }

  void keepUnfolded(Process::ProcessModel* p, Scenario::Command::Macro& m)
  {
    if(!item)
      return;
    if(!item->model().folded())
      m.setProperty<Process::ProcessModel::p_foldMode>(*p, Process::FoldMode::Unfolded);
  }

  void createProcess(const Process::ProcessDropHandler::ProcessDrop& proc)
  {
    if(!item)
      return;
    auto& old = item->model();
    Scenario::Command::Macro m{
        new Scenario::Command::DropProcessInIntervalMacro, m_context};
    score::Dispatcher_T<Scenario::Command::Macro> disp{m};
    if(auto p = m_interval
                    ? m.createProcessInNewSlot(*m_interval, proc.creation, old.position())
                    : m.createChildProcess(
                          *m_host, proc.creation.key, proc.creation.customData,
                          old.position()))
    {
      if(proc.setup)
        proc.setup(*p, disp);

      replaceBy(*p, m);
    }
  }

  void linkNewProcess(Process::ProcessModel* p, Scenario::Command::Macro& m)
  {
    if(!item)
      return;
    auto& old = item->model();
    if(p->inlets().size() > 0)
    {
      const auto dst = p->inlets()[0];
      const auto type = dst->type();

      if(old.inlets().size() > 0)
      {
        auto& old_dst = old.inlets()[0];
        if(old_dst->type() == type && !qobject_cast<Process::ControlInlet*>(dst)
           && !qobject_cast<Process::ControlInlet*>(old_dst))
        {
          for(auto& edge : old.inlets()[0]->cables())
          {
            auto& cable = edge.find(m_context);
            auto* src = cable.source().try_find(m_context);
            if(src && src->type() == type)
            {
              m.createCable(sm, *src, *dst, cable.type());
            }
          }
          m.setProperty<Process::Port::p_address>(*dst, old_dst->address());
        }
      }
    }

    if(p->outlets().size() > 0)
    {
      const auto src = p->outlets()[0];
      const auto type = src->type();

      if(old.outlets().size() > 0)
      {
        auto& old_src = old.outlets()[0];
        if(old_src->type() == type && !qobject_cast<Process::ControlInlet*>(src)
           && !qobject_cast<Process::ControlInlet*>(old_src))
        {
          for(auto& edge : old.outlets()[0]->cables())
          {
            auto& cable = edge.find(m_context);
            auto* dst = cable.sink().try_find(m_context);
            if(dst && dst->type() == type)
            {
              m.createCable(sm, *src, *dst, cable.type());
            }
          }
          m.setProperty<Process::Port::p_address>(*src, old_src->address());
          if(type == Process::PortType::Audio)
          {
            auto old_audio_src = safe_cast<Process::AudioOutlet*>(old_src);
            auto audio_src = safe_cast<Process::AudioOutlet*>(src);
            m.setProperty<Process::AudioOutlet::p_propagate>(
                *audio_src, old_audio_src->propagate());
          }

          src->setAddress(old_src->address());
        }
      }
    }

    relinkNamedPorts(p, m);
  }

  // For inlets and outlets beyond index 0, preserve cables and addresses on
  // ports whose name and type match exactly between old and new process. This
  // is the preset-replacement use case: e.g. both processes expose "Audio In"
  // and "MIDI In", we want to keep both wirings, not just the first.
  void relinkNamedPorts(Process::ProcessModel* p, Scenario::Command::Macro& m)
  {
    if(!item)
      return;
    auto& old = item->model();

    const auto new_in_count = p->inlets().size();
    const auto old_in_count = old.inlets().size();
    for(std::size_t i = 1; i < old_in_count; ++i)
    {
      auto* old_in = old.inlets()[i];
      Process::Inlet* dst = nullptr;
      for(std::size_t j = 1; j < new_in_count; ++j)
      {
        auto* candidate = p->inlets()[j];
        if(candidate->name() == old_in->name()
           && candidate->type() == old_in->type())
        {
          dst = candidate;
          break;
        }
      }
      if(!dst)
        continue;

      const auto type = dst->type();
      for(auto& edge : old_in->cables())
      {
        auto& cable = edge.find(m_context);
        auto* src = cable.source().try_find(m_context);
        if(src && src->type() == type)
        {
          m.createCable(sm, *src, *dst, cable.type());
        }
      }
      m.setProperty<Process::Port::p_address>(*dst, old_in->address());
    }

    const auto new_out_count = p->outlets().size();
    const auto old_out_count = old.outlets().size();
    for(std::size_t i = 1; i < old_out_count; ++i)
    {
      auto* old_out = old.outlets()[i];
      Process::Outlet* src = nullptr;
      for(std::size_t j = 1; j < new_out_count; ++j)
      {
        auto* candidate = p->outlets()[j];
        if(candidate->name() == old_out->name()
           && candidate->type() == old_out->type())
        {
          src = candidate;
          break;
        }
      }
      if(!src)
        continue;

      const auto type = src->type();
      for(auto& edge : old_out->cables())
      {
        auto& cable = edge.find(m_context);
        auto* dst = cable.sink().try_find(m_context);
        if(dst && dst->type() == type)
        {
          m.createCable(sm, *src, *dst, cable.type());
        }
      }
      m.setProperty<Process::Port::p_address>(*src, old_out->address());
      if(type == Process::PortType::Audio)
      {
        auto* old_audio = qobject_cast<Process::AudioOutlet*>(old_out);
        auto* new_audio = qobject_cast<Process::AudioOutlet*>(src);
        if(old_audio && new_audio)
        {
          m.setProperty<Process::AudioOutlet::p_propagate>(
              *new_audio, old_audio->propagate());
        }
      }
      src->setAddress(old_out->address());
    }
  }

  void drop(const QMimeData& mime)
  {
    if(!prepare())
      return;

    // Something tricky here is that we have to separate mime data processing and command execution:
    // mime data processing has to happen synchronously as it gets deleted after the NodeItem::dropEvent function returns.
    // On the other hand, we cannot run the command synchronously as it may delete the cable, which causes
    // the cableitem to be deleted too and thus it cannot finish the dropEvent without crashing.
    const auto& handlers = m_context.app.interfaces<Process::ProcessDropHandlerList>();

    if(mime.hasFormat(score::mime::layerdata()))
    {
      // The mime data is gone once the drop returns: read now, done after
      auto json = std::make_shared<rapidjson::Document>(
          readJson(mime.data(score::mime::layerdata())));
      QMetaObject::invokeMethod(this, [json, this]() { replaceWithCopy(*json); },
                                Qt::QueuedConnection);
    }
    else if(mime.hasFormat(score::mime::processpreset()))
    {
      const auto presetData = mime.data(score::mime::processpreset());
      QMetaObject::invokeMethod(this, [presetData, this]() {
        createPreset(presetData);
      }, Qt::QueuedConnection);
    }
    else if(auto res = handlers.getDrop(mime, m_context, Process::dropChooserMenu(m_context)); !res.empty())
    {
      if(res.size() >= 1)
      {
        QMetaObject::invokeMethod(this, [proc = res.front(), this]() {
          createProcess(proc);
        }, Qt::QueuedConnection);
      }
    }
    else if(mime.hasUrls())
    {
      // TODO
    }
  }
};
}
