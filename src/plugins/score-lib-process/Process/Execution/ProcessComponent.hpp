#pragma once
#include <Process/ExecutionComponent.hpp>
#include <Process/ExecutionContext.hpp>
#include <Process/ExecutionTransaction.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessComponent.hpp>

#include <score/model/ComponentFactory.hpp>
#include <score/plugins/ModelFactory.hpp>

#include <ossia/dataflow/graph_node.hpp>
#include <ossia/editor/scenario/time_process.hpp>

#include <QObject>

#include <score_lib_process_export.h>

#include <memory>
#include <verdigris>

#if __cpp_lib_concepts >= 202002L
#include <concepts>
#endif

namespace ossia
{
class scenario;
class time_process;
}

namespace Execution
{
struct Context;
struct Transaction;
template <typename T>
class InvalidProcessException : public std::runtime_error
{
public:
  InvalidProcessException(const QString& s)
      : std::runtime_error{(Metadata<PrettyName_k, T>::get() + ": " + s).toStdString()}
  {
  }
};

class SCORE_LIB_PROCESS_EXPORT ProcessComponent
    : public Process::GenericProcessComponent<const Context>
    , public std::enable_shared_from_this<ProcessComponent>
{
  W_OBJECT(ProcessComponent)
  ABSTRACT_COMPONENT_METADATA(
      Execution::ProcessComponent, "d0f714de-c832-42d8-a605-60f5ffd0b7af")

public:
  static constexpr bool is_unique = true;

  ProcessComponent(
      Process::ProcessModel& proc, const Context& ctx, const QString& name,
      QObject* parent);

  //! Reimplement this if the element needs two-phase initialization.
  virtual void lazy_init();

  virtual ~ProcessComponent();

  virtual void cleanup();
  virtual void stop()
  {
    process().setExecuting(false);
    process().stopExecution();
  }

  //! The node this process's propagated audio goes into (an interval's node,
  //! or the bus of the process hosting it). A process that hosts others sends
  //! their audio there as well.
  virtual void setPropagationTarget(const std::shared_ptr<ossia::graph_node>&) { }

  //! The process will be started again while it plays, at any sample, along with
  //! many others: a clip, a cell of a launcher. What a start costs is then to be
  //! prepared outside of the ticks. UI thread, best before the process plays.
  //! It starts at `from`, and may then go back to its beginning.
  virtual void setRestartable(bool, ossia::time_value from = {});

  //! What holds the process can cut a tick in that many parts, each one a
  //! request for its nodes: room for them is made here. UI thread.
  virtual void reserveRequests(std::size_t count);

  //! For the other nodes of a process, which it requests along with its own.
  void reserveNodeRequests(const ossia::node_ptr& node, std::size_t count);

  //! The interval of the process is about to be sent to this date of it. What
  //! has to be there by then is made now: its commands go before the seek.
  //! UI thread.
  virtual void aboutToSeek(ossia::time_value date);
  //! Whether what it plays from this date on is loaded. UI thread.
  [[nodiscard]] virtual bool isLoaded(ossia::time_value date) const;

  const std::shared_ptr<ossia::time_process>& OSSIAProcessPtr()
  {
    return m_ossia_process;
  }
  ossia::time_process& OSSIAProcess() const { return *m_ossia_process; }

  std::shared_ptr<ossia::graph_node> node;

public:
  void nodeChanged(
      const ossia::node_ptr& old_node, const ossia::node_ptr& new_node,
      Execution::Transaction* commands)
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, nodeChanged, old_node, new_node, commands)

  //! The node stays but some of its ossia ports were replaced in `commands`
  //! (a process with dynamic ports being resized); the edges of the ports
  //! that went away are gone with them. Whoever keeps edges to this node
  //! that are not document cables -- the interval's audio propagation --
  //! brings them back in sync in `commands`, after the swap.
  void portsReplaced(Execution::Transaction* commands)
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, portsReplaced, commands)

protected:
  //! What the process plays at this date of its interval, once looped and
  //! offset.
  [[nodiscard]] ossia::time_value contentDate(ossia::time_value date) const;

  std::shared_ptr<ossia::time_process> m_ossia_process;
};

template <typename Process_T, typename OSSIA_Process_T>
struct ProcessComponent_T
    : public Process::GenericProcessComponent_T<ProcessComponent, Process_T>
{
  using Process::GenericProcessComponent_T<
      ProcessComponent, Process_T>::GenericProcessComponent_T;

  OSSIA_Process_T& OSSIAProcess() const
  {
    return static_cast<OSSIA_Process_T&>(ProcessComponent::OSSIAProcess());
  }
};

class SCORE_LIB_PROCESS_EXPORT ProcessComponentFactory
    : public score::GenericComponentFactory<
          Process::ProcessModel, Execution::Context, Execution::ProcessComponentFactory>
{
  SCORE_ABSTRACT_COMPONENT_FACTORY(Execution::ProcessComponent)
public:
  virtual ~ProcessComponentFactory() override;
  virtual std::shared_ptr<ProcessComponent>
  make(Process::ProcessModel& proc, const Context& ctx, QObject* parent) const = 0;
};

template <typename ProcessComponent_T>
#if __cpp_lib_concepts >= 202002L
requires std::constructible_from<
    ProcessComponent_T, typename ProcessComponent_T::model_type&, const Context&,
    QObject*>
#endif
class ProcessComponentFactory_T
    : public score::GenericComponentFactoryImpl<
          ProcessComponent_T, ProcessComponentFactory>
{
public:
  using model_type = typename ProcessComponent_T::model_type;
  std::shared_ptr<ProcessComponent> make(
      Process::ProcessModel& proc, const Context& ctx,
      QObject* parent) const final override
  {
    try
    {
#if defined(SCORE_DEBUG)
      // A bit slower but really makes backtraces simpler
      auto comp = std::shared_ptr<ProcessComponent_T>(
          new ProcessComponent_T{static_cast<model_type&>(proc), ctx, parent});
#else
      auto comp = std::make_shared<ProcessComponent_T>(
          static_cast<model_type&>(proc), ctx, parent);
#endif
      comp->lazy_init();
      return comp;
    }
    catch(const std::runtime_error& e)
    {
      qDebug() << "Error during plug-in creation: " << e.what();
      return {};
    }
    catch(...)
    {
      return {};
    }
  }
};

class SCORE_LIB_PROCESS_EXPORT ProcessComponentFactoryList final
    : public score::GenericComponentFactoryList<
          Process::ProcessModel, Execution::Context, Execution::ProcessComponentFactory>
{
public:
  ~ProcessComponentFactoryList();
};
}

W_REGISTER_ARGTYPE(ossia::node_ptr)
Q_DECLARE_METATYPE(std::shared_ptr<Execution::ProcessComponent>)
W_REGISTER_ARGTYPE(std::shared_ptr<Execution::ProcessComponent>)
W_REGISTER_ARGTYPE(const std::shared_ptr<Execution::ProcessComponent>&)
