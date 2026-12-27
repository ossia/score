#pragma once
#include <Process/GenericProcessFactory.hpp>

#include <Patternist/PatternModel.hpp>
#include <Patternist/PatternPresenter.hpp>
#include <Patternist/PatternView.hpp>

namespace Patternist
{
class ProcessFactory final : public Process::ProcessFactory_T<Patternist::ProcessModel>
{
  void begin(
      const Process::ProcessModel& proc,
      const std::function<void(score::Command*)>& submit) const override;
};
struct LayerFactory final
    : Process::LayerFactory_T<
          Patternist::ProcessModel, Patternist::Presenter, Patternist::View>
{
  bool hasExternalUI(const Process::ProcessModel&, const score::DocumentContext&)
      const noexcept override;
  QWidget* makeExternalUI(
      Process::ProcessModel&, const score::DocumentContext&,
      QWidget* parent) const override;

  //! The editor: the grid with mute, solo and the selected lane's
  //! parameters, filling the view, its tools above and lane panel beside.
  bool hasFullView(const Process::ProcessModel&) const noexcept override;
  bool fullViewIsTemporal(const Process::ProcessModel&) const noexcept override;
  Process::LayerPresenter* makeFullViewPresenter(
      const Process::ProcessModel&, Process::LayerView*, const Process::Context&,
      QObject* parent) const override;
  FullViewWidgets makeFullViewWidgets(
      Process::ProcessModel&, const Process::Context&,
      Process::LayerPresenter& fullView) const override;
};
}
