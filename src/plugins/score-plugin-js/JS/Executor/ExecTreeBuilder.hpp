#pragma once
#include <JS/Executor/ExecTree.hpp>

#include <ossia/detail/hash_map.hpp>

#include <QObject>
#include <QPointer>

#include <score_plugin_js_export.h>

#include <memory>
#include <vector>

namespace Execution
{
struct Context;
struct ExecutionCommandQueue;
}
namespace score
{
class Command;
}
namespace Process
{
class ProcessModel;
class Port;
}
namespace Scenario
{
class IntervalModel;
class StateModel;
}

namespace JS::Executor
{
class Component;

/**
 * @brief Builds the ExecTree of a document and hands it to its running
 * Javascript processes, again after each edit.
 *
 * One per document, shared by its Javascript processes: they all read the
 * same tree. The first one is built when the execution starts, before the
 * first tick; later ones after each edit that changes what a tree holds: an
 * edit of a value only reaches the tree in place. Each execution of the
 * document has its own context, so the one used is always taken from a live
 * component.
 */
class SCORE_PLUGIN_JS_TEST_EXPORT ExecTreeBuilder final : public QObject
{
public:
  static ExecTreeBuilder& instance(const Execution::Context& ctx);

  void add(Component& c);
  void remove(Component& c);

  //! Rebuilds once the current edit is over and its execution objects exist.
  void schedule();

  //! Builds the tree and sends it to the scripts.
  void build();
  //! How many trees were built.
  std::size_t builds() const noexcept { return m_builds; }

private:
  explicit ExecTreeBuilder(const Execution::Context& ctx, QObject* parent);

  struct Builder;

  void command(const score::Command* cmd);
  void forget();

  std::vector<QPointer<Component>> m_components;

  //! What scripts read of a port, kept from one tree to the next while the
  //! port stays: a value a script set that is still on its way to the model
  //! stays what it reads, and a value outlet keeps what it last produced.
  struct PortState
  {
    QPointer<Process::Port> port;
    std::shared_ptr<ossia::value> value;
    std::shared_ptr<int> pendingSets;
    //! Brings the changes of a control made elsewhere to `value`.
    QMetaObject::Connection follow;
  };
  ossia::hash_map<const Process::Port*, PortState> m_ports;
  std::weak_ptr<Execution::ExecutionCommandQueue> m_portsExecution;
  //! What the scripts of this execution set
  std::shared_ptr<ControlWrites> m_writes;

  //! What changes a process without a command: its ports replaced, in the
  //! model or in its execution only, or the node of its execution.
  struct ProcessWatch
  {
    QPointer<Process::ProcessModel> process;
    QPointer<QObject> component;
    QMetaObject::Connection inlets, outlets, node, ports;
  };
  ossia::hash_map<const Process::ProcessModel*, ProcessWatch> m_processes;

  bool m_scheduled{};
  int m_commandIndex{};
  std::size_t m_builds{};
};
}
