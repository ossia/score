#pragma once
#include <Process/Execution/GraphicsForwarding.hpp>

#include <Gfx/GfxContext.hpp>
#include <Gfx/GfxExecNode.hpp>

#include <score/plugins/application/GUIApplicationPlugin.hpp>
#include <score/plugins/documentdelegate/plugin/DocumentPlugin.hpp>

#include <score_plugin_gfx_export.h>

namespace Gfx
{
class SCORE_PLUGIN_GFX_EXPORT DocumentPlugin final
    : public score::DocumentPlugin
    , public Execution::GraphicsForwarding
{
public:
  DocumentPlugin(const score::DocumentContext& doc, QObject* parent);
  ~DocumentPlugin() override;

  ossia::nodes::graphics_forward& graphicsForward() noexcept override { return exec; }

  GfxContext context;
  GfxExecutionAction exec{context};
};

class ApplicationPlugin final : public score::GUIApplicationPlugin
{
public:
  ApplicationPlugin(const score::GUIApplicationContext& app);

  //! Runtime switch for every shader preview: the library thumbnails and the
  //! live texture-outlet preview in the inspector. Seeded from

  score::GUIElements makeGUIElements() override;

protected:
  void on_createdDocument(score::Document& doc) override;
};
}
