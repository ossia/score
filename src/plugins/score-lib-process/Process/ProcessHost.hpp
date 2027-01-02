#pragma once
#include <Process/Dataflow/PortType.hpp>
#include <Process/TimeValue.hpp>

#include <score/model/EntityMap.hpp>

#include <ossia/detail/hash_map.hpp>

#include <QString>

#include <algorithm>
#include <optional>
#include <span>

#include <score_lib_process_export.h>

class QObject;
namespace score
{
class Command;
struct DocumentContext;
}
namespace Process
{
class Outlet;
class Port;
class ProcessModel;

/**
 * @brief A process that owns child processes of any kind.
 *
 * The children are QObject children of the host and are identified within
 * `childProcesses()`; their paths go through the host, so everything that
 * finds an object by path (commands, cables, scripts) reaches them.
 *
 * Code that needs the processes of a parent asks
 * `ProcessModel::asHost()` before falling back to intervals and states.
 */
class SCORE_LIB_PROCESS_EXPORT ProcessHost
{
public:
  virtual ~ProcessHost();

  //! In the order they were added: scripts reach them by index.
  virtual score::EntityMap<ProcessModel, true>& childProcesses() noexcept = 0;
  const score::EntityMap<ProcessModel, true>& childProcesses() const noexcept
  {
    return const_cast<ProcessHost*>(this)->childProcesses();
  }

  //! Whether the host made this child itself and removes it itself: the user
  //! can neither remove it nor move it elsewhere.
  virtual bool ownsChild(const ProcessModel&) const noexcept { return false; }

  //! For a host that has more than the process for this child (a lane, a pad): takes
  //! that out, to submit before the removal of the child. Null for nothing to do.
  virtual score::Command* forgetChild(const ProcessModel&) const { return nullptr; }

  //! For a host whose children are the way of what comes to it, the types of
  //! ports that go through: removing one of them cables what came to it to where
  //! it went. Empty for the others.
  virtual std::span<const PortType> chainedSignals() const noexcept { return {}; }
  //! What the first process of such a host is cabled from, or the last one to.
  virtual const Port* chainEnd(PortType, bool input) const noexcept { return nullptr; }
  //! What makes the next port that this type needs to go through such a host,
  //! as a command to submit before asking again; null once they are all there.
  virtual score::Command* makeChainPort(PortType) const { return nullptr; }
  //! After the first process is cabled in such a host; null for nothing to do.
  virtual score::Command* chainStarted() const { return nullptr; }

  //! What the children are cabled to for this port of the host. Null if they
  //! are not.
  virtual const Port* innerPort(const Port&) const noexcept { return nullptr; }

  //! For a host that only has the ports it needs, the one of this type that shows
  //! once it is cabled.
  virtual const Port* portOnDemand(PortType, bool input) const noexcept
  {
    return nullptr;
  }

  /**
   * @brief Its ports stay as they are for as long as this lives.
   *
   * For what replaces its children, its settings and its cables one after the
   * other: a host whose ports follow these looks at them once, in the end.
   */
  class SCORE_LIB_PROCESS_EXPORT HoldPorts
  {
  public:
    explicit HoldPorts(ProcessHost& host) noexcept;
    ~HoldPorts();
    HoldPorts(const HoldPorts&) = delete;
    HoldPorts& operator=(const HoldPorts&) = delete;

  private:
    ProcessHost& m_host;
  };

  //! Whether what goes through the ports that no child stands for is of any use
  //! where the host is.
  virtual bool usesOwnPorts() const noexcept { return true; }

  //! Whether the children are graphs whose outputs it mixes: what propagates in
  //! one of them plays in the mix, see isPropagated().
  virtual bool mixesGraphs() const noexcept { return false; }

  //! What the host calls a child, e.g. the name of a lane; empty for the name of
  //! the child itself.
  virtual QString childName(const ProcessModel&) const { return {}; }

  //! For a host whose full view shows one of its children, the current one: makes
  //! this child the current one, in the views too. False if it shows none, and the
  //! child then has a full view of its own.
  virtual bool showChild(const ProcessModel&) const { return false; }
  //! Null if there is none
  virtual const ProcessModel* shownChild() const noexcept { return nullptr; }
  //! Its full view shows another one
  mutable Nano::Signal<void()> shownChildChanged;

  //! The process implementing this interface.
  virtual ProcessModel& hostProcess() noexcept = 0;
  const ProcessModel& hostProcess() const noexcept
  {
    return const_cast<ProcessHost*>(this)->hostProcess();
  }

  //! Where a child is in its own time while it plays, as the execution last
  //! told the GUI; nullopt when it does not play. Children run on their own
  //! time, not their host's.
  std::optional<TimeVal> childDate(const ProcessModel& child) const noexcept
  {
    auto it = m_childDates.find(&child);
    return it != m_childDates.end() ? std::optional{it->second} : std::nullopt;
  }
  void setChildDate(const ProcessModel& child, std::optional<TimeVal> date)
  {
    if(date)
      m_childDates[&child] = *date;
    else
      m_childDates.erase(&child);
  }
  void clearChildDates() noexcept { m_childDates.clear(); }

protected:
  bool holdsPorts() const noexcept { return m_portHolds > 0; }
  //! They are not held anymore.
  virtual void updatePorts() { }

private:
  ossia::hash_map<const ProcessModel*, TimeVal> m_childDates;
  int m_portHolds{};
};

//! The host of @p obj if it is a process hosting other processes.
SCORE_LIB_PROCESS_EXPORT ProcessHost* asHost(QObject* obj) noexcept;
SCORE_LIB_PROCESS_EXPORT const ProcessHost* asHost(const QObject* obj) noexcept;

//! Whether the process was made by its host itself: ProcessHost::ownsChild, or
//! ProcessModel::madeByParent.
SCORE_LIB_PROCESS_EXPORT bool ownedByHost(const ProcessModel& proc) noexcept;

//! The ids of the processes that a host makes itself start here.
inline constexpr int32_t ownedByHostIds = 1'000'000'000;

//! For a process added to \p processes. Not after those of ownedByHostIds: the id is in
//! its default name.
template <typename Processes>
Id<ProcessModel> newProcessId(const Processes& processes) noexcept
{
  int32_t last = 0;
  for(const auto& process : processes)
    if(const int32_t id = process.id().val(); id < ownedByHostIds)
      last = std::max(last, id);
  return Id<ProcessModel>{last + 1};
}

//! Whether the outlet is of a process in a graph that is mixed
//! (ProcessHost::mixesGraphs): its cables then replace its propagation.
SCORE_LIB_PROCESS_EXPORT bool isInMixedGraph(const Outlet& outlet) noexcept;
//! Whether what comes out of the outlet goes to the parent of its process.
SCORE_LIB_PROCESS_EXPORT bool isPropagated(const Outlet& outlet) noexcept;

//! Whether what this outlet propagates goes to the parent. Not once a cable that is
//! on takes it to the outputs of what it is in: only the cable counts then.
SCORE_LIB_PROCESS_EXPORT bool isSentToParent(const Outlet& outlet) noexcept;

//! Whether a cable that is on takes what comes out of the outlet to the node of the
//! outputs of what its process is in.
SCORE_LIB_PROCESS_EXPORT bool isCabledToOutputs(const Outlet& outlet) noexcept;

//! Whether what its process is in has such a node.
SCORE_LIB_PROCESS_EXPORT bool leavesByOutputs(const Outlet& outlet) noexcept;

//! What the user reads and sets as Propagate: where there is a node of the outputs, it
//! is the cable to it. One undo step, none when nothing changes.
//! @{
SCORE_LIB_PROCESS_EXPORT bool isMarkedPropagated(const Outlet& outlet) noexcept;
SCORE_LIB_PROCESS_EXPORT void setPropagates(
    const Outlet& outlet, bool propagates, const score::DocumentContext& ctx);
//! @}
}
