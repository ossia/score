// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "Component.hpp"

#include <LocalTree/LocalTreeDocumentPlugin.hpp>

#include "CPUNode.hpp"
#include "ExecTreeBuilder.hpp"

#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <Scenario/Execution/score2OSSIA.hpp>

#include <Execution/DocumentPlugin.hpp>
#include <JS/JSProcessModel.hpp>

#include <score/tools/FilePath.hpp>

#if defined(SCORE_HAS_GPU_JS)
#include "GPUNode.hpp"

#include <Gfx/GfxApplicationPlugin.hpp>
#include <Gfx/TexturePort.hpp>
#endif

#include <score/tools/Bind.hpp>

#include <Scenario/Document/Interval/IntervalExecution.hpp>
#include <Scenario/Document/TimeSync/TimeSyncExecution.hpp>
#include <Scenario/Process/ScenarioExecution.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <score/model/ComponentUtils.hpp>

#include <ossia/dataflow/nodes/forward_node.hpp>
#include <ossia/editor/scenario/scenario.hpp>

#include <QTimer>

#include <stdexcept>

namespace JS
{
namespace Executor
{
Component::Component(
    JS::ProcessModel& element, const ::Execution::Context& ctx, QObject* parent)
    : ::Execution::ProcessComponent_T<JS::ProcessModel, ossia::hosting_node_process>{
        element, ctx, "JSComponent", parent}
{
#if defined(__EMSCRIPTEN__)
  // The QML engine runs on the audio thread, which in a browser is an
  // AudioWorklet: a Wasm Worker, not a pthread. pthread_self() is null there,
  // so Qt cannot tell threads apart and QRecursiveMutex excludes nothing; the
  // first contended lock spins forever and takes the page with it.
  throw std::runtime_error{"Javascript processes are not supported in the web build"};
#endif
  const bool isGpu = element.isGpu();
  this->node = makeNode(isGpu);
  // One process for both kinds of script: it stays, with what it hosts, when
  // an edit turns one kind into the other and the node is replaced.
  auto proc = std::make_shared<js_process>(this->node);
  m_ossia_process = proc;
  if(auto cpu = std::dynamic_pointer_cast<js_node>(this->node))
    cpu->m_children = std::shared_ptr<ossia::child_processes>{proc, &proc->children};
  on_scriptChange();

  con(element, &JS::ProcessModel::programChanged, this, &Component::on_scriptChange,
      Qt::DirectConnection);

  m_childBus = std::make_shared<ossia::nodes::forward_node>();
  m_childBus->prepare(*ctx.execState);
  {
    Execution::Transaction commands{system()};
    system().setup.register_node({}, {}, m_childBus, commands);
    commands.run_all();
  }
  auto host = std::static_pointer_cast<ossia::hosting_node_process>(m_ossia_process);
  host->bus = m_childBus;
  m_children = std::make_unique<Execution::HostedProcesses>(
      *this, element, std::shared_ptr<ossia::child_processes>{host, &host->children},
      m_childBus);
  m_children->setStartWithHost(startsChildren());
}

Component::~Component() { }

bool Component::startsChildren() const noexcept
{
  // As the execution reads it from its own instance of the script. A script
  // that renders has no Self to start its children with.
  if(process().isGpu())
    return true;
  auto script = process().currentExecutionObject();
  return !script || script->autoStartChildren();
}

std::shared_ptr<ossia::graph_node> Component::makeNode(bool gpu)
{
  auto& element = process();
  const ::Execution::Context& ctx = system();
  for(auto& c : m_nodeConnections)
    QObject::disconnect(c);
  m_nodeConnections.clear();

  if(gpu)
  {
#if defined(SCORE_HAS_GPU_JS)
    return ossia::make_node<gpu_exec_node>(
        *ctx.execState, ctx.doc.plugin<Gfx::DocumentPlugin>().exec);
#else
    throw std::runtime_error(
        "GPU Nodes not supported in this build of score, use a distribution with an "
        "up-to-date version of Qt.");
#endif
  }

  auto& tree = ctx.doc.plugin<LocalTree::DocumentPlugin>();
  std::shared_ptr<js_node> node
      = ossia::make_node<js_node>(*ctx.execState, *ctx.execState, tree.snapshot());

  // The old names go back to the GUI thread to be released
  m_nodeConnections.push_back(connect(
      &tree, &LocalTree::ScriptableTreeBase::snapshotChanged, this,
      [this, node, &tree] {
    in_exec([node, names = tree.snapshot(), gcq = weak_gc]() mutable {
      std::swap(node->m_names, names);
      node->m_namesChanged = true;
      if(auto q = gcq.lock())
        q->enqueue(Execution::gc(std::move(names)));
    });
  }));

  // FIXME also process in this GPU
  node->m_selfKey = score::IDocument::unsafe_path(element).toString();
  node->m_awaitsTree = true;
  node->m_heldDates.reserve(4);
  node->m_edition = ctx.acquireEditionQueue();
  node->m_gc = ctx.weakGCQueue();
  node->m_modelState = element.state();
  node->m_pathRoots = score::pathRoots(ctx.doc);
  node->m_forwardEdit = ExecutionEditor::forwarderFor(element);
  node->m_uiContext = this;
  node->m_modelContext = &element;
  if(auto host = std::static_pointer_cast<ossia::hosting_node_process>(m_ossia_process))
    node->m_children = std::shared_ptr<ossia::child_processes>{host, &host->children};
  node->m_messageToUi = [this](const QVariant& v) {
    OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
    this->process().executionToUi(v);
  };
  m_nodeConnections.push_back(connect(
      &element, &JS::ProcessModel::uiToExecution, this,
      [this, node](const QVariant& v) {
    auto encaps = std::make_unique<QVariant>(v);
    in_exec([node, vv = std::move(encaps)] { node->uiMessage(*vv); });
  }, Qt::QueuedConnection));
  m_nodeConnections.push_back(connect(
      &element, &JS::ProcessModel::stateElementChanged, this,
      [this, node](const QString& k, const ossia::value& v, int origin) {
    in_exec([node, k = k, v = v, origin] { node->stateElementChanged(k, v, origin); });
  }, Qt::QueuedConnection));
  return node;
}

void Component::lazy_init()
{
  m_children->init();
  ExecTreeBuilder::instance(system()).add(*this);
}

bool Component::readsTree() const noexcept
{
  return dynamic_cast<js_node*>(this->node.get());
}

void Component::sendTree(const std::shared_ptr<const ExecTree>& tree)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  auto node = std::dynamic_pointer_cast<js_node>(this->node);
  if(!node)
    return;
  in_exec([node, tree, gcq = weak_gc]() mutable {
    auto old = node->setTree(std::move(tree));
    if(auto q = gcq.lock())
      q->enqueue(Execution::gc(std::move(old)));
  });
}

void Component::stop()
{
  m_children->stop();
  ProcessComponent::stop();
}

void Component::setPropagationTarget(const std::shared_ptr<ossia::graph_node>& target)
{
  if(!target)
    return;
  in_exec([bus = std::weak_ptr{m_childBus}, target = std::weak_ptr{target},
           g = std::weak_ptr{system().execGraph}] {
    auto b = bus.lock();
    auto t = target.lock();
    auto graph = g.lock();
    if(!b || !t || !graph || t->root_inputs().empty())
      return;
    auto cable = graph->allocate_edge(
        ossia::immediate_glutton_connection{}, b->root_outputs()[0],
        t->root_inputs()[0], b, t);
    graph->connect(cable);
  });
}

void Component::cleanup()
{
  ExecTreeBuilder::instance(system()).remove(*this);
  m_children->clear();
  system().setup.unregister_node({}, {}, m_childBus);
  m_childBus.reset();

#if defined(SCORE_HAS_GPU_JS)
  for(auto* outlet : process().outlets())
    if(auto out = qobject_cast<Gfx::TextureOutlet*>(outlet))
      out->nodeId = score::gfx::invalid_node_index;
#endif
  Execution::ProcessComponent::cleanup();
}

void Component::on_scriptChange()
{
  enum Type
  {
    None,
    Cpu,
    Gpu
  };
  Type cur_type{};
  Type next_type = process().isGpu() ? Gpu : Cpu;

  if(!node)
  {
    cur_type = None;
  }
  else if(auto old_node = std::dynamic_pointer_cast<js_node>(node))
  {
    cur_type = Cpu;
  }
  else
  {
    cur_type = Gpu;
  }

  Execution::Transaction commands{system()};
  auto& setup = system().setup;
  const bool replaced = cur_type != None && cur_type != next_type;
  const auto old_node = node;
  std::vector<Process::Cable*> cables;

  // 0. Unregister all the previous inlets / outlets
  if(replaced)
  {
    // The script changed kind, which is another kind of node: the old one
    // goes with its edges, the cables that stay are connected to the new one.
    auto& doc = system().doc;
    const auto collect = [&](const Process::Port& port) {
      for(auto& path : port.cables())
        if(auto cable = path.try_find(doc); cable && !ossia::contains(cables, cable))
          cables.push_back(cable);
    };
    for(auto port : process().inlets())
      collect(*port);
    for(auto port : process().outlets())
      collect(*port);
    for(auto cable : cables)
      setup.removeCable(*cable, commands);

    setup.unregister_node(process(), old_node, commands);
    node = makeNode(next_type == Gpu);
    setup.register_node({}, {}, node, commands);
    setup.proc_map[node.get()] = &process();
    // The last reference to the old node is released on the GUI thread.
    commands.push_back(
        [proc = m_ossia_process, n = node, old_node, gcq = weak_gc]() mutable {
      proc->node = std::move(n);
      if(auto q = gcq.lock())
        q->enqueue(Execution::gc(std::move(old_node)));
    });
    // A script that renders has no Self to start its children: they run with
    // it. One that executes says so itself when it is instantiated.
    if(next_type == Gpu)
      commands.push_back(
          [host = std::static_pointer_cast<ossia::hosting_node_process>(
               m_ossia_process)] { host->children.set_auto_start(true); });
  }
  else
  {
    setup.unregister_node_soft(process().inlets(), process().outlets(), node, commands);
  }
#if defined(SCORE_HAS_GPU_JS)
  for(auto* outlet : process().outlets())
    if(auto out = qobject_cast<Gfx::TextureOutlet*>(outlet))
      out->nodeId = score::gfx::invalid_node_index;
#endif

  std::tuple<ossia::inlets, ossia::outlets, std::vector<Execution::ExecutionCommand>>
      new_ports;

  for(auto ctrl : process().inlets())
    disconnect(ctrl, nullptr, this, nullptr);
  for(auto ctrl : process().outlets())
    disconnect(ctrl, nullptr, this, nullptr);

  const auto& script = process().qmlData();
  // 1. Recreate ports & change the script
  if(next_type == Cpu)
    new_ports = on_cpuScriptChange(script, commands);
  else if(next_type == Gpu)
    new_ports = on_gpuScriptChange(script, commands);

  // 3. Register the inlets / outlets
  auto& [inls, outls, controlSetups] = new_ports;

  for(std::size_t i = 0; i < inls.size(); i++)
  {
    setup.register_inlet(*process().inlets()[i], inls[i], node, commands);
  }
  for(std::size_t i = 0; i < outls.size(); i++)
  {
    setup.register_outlet(*process().outlets()[i], outls[i], node, commands);
  }

  // Additional commands once the inlets / outlets are set
  commands.commands.reserve(commands.commands.size() + controlSetups.size());
  // OPTIMIZEME std::move algorithm
  for(auto& cmd : controlSetups)
    commands.commands.push_back(std::move(cmd));
  controlSetups.clear();

  if(replaced)
  {
    for(auto cable : cables)
      setup.connectCable(*cable, commands);
    nodeChanged(old_node, node, &commands);
    // A script that executes reads the document through Self.
    if(next_type == Cpu)
      ExecTreeBuilder::instance(system()).schedule();
  }

  commands.run_all();
  if(m_children)
    m_children->setStartWithHost(startsChildren());

  m_oldInlets = process().inlets();
  m_oldOutlets = process().outlets();
}

std::tuple<ossia::inlets, ossia::outlets, std::vector<Execution::ExecutionCommand>>
Component::on_gpuScriptChange(const QString& script, Execution::Transaction& commands)
{
#if defined(SCORE_HAS_GPU_JS)
  auto node = std::dynamic_pointer_cast<gpu_exec_node>(this->node);
  std::weak_ptr<Gfx::gfx_exec_node> weak_node = node;
  int script_index = ++node->script_index;

  // 1. Create new inlet & outlet arrays
  ossia::inlets inls;
  ossia::outlets outls;
  Gfx::exec_controls controls;
  std::vector<Execution::ExecutionCommand> controlSetups;

  int inlet_idx = 0;
  int outlet_idx = 0;
  std::size_t control_index = 0;
  {
    const Execution::Context& ctx = system();
    if(auto object = process().currentExecutionObject())
    {
      for(auto n : object->children())
      {
        auto inlet = qobject_cast<Inlet*>(n);
        auto outlet = qobject_cast<Outlet*>(n);
        if(!inlet && !outlet)
          continue;

        if([[maybe_unused]] auto val_in = qobject_cast<ValueInlet*>(inlet))
        {
          // NOTE! we do not use add_control() here as it changes the internal arrays,
          // while we will replace them after in ossia::recabler

          auto inletport = new ossia::value_inlet;
          auto control = std::make_shared<Gfx::gfx_exec_node::control>();
          control->port = &**inletport;
          control->changed = true;
          controls.push_back(control);

          inls.push_back(inletport);

          control_index++;
        }

        else if([[maybe_unused]] auto ctrl_in = qobject_cast<JS::ControlInlet*>(inlet))
        {
          auto inletport = new ossia::value_inlet;
          auto control = std::make_shared<Gfx::gfx_exec_node::control>();
          control->port = &**inletport;
          control->changed = true;

          // Configure control forwarding

          {
            auto model_port = process().inlets()[inlet_idx];
            auto model_ctrl = safe_cast<Process::ControlInlet*>(model_port);

            model_ctrl->setupExecution(*inletport, this);
            control->changed = true;

            // TODO assert that we aren't going to connect UI -> exec twice

            if(auto ctrl = model_ctrl; qobject_cast<Process::FileChooserBase*>(ctrl))
            {
              connect(
                  ctrl, &Process::ControlInlet::valueChanged, this,
                  [&ctx, control_index, script_index,
                   weak_node](const ossia::value& val) {
                if(auto str = val.target<std::string>())
                {
                  auto path = score::locateFilePath(
                      QString::fromStdString(*str).trimmed(), ctx.doc);
                  Gfx::con_unvalidated{ctx, control_index, script_index, weak_node}(
                      path.toStdString());
                }
              });
              control->value = model_ctrl->value();
              if(auto str = model_ctrl->value().target<std::string>())
              {
                auto path = score::locateFilePath(
                    QString::fromStdString(*str).trimmed(), ctx.doc);
                control->value = path.toStdString();
              }
            }
            else
            {
              QObject::connect(
                  model_ctrl, &Process::ControlInlet::valueChanged, this,
                  Gfx::con_unvalidated{ctx, control_index, script_index, weak_node});
              control->value = model_ctrl->value();
            }
            // FIXME initial control state
            // controlSetups.push_back([/* node, val = ctrl->value(), idx */] {
            //   // node->setControl(idx, val.apply(ossia::qt::ossia_to_qvariant{}));
            // });
          }

          controls.push_back(control);

          inls.push_back(inletport);

          control_index++;
        }
        else if([[maybe_unused]] auto tex_in = qobject_cast<TextureInlet*>(inlet))
        {
          auto model_port = process().inlets()[inlet_idx];
          auto p = new ossia::texture_inlet;
          inls.push_back(p);
          model_port->setupExecution(*p, this);
        }
        /*
        if(auto ctrl_in = qobject_cast<ControlInlet*>(n))
        {
          inls.push_back(new ossia::value_inlet);
          inls.back()->target<ossia::value_port>()->is_event = false;

          ++idx;
        }
        else if(auto val_in = qobject_cast<ValueInlet*>(n))
        {
          inls.push_back(new ossia::value_inlet);
          auto& vp = *inls.back()->target<ossia::value_port>();

          vp.is_event = !val_in->isEvent();
          if(auto ctrl = qobject_cast<Process::ControlInlet*>(process().inlets()[idx]))
          {
            vp.type = ctrl->value().get_type();
            vp.domain = ctrl->domain().get();

            disconnect(ctrl, nullptr, this, nullptr);
            if(auto impulse = qobject_cast<Process::ImpulseButton*>(ctrl))
            {
              // connect(
              //     ctrl, &Process::ControlInlet::valueChanged, this,
              //     [this, node, idx](const ossia::value& val) {
              //   this->in_exec([node, idx] { node->impulse(idx); });
              //     });
            }
            else
            {
              // // Common case
              // connect(
              //     ctrl, &Process::ControlInlet::valueChanged, this,
              //     [this, node, idx](const ossia::value& val) {
              //   this->in_exec([node, val, idx] {
              //     node->setControl(idx, val.apply(ossia::qt::ossia_to_qvariant{}));
              //   });
              //     });
              // controlSetups.push_back([node, val = ctrl->value(), idx] {
              //   node->setControl(idx, val.apply(ossia::qt::ossia_to_qvariant{}));
              // });
            }
          }

          ++idx;
        }
        else if(auto aud_in = qobject_cast<AudioInlet*>(n))
        {
          inls.push_back(new ossia::audio_inlet);

          ++idx;
        }
        else if(auto mid_in = qobject_cast<MidiInlet*>(n))
        {
          inls.push_back(new ossia::midi_inlet);

          ++idx;
        }
        else if(auto val_out = qobject_cast<ValueOutlet*>(n))
        {
          outls.push_back(new ossia::value_outlet);
        }
        else if(auto aud_out = qobject_cast<AudioOutlet*>(n))
        {
          outls.push_back(new ossia::audio_outlet);
        }
        else if(auto mid_out = qobject_cast<MidiOutlet*>(n))
        {
          outls.push_back(new ossia::midi_outlet);
        }
*/

        else if(qobject_cast<ValueOutlet*>(outlet))
        {
          outls.push_back(new ossia::value_outlet);
        }
        else if([[maybe_unused]] auto tex_out = qobject_cast<TextureOutlet*>(outlet))
        {
          outls.push_back(new ossia::texture_outlet);
        }

        if(inlet)
          inlet_idx++;
        else if(outlet)
          outlet_idx++;
      }
    }
    else
    {
      return {};
    }
  }

  // Send the updates to the node
  auto recable = std::shared_ptr<ossia::recabler>(
      new ossia::recabler{node, system().execGraph, inls, outls});
  commands.push_back(
      [node, controls, recable, self = QPointer{this}, weak_node, script_index,
       source = std::make_unique<std::tuple<QString, QString, JS::JSState>>(
           process().rootPath(), script, process().state())]() mutable {
    using namespace std;
    // Note: we need to do this because we try to keep the Javascript node around
    // because it's slow to recreate.
    // But this causes a lot of problems, it'd be better to do like e.g. the faust
    // process and entirely recreate a new node, + call update node.
    (*recable)();

    swap(node->controls, controls);
    auto& [root, script, state] = *source;
    // This runs on the execution thread, while the UI thread may be removing
    // the process: build the new GpuNode here, but connect and register it
    // from the UI thread, and only if the component (hence its process) is
    // still alive and this is still the latest script.
    auto box = std::make_shared<std::unique_ptr<score::gfx::Node>>(
        node->prepareScript(root, script, std::move(state)));
    QMetaObject::invokeMethod(
        qApp,
        [self, weak_node, script_index, box] {
      const auto exec = std::dynamic_pointer_cast<gpu_exec_node>(weak_node.lock());
      if(!self || !exec || self->node != exec || exec->script_index != script_index
         || !*box)
        return; // dropping the box deletes the unregistered node, here on the UI thread
      const int32_t id = exec->attachAndRegister(std::move(*box), self->process());
      self->system().executionQueue.enqueue(
          [exec, id, script_index] { exec->adoptId(id, script_index); });
      for(auto* outlet : self->process().outlets())
        if(auto out = qobject_cast<Gfx::TextureOutlet*>(outlet))
          out->nodeId = id;
    },
        Qt::QueuedConnection);
  });

  SCORE_ASSERT(process().inlets().size() == inls.size());
  SCORE_ASSERT(process().outlets().size() == outls.size());
  return {std::move(inls), std::move(outls), std::move(controlSetups)};
#else
  return {};
#endif
}

std::tuple<ossia::inlets, ossia::outlets, std::vector<Execution::ExecutionCommand>>
Component::on_cpuScriptChange(const QString& script, Execution::Transaction& commands)
{
  [[maybe_unused]] auto& setup = system().setup;
  auto node = std::dynamic_pointer_cast<js_node>(this->node);

  // 1. Create new inlet & outlet arrays
  ossia::inlets inls;
  ossia::outlets outls;
  std::vector<Execution::ExecutionCommand> controlSetups;

  {
    if(auto object = process().currentExecutionObject())
    {
      int idx = 0;
      auto process_if_control
          = [this, &node, &controlSetups](ossia::value_port& vp, int idx) {
        if(auto ctrl = qobject_cast<Process::ControlInlet*>(process().inlets()[idx]))
        {
          vp.type = ctrl->value().get_type();
          vp.domain = ctrl->domain().get();

          if([[maybe_unused]] auto impulse = qobject_cast<Process::ImpulseButton*>(ctrl))
          {
            connect(
                ctrl, &Process::ControlInlet::valueChanged, this,
                [this, node, idx](const ossia::value& val) {
              in_exec([node, idx] { node->impulse(idx); });
            });
          }
          else if(
              [[maybe_unused]] auto impulse
              = qobject_cast<Process::FileChooserBase*>(ctrl))
          {
            connect(
                ctrl, &Process::ControlInlet::valueChanged, this,
                [&ctx = system().context().doc, node, idx](const ossia::value& val) {
              if(auto str = val.target<std::string>())
              {
                auto path
                    = score::locateFilePath(QString::fromStdString(*str).trimmed(), ctx);
                node->setControl(idx, path);
              }
            });
            controlSetups.push_back(
                [&ctx = system().context().doc, node, val = ctrl->value(), idx] {
              if(auto str = val.target<std::string>())
              {
                auto path
                    = score::locateFilePath(QString::fromStdString(*str).trimmed(), ctx);
                node->setControl(idx, path);
              }
            });
          }
          else
          {
            // Common case
            connect(
                ctrl, &Process::ControlInlet::valueChanged, this,
                [this, node, idx](const ossia::value& val) {
              in_exec([node, val, idx] {
                node->setControl(idx, val.apply(ossia::qt::ossia_to_qvariant{}));
              });
            });
            controlSetups.push_back([node, val = ctrl->value(), idx] {
              node->setControl(idx, val.apply(ossia::qt::ossia_to_qvariant{}));
            });
          }
        }
      };
      for(auto n : object->children())
      {
        if(qobject_cast<ControlInlet*>(n))
        {
          inls.push_back(new ossia::value_inlet);
          auto& vp = *inls.back()->target<ossia::value_port>();
          vp.is_event = false;

          process_if_control(vp, idx);

          ++idx;
        }
        else if(auto val_in = qobject_cast<ValueInlet*>(n))
        {
          inls.push_back(new ossia::value_inlet);
          auto& vp = *inls.back()->target<ossia::value_port>();
          vp.is_event = !val_in->isEvent();

          process_if_control(vp, idx);

          ++idx;
        }
        else if(qobject_cast<AudioInlet*>(n))
        {
          inls.push_back(new ossia::audio_inlet);

          ++idx;
        }
        else if(qobject_cast<MidiInlet*>(n))
        {
          inls.push_back(new ossia::midi_inlet);

          ++idx;
        }
        else if(qobject_cast<ValueOutlet*>(n))
        {
          outls.push_back(new ossia::value_outlet);
        }
        else if(qobject_cast<AudioOutlet*>(n))
        {
          outls.push_back(new ossia::audio_outlet);
        }
        else if(qobject_cast<MidiOutlet*>(n))
        {
          outls.push_back(new ossia::midi_outlet);
        }
      }
    }
    else
    {
      return {};
    }
  }

  // Send the updates to the node
  auto recable = std::shared_ptr<ossia::recabler>(
      new ossia::recabler{node, system().execGraph, inls, outls});
  commands.push_back([node, path = process().rootPath(), script, recable,
                      st = std::make_unique<JS::JSState>(process().state())]() mutable {
    // Note: we need to do this because we try to keep the Javascript node around
    // because it's slow to recreate.
    // But this causes a lot of problems, it'd be better to do like e.g. the faust
    // process and entirely recreate a new node, + call update node.
    (*recable)();

    node->m_modelState = std::move(*st);
    node->setScript(path, std::move(script));
  });

  SCORE_ASSERT(process().inlets().size() == inls.size());
  SCORE_ASSERT(process().outlets().size() == outls.size());
  return {std::move(inls), std::move(outls), std::move(controlSetups)};
}

}
}
