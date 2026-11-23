#pragma once
#include <score_plugin_nodal_export.h>
#include <Process/Dataflow/Port.hpp>
#include <Process/GenericProcessFactory.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessHost.hpp>

#include <Nodal/Metadata.hpp>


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
  }

  ~Model() override;

  score::EntityMap<Process::ProcessModel, true> nodes;

  Process::ProcessHost* asHost() noexcept override { return this; }
  score::EntityMap<Process::ProcessModel, true>& childProcesses() noexcept override
  {
    return nodes;
  }
  Process::ProcessModel& hostProcess() noexcept override { return *this; }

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

  const score::DocumentContext& m_context;
};

using ProcessFactory = Process::ProcessFactory_T<Nodal::Model>;

}
