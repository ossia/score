#include "score_plugin_threedim.hpp"

#include <Process/Drop/ProcessDropHandler.hpp>

#include <Library/LibraryInterface.hpp>
#include <Library/LibrarySettings.hpp>
#include <Library/ProcessesItemModel.hpp>

#include <score/plugins/FactorySetup.hpp>

#include <Avnd/Factories.hpp>
#include <Threedim/AnimationPlayer.hpp>
#include <Threedim/ArrayToGeometry.hpp>
#include <Threedim/ArrayToTexture.hpp>
#include <Threedim/CubemapComposer.hpp>
#include <Threedim/CubemapLoader.hpp>
#include <Threedim/BufferLoader.hpp>
#include <Threedim/BufferToGeometry.hpp>
#include <Threedim/BufferToGeometry2.hpp>
#include <Threedim/GeometryInfo.hpp>
#include <Threedim/GeometryPacker.hpp>
#include <Threedim/GltfLiveLink.hpp>
#include <Threedim/GeometryToBuffer.hpp>
#include <Threedim/GeometryViewer/Executor.hpp>
#include <Threedim/GeometryViewer/Inspector.hpp>
#include <Threedim/GeometryViewer/Layer.hpp>
#include <Threedim/GeometryViewer/Process.hpp>
#include <Threedim/SceneEditor/Executor.hpp>
#include <Threedim/SceneEditor/Layer.hpp>
#include <Threedim/SceneEditor/Process.hpp>
#include <Threedim/ModelDisplay/Executor.hpp>
#include <Threedim/ModelDisplay/Process.hpp>
#include <Threedim/ConfigurePrimitive.hpp>
#include <Threedim/EnvironmentLoader.hpp>
#include <Threedim/ExtractBuffer2.hpp>
#include <Threedim/ExtractSceneBuffer.hpp>
#include <Threedim/ExtractTexture.hpp>
#include <Threedim/Instancer.hpp>
#include <Threedim/MaterialOverride.hpp>
#include <Threedim/PBRMesh.hpp>
#include <Threedim/ShadowCascadeSetup.hpp>
#include <Threedim/FlattenedSceneFilter/Executor.hpp>
#include <Threedim/FlattenedSceneFilter/Process.hpp>
#include <Threedim/HumanoidRetarget.hpp>
#include <Threedim/InverseKinematics.hpp>
#include <Gfx/FormatRegistry.hpp>
#include <Threedim/InjectBuffer.hpp>
#include <Threedim/InjectTexture.hpp>
#include <Threedim/TagAs.hpp>
#include <Threedim/MergeGeometries/Executor.hpp>
#include <Threedim/MergeGeometries/Process.hpp>
#include <Threedim/CreateCollection.hpp>
#include <Threedim/SceneDuplicator.hpp>
#include <Threedim/SceneFilter/Executor.hpp>
#include <Threedim/SceneFilter/Process.hpp>
#include <Threedim/SceneGraphFilter.hpp>
#include <Threedim/SceneGroup.hpp>
#include <Threedim/SceneInspector.hpp>
#include <Threedim/SceneResourceRoute.hpp>
#include <Threedim/SceneSelector.hpp>
#include <Threedim/SceneSwitch.hpp>
#include <Threedim/ScenePreprocessor/Executor.hpp>
#include <Threedim/ScenePreprocessor/Process.hpp>
#include <Threedim/Noise.hpp>
#include <Threedim/AssetLoader.hpp>
#include <Threedim/AssetSequence.hpp>
#include <Threedim/BufferInfo.hpp>
#include <Threedim/Camera.hpp>
#include <Threedim/CameraArray.hpp>
#include <Threedim/CameraSwitch.hpp>
#include <Threedim/GeometryLoader.hpp>
#include <Threedim/ImageLoader.hpp>
#include <Threedim/Light.hpp>
#include <Threedim/TextureInfo.hpp>
#include <Threedim/Transform3D.hpp>
#include <Threedim/PCLToGeometry.hpp>
#include <Threedim/VoxelLoader.hpp>
#include <Threedim/Primitive.hpp>
#include <Threedim/RenderPipeline/Executor.hpp>
#include <Threedim/RenderPipeline/Layer.hpp>
#include <Threedim/RenderPipeline/Process.hpp>
#include <Threedim/RaytracePipeline/Executor.hpp>
#include <Threedim/RaytracePipeline/Layer.hpp>
#include <Threedim/RaytracePipeline/Process.hpp>
#include <Threedim/Splat/Executor.hpp>
#include <Threedim/Splat/Process.hpp>
#include <Threedim/StructureSynth.hpp>
#include <Threedim/TextToMesh.hpp>
#include <Threedim/TextToTexture.hpp>
#include <Threedim/TextureToBuffer.hpp>
#include <avendish/examples/Gpu/ArrayToBuffer.hpp>
#include <avendish/examples/Gpu/BufferToArray.hpp>

#include <score_plugin_engine.hpp>
#include <score_plugin_threedim_commands_files.hpp>
namespace Gfx
{

class RawRasterLibraryHandler final : public Library::LibraryInterface
{
  SCORE_CONCRETE("439554e9-fabd-489b-b79e-84273aed0831")

  QSet<QString> acceptedFiles() const noexcept override;

  void setup(Library::ProcessesItemModel& model, const score::GUIApplicationContext& ctx)
      override;

  std::optional<Library::ProcessEntry> scanPath(std::string_view path) override;
  QWidget* previewWidget(const QString& path, QWidget* parent) const noexcept override;
  QWidget*
  previewWidget(const Process::Preset& path, QWidget* parent) const noexcept override;

  Library::CategoryPaths categories;
};

QSet<QString> RawRasterLibraryHandler::acceptedFiles() const noexcept
{
  return {"fs", "frag"};
}

void RawRasterLibraryHandler::setup(
    Library::ProcessesItemModel& model, const score::GUIApplicationContext& ctx)
{
  categories.init(Metadata<PrettyName_k, Gfx::RenderPipeline::Model>::get().toStdString(), ctx);
}

std::optional<Library::ProcessEntry> RawRasterLibraryHandler::scanPath(std::string_view path)
{
  score::PathInfo file{path};
  QFile f{file.absoluteFilePath.data()};
  if(!score::fileContains(f, "\"RAW_RASTER_PIPELINE\""))
    return std::nullopt;

  Library::ProcessData pdata;
  pdata.prettyName
      = QString::fromUtf8(file.completeBaseName.data(), file.completeBaseName.size());
  pdata.key = Metadata<ConcreteKey_k, Gfx::RenderPipeline::Model>::get();
  pdata.customData = QString::fromUtf8(path.data(), path.size());
  return Library::ProcessEntry{pdata.key, categories(file), {std::move(pdata), {}}};
}

QWidget* RawRasterLibraryHandler::previewWidget(
    const QString& path, QWidget* parent) const noexcept
{
  return nullptr;
}

QWidget* RawRasterLibraryHandler::previewWidget(
    const Process::Preset& path, QWidget* parent) const noexcept
{
  return nullptr;
}

class RawRasterDropHandler final : public Process::ProcessDropHandler
{
  SCORE_CONCRETE("3b0a1a6a-6e6f-4a35-9c4f-3fa2d0d07a09")

  QSet<QString> fileExtensions() const noexcept override { return {"fs", "frag"}; }

  //! Shares its extensions with ISF filters: the MODE of the file says which
  bool accepts(const score::FilePath& path) const noexcept override
  {
    return Gfx::shaderFileFamily(path.absolute) == Gfx::ShaderFamily::RawRaster;
  }

  UuidKey<Process::ProcessModel> processKey() const noexcept override
  {
    return Metadata<ConcreteKey_k, Gfx::RenderPipeline::Model>::get();
  }

  void dropPath(
      std::vector<ProcessDrop>& vec, const score::FilePath& filename,
      const score::DocumentContext& ctx) const noexcept override
  {
    if(!accepts(filename))
      return;

    Process::ProcessDropHandler::ProcessDrop p;
    p.creation.key = Metadata<ConcreteKey_k, Gfx::RenderPipeline::Model>::get();
    p.creation.prettyName = filename.basename;
    p.creation.customData = filename.relative;

    vec.push_back(std::move(p));
  }
};

//! Lists the `.rt` files of the library that are ray tracing pipelines.
class RaytraceLibraryHandler final : public Library::LibraryInterface
{
  SCORE_CONCRETE("0fac9410-1c80-409d-b63a-d5de78af860e")

  QSet<QString> acceptedFiles() const noexcept override { return {"rt"}; }

  void setup(Library::ProcessesItemModel& model, const score::GUIApplicationContext& ctx)
      override
  {
    categories.init(
        Metadata<PrettyName_k, Gfx::RaytracePipeline::Model>::get().toStdString(), ctx);
  }

  std::optional<Library::ProcessEntry> scanPath(std::string_view path) override
  {
    score::PathInfo file{path};
    QFile f{file.absoluteFilePath.data()};
    if(!score::fileContains(f, "\"RAW_RAYTRACE_PIPELINE\""))
      return std::nullopt;

    Library::ProcessData pdata;
    pdata.prettyName
        = QString::fromUtf8(file.completeBaseName.data(), file.completeBaseName.size());
    pdata.key = Metadata<ConcreteKey_k, Gfx::RaytracePipeline::Model>::get();
    pdata.customData = QString::fromUtf8(path.data(), path.size());
    return Library::ProcessEntry{pdata.key, categories(file), {std::move(pdata), {}}};
  }

  Library::CategoryPaths categories;
};

class RaytraceDropHandler final : public Process::ProcessDropHandler
{
  SCORE_CONCRETE("a6759b7f-cae1-4b40-88ce-c3da47fa6471")

  QSet<QString> fileExtensions() const noexcept override { return {"rt"}; }

  void dropPath(
      std::vector<ProcessDrop>& vec, const score::FilePath& filename,
      const score::DocumentContext& ctx) const noexcept override
  {
    if(Gfx::shaderFileFamily(filename.absolute) != Gfx::ShaderFamily::RawRaytrace)
      return;

    Process::ProcessDropHandler::ProcessDrop p;
    p.creation.key = Metadata<ConcreteKey_k, Gfx::RaytracePipeline::Model>::get();
    p.creation.prettyName = filename.basename;
    p.creation.customData = filename.relative;

    vec.push_back(std::move(p));
  }
};
}

namespace Threedim
{

class SSynthLibraryHandler final
    : public QObject
    , public Library::LibraryInterface
{
  SCORE_CONCRETE("623f6c12-f661-474d-9bba-dee208e9a6a4")

  QSet<QString> acceptedFiles() const noexcept override { return {"es"}; }

  Library::CategoryPaths categories;

  using proc = oscr::ProcessModel<StrucSynth>;
  void setup(Library::ProcessesItemModel& model, const score::GUIApplicationContext& ctx)
      override
  {
    categories.init("Structure Synth", ctx);
  }

  std::optional<Library::ProcessEntry> scanPath(std::string_view path) override
  {
    score::PathInfo file{path};
    QFile f{QString::fromUtf8(file.absoluteFilePath.data(), file.absoluteFilePath.size())};
    if (!f.open(QIODevice::ReadOnly))
      return std::nullopt;

    Library::ProcessData pdata;
    pdata.prettyName
        = QString::fromUtf8(file.completeBaseName.data(), file.completeBaseName.size());
    pdata.key = Metadata<ConcreteKey_k, proc>::get();
    pdata.customData = score::readFileAsQString(f);

    return Library::ProcessEntry{pdata.key, categories(file), {std::move(pdata), {}}};
  }
};

class SSynthDropHandler final : public Process::ProcessDropHandler
{
  SCORE_CONCRETE("8b7892e1-f8ac-4579-bbf5-d71eb9810598")

  QSet<QString> fileExtensions() const noexcept override { return {"es"}; }

  using proc = oscr::ProcessModel<StrucSynth>;
  void dropData(
      std::vector<ProcessDrop>& vec,
      const DroppedFile& data,
      const score::DocumentContext& ctx) const noexcept override
  {
    const auto& [filename, content] = data;

    {
      Process::ProcessDropHandler::ProcessDrop p;
      p.creation.key = Metadata<ConcreteKey_k, proc>::get();
      p.creation.prettyName = filename.basename;
      p.setup = [s = content](Process::ProcessModel& m, score::Dispatcher& disp) mutable
      {
        auto& pp = static_cast<proc&>(m);
        auto& inl = *safe_cast<Process::ControlInlet*>(pp.inlets()[0]);
        disp.submit(new Process::SetControlValue{inl, s.toStdString()});
      };
      vec.push_back(std::move(p));
    }
  }
};

class AssetLibraryHandler final
    : public QObject
    , public Library::LibraryInterface
{
  SCORE_CONCRETE("da4af155-3cb6-41df-8c10-5a002b9d97ca")

  QSet<QString> acceptedFiles() const noexcept override
  {
    // Extension list must stay aligned with AssetDropHandler::fileExtensions
    // below — the Library panel surfaces files by acceptedFiles, the canvas
    // drag-drop accepts them via fileExtensions, and AssetLoader::process
    // routes the underlying parser by extension. .splat and .spz arrive
    // through the splat_binary / spz parsers (see PrimitiveCloud/SplatBinary
    // and SpzCodec).
    return {"fbx", "gltf", "glb", "obj", "ply", "stl", "off",
            "usd", "usda", "usdc", "usdz", "splat", "spz"};
  }

  Library::CategoryPaths categories;

  using proc = oscr::ProcessModel<AssetLoader>;
  void setup(Library::ProcessesItemModel& model, const score::GUIApplicationContext& ctx)
      override
  {
    categories.init("Asset Loader", ctx);
  }

  std::optional<Library::ProcessEntry> scanPath(std::string_view path) override
  {
    score::PathInfo file{path};

    Library::ProcessData pdata;
    pdata.prettyName
        = QString::fromUtf8(file.completeBaseName.data(), file.completeBaseName.size());
    pdata.key = Metadata<ConcreteKey_k, proc>::get();
    pdata.customData
        = QString::fromUtf8(file.absoluteFilePath.data(), file.absoluteFilePath.size());

    return Library::ProcessEntry{pdata.key, categories(file), {std::move(pdata), {}}};
  }
};

class AssetDropHandler final : public Process::ProcessDropHandler
{
  SCORE_CONCRETE("1d6cac56-2059-4fb8-9cef-19301a1fba3d")

  QSet<QString> fileExtensions() const noexcept override
  {
    return {"fbx", "gltf", "glb", "obj", "ply", "stl", "off",
            "splat", "spz",
            "usd", "usda", "usdc", "usdz"};
  }

  using proc = oscr::ProcessModel<AssetLoader>;
  void dropData(
      std::vector<ProcessDrop>& vec,
      const DroppedFile& data,
      const score::DocumentContext& ctx) const noexcept override
  {
    const auto& [filename, content] = data;

    {
      Process::ProcessDropHandler::ProcessDrop p;
      p.creation.key = Metadata<ConcreteKey_k, proc>::get();
      p.creation.prettyName = filename.basename;
      p.setup = [s = filename.relative](
                    Process::ProcessModel& m, score::Dispatcher& disp) mutable
      {
        auto& pp = static_cast<proc&>(m);
        auto& inl = *safe_cast<Process::ControlInlet*>(pp.inlets()[0]);
        disp.submit(new Process::SetControlValue{inl, s.toStdString()});
      };
      vec.push_back(std::move(p));
    }
  }
};

class VoxLibraryHandler final
    : public QObject
    , public Library::LibraryInterface
{
  SCORE_CONCRETE("9f3a5cfe-962c-4c1c-b9ef-6f489da9734c")

  QSet<QString> acceptedFiles() const noexcept override { return {"vox"}; }

  Library::CategoryPaths categories;

  using proc = oscr::ProcessModel<VoxelLoader>;
  void setup(Library::ProcessesItemModel& model, const score::GUIApplicationContext& ctx)
      override
  {
    categories.init("Voxel Loader", ctx);
  }

  std::optional<Library::ProcessEntry> scanPath(std::string_view path) override
  {
    score::PathInfo file{path};

    Library::ProcessData pdata;
    pdata.prettyName
        = QString::fromUtf8(file.completeBaseName.data(), file.completeBaseName.size());
    pdata.key = Metadata<ConcreteKey_k, proc>::get();
    pdata.customData
        = QString::fromUtf8(file.absoluteFilePath.data(), file.absoluteFilePath.size());

    return Library::ProcessEntry{pdata.key, categories(file), {std::move(pdata), {}}};
  }
};

class VoxDropHandler final : public Process::ProcessDropHandler
{
  SCORE_CONCRETE("4e717693-0c51-454a-ae51-6808d002ff95")

  QSet<QString> fileExtensions() const noexcept override { return {"vox"}; }

  using proc = oscr::ProcessModel<VoxelLoader>;
  void dropData(
      std::vector<ProcessDrop>& vec, const DroppedFile& data,
      const score::DocumentContext& ctx) const noexcept override
  {
    const auto& [filename, content] = data;

    {
      Process::ProcessDropHandler::ProcessDrop p;
      p.creation.key = Metadata<ConcreteKey_k, proc>::get();
      p.creation.prettyName = filename.basename;
      p.setup = [s = filename.relative](
                    Process::ProcessModel& m, score::Dispatcher& disp) mutable {
        auto& pp = static_cast<proc&>(m);
        auto& inl = *safe_cast<Process::ControlInlet*>(pp.inlets()[0]);
        disp.submit(new Process::SetControlValue{inl, s.toStdString()});
      };
      vec.push_back(std::move(p));
    }
  }
};
}
/**
 * This file instantiates the classes that are provided by this plug-in.
 */
score_plugin_threedim::score_plugin_threedim()
{
}
score_plugin_threedim::~score_plugin_threedim() = default;

std::vector<score::InterfaceBase*> score_plugin_threedim::factories(
    const score::ApplicationContext& ctx, const score::InterfaceKey& key) const
{
  std::vector<score::InterfaceBase*> fx;
  oscr::instantiate_fx<uo::ArrayToBuffer>(fx, ctx, key);
  oscr::instantiate_fx<uo::BufferToArray>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::ArrayToMesh>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::ArrayToTexture>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::Noise>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::StrucSynth>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::GeometryLoader>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::AssetLoader>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::AssetSequence>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::GltfLiveLink>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::BufferInfo>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::TextureInfo>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::ImageLoader>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::Camera>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::CameraArray>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::CameraSwitch>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::Light>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::Transform3D>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::SceneGraphFilter>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::SceneSwitch>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::SceneGroup>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::SceneSelector>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::SceneInspector>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::SceneDuplicator>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::CreateCollection>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::SceneResourceRoute>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::InjectBuffer>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::InjectTexture>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::TagAs>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::PBRMesh>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::MaterialOverride>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::ConfigurePrimitive>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::Instancer>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::ShadowCascadeSetup>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::EnvironmentLoader>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::AnimationPlayer>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::HumanoidRetarget>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::InverseKinematics>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::TextToMesh>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::TextToTexture>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::VoxelLoader>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::Plane>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::Cube>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::Sphere>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::GeometryInfo>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::Icosahedron>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::Cylinder>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::Cone>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::Torus>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::PCLToMesh2>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::ExtractBuffer>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::ExtractBuffer2>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::ExtractSceneBuffer>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::ExtractTexture>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::GeometryPacker>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::BuffersToGeometry>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::BuffersToGeometry2>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::TextureToBuffer>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::SplatLoader>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::CubemapLoader>(fx, ctx, key);
  oscr::instantiate_fx<Threedim::CubemapComposer>(fx, ctx, key);
  auto add = instantiate_factories<
      score::ApplicationContext,
      FW<Process::ProcessModelFactory, Gfx::ModelDisplay::ProcessFactory,
         Gfx::GeometryViewer::ProcessFactory,
         Gfx::RenderPipeline::ProcessFactory, Gfx::RaytracePipeline::ProcessFactory,
         Gfx::Splat::ProcessFactory,
         Gfx::ScenePreprocessor::ProcessFactory,
         Gfx::SceneFilter::ProcessFactory,
         Gfx::FlattenedSceneFilter::ProcessFactory,
         Gfx::MergeGeometries::ProcessFactory,
         Gfx::SceneEditor::ProcessFactory>,
      FW<Process::LayerFactory, Gfx::RenderPipeline::LayerFactory,
         Gfx::RaytracePipeline::LayerFactory,
         Gfx::GeometryViewer::LayerFactory,
         Gfx::SceneEditor::LayerFactory>,
      FW<Inspector::InspectorWidgetFactory, Gfx::GeometryViewer::InspectorFactory>,
      FW<Library::LibraryInterface, Threedim::SSynthLibraryHandler,
         Threedim::AssetLibraryHandler, Gfx::RawRasterLibraryHandler,
         Gfx::RaytraceLibraryHandler,
         Threedim::VoxLibraryHandler>,
      FW<Process::ProcessDropHandler, Threedim::SSynthDropHandler,
         Threedim::AssetDropHandler, Threedim::VoxDropHandler,
         Gfx::RawRasterDropHandler, Gfx::RaytraceDropHandler>,
      FW<Execution::ProcessComponentFactory,
         Gfx::ModelDisplay::ProcessExecutorComponentFactory,
         Gfx::GeometryViewer::ProcessExecutorComponentFactory,
         Gfx::RenderPipeline::ProcessExecutorComponentFactory,
         Gfx::RaytracePipeline::ProcessExecutorComponentFactory,
         Gfx::Splat::ProcessExecutorComponentFactory,
         Gfx::ScenePreprocessor::ProcessExecutorComponentFactory,
         Gfx::SceneFilter::ProcessExecutorComponentFactory,
         Gfx::FlattenedSceneFilter::ProcessExecutorComponentFactory,
         Gfx::MergeGeometries::ProcessExecutorComponentFactory,
         Gfx::SceneEditor::ProcessExecutorComponentFactory>>(ctx, key);
  fx.insert(
      fx.end(),
      std::make_move_iterator(add.begin()),
      std::make_move_iterator(add.end()));
  return fx;
}

std::pair<const CommandGroupKey, CommandGeneratorMap>
score_plugin_threedim::make_commands()
{
  using namespace Gfx;
  std::pair<const CommandGroupKey, CommandGeneratorMap> cmds{
      CommandFactoryName(), CommandGeneratorMap{}};

  ossia::for_each_type<
#include <score_plugin_threedim_commands.hpp>
      >(score::commands::FactoryInserter{cmds.second});

  return cmds;
}
std::vector<score::PluginKey> score_plugin_threedim::required() const
{
  return {score_plugin_engine::static_key()};
}

#include <score/plugins/PluginInstances.hpp>
SCORE_EXPORT_PLUGIN(score_plugin_threedim)
