#pragma once
#include <ossia/sync/follower.hpp>

#include <vector>
#include <ossia/sync/hub.hpp>
#include <State/Address.hpp>

#include <Process/Dataflow/Port.hpp>
#include <Process/Process.hpp>

#include <Sync/TimelineSync/Metadata.hpp>

#include <score/model/path/Path.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <score/serialization/VisitorCommon.hpp>

#include <score_plugin_sync_export.h>

#include <verdigris>

namespace Process
{
class ControlInlet;
class ValueInlet;
}
namespace Sync::TimelineSync
{
enum class Role : int
{
  Follow = 0,
  Lead = 1,
  Peer = 2
};

SCORE_PLUGIN_SYNC_EXPORT ossia::sync::binding_role bindingRole(Role r) noexcept;

/**
 * @brief Binds its interval to a sync endpoint, score:/sync/<device>/<kind>,
 * or to the clock of a process.
 *
 * Follow: the clock drives the interval's speed and position, with the
 * process's follow settings.
 * Lead: the interval's position and tempo go to the endpoint.
 * Peer: followed like Follow; its own tempo changes, starts and stops go to
 * the endpoint (Ableton Link).
 */
class SCORE_PLUGIN_SYNC_EXPORT Model final : public Process::ProcessModel
{
  SCORE_SERIALIZE_FRIENDS
  PROCESS_METADATA_IMPL(Sync::TimelineSync::Model)
  W_OBJECT(Model)

public:
  explicit Model(
      const TimeVal& duration, const Id<Process::ProcessModel>& id, QObject* parent);
  ~Model() override;

  template <typename Impl>
  explicit Model(Impl& vis, QObject* parent)
      : Process::ProcessModel{vis, parent}
  {
    vis.writeTo(*this);
    init();
  }

  void init();

  //! Where the endpoint inlet points: score:/sync/<device>/<kind>
  State::Address endpointAddress() const;
  void setEndpointAddress(const State::Address& a);

  //! The process whose clock is followed instead of an endpoint; empty if none
  const Path<Process::ProcessModel>& clockProcess() const noexcept { return m_clockProcess; }
  void setClockProcess(const Path<Process::ProcessModel>& p);
  void clockProcessChanged(const Path<Process::ProcessModel>& p)
      E_SIGNAL(SCORE_PLUGIN_SYNC_EXPORT, clockProcessChanged, p)
  PROPERTY(
      Path<Process::ProcessModel>,
      clockProcess W_READ clockProcess W_WRITE setClockProcess W_NOTIFY clockProcessChanged)

  Role role() const;
  //! From its follow controls
  ossia::sync::follow_options followOptions() const;

  std::unique_ptr<Process::ValueInlet> endpoint;
  std::unique_ptr<Process::ControlInlet> roleControl;
  //! Offset, Drive mode, If no clock, Jump threshold, Max correction, Time
  //! constant, Smoothing, Dead reckoning, Estimation window, Filter strength,
  //! Jam sync
  std::vector<std::unique_ptr<Process::ControlInlet>> followControls;

private:
  Path<Process::ProcessModel> m_clockProcess;
};
}

W_REGISTER_ARGTYPE(Path<Process::ProcessModel>)
