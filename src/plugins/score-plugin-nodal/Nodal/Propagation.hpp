#pragma once
#include <QObject>

#include <nano_observer.hpp>

#include <score_plugin_nodal_export.h>

#include <functional>

namespace Process
{
class ProcessHost;
class ProcessModel;
}
namespace Nodal
{
//! Whether something in the graph of a lane or of a pad propagates audio: it is
//! then heard without a cable. What is in the hosts of the graph propagates to
//! them, and they do in turn.
SCORE_PLUGIN_NODAL_EXPORT bool propagatesAudio(const Process::ProcessModel& graph);

//! Tells when propagatesAudio() may have changed, and when a process inside got
//! another name.
class PropagationWatch final
    : public QObject
    , public Nano::Observer
{
public:
  PropagationWatch(
      Process::ProcessModel& graph, std::function<void()> changed,
      std::function<void()> renamed = {});
  ~PropagationWatch() override;

  const Process::ProcessModel& graph() const noexcept { return m_graph; }

private:
  void watch(Process::ProcessHost& host);
  void watch(const Process::ProcessModel& process);
  void unwatch(const Process::ProcessModel& process);
  void watchOutlets(const Process::ProcessModel& process);
  void added(Process::ProcessModel& process);
  void removed(const Process::ProcessModel& process);
  void changed();
  void renamed();

  const Process::ProcessModel& m_graph;
  std::function<void()> m_changed;
  std::function<void()> m_renamed;
};
}
