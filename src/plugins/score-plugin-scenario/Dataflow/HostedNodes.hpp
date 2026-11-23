#pragma once
#include <Process/Dataflow/NodeItem.hpp>
#include <Process/ProcessContext.hpp>

#include <score/model/IdentifiedObjectMap.hpp>
#include <score/model/Identifier.hpp>

#include <QObject>
#include <QPointer>

#include <nano_observer.hpp>

#include <score_plugin_scenario_export.h>

class QGraphicsItem;
namespace Process
{
class ProcessModel;
class ProcessHost;
}

namespace Dataflow
{
/**
 * @brief The children of a Process::ProcessHost as node items, in a layer.
 *
 * Each child is a Process::NodeItem at its position under `parent`, created
 * and removed with the child, and showing where the child is in its own
 * time. Used by Nodal's layer and by the Javascript process's.
 */
class SCORE_PLUGIN_SCENARIO_EXPORT HostedNodes final
    : public QObject
    , public Nano::Observer
{
public:
  HostedNodes(
      const Process::ProcessModel& host, const Process::Context& ctx,
      QGraphicsItem* parent, QObject* owner);
  ~HostedNodes() override;

  //! Duration of the host, for the nodes' small views.
  void setParentDuration(const TimeVal& d);

  template <typename F>
  void forEach(F&& f)
  {
    for(Process::NodeItem& node : m_nodes)
      f(node);
  }

private:
  void on_created(Process::ProcessModel& n);
  void on_removing(const Process::ProcessModel& n);

  const Process::ProcessModel& m_host;
  const Process::Context& m_context;
  QGraphicsItem* m_parent{};
  IdContainer<Process::NodeItem, Process::ProcessModel> m_nodes;
};
}
