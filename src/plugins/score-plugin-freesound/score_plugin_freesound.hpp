#pragma once
#include <score/plugins/qt_interfaces/FactoryInterface_QtInterface.hpp>
#include <score/plugins/qt_interfaces/PluginRequirements_QtInterface.hpp>

class score_plugin_freesound final
    : public score::Plugin_QtInterface
    , public score::FactoryInterface_QtInterface
{
  SCORE_PLUGIN_METADATA(1, "39ac08bc-8c3d-458f-a618-50fa834e2efb")
  std::vector<score::PluginKey> required() const override;
  std::vector<score::InterfaceBase*> guiFactories(
      const score::GUIApplicationContext&, const score::InterfaceKey&) const override;
};
