#pragma once
#include "BaseScenarioComponent.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/ExecutionAction.hpp>
#include <Process/ExecutionContext.hpp>
#include <Process/ExecutionSetup.hpp>

#include <score/plugins/documentdelegate/plugin/DocumentPlugin.hpp>
#include <score/tools/Metadata.hpp>

#include <ossia/dataflow/dataflow_fwd.hpp>
#include <ossia/network/generic/generic_device.hpp>
#include <ossia/network/local/local.hpp>

#include <QTimer>

#include <memory>
#include <verdigris>

namespace ossia
{
class audio_protocol;
struct bench_state;
namespace telemetry
{
class arena;
}
}
namespace Device
{
class DeviceInterface;
}
namespace score
{
class DocumentModel;
}
namespace Scenario
{
class BaseScenario;
class IntervalModel;
}
namespace Dataflow
{
class AudioDevice;
}
namespace Execution
{
struct Queues
{
};
class ExecutionController;
class Telemetry;
class SCORE_PLUGIN_ENGINE_EXPORT DocumentPlugin final
    : public score::DocumentPlugin
    , public ContextProvider
{
  W_OBJECT(DocumentPlugin)
public:
  struct ContextData
  {
    explicit ContextData(const score::DocumentContext& ctx);

    //! Runs the pending edit and GC commands, on the UI thread
    void processEditCommands();
    //! Execute and retire command captures on the same path for all audio ticks.
    void runAudioCommands();

    ExecutionCommandQueue m_execQueue{1024};
    EditionCommandQueue m_editionQueue{1024};
    GCCommandQueue m_gcQueue{1024};
    std::atomic_bool m_created{};

    std::shared_ptr<ossia::graph_interface> execGraph;
    std::shared_ptr<ossia::execution_state> execState;
    bool execParallel{};
    std::shared_ptr<ossia::bench_state> bench;
    //! Written from the execution thread only, through the execution queue.
    std::shared_ptr<ossia::telemetry::arena> telemetry;
    SetupContext setupContext;

    Context context;
  };

  DocumentPlugin(const score::DocumentContext& ctx, QObject* parent);

  ~DocumentPlugin() override;
  //! See BaseScenarioElement::init
  void reload(
      bool forcePlay, Scenario::IntervalModel& doc, bool ignoreStart = false);
  void clear();

  void on_documentStopping() override;
  //! Whether the audio thread is done with the play tick of the last
  //! execution, whose graph reads the devices' parameters.
  bool released() override;
  void on_documentClosing() override;
  //! What the play tick of the execution that starts owns
  void setPlayTick(std::weak_ptr<const void> tick) noexcept
  {
    m_playTick = std::move(tick);
  }
  const std::shared_ptr<BaseScenarioElement>& baseScenario() const noexcept;

  void playStartState();
  void playStopState();

  bool isPlaying() const;
  const Context* runningContext() const noexcept override;

  const std::shared_ptr<ContextData>& contextData() const noexcept { return m_ctxData; }
  const Context& context() const noexcept { return m_ctxData->context; }
  const ExecutionController& executionController() const noexcept;
  std::shared_ptr<ossia::audio_protocol> audioProto() const;

  void runAllCommands() const;

  Telemetry& telemetry() const noexcept { return *m_telemetry; }

  void registerAction(ExecutionAction& act);
  const std::vector<ExecutionAction*>& actions() const noexcept { return m_actions; }

  const Execution::Settings::Model& settings;

  QPointer<Dataflow::AudioDevice> audio_device{};
  QPointer<Device::DeviceInterface> local_device{};

public:
  void finished() E_SIGNAL(SCORE_PLUGIN_ENGINE_EXPORT, finished)
  //! Emitted once the graph and all its bindings are destroyed
  void cleared() E_SIGNAL(SCORE_PLUGIN_ENGINE_EXPORT, cleared)
  void started() E_SIGNAL(SCORE_PLUGIN_ENGINE_EXPORT, started)
  //! Nodes of the devices came or are about to go: the expressions on them must
  //! be made again before this returns.
  void deviceExpressionsChanged()
      E_SIGNAL(SCORE_PLUGIN_ENGINE_EXPORT, deviceExpressionsChanged)


private:
  void on_deviceAdded(Device::DeviceInterface* device);
  void onDeviceChanged(ossia::net::device_base* old_dev, ossia::net::device_base* new_dev);
  void on_finished();
  void timerEvent(QTimerEvent* event) override;
  bool registerDevice(ossia::net::device_base*);
  bool unregisterDevice(ossia::net::device_base*);
  void updateDeviceExpressions();
  void requestExpressionUpdate();
  void requestRebind();
  void rebindRestoredPorts();
  void waitForExecutionQueue();
  void followDevice(Device::DeviceInterface* device);
  void on_nodeAboutToBeRemoved(ossia::net::node_base* root);
  //! False when none has an address there
  bool letGoOfMessages(
      const ossia::net::node_base& root, const QString& device, const QStringList& path);
  void on_nodeAboutToBeRenamed(ossia::net::node_base* node);
  void makeGraph();
  void initExecState();
  void recreateBase();
  void processEditCommands();
  void stopForClosing();

  std::shared_ptr<ContextData> m_ctxData;
  std::unique_ptr<Telemetry> m_telemetry;
  std::shared_ptr<BaseScenarioElement> m_base;
  std::weak_ptr<const void> m_playTick;
  std::vector<ExecutionAction*> m_actions;

  int m_tid{};
  bool m_expressionUpdatePending{};
  bool m_rebindPending{};

  //! What running ports let go of because it was removed: they are bound again
  //! when it comes back, e.g. with an undo. Patterns, at once.
  std::vector<State::Address> m_lostAddresses;
  //! The same for the messages of the states.
  std::vector<State::Address> m_lostByStates;
};
}
