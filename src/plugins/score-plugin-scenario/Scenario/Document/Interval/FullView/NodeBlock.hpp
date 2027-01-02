#pragma once
#include <score/plugins/Interface.hpp>
#include <score/plugins/InterfaceList.hpp>

#include <score_plugin_scenario_export.h>

class IdentifiedObjectAbstract;
class QGraphicsItem;
namespace Process
{
struct Context;
}
namespace score
{
class EmptyRectItem;
}
namespace Scenario
{
//! What stands among the nodes for the inputs, or the outputs, of what has them
//! while there are none: a place to add the first one. Nothing of it is saved.
class SCORE_PLUGIN_SCENARIO_EXPORT NodeBlockFactory : public score::InterfaceBase
{
  SCORE_INTERFACE(NodeBlockFactory, "0d2f5f1c-6f0b-4a53-9b83-2c1f7b1d5e94")
public:
  ~NodeBlockFactory() override;
  //! In the coordinates of the nodes. Null when \p host has no such ports, or has
  //! some already.
  [[nodiscard]] virtual score::EmptyRectItem*
  make(const IdentifiedObjectAbstract& host, bool inputs, const Process::Context& ctx,
       QGraphicsItem* nodes) const
      = 0;
};

class SCORE_PLUGIN_SCENARIO_EXPORT NodeBlockFactoryList final
    : public score::InterfaceList<NodeBlockFactory>
{
public:
  ~NodeBlockFactoryList() override;
};
}
