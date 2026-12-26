#pragma once
#include <Process/GenericProcessFactory.hpp>

#include <Dataset/LayerPresenter.hpp>
#include <Dataset/LayerView.hpp>
#include <Dataset/Model.hpp>

namespace Dataset
{
//! The layer, and the editor as the process's UI.
struct LayerFactory final
    : Process::LayerFactory_T<Dataset::ProcessModel, Dataset::LayerPresenter, Dataset::LayerView>
{
  bool hasExternalUI(const Process::ProcessModel&, const score::DocumentContext&)
      const noexcept override;
  QWidget* makeExternalUI(
      Process::ProcessModel&, const score::DocumentContext&,
      QWidget* parent) const override;
};
}
