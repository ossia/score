#include "BuiltinEndpoints.hpp"

#include <Device/Protocol/DeviceInterface.hpp>

#include <ossia/detail/config.hpp>

#include <ossia/network/base/device.hpp>
#include <ossia/protocols/midi/midi_protocol.hpp>
#include <ossia/sync/jack_endpoint.hpp>
#include <ossia/sync/midi_endpoint.hpp>
#include <ossia/sync/osc_endpoint.hpp>
#if defined(OSSIA_PROTOCOL_ARTNET)
#include <ossia/protocols/artnet/artnet_protocol.hpp>
#include <ossia/sync/artnet_endpoint.hpp>
#endif

#include <Audio/Settings/Model.hpp>
#if __has_include(<Audio/JackInterface.hpp>)
#include <Audio/JackInterface.hpp>
#endif

#include <score/application/ApplicationContext.hpp>

#include <Library/LibrarySettings.hpp>

#include <QDir>
#include <QFile>
#include <QObject>

#include <algorithm>

namespace Sync
{
namespace
{
using Key = UuidKey<Device::ProtocolFactory>;
using namespace std::literals;

bool isMidiIn(const Key& k)
{
  static const Key in = Key::fromString("f5e04ef0-16dd-4997-8f81-f5a04b8702bc"s);
  return k == in;
}

bool isMidiOut(const Key& k)
{
  static const Key out = Key::fromString("d5a4a701-d152-4b3b-be05-4d847b623451"s);
  return k == out;
}

bool isMidi(const Key& k)
{
  return isMidiIn(k) || isMidiOut(k);
}

bool isOsc(const Key& k)
{
  static const Key osc = Key::fromString("9a42de4b-f6eb-4bca-9564-01b975f601b9"s);
  static const Key oscquery = Key::fromString("1187fefe-0468-49d1-9eb7-92d7f4e11f6f"s);
  return k == osc || k == oscquery;
}

bool isArtnet(const Key& k)
{
  static const Key artnet = Key::fromString("1c199b75-8052-4d5b-9f85-1b2b0d7e26a9"s);
  return k == artnet;
}

ossia::net::midi::midi_protocol* midiProtocol(Device::DeviceInterface& dev)
{
  if(auto d = dev.getDevice())
    return dynamic_cast<ossia::net::midi::midi_protocol*>(&d->get_protocol());
  return nullptr;
}

Option deviceIdOption()
{
  Option o{"device", QObject::tr("Device ID"), Option::Int, "127", {}, {}, 0, 127};
  o.all = 127;
  return o;
}

Option offsetOption()
{
  Option o{"offset", QObject::tr("Offset"), Option::Double, "0", {}, {}, -86400, 86400};
  o.suffix = QStringLiteral(" s");
  o.sendOnly = true;
  return o;
}

ossia::sync::midi_endpoint_options
midiOptions(const EndpointFactory& f, const Device::SyncEndpointSettings& s)
{
  ossia::sync::midi_endpoint_options o;
  bool ok{};
  const int dev = f.option(s, "device").toInt(&ok);
  o.device_id = uint8_t(ok ? std::clamp(dev, 0, 127) : 127);
  return o;
}
}

ossia::sync::frame_rate timecodeRate(const QString& v) noexcept
{
  using r = ossia::sync::frame_rate;
  if(v == "24")
    return r::fps_24;
  if(v == "29.97df")
    return r::fps_29_97df;
  if(v == "30")
    return r::fps_30;
  return r::fps_25;
}

Option timecodeRateOption()
{
  return {"fps",
          QObject::tr("Frame rate"),
          Option::Choice,
          "25",
          {"24", "25", "29.97df", "30"},
          {"24", "25", "29.97 DF", "30"}};
}

// MTC
QString MtcEndpointFactory::kind() const { return "mtc"; }
QString MtcEndpointFactory::shortName() const { return QStringLiteral("MTC"); }
QString MtcEndpointFactory::prettyName() const { return QObject::tr("MIDI Time Code"); }
bool MtcEndpointFactory::isClock() const { return true; }
ossia::sync::time_domain MtcEndpointFactory::domain() const
{
  return ossia::sync::time_domain::seconds;
}
bool MtcEndpointFactory::supports(const Key& p) const { return isMidi(p); }
bool MtcEndpointFactory::canReceive(const Key& p) const { return isMidiIn(p); }
bool MtcEndpointFactory::canSend(const Key& p) const { return isMidiOut(p); }
std::vector<Option> MtcEndpointFactory::options() const
{
  return {timecodeRateOption(), offsetOption()};
}
std::shared_ptr<ossia::sync::endpoint> MtcEndpointFactory::make(
    Device::DeviceInterface& dev, const Device::SyncEndpointSettings& s) const
{
  auto proto = midiProtocol(dev);
  if(!proto)
    return {};
  auto o = midiOptions(*this, s);
  o.mtc_in = s.receive;
  o.mtc_out = s.send;
  o.mtc_rate = timecodeRate(option(s, "fps"));
  o.mtc_offset = option(s, "offset").toDouble();
  return std::make_shared<ossia::sync::midi_endpoint>(*proto, o);
}

// MIDI clock
QString MidiClockEndpointFactory::kind() const { return "midiclock"; }
QString MidiClockEndpointFactory::shortName() const { return QStringLiteral("MIDI Clock"); }
QString MidiClockEndpointFactory::prettyName() const { return QObject::tr("MIDI Clock"); }
bool MidiClockEndpointFactory::isClock() const { return true; }
ossia::sync::time_domain MidiClockEndpointFactory::domain() const
{
  return ossia::sync::time_domain::quarters;
}
bool MidiClockEndpointFactory::supports(const Key& p) const { return isMidi(p); }
bool MidiClockEndpointFactory::canReceive(const Key& p) const { return isMidiIn(p); }
bool MidiClockEndpointFactory::canSend(const Key& p) const { return isMidiOut(p); }
std::vector<Option> MidiClockEndpointFactory::options() const { return {}; }
std::shared_ptr<ossia::sync::endpoint> MidiClockEndpointFactory::make(
    Device::DeviceInterface& dev, const Device::SyncEndpointSettings& s) const
{
  auto proto = midiProtocol(dev);
  if(!proto)
    return {};
  auto o = midiOptions(*this, s);
  o.clock_in = s.receive;
  o.clock_out = s.send;
  return std::make_shared<ossia::sync::midi_endpoint>(*proto, o);
}

// MMC
QString MmcEndpointFactory::kind() const { return "mmc"; }
QString MmcEndpointFactory::shortName() const { return QStringLiteral("MMC"); }
QString MmcEndpointFactory::prettyName() const { return QObject::tr("MIDI Machine Control"); }
bool MmcEndpointFactory::isClock() const { return false; }
ossia::sync::time_domain MmcEndpointFactory::domain() const
{
  return ossia::sync::time_domain::seconds;
}
bool MmcEndpointFactory::supports(const Key& p) const { return isMidi(p); }
bool MmcEndpointFactory::canReceive(const Key& p) const { return isMidiIn(p); }
bool MmcEndpointFactory::canSend(const Key& p) const { return isMidiOut(p); }
std::vector<Option> MmcEndpointFactory::options() const
{
  return {deviceIdOption(), timecodeRateOption()};
}
std::shared_ptr<ossia::sync::endpoint> MmcEndpointFactory::make(
    Device::DeviceInterface& dev, const Device::SyncEndpointSettings& s) const
{
  auto proto = midiProtocol(dev);
  if(!proto)
    return {};
  auto o = midiOptions(*this, s);
  o.mmc_in = s.receive;
  o.mmc_out = s.send;
  o.mtc_rate = timecodeRate(option(s, "fps"));
  return std::make_shared<ossia::sync::midi_endpoint>(*proto, o);
}

// MSC
QString MscEndpointFactory::kind() const { return "msc"; }
QString MscEndpointFactory::shortName() const { return QStringLiteral("MSC"); }
QString MscEndpointFactory::prettyName() const { return QObject::tr("MIDI Show Control"); }
bool MscEndpointFactory::isClock() const { return false; }
ossia::sync::time_domain MscEndpointFactory::domain() const
{
  return ossia::sync::time_domain::seconds;
}
bool MscEndpointFactory::supports(const Key& p) const { return isMidi(p); }
bool MscEndpointFactory::canReceive(const Key& p) const { return isMidiIn(p); }
bool MscEndpointFactory::canSend(const Key& p) const { return isMidiOut(p); }
std::vector<Option> MscEndpointFactory::options() const
{
  return {
      deviceIdOption(),
      {"format",
       QObject::tr("Command format"),
       Option::Choice,
       "127",
       {"127", "1", "16", "32", "48", "64", "80", "96"},
       {QObject::tr("All types"), QObject::tr("Lighting"), QObject::tr("Sound"),
        QObject::tr("Machinery"), QObject::tr("Video"), QObject::tr("Projection"),
        QObject::tr("Process control"), QObject::tr("Pyro")}}};
}
std::shared_ptr<ossia::sync::endpoint> MscEndpointFactory::make(
    Device::DeviceInterface& dev, const Device::SyncEndpointSettings& s) const
{
  auto proto = midiProtocol(dev);
  if(!proto)
    return {};
  auto o = midiOptions(*this, s);
  o.msc_in = s.receive;
  o.msc_out = s.send;
  o.msc_command_format = uint8_t(std::clamp(option(s, "format").toInt(), 0, 127));
  return std::make_shared<ossia::sync::midi_endpoint>(*proto, o);
}

// Art-Net timecode
QString ArtnetTimecodeEndpointFactory::kind() const { return "artnet-timecode"; }
QString ArtnetTimecodeEndpointFactory::shortName() const { return QStringLiteral("Art-Net TimeCode"); }
QString ArtnetTimecodeEndpointFactory::prettyName() const
{
  return QObject::tr("Art-Net TimeCode");
}
bool ArtnetTimecodeEndpointFactory::isClock() const { return true; }
ossia::sync::time_domain ArtnetTimecodeEndpointFactory::domain() const
{
  return ossia::sync::time_domain::seconds;
}
bool ArtnetTimecodeEndpointFactory::supports(const Key& p) const { return isArtnet(p); }
bool ArtnetTimecodeEndpointFactory::canReceive(const Key&) const { return true; }
bool ArtnetTimecodeEndpointFactory::canSend(const Key&) const { return true; }
std::vector<Option> ArtnetTimecodeEndpointFactory::options() const
{
  return {timecodeRateOption(), offsetOption()};
}
std::shared_ptr<ossia::sync::endpoint> ArtnetTimecodeEndpointFactory::make(
    Device::DeviceInterface& dev, const Device::SyncEndpointSettings& s) const
{
#if defined(OSSIA_PROTOCOL_ARTNET)
  auto d = dev.getDevice();
  if(!d)
    return {};
  auto in = dynamic_cast<ossia::net::artnet_input_protocol*>(&d->get_protocol());
  auto out = dynamic_cast<ossia::net::artnet_protocol*>(&d->get_protocol());
  if(!in && !out)
    return {};
  ossia::sync::artnet_endpoint_options o;
  o.timecode_in = s.receive && in;
  o.timecode_out = s.send && out;
  o.rate = timecodeRate(option(s, "fps"));
  o.offset = option(s, "offset").toDouble();
  return std::make_shared<ossia::sync::artnet_endpoint>(in, out, o);
#else
  return {};
#endif
}

// Art-Net trigger
QString ArtnetTriggerEndpointFactory::kind() const { return "artnet-trigger"; }
QString ArtnetTriggerEndpointFactory::shortName() const { return QStringLiteral("Art-Net Trigger"); }
QString ArtnetTriggerEndpointFactory::prettyName() const
{
  return QObject::tr("Art-Net Trigger");
}
bool ArtnetTriggerEndpointFactory::isClock() const { return false; }
ossia::sync::time_domain ArtnetTriggerEndpointFactory::domain() const
{
  return ossia::sync::time_domain::seconds;
}
bool ArtnetTriggerEndpointFactory::supports(const Key& p) const { return isArtnet(p); }
bool ArtnetTriggerEndpointFactory::canReceive(const Key&) const { return true; }
bool ArtnetTriggerEndpointFactory::canSend(const Key&) const { return true; }
std::vector<Option> ArtnetTriggerEndpointFactory::options() const
{
  return {{"oem", QObject::tr("OEM code"), Option::Int, "65535", {}, {}, 0, 65535}};
}
std::shared_ptr<ossia::sync::endpoint> ArtnetTriggerEndpointFactory::make(
    Device::DeviceInterface& dev, const Device::SyncEndpointSettings& s) const
{
#if defined(OSSIA_PROTOCOL_ARTNET)
  auto d = dev.getDevice();
  if(!d)
    return {};
  auto in = dynamic_cast<ossia::net::artnet_input_protocol*>(&d->get_protocol());
  auto out = dynamic_cast<ossia::net::artnet_protocol*>(&d->get_protocol());
  if(!in && !out)
    return {};
  ossia::sync::artnet_endpoint_options o;
  o.trigger_in = s.receive && in;
  o.trigger_out = s.send && out;
  o.oem = uint16_t(std::clamp(option(s, "oem").toInt(), 0, 65535));
  return std::make_shared<ossia::sync::artnet_endpoint>(in, out, o);
#else
  return {};
#endif
}

// OSC commands
QString OscCommandsEndpointFactory::kind() const { return "osc"; }
QString OscCommandsEndpointFactory::shortName() const { return QStringLiteral("OSC"); }
QString OscCommandsEndpointFactory::prettyName() const { return QObject::tr("OSC commands"); }
bool OscCommandsEndpointFactory::isClock() const { return false; }
ossia::sync::time_domain OscCommandsEndpointFactory::domain() const
{
  return ossia::sync::time_domain::seconds;
}
bool OscCommandsEndpointFactory::supports(const Key& p) const { return isOsc(p); }
bool OscCommandsEndpointFactory::canReceive(const Key&) const { return true; }
bool OscCommandsEndpointFactory::canSend(const Key&) const { return true; }
namespace
{
//! The OSC command namespaces of the library, by file name: the packages'
//! first, then the user's, which take over a package's of the same name
std::vector<std::pair<QString, QString>> oscNamespaceFiles()
{
  std::vector<std::pair<QString, QString>> res;
  auto& lib = score::AppContext().settings<Library::Settings::Model>();
  QStringList roots;
  for(const auto& pkg : QDir{lib.getPackagesPath()}.entryInfoList(
          QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name))
    roots.push_back(pkg.absoluteFilePath());
  roots.push_back(lib.getUserLibraryPath());
  for(const auto& root : roots)
  {
    for(const auto& f :
        QDir{root + "/Sync/OSC"}.entryInfoList({"*.json"}, QDir::Files, QDir::Name))
    {
      const auto id = f.completeBaseName();
      auto it = std::find_if(res.begin(), res.end(), [&](auto& e) { return e.first == id; });
      if(it != res.end())
        it->second = f.absoluteFilePath();
      else
        res.emplace_back(id, f.absoluteFilePath());
    }
  }
  return res;
}

std::shared_ptr<const ossia::sync::osc_commands> loadOscNamespace(const QString& id)
{
  for(const auto& [name, path] : oscNamespaceFiles())
  {
    if(name != id)
      continue;
    QFile f{path};
    if(!f.open(QIODevice::ReadOnly))
      break;
    const auto data = f.readAll();
    std::string error;
    if(auto c = ossia::sync::osc_commands::from_json(
           std::string_view{data.constData(), std::size_t(data.size())}, &error))
      return std::make_shared<const ossia::sync::osc_commands>(std::move(*c));
    qWarning() << "OSC commands:" << path << ":" << QString::fromStdString(error);
    break;
  }
  return {};
}
}

std::vector<Option> OscCommandsEndpointFactory::options() const
{
  Option ns{"namespace", QObject::tr("Namespace"), Option::Choice, "score"};
  for(const auto& [id, path] : oscNamespaceFiles())
  {
    QString label = id;
    QFile f{path};
    if(f.open(QIODevice::ReadOnly))
    {
      const auto data = f.readAll();
      if(auto c = ossia::sync::osc_commands::from_json(
             std::string_view{data.constData(), std::size_t(data.size())});
         c && !c->name().empty())
        label = QString::fromStdString(c->name());
    }
    ns.values.push_back(id);
    ns.labels.push_back(label);
  }
  return {ns};
}
std::shared_ptr<ossia::sync::endpoint> OscCommandsEndpointFactory::make(
    Device::DeviceInterface& dev, const Device::SyncEndpointSettings& s) const
{
  auto d = dev.getDevice();
  if(!d)
    return {};
  ossia::sync::osc_endpoint_options o;
  o.receive = s.receive;
  o.send = s.send;
  o.commands = true;
  o.command_map = loadOscNamespace(option(s, "namespace"));
  return std::make_shared<ossia::sync::osc_endpoint>(*d, o);
}

// OSC position
QString OscPositionEndpointFactory::kind() const { return "osc-position"; }
QString OscPositionEndpointFactory::shortName() const { return QStringLiteral("OSC position"); }
QString OscPositionEndpointFactory::prettyName() const { return QObject::tr("OSC position"); }
bool OscPositionEndpointFactory::isClock() const { return true; }
ossia::sync::time_domain OscPositionEndpointFactory::domain() const
{
  return ossia::sync::time_domain::seconds;
}
bool OscPositionEndpointFactory::supports(const Key& p) const { return isOsc(p); }
bool OscPositionEndpointFactory::canReceive(const Key&) const { return true; }
bool OscPositionEndpointFactory::canSend(const Key&) const { return true; }
std::vector<Option> OscPositionEndpointFactory::options() const
{
  Option prefix{"prefix", QObject::tr("Address"), Option::String, "/score"};
  Option rate{"rate", QObject::tr("Rate"), Option::Int, "30", {}, {}, 1, 1000};
  rate.suffix = QStringLiteral(" Hz");
  rate.sendOnly = true;
  return {prefix, rate, timecodeRateOption(), offsetOption()};
}
std::shared_ptr<ossia::sync::endpoint> OscPositionEndpointFactory::make(
    Device::DeviceInterface& dev, const Device::SyncEndpointSettings& s) const
{
  auto d = dev.getDevice();
  if(!d)
    return {};
  ossia::sync::osc_endpoint_options o;
  o.receive = s.receive;
  o.send = s.send;
  o.position = true;
  o.prefix = option(s, "prefix").toStdString();
  o.position_rate = std::max(1, option(s, "rate").toInt());
  o.rate = timecodeRate(option(s, "fps"));
  o.offset = option(s, "offset").toDouble();
  return std::make_shared<ossia::sync::osc_endpoint>(*d, o);
}

// JACK transport
QString JackTransportEndpointFactory::kind() const { return "jack"; }
QString JackTransportEndpointFactory::shortName() const { return QStringLiteral("JACK"); }
QString JackTransportEndpointFactory::prettyName() const { return QObject::tr("JACK transport"); }
bool JackTransportEndpointFactory::isClock() const { return false; }
ossia::sync::time_domain JackTransportEndpointFactory::domain() const
{
  return ossia::sync::time_domain::seconds;
}
bool JackTransportEndpointFactory::supports(const Key& p) const
{
#if defined(OSSIA_SYNC_JACK) && defined(OSSIA_AUDIO_JACK)
  static const Key audio = Key::fromString("2835e6da-9b55-4029-9802-e1c817acbdc1"s);
  return p == audio
         && score::AppContext().settings<Audio::Settings::Model>().getDriver()
                == Audio::JackFactory::static_concreteKey();
#else
  return false;
#endif
}
bool JackTransportEndpointFactory::canReceive(const Key&) const { return true; }
bool JackTransportEndpointFactory::canSend(const Key&) const { return true; }
std::vector<Option> JackTransportEndpointFactory::options() const
{
  return {
      {"mode",
       QObject::tr("Mode"),
       Option::Choice,
       "follow",
       {"follow", "lead"},
       {QObject::tr("Follow JACK"), QObject::tr("Lead JACK")}}};
}
std::shared_ptr<ossia::sync::endpoint> JackTransportEndpointFactory::make(
    Device::DeviceInterface&, const Device::SyncEndpointSettings&) const
{
  return {};
}

QString MtcEndpointFactory::nodeName() const { return "mtc"; }
ossia::sync::command_families MtcEndpointFactory::commands() const { return {}; }
QString MidiClockEndpointFactory::nodeName() const { return "clock"; }
ossia::sync::command_families MidiClockEndpointFactory::commands() const { return {}; }
QString MmcEndpointFactory::nodeName() const { return "mmc"; }
ossia::sync::command_families MmcEndpointFactory::commands() const { return {.transport = true}; }
QString MscEndpointFactory::nodeName() const { return "msc"; }
ossia::sync::command_families MscEndpointFactory::commands() const { return {.cues = true, .show = true, .set = true, .macro = true, .clock = true}; }
QString ArtnetTimecodeEndpointFactory::nodeName() const { return "timecode"; }
ossia::sync::command_families ArtnetTimecodeEndpointFactory::commands() const { return {}; }
QString ArtnetTriggerEndpointFactory::nodeName() const { return "trigger"; }
ossia::sync::command_families ArtnetTriggerEndpointFactory::commands() const { return {.macro = true, .show_load = true, .key = true, .soft_key = true}; }
QString OscCommandsEndpointFactory::nodeName() const { return "commands"; }
ossia::sync::command_families OscCommandsEndpointFactory::commands() const { return {.transport = true, .cues = true}; }
QString OscPositionEndpointFactory::nodeName() const { return "timeline"; }
ossia::sync::command_families OscPositionEndpointFactory::commands() const { return {}; }
QString JackTransportEndpointFactory::nodeName() const { return "transport"; }
ossia::sync::command_families JackTransportEndpointFactory::commands() const { return {}; }
}
