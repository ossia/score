#pragma once
#include <Process/GenericProcessFactory.hpp>

#include <EffectSequencer/Presenter.hpp>
#include <EffectSequencer/View.hpp>

namespace EffectSequencer
{
//! A new lane, but for a preset of the whole sequencer.
SCORE_PLUGIN_NODAL_EXPORT bool dropOnSequencer(
    const Model& model, const QMimeData& mime, const score::DocumentContext& ctx);

//! The grid; its full view has the graph of the selected lane under it.
struct LayerFactory final : Process::LayerFactory_T<Model, Presenter, View>
{
  bool hasFullView(const Process::ProcessModel&) const noexcept override { return true; }
  bool fullViewIsTemporal(const Process::ProcessModel&) const noexcept override
  {
    return false;
  }
  bool dropOnNode(
      const Process::ProcessModel& proc, const QMimeData& mime,
      const score::DocumentContext& ctx) const override
  {
    return dropOnSequencer(static_cast<const Model&>(proc), mime, ctx);
  }
};
}
