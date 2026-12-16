#pragma once
#include <Process/GenericProcessFactory.hpp>
#include <Process/Script/ScriptEditor.hpp>

#include <Control/DefaultEffectItem.hpp>
#include <Effect/EffectFactory.hpp>

#include <Threedim/RaytracePipeline/Process.hpp>

namespace Gfx::RaytracePipeline
{
struct LanguageSpec
{
  static constexpr const char* language = "GLSL";
};
// One source, one editor: the shader has no vertex stage to show a tab for.
using LayerFactory = Process::ScriptLayerFactory_T<
    Gfx::RaytracePipeline::Model,
    Process::ProcessScriptEditDialog<
        Gfx::RaytracePipeline::Model, Gfx::RaytracePipeline::Model::p_source,
        LanguageSpec>>;
}
