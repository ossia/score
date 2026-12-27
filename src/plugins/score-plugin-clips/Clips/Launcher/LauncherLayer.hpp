#pragma once
#include <Process/GenericProcessFactory.hpp>
#include <Process/HeaderDelegate.hpp>

#include <Clips/Launcher/LauncherModel.hpp>
#include <Clips/Launcher/LauncherPresenter.hpp>
#include <Clips/Launcher/LauncherView.hpp>

namespace Clips::Launcher
{
using LayerFactory
    = Process::LayerFactory_T<Model, Presenter, View, Process::DefaultHeaderDelegate>;
}
