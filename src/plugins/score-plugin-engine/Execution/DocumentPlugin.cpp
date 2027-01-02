// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "DocumentPlugin.hpp"

#include "BaseScenarioComponent.hpp"

#include <Process/Execution/TapLink.hpp>
#include <Process/ExecutionFunctions.hpp>

#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <Process/ExecutionTransaction.hpp>

#include <Scenario/Application/ScenarioActions.hpp>
#include <Scenario/Document/BaseScenario/BaseScenario.hpp>
#include <Scenario/Document/Event/EventExecution.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/IntervalExecution.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/State/StateExecution.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncExecution.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Execution/score2OSSIA.hpp>

#include <Audio/AudioApplicationPlugin.hpp>
#include <Audio/AudioDevice.hpp>
#include <Audio/AudioTick.hpp>
#include <Audio/Settings/Model.hpp>
#include <Engine/ApplicationPlugin.hpp>
#include <Execution/DeviceAddresses.hpp>
#include <Execution/Settings/ExecutorModel.hpp>
#include <Execution/Telemetry.hpp>
#include <LocalTree/LocalTreeDocumentPlugin.hpp>

#include <score/actions/ActionManager.hpp>
#include <score/model/ComponentUtils.hpp>
#include <score/plugins/documentdelegate/plugin/DocumentPlugin.hpp>
#include <score/tools/Bind.hpp>

#include <core/application/ApplicationSettings.hpp>
#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>

#include <ossia/audio/audio_protocol.hpp>
#include <ossia/dataflow/bench_state.hpp>
#include <ossia/detail/algorithms.hpp>
#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/for_each_port.hpp>
#include <ossia/dataflow/graph/graph_interface.hpp>
#include <ossia/dataflow/graph_edge.hpp>
#include <ossia/dataflow/nodes/state.hpp>
#include <ossia/dataflow/port.hpp>
#include <ossia/detail/flicks.hpp>
#include <ossia/detail/logger.hpp>
#include <ossia/editor/scenario/time_interval.hpp>
#include <ossia/editor/state/state_element.hpp>
#include <ossia/network/base/osc_address.hpp>
#include <ossia/network/common/node_visitor.hpp>
#include <ossia/network/common/path.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QTimer>

#include <atomic>
#include <thread>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Execution::DocumentPlugin)
namespace Execution
{
DocumentPlugin::ContextData::ContextData(const score::DocumentContext& ctx)
    : setupContext{context}
    , context
{
  {}, ctx, m_created, {}, {}, m_execQueue, m_editionQueue, m_gcQueue, setupContext,
      execGraph, execState, execParallel, nullptr
#if(__cplusplus > 201703L) && !defined(_MSC_VER)
      ,
  {
    ossia::disable_init
  }
#endif
}
{
}
DocumentPlugin::DocumentPlugin(const score::DocumentContext& ctx, QObject* parent)
    : score::DocumentPlugin{ctx, "OSSIADocumentPlugin", parent}
    , settings{ctx.app.settings<Execution::Settings::Model>()}
    , m_ctxData{std::make_shared<ContextData>(ctx)}
    , m_telemetry{std::make_unique<Telemetry>(ctx, *this)}
{
  m_ctxData->context.alias = m_ctxData;
  m_ctxData->context.telemetry = m_telemetry.get();
  makeGraph();
  auto& devs = ctx.plugin<Explorer::DeviceDocumentPlugin>();
  local_device = devs.list().localDevice();
  if(auto dev = devs.list().audioDevice())
  {
    audio_device = static_cast<Dataflow::AudioDevice*>(dev);
  }
  else
  {
    audio_device = new Dataflow::AudioDevice(
        {Dataflow::AudioProtocolFactory::static_concreteKey(), "audio", {}});
    ctx.plugin<Explorer::DeviceDocumentPlugin>().list().setAudioDevice(audio_device);
  }

  // Its tree may be replaced, e.g. when the audio settings change.
  followDevice(audio_device);

  devs.list().apply([this](auto& d) { on_deviceAdded(&d); });
  con(devs.list(), &Device::DeviceList::deviceAdded, this,
      &DocumentPlugin::on_deviceAdded);
  con(devs.list(), &Device::DeviceList::deviceRemoved, this, [this](auto* dev) {
    if(auto d = dev->getDevice())
      onDeviceChanged(d, nullptr);
  });
  // Many devices do not tell of the addresses added by hand
  connect(
      &devs.explorer(), &QAbstractItemModel::rowsInserted, this,
      &DocumentPlugin::requestExpressionUpdate);

  connect(
      this, &DocumentPlugin::finished, this, &DocumentPlugin::on_finished,
      Qt::DirectConnection);
}

void DocumentPlugin::recreateBase()
{
  m_base = std::make_shared<BaseScenarioElement>(m_ctxData->context, this);
  connect(
      m_base.get(), &Execution::BaseScenarioElement::finished, this,
      [this] {
    auto& app = context().doc.app;
    // The transport actions only exist with a GUI: headless (--no-gui),
    // looking up Actions::Stop throws out_of_range.
    if(app.applicationSettings.gui)
      app.actions.action<Actions::Stop>().action()->trigger();
    else
      app.guiApplicationPlugin<Engine::ApplicationPlugin>().execution().request_stop();
      },
      Qt::QueuedConnection);
}

DocumentPlugin::~DocumentPlugin()
{
  if(m_base)
  {
    if(m_base->active())
    {
      m_base->baseInterval().stop();
      clear();
    }
  }

  if(audio_device)
  {
    // The meters of its ports outlive it.
    if(auto dev = audio_device->getDevice())
      m_telemetry->forgetUnder(dev->get_root_node());
    if(auto devs = context().doc.findPlugin<Explorer::DeviceDocumentPlugin>())
    {
      const auto& rootNode = devs->explorer().rootNode();
      auto it = ossia::find_if(rootNode, [&](const Device::Node& val) {
        return val.is<Device::DeviceSettings>()
               && val.get<Device::DeviceSettings>().name == audio_device->name();
      });
      if(it != rootNode.end())
        devs->updateProxy.removeDevice(audio_device->settings());

      devs->list().setAudioDevice(nullptr);
    }
  }
  if(audio_device)
    delete audio_device;
  if(m_ctxData)
  {
    m_ctxData->context.alias.reset();
  }
}

// An edit command runs arbitrary UI code on behalf of the audio thread: one
// that fails must not unwind through the event loop (which aborts the
// application) nor starve the commands queued after it.
static void runEditCommand(ExecutionCommand& cmd) noexcept
{
  try
  {
    cmd();
  }
  catch(const std::exception& e)
  {
    qCritical() << "Execution: an edit command failed:" << e.what();
  }
  catch(...)
  {
    qCritical() << "Execution: an edit command failed (non-std exception)";
  }
}

void DocumentPlugin::ContextData::processEditCommands()
{
  ExecutionCommand cmd;
  GCCommand gc;
  bool ok = false;
  bool gc_ok = false;
  do
  {
    if((ok = m_editionQueue.try_dequeue(cmd)))
      runEditCommand(cmd);

    if((gc_ok = m_gcQueue.try_dequeue(gc)))
      gc();
  } while(ok || gc_ok);
}

void DocumentPlugin::processEditCommands()
{
  m_ctxData->processEditCommands();
}

void DocumentPlugin::on_finished()
{
  if(m_tid != -1)
  {
    killTimer(m_tid);
    m_tid = -1;
  }

  processEditCommands();
  clear();

  initExecState();

  for(auto& v : m_ctxData->setupContext.runtime_connections)
  {
    v.second.clear();
  }
  m_ctxData->setupContext.runtime_connections.clear();
}

void DocumentPlugin::initExecState()
{
  m_ctxData->execState = std::make_shared<ossia::execution_state>();
  auto& list
      = score::DocumentPlugin::context().plugin<Explorer::DeviceDocumentPlugin>().list();
  local_device = list.localDevice();
  if(audio_device)
    if(auto d = audio_device->getDevice())
      m_ctxData->execState->register_device(d);
  if(local_device)
    if(auto d = local_device->getDevice())
      m_ctxData->execState->register_device(d);
  for(auto dev : list.devices())
  {
    registerDevice(dev->getDevice());
  }
  m_ctxData->execState->apply_device_changes();
}

void DocumentPlugin::timerEvent(QTimerEvent* event)
{
  processEditCommands();
}

bool DocumentPlugin::registerDevice(ossia::net::device_base* d)
{
  if(!d)
    return false;
  if(m_ctxData->execState)
  {
    if(ossia::contains(m_ctxData->execState->edit_devices(), d))
      return false;
    m_ctxData->execState->register_device(d);

    if(m_base && m_base->active())
      d->get_protocol().start_execution();
    return true;
  }
  return false;
}

namespace
{
// Such a port looks the nodes up in each tick, by their names.
bool isPattern(const State::Address& addr)
{
  return ossia::traversal::is_pattern(addr.toString().toStdString());
}

bool isPatternOn(const State::Address& addr, const QString& device)
{
  return isPattern(addr)
         && (addr.device == device
             || ossia::traversal::is_pattern(addr.device.toStdString()));
}

// Whether a port's address may resolve to something under `root`: the same
// device, and a path under root's, or a pattern.
bool mayPointUnder(
    const State::Address& addr, const QString& device, const QStringList& root_path)
{
  if(isPatternOn(addr, device))
    return true;
  if(addr.device != device)
    return false;
  if(addr.path.size() < root_path.size())
    return false;
  for(int i = 0; i < root_path.size(); i++)
    if(addr.path[i] != root_path[i])
      return false;
  return true;
}

ossia::net::parameter_base* destination(const ossia::state_element& e)
{
  if(auto m = e.target<ossia::message>())
    return &m->dest.address();
  if(auto m = e.target<ossia::piecewise_message>())
    return &m->address.get();
  if(auto m = e.target<ossia::piecewise_vec_message<2>>())
    return &m->address.get();
  if(auto m = e.target<ossia::piecewise_vec_message<3>>())
    return &m->address.get();
  if(auto m = e.target<ossia::piecewise_vec_message<4>>())
    return &m->address.get();
  return nullptr;
}

// Takes the messages to the parameters that are `gone` out of a state.
template <typename F>
void removeMessages(ossia::state& s, const F& gone)
{
  for(auto it = s.begin(); it != s.end();)
  {
    if(auto child = it->target<ossia::state>())
      removeMessages(*child, gone);
    const auto param = destination(*it);
    if(!param || !gone(*param))
    {
      ++it;
      continue;
    }
    const auto pos = it - s.begin();
    s.remove(it);
    it = s.begin() + pos;
  }
}
}

// States, clips, messages, triggers and conditions find their addresses once. The
// commands that this queues are run before the node goes, see on_nodeAboutToBeRemoved.
bool DocumentPlugin::letGoOfMessages(
    const ossia::net::node_base& root, const QString& device, const QStringList& path)
{
  const auto tree = m_context.findPlugin<LocalTree::DocumentPlugin>();
  if(!tree || !ossia::contains(m_ctxData->execState->edit_devices(), &root.get_device()))
    return false;
  bool used = false;
  tree->references().forEachAddress(device, [&](const State::Address& addr) {
    if(!mayPointUnder(addr, device, path))
      return;
    used = true;
    if(!ossia::contains(m_lostByStates, addr))
      m_lostByStates.push_back(addr);
  });
  if(!used)
    return false;
  const Execution::LeavingNode leaving{root};
  updateDeviceExpressions();
  return true;
}

void DocumentPlugin::on_nodeAboutToBeRemoved(ossia::net::node_base* root)
{
  if(!root)
    return;
  m_telemetry->forgetUnder(*root);

  // Ports keep raw pointers to the nodes and parameters they read and write,
  // which are destroyed as soon as this returns: the ports that point there
  // let go of them between two audio ticks, once for the whole removal.
  const auto& g = m_ctxData->execGraph;
  const auto& st = m_ctxData->execState;
  if(!g || !st || !m_base)
    return;

  // Most removals concern nodes no port points to: they need nothing. A port
  // that just changed may still point there on the execution thread.
  const auto device = QString::fromStdString(root->get_device().get_name());
  const auto root_path
      = QString::fromStdString(root->osc_address()).split('/', Qt::SkipEmptyParts);
  // The metronome and the count-in are not in the setup.
  bool pointed
      = m_ctxData->context.portsPending || m_ctxData->context.portsOutsideSetup
        || dynamic_cast<ossia::audio_protocol*>(&root->get_device().get_protocol());
  auto collect = [&](const auto& ports) {
    for(const auto& [port, exec] : ports)
    {
      if(!port)
        continue;
      const auto& addr = port->address().address;
      // The ports with a pattern are all let go of, and bound again right after.
      const bool under = mayPointUnder(addr, device, root_path);
      if(!under && !isPattern(addr))
        continue;
      pointed |= under;
      if(!ossia::contains(m_lostAddresses, addr))
        m_lostAddresses.push_back(addr);
    }
  };
  collect(m_ctxData->setupContext.inlets);
  collect(m_ctxData->setupContext.outlets);
  pointed |= letGoOfMessages(*root, device, root_path);
  if(!pointed)
    return;
  if(ossia::any_of(m_lostAddresses, isPattern))
    requestRebind();

  std::vector<const void*> nodes, params;
  ossia::net::visit(*root, [&](ossia::net::node_base& node) {
    nodes.push_back(&node);
    if(auto p = node.get_parameter())
      params.push_back(p);
  });
  ossia::sort(nodes);
  ossia::sort(params);

  // Filled between the ticks, without allocating there.
  std::vector<const ossia::net::parameter_base*> lostByStates;
  lostByStates.reserve(params.size());
  auto goneFromState = [&](const ossia::net::parameter_base& p) {
    if(!std::binary_search(params.begin(), params.end(), (const void*)&p))
      return false;
    if(!ossia::contains(lostByStates, &p))
      lostByStates.push_back(&p);
    return true;
  };

  auto drop = [&] {
    // Those that bind ports to these nodes must not run once they are gone.
    m_ctxData->runAudioCommands();
    auto refers = [&](const ossia::destination_t& dest) {
      if(auto x = dest.target<ossia::net::parameter_base*>())
        return std::binary_search(params.begin(), params.end(), (const void*)*x);
      if(auto x = dest.target<ossia::net::node_base*>())
        return std::binary_search(nodes.begin(), nodes.end(), (const void*)*x);
      return bool(dest.target<ossia::traversal::path>());
    };
    bool dirty = false;
    auto forget = [&](auto& port) {
      if(refers(port.address))
      {
        st->unregister_port(port);
        port.address = {};
        dirty = true;
      }
    };
    for(auto node : g->get_nodes())
    {
      ossia::for_each_inlet(*node, forget);
      ossia::for_each_outlet(*node, forget);
      if(auto state = dynamic_cast<ossia::nodes::state_writer*>(node))
        removeMessages(state->data, goneFromState);
    }
    if(dirty)
      g->mark_dirty();
  };

  auto& engine = m_context.app.guiApplicationPlugin<Audio::ApplicationPlugin>().audio;
  if(engine)
    engine->run_between_ticks(drop);
  else
    drop();
  m_ctxData->context.portsPending = false;

  for(auto p : lostByStates)
    if(auto addr = State::Address::fromString(
           QString::fromStdString(ossia::net::address_string_from_node(*p)));
       addr && !ossia::contains(m_lostByStates, *addr))
      m_lostByStates.push_back(*std::move(addr));
}

void DocumentPlugin::on_nodeAboutToBeRenamed(ossia::net::node_base* node)
{
  const auto& g = m_ctxData->execGraph;
  const auto& st = m_ctxData->execState;
  if(!node || !g || !st || !m_base)
    return;

  const auto device = QString::fromStdString(node->get_device().get_name());
  bool matched = m_ctxData->context.portsPending;
  auto collect = [&](const auto& ports) {
    for(const auto& [port, exec] : ports)
    {
      if(!port || !isPattern(port->address().address))
        continue;
      matched |= isPatternOn(port->address().address, device);
      if(!ossia::contains(m_lostAddresses, port->address().address))
        m_lostAddresses.push_back(port->address().address);
    }
  };
  collect(m_ctxData->setupContext.inlets);
  collect(m_ctxData->setupContext.outlets);
  if(!matched)
    return;

  auto drop = [&] {
    m_ctxData->runAudioCommands();
    bool dirty = false;
    auto forget = [&](auto& port) {
      if(!port.address.template target<ossia::traversal::path>())
        return;
      st->unregister_port(port);
      port.address = {};
      dirty = true;
    };
    for(auto n : g->get_nodes())
    {
      ossia::for_each_inlet(*n, forget);
      ossia::for_each_outlet(*n, forget);
    }
    if(dirty)
      g->mark_dirty();
  };
  auto& engine = m_context.app.guiApplicationPlugin<Audio::ApplicationPlugin>().audio;
  if(engine)
    engine->run_between_ticks(drop);
  else
    drop();
  m_ctxData->context.portsPending = false;
  requestRebind();
}

void DocumentPlugin::requestRebind()
{
  if(!m_base || m_rebindPending || (m_lostAddresses.empty() && m_lostByStates.empty()))
    return;
  // Once the nodes under the one that came back are there too
  m_rebindPending = true;
  QTimer::singleShot(0, this, [this] {
    m_rebindPending = false;
    rebindRestoredPorts();
  });
}

void DocumentPlugin::rebindRestoredPorts()
{
  if(!m_base || !m_ctxData->execState)
    return;

  auto& setup = m_ctxData->setupContext;
  const auto unbound = m_lostAddresses.size();
  ossia::remove_erase_if(m_lostAddresses, [&](const State::Address& addr) {
    if(!isPattern(addr)
       && !Execution::findNode(*m_ctxData->execState, addr))
      return false;
    auto rebind = [&](const auto& ports) {
      for(const auto& [port, exec] : ports)
        if(port && port->address().address == addr)
          setup.rebind(port);
    };
    rebind(setup.inlets);
    rebind(setup.outlets);
    return true;
  });
  if(m_lostAddresses.size() != unbound)
    for(auto tap : m_ctxData->context.inletTaps)
      tap->rebind();

  const auto lost = m_lostByStates.size();
  ossia::remove_erase_if(m_lostByStates, [&](const State::Address& addr) {
    return bool(Execution::findNode(*m_ctxData->execState, addr));
  });
  if(m_lostByStates.size() != lost)
    updateDeviceExpressions();
}

bool DocumentPlugin::unregisterDevice(ossia::net::device_base* d)
{
  if(!m_ctxData->execState)
    return false;
  if(!ossia::contains(m_ctxData->execState->edit_devices(), d))
    return false;

  m_ctxData->execState->unregister_device(d);

  // Ports keep raw pointers into the device tree and must be dropped from the
  // execution thread. The cleanup is queued, so by the time it runs this
  // device - and any other removed since - may be destroyed: snapshot the
  // addresses here and match on pointer identity below. One set for both kinds
  // also keeps the capture within the 128-byte ExecutionCommand budget.
  auto owned = deviceAddresses(*d);

  m_ctxData->context.executionQueue.enqueue(
      [wg = std::weak_ptr{m_ctxData->execGraph}, owned = std::move(owned)]() noexcept {
    if(auto g = wg.lock())
      clearAddresses(g->get_nodes(), owned);
  });
  return true;
}

void DocumentPlugin::updateDeviceExpressions()
{
  if(!m_base)
    return;

  auto& model = score::DocumentPlugin::context().document.model();
  for(auto ts : model.findChildren<Scenario::TimeSyncModel*>())
    if(auto c = score::findComponent<TimeSyncComponent>(ts->components()))
      if(c->OSSIATimeSync())
        c->updateTrigger();
  for(auto ev : model.findChildren<Scenario::EventModel*>())
    if(auto c = score::findComponent<EventComponent>(ev->components()))
      c->updateCondition();

  m_ctxData->setupContext.devicesChanged();
  deviceExpressionsChanged();
}

void DocumentPlugin::waitForExecutionQueue()
{
  if(!m_base || !m_base->active())
    return;

  auto done = std::make_shared<std::atomic_bool>(false);
  m_ctxData->context.executionQueue.enqueue([done] { *done = true; });

  // The execution thread drains its queue every tick; the audio thread never
  // waits on this.
  QElapsedTimer t;
  t.start();
  while(!*done && t.elapsed() < 1000)
  {
    std::this_thread::yield();
    processEditCommands();
  }
  if(!*done)
    qDebug() << "Device removal: the execution thread did not answer in time";
}

void DocumentPlugin::makeGraph()
{
  using namespace ossia;
  auto& audiosettings = this->m_context.app.settings<Audio::Settings::Model>();

  static const Execution::Settings::SchedulingPolicies sched_t;
  static const Execution::Settings::OrderingPolicies order_t;
  static const Execution::Settings::MergingPolicies merge_t;

  // note: cas qui n'ont pas de sens: dynamic avec les cas ou on append les
  // valeurs. parallel avec dynamic il manque le cas "default score order" il
  // manque le log pour dynamic

  auto sched = settings.getScheduling();

  auto& execGraph = m_ctxData->execGraph;
  auto& execState = m_ctxData->execState;
  auto& bench = m_ctxData->bench;

  if(execGraph)
  {
    SCORE_SOFT_ASSERT(!execGraph); // "execGraph should always be unset here");
    execGraph->clear();
  }
  execGraph.reset();

  execState.reset();

  initExecState();

  execState->bufferSize = audiosettings.getBufferSize();
  execState->maxBufferSize = execState->bufferSize;
  execState->sampleRate = audiosettings.getRate();
  if(auto& audio = m_context.app.guiApplicationPlugin<Audio::ApplicationPlugin>().audio)
  {
    execState->inputLatency = audio->effective_input_latency;
    execState->outputLatency = audio->effective_output_latency;
  }

  // Publish audio clock state for video frame pacing
  Audio::execution_samples.store(0, std::memory_order_relaxed);
  Audio::execution_sample_rate.store(audiosettings.getRate(), std::memory_order_relaxed);
  execState->modelToSamplesRatio
      = audiosettings.getRate() / ossia::flicks_per_second<double>;
  execState->samplesToModelRatio
      = ossia::flicks_per_second<double> / audiosettings.getRate();
  execState->samples_since_start = 0;
  execState->start_date = 0; // TODO set it in the first callback
  execState->cur_date = execState->start_date;

  auto& p = ossia::audio_buffer_pool::instance();
  for(int i = 0; i < 500; i++)
  {
    auto v = p.acquire();
    v.reserve(execState->bufferSize);
    p.release(std::move(v));
  }

  ossia::graph_setup_options opt;
  opt.parallel = settings.getParallel();
  opt.parallel_threads = settings.getThreads();
  if(settings.getLogging())
    opt.log = ossia::logger_ptr();
  if(settings.getBench())
  {
    bench = std::make_shared<bench_state>();
    bench->measure = true;
    opt.bench = bench;
  }

  if(sched == sched_t.StaticFixed)
    opt.scheduling = ossia::graph_setup_options::StaticFixed;
  else if(sched == sched_t.StaticBFS)
    opt.scheduling = ossia::graph_setup_options::StaticBFS;
  else if(sched == sched_t.StaticTC)
    opt.scheduling = ossia::graph_setup_options::StaticTC;
  else if(sched == sched_t.Dynamic)
    opt.scheduling = ossia::graph_setup_options::Dynamic;

  opt.scheduling = ossia::graph_setup_options::StaticFixed;
  execGraph = ossia::make_graph(opt);
  m_ctxData->execParallel = opt.parallel;
}

void DocumentPlugin::reload(bool forcePlay, Scenario::IntervalModel& cst)
{
  reload(forcePlay ? TriggerPolicy::ForcePlay : TriggerPolicy::Follow, cst);
}

void DocumentPlugin::reload(TriggerPolicy triggers, Scenario::IntervalModel& cst)
{
  if(m_base)
  {
    if(m_base->active())
    {
      m_base->baseInterval().stop();
    }
  }
  clear();

  const score::DocumentContext& ctx = m_context;
  auto& settings = ctx.app.settings<Execution::Settings::Model>();

  SCORE_ASSERT(m_ctxData);
  m_ctxData->context.time = settings.makeTimeFunction(ctx);
  m_ctxData->context.reverseTime = settings.makeReverseTimeFunction(ctx);

  // Notify devices that they have to start running stuff, polling frames, etc.
  auto& devs = m_context.plugin<Explorer::DeviceDocumentPlugin>();
  devs.list().apply([](const Device::DeviceInterface& d) {
    if(auto dev = d.getDevice())
      dev->get_protocol().start_execution();
  });

  makeGraph();

  auto parent = dynamic_cast<Scenario::ScenarioInterface*>(cst.parent());
  SCORE_ASSERT(parent);

  recreateBase();
  m_base->init(triggers, BaseScenarioRefContainer{cst, *parent});
  m_ctxData->m_created = true;

  auto& model = context().doc.model<Scenario::ScenarioDocumentModel>();
  Transaction t{m_ctxData->context};
  for(auto& cable : model.cables)
  {
    m_ctxData->setupContext.connectCable(cable, t);
  }
  t.run_all();
  m_ctxData->setupContext.applyChanges();

  m_telemetry->executionStarted();

  m_tid = startTimer(32);
  started();
}

void DocumentPlugin::clear()
{
  if(m_telemetry)
    m_telemetry->executionStopped();
  m_lostAddresses.clear();
  m_lostByStates.clear();

  if(m_ctxData)
  {
    m_ctxData->setupContext.inlets.clear();
    m_ctxData->setupContext.outlets.clear();
    m_ctxData->setupContext.m_cables.clear();
    m_ctxData->setupContext.proc_map.clear();
  }
  // TODO do this in some shared object instead.
  m_base.reset();

  if(m_ctxData)
  {
    for(int i = 0; i < 100; i++)
    {
      processEditCommands();
      std::this_thread::yield();
    }
  }
  if(m_ctxData)
  {
    m_ctxData->m_created = false;
    if(m_ctxData)
      for(int i = 0; i < 100; i++)
      {
        processEditCommands();
        std::this_thread::yield();
        std::atomic_thread_fence(std::memory_order_seq_cst);
      }
  }
  // Releasing m_ctxData rarely destroys it: the tick holds a strong reference.
  // Mark it retired so it stops acting on its stale state while it survives.
  if(m_ctxData)
  {
    m_ctxData->context.retired = true;
    if(m_ctxData->execState)
      m_ctxData->execState->clear_devices();
  }

  m_ctxData.reset();
  m_ctxData = std::make_shared<ContextData>(this->m_context);
  m_ctxData->context.alias = m_ctxData;
  m_ctxData->context.telemetry = m_telemetry.get();

  auto& model = this->m_context.model<Scenario::ScenarioDocumentModel>();
  model.cables.mutable_added.connect<&SetupContext::on_cableCreated>(
      m_ctxData->setupContext);
  model.cables.removing.connect<&SetupContext::on_cableRemoved>(m_ctxData->setupContext);

  // Notify devices that they have to stop running stuff, polling frames, etc.
  auto& devs = m_context.plugin<Explorer::DeviceDocumentPlugin>();
  devs.list().apply([](const Device::DeviceInterface& d) {
    if(auto dev = d.getDevice())
      dev->get_protocol().stop_execution();
  });

  cleared();
}

void DocumentPlugin::stopForClosing()
{
  if(m_base && m_base->active())
  {
    m_base->baseInterval().stop();
    // Now: the wait for the audio thread below runs no events, in which a
    // transport that answers later (JACK) would stop the execution
    m_context.app.guiApplicationPlugin<Engine::ApplicationPlugin>()
        .execution()
        .request_stop_now();
    clear();
  }
}

void DocumentPlugin::on_documentStopping()
{
  QElapsedTimer t;
  t.start();
  stopForClosing();

  // Stopping waits a few buffers for the audio thread to leave the play tick;
  // a thread held longer is waited for here, a second at most. A stopped or
  // failed engine runs no tick until it is restarted.
  const auto& e = m_context.app.guiApplicationPlugin<Audio::ApplicationPlugin>().audio;
  while(!released() && e && e->running() && !e->failed() && t.elapsed() < 1000)
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
}

bool DocumentPlugin::released()
{
  if(m_playTick.expired())
    return true;
  // Frees, on this thread, the ticks the audio thread has replaced
  if(auto& e = m_context.app.guiApplicationPlugin<Audio::ApplicationPlugin>().audio)
    e->gc();
  return m_playTick.expired();
}

void DocumentPlugin::on_documentClosing()
{
  stopForClosing();
  m_ctxData->execState.reset();
}

const std::shared_ptr<BaseScenarioElement>& DocumentPlugin::baseScenario() const noexcept
{
  return m_base;
}

void DocumentPlugin::playStartState()
{
  auto scenar = score::IDocument::try_get<Scenario::ScenarioDocumentModel>(
      this->m_context.document);
  if(!scenar)
    return;
  auto& sm = scenar->baseScenario().startState();

  Engine::score_to_ossia::play_state_from_ui(sm, this->context());
}

void DocumentPlugin::playStopState()
{
  // A document that closes while it plays stops, and sends nothing
  if(m_context.document.closing())
    return;
  auto scenar = score::IDocument::try_get<Scenario::ScenarioDocumentModel>(
      this->m_context.document);
  if(!scenar)
    return;
  auto& sm = scenar->baseScenario().endState();
  Engine::score_to_ossia::play_state_from_ui(sm, this->context());
}

const Context* DocumentPlugin::runningContext() const noexcept
{
  return isPlaying() ? &m_ctxData->context : nullptr;
}

bool DocumentPlugin::isPlaying() const
{
  if(m_base)
    return m_base->active();
  return false;
}

const ExecutionController& DocumentPlugin::executionController() const noexcept
{
  return m_context.app.guiApplicationPlugin<Engine::ApplicationPlugin>().execution();
}

std::shared_ptr<ossia::audio_protocol> DocumentPlugin::audioProto() const
{
  auto dev = audio_device->sharedDevice();
  auto proto
      = &static_cast<ossia::audio_protocol&>(audio_device->getDevice()->get_protocol());

  return std::shared_ptr<ossia::audio_protocol>(dev, proto);
}

void DocumentPlugin::ContextData::runAudioCommands()
{
  ExecutionCommand command;
  while(m_execQueue.try_dequeue(command))
  {
    try
    {
      command();
    }
    catch(...)
    {
      // A failed command must still release its captures on the UI thread.
    }
    m_gcQueue.enqueue(gc(std::move(command)));
  }
}

void DocumentPlugin::runAllCommands() const
{
  std::atomic_thread_fence(std::memory_order_seq_cst);
  const auto role = ossia::get_current_thread_type();
  if(role == ossia::thread_type::Audio || role == ossia::thread_type::AudioTask)
    return m_ctxData->runAudioCommands();

  ExecutionCommand command;
  while(m_ctxData->m_execQueue.try_dequeue(command))
    command();
}

void DocumentPlugin::registerAction(ExecutionAction& act)
{
  m_actions.push_back(&act);
}

void DocumentPlugin::on_deviceAdded(Device::DeviceInterface* dev)
{
  // The audio device is followed from the start, in or out of the list.
  if(dev == audio_device)
    return;
  followDevice(dev);
}

void DocumentPlugin::followDevice(Device::DeviceInterface* dev)
{
  // Also for an unconnected device: its ossia device arrives later through
  // deviceChanged.
  connect(
      dev, &Device::DeviceInterface::deviceChanged, this,
      &DocumentPlugin::onDeviceChanged);
  // Most devices destroy their nodes before they say the device changed.
  connect(
      dev, &Device::DeviceInterface::deviceClearing, this,
      [this](ossia::net::device_base* d) { onDeviceChanged(d, nullptr); });
  connect(
      dev, &Device::DeviceInterface::nodeAboutToBeRemoved, this,
      &DocumentPlugin::on_nodeAboutToBeRemoved, Qt::DirectConnection);
  connect(
      dev, &Device::DeviceInterface::nodeAboutToBeRenamed, this,
      &DocumentPlugin::on_nodeAboutToBeRenamed, Qt::DirectConnection);
  connect(
      dev, &Device::DeviceInterface::pathAdded, this, &DocumentPlugin::requestRebind);
  if(auto audio = qobject_cast<Dataflow::AudioDevice*>(dev))
    connect(
        audio, &Dataflow::AudioDevice::portsChanged, this,
        &DocumentPlugin::requestRebind);
  // A device that comes back gets its nodes after it says it changed, and some
  // only learn their namespace later on.
  connect(
      dev, &Device::DeviceInterface::pathAdded, this,
      &DocumentPlugin::requestExpressionUpdate);
  connect(
      dev, &Device::DeviceInterface::namespaceUpdated, this,
      &DocumentPlugin::requestExpressionUpdate);
  if(auto d = dev->getDevice())
    onDeviceChanged(nullptr, d);
}

void DocumentPlugin::requestExpressionUpdate()
{
  if(!m_base || m_expressionUpdatePending)
    return;
  m_expressionUpdatePending = true;
  QTimer::singleShot(0, this, [this] {
    m_expressionUpdatePending = false;
    updateDeviceExpressions();
  });
}

void DocumentPlugin::onDeviceChanged(
    ossia::net::device_base* old_dev, ossia::net::device_base* new_dev)
{
  if(old_dev)
    m_telemetry->forgetUnder(old_dev->get_root_node());
  const bool removed = old_dev && unregisterDevice(old_dev);
  const bool added = new_dev && registerDevice(new_dev);

  // Triggers and conditions resolve their addresses once: those on this
  // device are false while it is gone, and work again when it comes back.
  if(removed)
  {
    updateDeviceExpressions();

    // The old device's nodes are destroyed when this returns: the execution
    // thread must release the ports and expressions pointing into them first.
    waitForExecutionQueue();
  }
  else if(added)
  {
    requestExpressionUpdate();
  }
}
}
