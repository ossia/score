#pragma once
#include <Process/ExecutionContext.hpp>
#include <Process/ExecutionSetup.hpp>

#include <QObject>
#include <QPointer>

#include <memory>

namespace ossia
{
class clip;
}
namespace Clips
{
class ClipModel;

//! Gives the level of the fades of a clip to what is cabled to its "Fade" port.
//! There is no node while nothing is.
class FadeComponent final
    : public QObject
    , public Execution::SharedPorts
{
public:
  FadeComponent(
      const ClipModel& clip, std::shared_ptr<ossia::clip> played,
      const Execution::Context& ctx);
  ~FadeComponent() override;

  std::pair<ossia::node_ptr, ossia::outlet_ptr>
  source(const Id<Process::Port>& inlet) override;

  //! Once the content is gone
  void cleanup();

private:
  void on_cablesChanged();
  void setNode(ossia::node_ptr node);

  const ClipModel& m_clip;
  const Execution::Context& m_ctx;
  std::shared_ptr<ossia::clip> m_played;
  QPointer<const Process::Outlet> m_port;
  ossia::node_ptr m_node;
};
}
