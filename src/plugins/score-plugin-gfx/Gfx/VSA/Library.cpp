#include <Process/PreviewSettings.hpp>
#include <Gfx/Filter/PreviewWidget.hpp>
#include <Gfx/VSA/Library.hpp>
#include <Gfx/VSA/Process.hpp>
#include <Gfx/ShaderProgram.hpp>
#include <Library/LibrarySettings.hpp>
#include <Library/ProcessesItemModel.hpp>

#include <score/tools/File.hpp>

#include <wobjectimpl.h>

namespace Gfx::VSA
{

QSet<QString> LibraryHandler::acceptedFiles() const noexcept
{
  return {"vs", "vert"};
}

void LibraryHandler::setup(
    Library::ProcessesItemModel& model, const score::GUIApplicationContext& ctx)
{
  categories.init(Metadata<PrettyName_k, VSA::Model>::get().toStdString(), ctx);
}

std::optional<Library::ProcessEntry> LibraryHandler::scanPath(std::string_view path)
{
  score::PathInfo file{path};
  QFile f{file.absoluteFilePath.data()};

  if(!score::fileContains(f, "\"VERTEX_SHADER_ART\""))
    return std::nullopt;

  Library::ProcessData pdata;
  pdata.prettyName
      = QString::fromUtf8(file.completeBaseName.data(), file.completeBaseName.size());
  pdata.key = Metadata<ConcreteKey_k, VSA::Model>::get();
  pdata.customData = QString::fromUtf8(path.data(), path.size());

  return Library::ProcessEntry{pdata.key, categories(file), {std::move(pdata), {}}};
}

QWidget*
LibraryHandler::previewWidget(const QString& path, QWidget* parent) const noexcept
{
  return previewWidget(path, QByteArray{}, parent);
}

QWidget* LibraryHandler::previewWidget(
    const QString& path, const QByteArray& contents, QWidget* parent) const noexcept
{
  if(Process::PreviewSettings::instance().enabled())
    return new ShaderPreviewWidget{path, contents, parent};
  else
    return nullptr;
}

QWidget* LibraryHandler::previewWidget(
    const Process::Preset& preset, QWidget* parent) const noexcept
{
  // See Gfx::Filter::LibraryHandler::previewWidget: the library takes the
  // first widget any interface hands it, so this one has to say no to presets
  // that are not its own.
  if(preset.key.key != Metadata<ConcreteKey_k, VSA::Model>::get())
    return nullptr;

  if(Process::PreviewSettings::instance().enabled())
    return new ShaderPreviewWidget{preset, parent};
  else
    return nullptr;
}

QSet<QString> DropHandler::fileExtensions() const noexcept
{
  return {"vs", "vert"};
}

void DropHandler::dropPath(
    std::vector<ProcessDrop>& vec, const score::FilePath& filename,
    const score::DocumentContext& ctx) const noexcept
{
  // ISF and raw-raster fragment shaders keep their vertex stage in a sibling
  // file of exactly these extensions. One of those is not a process of its own:
  // it is dropped along with, or next to, the fragment shader that owns it.
  switch(Gfx::shaderFileFamily(filename.absolute))
  {
    case Gfx::ShaderFamily::VertexShaderArt:
      break;
    case Gfx::ShaderFamily::Unknown:
      if(!Gfx::fragmentShaderSibling(filename.absolute).isEmpty())
        return;
      break;
    default:
      return;
  }

  Process::ProcessDropHandler::ProcessDrop p;
  p.creation.key = Metadata<ConcreteKey_k, Gfx::VSA::Model>::get();
  p.creation.prettyName = filename.basename;
  p.creation.customData = filename.relative;

  vec.push_back(std::move(p));
}

}
