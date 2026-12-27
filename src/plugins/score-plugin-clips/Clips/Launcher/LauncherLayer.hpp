#pragma once
#include <Process/GenericProcessFactory.hpp>
#include <Process/HeaderDelegate.hpp>

#include <Clips/Launcher/LauncherModel.hpp>
#include <Clips/Launcher/LauncherPresenter.hpp>
#include <Clips/Launcher/LauncherView.hpp>

namespace Clips::Launcher
{
//! Its clips have their own time: alone, it is without a timeline
struct LayerFactory final
    : Process::LayerFactory_T<Model, Presenter, View, Process::DefaultHeaderDelegate>
{
  bool fullViewIsTemporal(const Process::ProcessModel&) const noexcept override
  {
    return false;
  }
};
}
