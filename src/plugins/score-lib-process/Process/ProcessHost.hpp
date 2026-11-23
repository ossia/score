#pragma once
#include <Process/TimeValue.hpp>

#include <score/model/EntityMap.hpp>

#include <ossia/detail/hash_map.hpp>

#include <optional>

#include <score_lib_process_export.h>

class QObject;
namespace score
{
struct DocumentContext;
}
namespace Process
{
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
}
