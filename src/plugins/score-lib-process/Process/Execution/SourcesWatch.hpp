#pragma once
#include <ossia/dataflow/dataflow_fwd.hpp>
#include <ossia/dataflow/inlet_watch.hpp>

#include <score_lib_process_export.h>

#include <memory>
#include <span>

namespace ossia
{
struct inlet;
}
namespace Process
{
class Cable;
class Inlet;
}
namespace Execution
{
struct Context;

/**
 * Follows what each source of a value inlet brings while it plays, as long as
 * this exists: see ossia::inlet_watch. The sources are the cables in the order
 * they are given, then the address, then what is written directly.
 */
class SCORE_LIB_PROCESS_EXPORT SourcesWatch
{
public:
  SourcesWatch(
      const Process::Inlet& inlet, const Execution::Context& ctx,
      std::span<const Process::Cable* const> cables);
  ~SourcesWatch();
  SourcesWatch(const SourcesWatch&) = delete;
  SourcesWatch& operator=(const SourcesWatch&) = delete;

  //! False once the execution it was made in, or the port, is gone
  bool valid() const noexcept;
  //! See ossia::inlet_watch::read
  bool read(ossia::inlet_watch::state& s) noexcept;

private:
  void set(std::shared_ptr<ossia::inlet_watch> watch);

  std::weak_ptr<const Context> m_context;
  std::weak_ptr<ossia::graph_node> m_node;
  std::shared_ptr<ossia::inlet_watch> m_watch;
  const Process::Inlet* m_inlet{};
  ossia::inlet* m_port{};
};
}
