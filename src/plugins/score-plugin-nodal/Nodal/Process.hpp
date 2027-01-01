#pragma once
#include <score_plugin_nodal_export.h>
#include <Process/Dataflow/Port.hpp>
#include <Process/GenericProcessFactory.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessHost.hpp>

#include <Dataflow/UserPorts.hpp>

#include <Nodal/Metadata.hpp>
#include <Nodal/Ports.hpp>
#include <Nodal/PortsBlock.hpp>

#include <span>
#include <verdigris>

namespace Nodal
{

class SCORE_PLUGIN_NODAL_EXPORT Model final
    : public Process::ProcessModel
    , public Process::ProcessHost
{
  SCORE_SERIALIZE_FRIENDS
  PROCESS_METADATA_IMPL(Nodal::Model)
  W_OBJECT(Model)

public:
  std::unique_ptr<Process::AudioInlet> inlet;
  std::unique_ptr<Process::AudioOutlet> outlet;

  Model(
      const TimeVal& duration, const Id<Process::ProcessModel>& id,
      const score::DocumentContext& ctx, QObject* parent);

  template <typename Impl>
  Model(Impl& vis, const score::DocumentContext& ctx, QObject* parent)
      : Process::ProcessModel{vis, parent}
      , m_context{ctx}
  {
    vis.writeTo(*this);
    init();
  }

  void init()
  {
    m_inlets.push_back(inlet.get());
    m_outlets.push_back(outlet.get());
    connect(this, &Process::ProcessModel::resetExecution, this, [this] {
      for(auto& node : nodes)
        node.resetExecution();
    });
    m_userPorts.attach();
  }

  ~Model() override;

  score::EntityMap<Process::ProcessModel, true> nodes;

  Process::ProcessHost* asHost() noexcept override { return this; }
  score::EntityMap<Process::ProcessModel, true>& childProcesses() noexcept override
  {
    return nodes;
  }
  Process::ProcessModel& hostProcess() noexcept override { return *this; }
  bool ownsChild(const Process::ProcessModel& p) const noexcept override
  {
    return qobject_cast<const PortsModel*>(&p);
  }

  //! Those of a lane of an effect sequencer, none elsewhere.
  std::span<const Process::PortType> chainedSignals() const noexcept override;
  const Process::Port* chainEnd(Process::PortType, bool input) const noexcept override;
  score::Command* makeChainPort(Process::PortType) const override;
  score::Command* chainStarted() const override;
  const Process::Port* innerPort(const Process::Port& port) const noexcept override;
  bool usesOwnPorts() const noexcept override;

  //! Any number of ports of any type, after the audio ones. Inside, those of
  //! each side are the ports of a node: a PortsModel among the children.
  Process::UserPorts* userPorts() noexcept override { return &m_userPorts; }
  const Dataflow::UserPortList& userPortList() const noexcept { return m_userPorts; }
  //! The node of a side, null without ports there.
  PortsModel* portsNode(bool inputs) const noexcept;

  //! Of the ports of the nodes of the ports.
  void innerCablesChanged() E_SIGNAL(SCORE_PLUGIN_NODAL_EXPORT, innerCablesChanged)

private:
  void loadPreset(const Process::Preset& preset) override;
  Process::Preset savePreset() const noexcept override;
  bool presetChangesPorts(const Process::Preset& preset) const noexcept override;

  QString prettyName() const noexcept override;

  void setDurationAndScale(const TimeVal& newDuration) noexcept override;
  void setDurationAndGrow(const TimeVal& newDuration) noexcept override;
  void setDurationAndShrink(const TimeVal& newDuration) noexcept override;

  void ancestorStartDateChanged() override;
  void ancestorTempoChanged() override;

  struct Ports final : Dataflow::UserPortList
  {
    using UserPortList::UserPortList;
    //! The graph of a pad has one MIDI input: only the first gets its notes.
    bool canAdd(bool input, Process::PortType type) const noexcept override;
    Process::Port* counterpart(const Process::Port& port) const noexcept override;
    QByteArray saveCounterpart(const Process::Port& port) const override;
    void loadCounterpart(bool input, int position, const QByteArray& data) override;
    std::vector<const Process::Outlet*>
    leavingBy(const Process::Outlet& outlet) const override;
    bool hasOutputs() const noexcept override { return true; }
    const Process::Inlet*
    output(const QObject& inside, Process::PortType type) const noexcept override;
    score::Command*
    makeOutput(const QObject& inside, Process::PortType type) const override;
    void setOwnPortInside(bool input, bool there) override;
    std::vector<NewPort> newInletsFor(const QObject& inside) const override;
    std::vector<NewPort> newOutletsFor(const QObject& inside) const override;
    score::Command* makeInletFor(
        const QObject& inside, Process::PortType type, QString name) const override;
    score::Command* makeOutletFor(
        const QObject& inside, Process::PortType type, QString name) const override;
    //! Null too in a lane or a pad, which do not use it
    score::Command* makeOwnPortInside(bool input) const override;
    void inserted(Process::Port& port) override;
    void removed(Process::Port& port) override;
    Model& nodal() const noexcept;
    PortsBlock block(bool input) const noexcept;
  };
  Ports m_userPorts{*this, m_inlets, m_outlets};
  //! The nodes of the ports are about to be loaded.
  bool m_loadingPreset{};

  const score::DocumentContext& m_context;
};

using ProcessFactory = Process::ProcessFactory_T<Nodal::Model>;

}
