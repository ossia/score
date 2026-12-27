#include "PatternFactory.hpp"

#include <Scenario/Commands/Scene/SceneCommands.hpp>

#include <Patternist/PatternEditor.hpp>

namespace Patternist
{
void ProcessFactory::begin(
    const Process::ProcessModel& proc,
    const std::function<void(score::Command*)>& submit) const
{
  Scenario::Command::beginPatterns(proc, submit);
}

bool LayerFactory::hasExternalUI(
    const Process::ProcessModel&, const score::DocumentContext&) const noexcept
{
  return true;
}

QWidget* LayerFactory::makeExternalUI(
    Process::ProcessModel& proc, const score::DocumentContext& ctx,
    QWidget* parent) const
{
  return new Editor{static_cast<ProcessModel&>(proc), ctx, parent};
}

bool LayerFactory::hasFullView(const Process::ProcessModel&) const noexcept
{
  return true;
}

bool LayerFactory::fullViewIsTemporal(const Process::ProcessModel&) const noexcept
{
  return false;
}

Process::LayerPresenter* LayerFactory::makeFullViewPresenter(
    const Process::ProcessModel& proc, Process::LayerView* view,
    const Process::Context& ctx, QObject* parent) const
{
  auto v = static_cast<View*>(view);
  auto p = new Presenter{static_cast<const ProcessModel&>(proc), v, ctx, parent};
  v->setMode(View::Mode::Fit);
  v->setAdvanced(true);
  p->selectLanes();
  return p;
}

LayerFactory::FullViewWidgets LayerFactory::makeFullViewWidgets(
    Process::ProcessModel& proc, const Process::Context& ctx,
    Process::LayerPresenter& fullView) const
{
  auto& grid = static_cast<Presenter&>(fullView).view();
  auto tools = new Editor{static_cast<ProcessModel&>(proc), ctx, nullptr, &grid};
  return {tools, tools->lanePanel()};
}
}
