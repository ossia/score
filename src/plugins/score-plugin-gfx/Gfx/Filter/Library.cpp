#include <Process/PreviewSettings.hpp>
#include <Gfx/Filter/Library.hpp>
#include <Gfx/Filter/PreviewWidget.hpp>
#include <Gfx/Filter/Process.hpp>
#include <Gfx/ShaderProgram.hpp>
#include <Gfx/GfxDevice.hpp>
#include <Library/ProcessesItemModel.hpp>
#include <State/MessageListSerialization.hpp>
#include <Device/Node/NodeListMimeSerialization.hpp>
#include <Process/Commands/EditPort.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <score/tools/File.hpp>
#include <ossia/gfx/texture_parameter.hpp>
#include <ossia/network/base/device.hpp>

namespace Gfx::Filter
{

QSet<QString> LibraryHandler::acceptedFiles() const noexcept
{
  return {"fs"};
}

void LibraryHandler::setup(
    Library::ProcessesItemModel& model, const score::GUIApplicationContext& ctx)
{
  categories.init(Metadata<PrettyName_k, Filter::Model>::get().toStdString(), ctx);
}

std::optional<Library::ProcessEntry> LibraryHandler::scanPath(std::string_view path)
{
  score::PathInfo file{path};
  QFile f{file.absoluteFilePath.data()};
  if(score::fileContains(f, "\"RAW_RASTER_PIPELINE\""))
    return std::nullopt;

  Library::ProcessData pdata;
  pdata.prettyName
      = QString::fromUtf8(file.completeBaseName.data(), file.completeBaseName.size());
  pdata.key = Metadata<ConcreteKey_k, Filter::Model>::get();
  pdata.customData = QString::fromUtf8(path.data(), path.size());

  return Library::ProcessEntry{pdata.key, categories(file), {std::move(pdata), {}}};
}

QWidget*
LibraryHandler::previewWidget(const QString& path, QWidget* parent) const noexcept
{
  if(Process::PreviewSettings::instance().enabled())
    return new ShaderPreviewWidget{path, parent};
  else
    return nullptr;
}

QWidget* LibraryHandler::previewWidget(
    const Process::Preset& preset, QWidget* parent) const noexcept
{
  // The library asks every interface in turn and takes the first widget it is
  // handed, so a preset of some other process used to get a shader preview --
  // an empty black one -- from here.
  if(preset.key.key != Metadata<ConcreteKey_k, Filter::Model>::get())
    return nullptr;

  if(Process::PreviewSettings::instance().enabled())
    return new ShaderPreviewWidget{preset, parent};
  else
    return nullptr;
}

QSet<QString> DropHandler::fileExtensions() const noexcept
{
  // Not .glsl: that is the geometry filters' extension and the includes', and
  // an ISF process only loads .fs / .frag (shader board F01).
  return {"frag", "fs"};
}

void DropHandler::dropPath(
    std::vector<ProcessDrop>& vec, const score::FilePath& filename,
    const score::DocumentContext& ctx) const noexcept
{
  // ISF is the family without a MODE of its own: anything that declares one
  // belongs to the handler of that family, which gets its own turn at the file.
  if(Gfx::shaderFileFamily(filename.absolute) != Gfx::ShaderFamily::Unknown)
    return;

  Process::ProcessDropHandler::ProcessDrop p;
  p.creation.key = Metadata<ConcreteKey_k, Gfx::Filter::Model>::get();
  p.creation.prettyName = filename.basename;
  p.creation.customData = filename.relative;

  vec.push_back(std::move(p));
}

QSet<QString> VideoTextureDropHandler::mimeTypes() const noexcept
{
  return {score::mime::nodelist(), score::mime::messagelist()};
}

bool VideoTextureDropHandler::create(
    std::vector<ProcessDrop>& drops, const std::vector<State::Address>& addresses,
    const Device::DeviceList& devicelist) const
{
  if(addresses.empty())
    return false;

  static const QString passthroughISF =
      QStringLiteral(R"_(/*{
  "CREDIT": "ossia score",
  "ISFVSN": "2",
  "DESCRIPTION": "Copy the input texture without changes",
  "CATEGORIES": [
    "Utility"
  ],
  "INPUTS": [ {
      "NAME": "inputImage",
      "TYPE": "image"
    }
  ]
}*/

void main() { gl_FragColor = IMG_THIS_PIXEL(inputImage); })_");

  for(auto& addr : addresses)
  {
    // For immediate feedback, add a placeholder
    Process::ProcessDropHandler::ProcessDrop p;
    p.creation.key = Metadata<ConcreteKey_k, Gfx::Filter::Model>::get();
    p.creation.prettyName = addr.device;
    // Which end of the passthrough the address belongs on: a camera is read
    // from, so it feeds the inlet; a window is sent to, so it takes what the
    // outlet produces. Putting a screen on the inlet asks it for a picture it
    // does not have.
    const bool sink = isTextureSink(addr, devicelist);
    p.setup = [addr, sink](Process::ProcessModel& p, score::Dispatcher& d) {
      auto& filter = (Gfx::Filter::Model&)p;
      Gfx::ShaderSource source;
      source.fragment = passthroughISF;
      auto cmd = new Gfx::ChangeShader{filter, source, score::IDocument::documentContext(p)};
      d.submit(cmd);

      Process::Port* port = sink ? static_cast<Process::Port*>(filter.outlets().front())
                                 : static_cast<Process::Port*>(filter.inlets().front());
      auto cmd2 = new Process::ChangePortAddress{*port, State::AddressAccessor{addr}};
      d.submit(cmd2);
    };
    drops.push_back(std::move(p));
  }
  return true;
}

bool VideoTextureDropHandler::isTexture(const State::Address &addr, const Device::DeviceList &devicelist) const noexcept
{
  if(auto* dev = devicelist.findDevice(addr.device))
    if(auto* ossia_dev = dev->getDevice())
      if(auto& node = ossia_dev->get_root_node(); auto p = node.get_parameter())
        if(auto texture_parameter = dynamic_cast<ossia::gfx::texture_parameter*>(p))
          return true;
  return false;
}

bool VideoTextureDropHandler::isTextureSink(
    const State::Address& addr, const Device::DeviceList& devicelist) const noexcept
{
  return qobject_cast<const Gfx::GfxOutputDevice*>(devicelist.findDevice(addr.device))
         != nullptr;
}

void VideoTextureDropHandler::dropCustom(std::vector<ProcessDrop> &drops, const QMimeData &mime, const score::DocumentContext &ctx) const noexcept
{
  const auto& devicelist = ctx.plugin<Explorer::DeviceDocumentPlugin>().list();
  if(mime.hasFormat(score::mime::nodelist()))
  {
    Mime<Device::FreeNodeList>::Deserializer des{mime};
    Device::FreeNodeList nl = des.deserialize();
    if(nl.empty())
      return;

    // Look for all the addresses that map to some texture input
    std::vector<State::Address> addresses;
    for(auto& np : nl)
    {
      if(isTexture(np.first, devicelist))
        addresses.push_back( np.first);
    }
    create(drops, addresses, devicelist);
  }
  else if(mime.hasFormat(score::mime::messagelist()))
  {
    Mime<State::MessageList>::Deserializer des{mime};
    State::MessageList ml = des.deserialize();
    if(ml.empty())
      return;

    // Look for all the addresses that map to some texture input
    std::vector<State::Address> addresses;
    for(auto& mp : ml)
    {
      if(isTexture(mp.address.address, devicelist))
        addresses.push_back(mp.address.address);
    }
    create(drops, addresses, devicelist);
  }
}

}
