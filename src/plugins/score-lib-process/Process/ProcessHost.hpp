#pragma once
#include <Process/Dataflow/PortType.hpp>
#include <Process/TimeValue.hpp>

#include <score/model/EntityMap.hpp>

#include <ossia/detail/hash_map.hpp>

#include <QString>

#include <optional>
#include <span>

#include <score_lib_process_export.h>

class QObject;
namespace score
{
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

private:
  ossia::hash_map<const ProcessModel*, TimeVal> m_childDates;
};

//! The host of @p obj if it is a process hosting other processes.
SCORE_LIB_PROCESS_EXPORT ProcessHost* asHost(QObject* obj) noexcept;
SCORE_LIB_PROCESS_EXPORT const ProcessHost* asHost(const QObject* obj) noexcept;

//! Whether the process was made by its host itself: ProcessHost::ownsChild, or
//! ProcessModel::madeByParent.
SCORE_LIB_PROCESS_EXPORT bool ownedByHost(const ProcessModel& proc) noexcept;

//! Whether the outlet is of a process in a graph that is mixed
//! (ProcessHost::mixesGraphs): its cables then replace its propagation.
SCORE_LIB_PROCESS_EXPORT bool isInMixedGraph(const Outlet& outlet) noexcept;
//! Whether what comes out of the outlet goes to the parent of its process.
SCORE_LIB_PROCESS_EXPORT bool isPropagated(const Outlet& outlet) noexcept;

}
