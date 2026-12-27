#pragma once
#include <State/Message.hpp>

#include <Process/ExecutionSetup.hpp>

#include <ossia/network/value/value.hpp>

#include <QObject>
#include <QPointer>

#include <score_plugin_scenario_export.h>

#include <functional>
#include <memory>
#include <vector>

namespace ossia
{
class time_process;
}
namespace ossia::nodes
{
struct state_writer;
}
namespace Process
{
class ControlInlet;
}

namespace Execution
{
struct Context;
struct Transaction;

/**
 * Plays a list of messages, and follows what it reaches while it runs.
 *
 * What names a control of a running process is written in its inlet, and what
 * asks for a scene goes to the clock of its interval: both in the temporal
 * pass, at the sample of the state. The rest is sent to the devices.
 */
class SCORE_PLUGIN_SCENARIO_EXPORT StateSender final
    : public QObject
    , private DirectUser
{
public:
  using Messages = std::function<std::vector<State::Message>()>;

  StateSender(const Context& ctx, Messages messages);
  ~StateSender() override;

  const std::shared_ptr<ossia::nodes::state_writer>& node() const noexcept
  {
    return m_node;
  }
  const std::shared_ptr<ossia::time_process>& process() const noexcept
  {
    return m_process;
  }

  //! The messages changed. The changes made together, e.g. by one command, are
  //! converted once: when it is done, else at the next pass of the event loop.
  //! Until then the state is sent as it was, never a part of the changes.
  void changed();

  //! The node is added to the graph, and removed from it, by the same commands as
  //! the process from what plays it: in between, it would be sent a buffer late,
  //! or not at all.
  void registerNode(Transaction& commands);
  //! Before the execution goes away. The process has to be removed by its owner.
  void cleanup(Transaction& commands);

private:
  struct Written
  {
    struct value
    {
      QPointer<Process::ControlInlet> inlet;
      ossia::value value;
      bool event{};
    };
    std::vector<value> values;
    void show(const Context& ctx) const;
  };
  struct Content;

  void targetChanged() override { changed(); }
  void applyChanges() override { flush(); }
  void flush();
  Content prepare();

  const Context& m_ctx;
  Messages m_messages;
  std::shared_ptr<ossia::nodes::state_writer> m_node;
  std::shared_ptr<ossia::time_process> m_process;
  //! Only what is played now is shown: released when it is replaced
  std::shared_ptr<const Written> m_written;
  bool m_pending{};
};
}
