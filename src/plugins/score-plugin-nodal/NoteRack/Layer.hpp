#pragma once
#include <Process/GenericProcessFactory.hpp>

#include <NoteRack/Presenter.hpp>
#include <NoteRack/View.hpp>

namespace NoteRack
{
//! On new pads, but for a preset of the whole rack.
SCORE_PLUGIN_NODAL_EXPORT bool dropOnRack(
    const Model& model, const QMimeData& mime, const score::DocumentContext& ctx);

//! The pads; its full view has the graph of the selected one under them.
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
    return dropOnRack(static_cast<const Model&>(proc), mime, ctx);
  }
};
}
