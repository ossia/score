#include "score_plugin_gfx.hpp"

#include <Dataflow/WidgetInletFactory.hpp>
#include <Gfx/CSF/Executor.hpp>
#include <Gfx/CSF/Layer.hpp>
#include <Gfx/CSF/Library.hpp>
#include <Gfx/CSF/Process.hpp>
#include <Gfx/CameraDevice.hpp>
#include <Gfx/CommandFactory.hpp>
#include <Gfx/Filter/Executor.hpp>
#include <Gfx/Filter/Layer.hpp>
#include <Gfx/Filter/Library.hpp>
#include <Gfx/Filter/Process.hpp>
#include <Gfx/Filter/ShadertoySource.hpp>
#include <Gfx/GeometryFilter/Executor.hpp>
#include <Gfx/GeometryFilter/Layer.hpp>
#include <Gfx/GeometryFilter/Library.hpp>
#include <Gfx/GeometryFilter/Process.hpp>
#include <Gfx/GfxApplicationPlugin.hpp>
#include <Gfx/GfxDevice.hpp>
#include <Gfx/Graph/Window.hpp> // Important to have for the Q_DECLARE_METATYPE(Window*) needed by WindowDevice.
#include <Gfx/Images/Executor.hpp>
#include <Gfx/Images/ImageListChooser.hpp>
#include <Gfx/Images/Process.hpp>
#include <Gfx/Libav/LibavDevice.hpp>
#include <Gfx/Settings/Factory.hpp>
#include <Gfx/SharedInputSettings.hpp>
#include <Gfx/SharedOutputSettings.hpp>
#include <Gfx/Sink/Executor.hpp>
#include <Gfx/Sink/Process.hpp>
#include <Gfx/Text/Executor.hpp>
#include <Gfx/Text/Process.hpp>
#include <Gfx/TexturePort.hpp>
#include <Gfx/TexturePortBackgroundRenderer.hpp>
#include <Gfx/VSA/Executor.hpp>
#include <Gfx/VSA/Layer.hpp>
#include <Gfx/VSA/Library.hpp>
#include <Gfx/VSA/Process.hpp>
#include <Gfx/Video/Executor.hpp>
#include <Gfx/Video/Inspector.hpp>
#include <Gfx/Video/Layer.hpp>
#include <Gfx/Video/Process.hpp>
#include <Gfx/WindowDevice.hpp>
#include <Library/ExternalSettings.hpp>

#include <score/plugins/FactorySetup.hpp>

#if defined(SCORE_HAS_SH4LT)
#include <Gfx/Sh4lt/Sh4ltInputDevice.hpp>
#include <Gfx/Sh4lt/Sh4ltOutputDevice.hpp>
#endif
#if defined(SCORE_HAS_SHMDATA)
#include <Gfx/Shmdata/ShmdataInputDevice.hpp>
#include <Gfx/Shmdata/ShmdataOutputDevice.hpp>
#endif
#if defined(HAS_SPOUT)
#include <Gfx/Spout/SpoutInput.hpp>
#include <Gfx/Spout/SpoutOutput.hpp>
#endif
#if defined(HAS_SYPHON)
#include <Gfx/Syphon/SyphonInput.hpp>
#include <Gfx/Syphon/SyphonOutput.hpp>
#endif
#if defined(HAS_WINDOW_CAPTURE)
#include <Gfx/WindowCapture/WindowCaptureDevice.hpp>
#endif
#if defined(HAS_FREENECT2)
#include <Gfx/Kinect2Device.hpp>
#endif
#if defined(HAS_GPHOTO2)
#include <Gfx/GPhoto2/GPhoto2Device.hpp>
#endif
#if defined(HAS_GSTREAMER)
#include <Gfx/GStreamer/GStreamerDevice.hpp>
#endif
#if defined(SCORE_HAS_PIPEWIRE_VIDEO_IO)
#include <Gfx/Pipewire/PipewireInputDevice.hpp>
#include <Gfx/Pipewire/PipewireOutputDevice.hpp>
#endif
#include <QWindow>

#include <score_plugin_engine.hpp>
#include <score_plugin_gfx_commands_files.hpp>
score_plugin_gfx::score_plugin_gfx()
{
  qRegisterMetaType<Gfx::SharedInputSettings>();
  qRegisterMetaType<Gfx::SharedOutputSettings>();
  qRegisterMetaType<Gfx::CameraSettings>();
#if SCORE_HAS_LIBAV
  qRegisterMetaType<Gfx::LibavSettings>();
#endif

#if defined(HAS_WINDOW_CAPTURE)
  qRegisterMetaType<Gfx::WindowCapture::WindowCaptureSettings>();
#endif
#if defined(HAS_FREENECT2)
  qRegisterMetaType<Gfx::Kinect2::Kinect2Settings>();
#endif
#if defined(HAS_GPHOTO2)
  qRegisterMetaType<Gfx::GPhoto2::GPhoto2Settings>();
#endif
#if defined(HAS_GSTREAMER)
  qRegisterMetaType<Gfx::GStreamer::GStreamerSettings>();
#endif
}

score_plugin_gfx::~score_plugin_gfx() { }

std::vector<score::InterfaceBase*> score_plugin_gfx::factories(
    const score::ApplicationContext& ctx, const score::InterfaceKey& key) const
{
  return instantiate_factories<
      score::ApplicationContext,
      FW<Device::ProtocolFactory, Gfx::WindowProtocolFactory, Gfx::CameraProtocolFactory
#if SCORE_HAS_LIBAV
         ,
         Gfx::LibavProtocolFactory
#endif
#if defined(SCORE_HAS_SH4LT)
         ,
         Gfx::Sh4lt::InputFactory, Gfx::Sh4ltOutputProtocolFactory
#endif
#if defined(SCORE_HAS_SHMDATA)
         ,
         Gfx::Shmdata::InputFactory, Gfx::ShmdataOutputProtocolFactory
#endif
#if defined(HAS_SPOUT)
         ,
         Gfx::Spout::InputFactory, Gfx::SpoutProtocolFactory
#endif
#if defined(HAS_SYPHON)
         ,
         Gfx::Syphon::InputFactory, Gfx::SyphonProtocolFactory
#endif
#if defined(HAS_WINDOW_CAPTURE)
         ,
         Gfx::WindowCapture::WindowCaptureProtocolFactory
#endif
#if defined(HAS_FREENECT2)
         ,
         Gfx::Kinect2::ProtocolFactory
#endif
#if defined(HAS_GPHOTO2)
         ,
         Gfx::GPhoto2::ProtocolFactory
#endif
#if defined(HAS_GSTREAMER)
         ,
         Gfx::GStreamer::ProtocolFactory
#endif
#if defined(SCORE_HAS_PIPEWIRE_VIDEO_IO)
         ,
         Gfx::PipeWire::InputFactory, Gfx::PipeWire::OutputFactory
#endif
         >,
      FW<Process::ProcessModelFactory, Gfx::Filter::ProcessFactory,
         Gfx::GeometryFilter::ProcessFactory, Gfx::Video::ProcessFactory,
         Gfx::Text::ProcessFactory, Gfx::Images::ProcessFactory, Gfx::Sink::ProcessFactory,
         Gfx::VSA::ProcessFactory, Gfx::CSF::ProcessFactory>,
      FW<Process::LayerFactory, Gfx::Filter::LayerFactory,
         Gfx::GeometryFilter::LayerFactory, Gfx::Video::LayerFactory,
         Gfx::VSA::LayerFactory, Gfx::CSF::LayerFactory>,
      FW<Execution::ProcessComponentFactory,
         Gfx::Filter::ProcessExecutorComponentFactory,
         Gfx::GeometryFilter::ProcessExecutorComponentFactory,
         Gfx::Video::ProcessExecutorComponentFactory,
         Gfx::Text::ProcessExecutorComponentFactory,
         Gfx::Sink::ProcessExecutorComponentFactory,
         Gfx::Images::ProcessExecutorComponentFactory,
         Gfx::VSA::ProcessExecutorComponentFactory,
         Gfx::CSF::ProcessExecutorComponentFactory>,
      FW<Inspector::InspectorWidgetFactory, Gfx::Video::InspectorFactory>,
      FW<Process::PortFactory,
         Dataflow::WidgetInletFactory<
             Gfx::Images::ImageListChooser, WidgetFactory::ImageListChooserItems>,
         Gfx::TextureInletFactory, Gfx::TextureOutletFactory, Gfx::GeometryInletFactory,
         Gfx::GeometryOutletFactory>,
      FW<Process::ProcessDropHandler, Gfx::Filter::DropHandler, Gfx::Video::DropHandler,
         Gfx::Images::DropHandler, Gfx::Filter::VideoTextureDropHandler,
         Gfx::CSF::DropHandler, Gfx::GeometryFilter::DropHandler,
         Gfx::VSA::DropHandler>,

      FW<Library::ContentSource, Gfx::Shadertoy::Source>,
      FW<Library::External::TabFactory, Library::External::ShadertoyTabFactory>,
      FW<Scenario::DropHandler, Gfx::Shadertoy::LinkDrop>,
      FW<Scenario::IntervalDropHandler, Gfx::Shadertoy::IntervalLinkDrop>,
      FW<Library::LibraryInterface, Gfx::Filter::LibraryHandler,
         Gfx::VSA::LibraryHandler, Gfx::Video::LibraryHandler,
         Gfx::Images::LibraryHandler, Gfx::GeometryFilter::LibraryHandler,
         Gfx::CSF::LibraryHandler>,
      FW<score::SettingsDelegateFactory, Gfx::Settings::Factory>,
      FW<score::BackgroundRendererFactory, Gfx::TextureOutletBackgroundRendererFactory>>(
      ctx, key);
}

score::GUIApplicationPlugin*
score_plugin_gfx::make_guiApplicationPlugin(const score::GUIApplicationContext& app)
{
  return new Gfx::ApplicationPlugin{app};
}

std::pair<const CommandGroupKey, CommandGeneratorMap> score_plugin_gfx::make_commands()
{
  using namespace Gfx;
  std::pair<const CommandGroupKey, CommandGeneratorMap> cmds{
      CommandFactoryName(), CommandGeneratorMap{}};

  ossia::for_each_type<
#include <score_plugin_gfx_commands.hpp>
      >(score::commands::FactoryInserter{cmds.second});

  return cmds;
}
auto score_plugin_gfx::required() const -> std::vector<score::PluginKey>
{
  return {score_plugin_engine::static_key()};
}

#include <score/plugins/PluginInstances.hpp>
SCORE_EXPORT_PLUGIN(score_plugin_gfx)
