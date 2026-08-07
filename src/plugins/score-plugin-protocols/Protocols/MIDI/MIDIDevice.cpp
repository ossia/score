// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "MIDIDevice.hpp"

#include <State/MessageListSerialization.hpp>

#include <Device/Protocol/DeviceSettings.hpp>

#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <Protocols/MIDI/MIDIKeyboardEventFilter.linux.hpp>
#include <Protocols/MIDI/MIDIKeyboardEventFilter.macos.hpp>
#include <Protocols/MIDI/MIDISpecificSettings.hpp>
#include <Protocols/MIDIUtils.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/serialization/MimeVisitor.hpp>

#include <ossia/network/base/device.hpp>
#include <ossia/protocols/midi/midi.hpp>

#include <QDebug>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMainWindow>
#include <QMimeData>

// clang-format off
#include <libremidi/libremidi.hpp>
#include <libremidi/backends.hpp>
#include <libremidi/configurations.hpp>
#include <libremidi/port_comparison.hpp>
#include <magic_enum/magic_enum.hpp>
// clang-format on

#include <score_plugin_protocols_export.h>

#include <memory>
namespace Protocols
{

MIDIDevice::MIDIDevice(
    const Device::DeviceSettings& settings, const ossia::net::network_context_ptr& ctx)
    : OwningDeviceInterface{settings}
    , m_ctx{ctx}
{
  using namespace ossia;

  const auto set = settings.deviceSpecificSettings.value<MIDISpecificSettings>();
  m_capas.canRefreshTree = true;
  m_capas.canSerialize = !set.createWholeTree;
  m_capas.hasCallbacks = false;
  m_capas.canRenameNode = false;
  m_capas.canSetProperties = false;
  m_capas.canLearn = true;
  m_capas.nodeKinds = set.io == MIDISpecificSettings::IO::In ? Device::NodeKind::MidiIn
                                                              : Device::NodeKind::MidiOut;
}

MIDIDevice::~MIDIDevice()
{
  delete m_kbdfilter;
}

//! Is the API this document asks for actually present in this build / on this
//! machine? libremidi::available_apis() lists the backends that were compiled
//! in, so a document written on Linux with ALSA_SEQ answers "no" on a macOS or
//! Windows build, and on a Linux build made without ALSA.
//!
//! This has to be checked, not asserted: midi_in_configuration_for() only
//! fills the API configuration variant for a compiled-in backend
//! (libremidi.cpp: midi_any::for_backend), so on a build without ALSA the
//! variant holds unspecified_configuration, a get_if on
//! alsa_seq::input_configuration returns null, and asserting on it would abort
//! the application while opening the document. An absent backend is external
//! state, not a programming error.
bool midiApiAvailable(libremidi::API api) noexcept
{
  if(api == libremidi::API::UNSPECIFIED)
    return true;

  for(auto a : libremidi::available_apis())
    if(a == api)
      return true;
  for(auto a : libremidi::available_ump_apis())
    if(a == api)
      return true;
  return false;
}

static bool locateDevice(libremidi::observer& obs, MIDISpecificSettings& set)
{
  switch(set.handle.api)
  {
    case libremidi::API::KEYBOARD:
    case libremidi::API::KEYBOARD_UMP:
    case libremidi::API::NETWORK:
    case libremidi::API::NETWORK_UMP:
      break;
    default: {
      if(set.io == MIDISpecificSettings::IO::In)
      {
        const auto ip = obs.get_input_ports();
        if(ip.empty())
          return false;

        // Default midi device case
        if(set.handle.api == libremidi::API::UNSPECIFIED
           && set.handle.port == static_cast<libremidi::port_handle>(-1)
           && set.handle.device_name == std::string{}
           && set.handle.port_name == std::string{}
           && set.handle.display_name == std::string{})
        {
          set.handle = ip.front();
        }
        else
        {
          auto candidates = libremidi::optimistic_serialized_port_lookup(
              static_cast<const libremidi::input_port&>(set.handle),
              std::span<const libremidi::input_port>(ip));
          // FIXME ideally we would try to open them all if e.g. the first one fails
          if(!candidates.empty())
            set.handle = *candidates.front();
        }
      }
      else
      {
        const auto op = obs.get_output_ports();
        if(op.empty())
          return false;

        // Default midi device case
        if(set.handle.api == libremidi::API::UNSPECIFIED
           && set.handle.port == static_cast<libremidi::port_handle>(-1)
           && set.handle.device_name == std::string{}
           && set.handle.port_name == std::string{}
           && set.handle.display_name == std::string{})
        {
          set.handle = op.front();
        }
        else
        {
          auto candidates = libremidi::optimistic_serialized_port_lookup(
              static_cast<const libremidi::output_port&>(set.handle),
              std::span<const libremidi::output_port>(op));
          // FIXME ideally we would try to open them all if e.g. the first one fails
          if(!candidates.empty())
            set.handle = *candidates.front();
        }
      }
    }
  }
  return true;
}

std::pair<libremidi::input_configuration, libremidi::input_api_configuration>
makeInputConfiguration(MIDIDevice* self, MIDISpecificSettings& set)
{
  libremidi::input_configuration conf;
  auto api_conf = libremidi::midi_in_configuration_for(set.handle.api);
  libremidi::midi_any::for_input_configuration([&](auto& conf) {
    if constexpr(requires { conf.client_name; })
      conf.client_name = "ossia score";
  }, api_conf);

  // FIXME get the frame time in here in some way.
  // MIDIDevice needs to go in a plug-in after exec plugin, but is depended-on by dataflow
  // for access to the midi ports...
  // Note: which time do we use when no audio engine is running?
  // else
  // {
  //   input_conf.timestamps = libremidi::timestamp_mode::Custom;
  //   input_conf.get_timestamp = [this](int64_t) { return 0; };
  // }

  switch(set.handle.api)
  {
    case libremidi::API::ALSA_SEQ: {
      conf.timestamps = libremidi::timestamp_mode::AudioFrame;

      // Null when the ALSA backend is not compiled in. reconnect() refuses
      // such a device before we get here; if that check is ever bypassed, skip
      // the tuning rather than abort — the generic configuration is still a
      // valid one to hand to libremidi, which reports the failure itself.
      if(auto ptr = get_if<libremidi::alsa_seq::input_configuration>(&api_conf))
        ptr->client_name = "ossia score";
      break;
    }
    case libremidi::API::JACK_MIDI: {
      conf.timestamps = libremidi::timestamp_mode::AudioFrame;
      break;
    }
    case libremidi::API::PIPEWIRE: {
      conf.timestamps = libremidi::timestamp_mode::AudioFrame;
      break;
    }
    case libremidi::API::PIPEWIRE_UMP: {
      conf.timestamps = libremidi::timestamp_mode::AudioFrame;
      break;
    }
    case libremidi::API::KEYBOARD: {
      auto ptr = get_if<libremidi::kbd_input_configuration>(&api_conf);
      if(!ptr || !self) // keyboard backend not compiled in; see the ALSA case above
        break;
      ptr->set_input_scancode_callbacks = [self](auto keypress, auto keyrelease) {
        self->m_kbdfilter = new MidiKeyboardEventFilter{keypress, keyrelease};
#if !defined(__APPLE__)
        qApp->installEventFilter(self->m_kbdfilter);
#endif
      };
      break;
    }
    default:
      break;
  }
  return std::make_pair(conf, api_conf);
}

std::pair<libremidi::output_configuration, libremidi::output_api_configuration>
makeOutputConfiguration(MIDIDevice* self, MIDISpecificSettings& set)
{
  libremidi::output_configuration conf;
  auto api_conf = libremidi::midi_out_configuration_for(set.handle.api);
  libremidi::midi_any::for_output_configuration([&](auto& conf) {
    if constexpr(requires { conf.client_name; })
      conf.client_name = "ossia score";
  }, api_conf);
  return std::make_pair(conf, api_conf);
}

ossia::net::midi::midi_protocol_configuration
makeProtocolConfiguration(const MIDISpecificSettings& set)
{
  ossia::net::midi::midi_protocol_configuration conf;
  conf.device_name = set.handle.display_name;
  conf.velocity_zero_is_note_off = set.velocityZeroIsNoteOff;
  conf.controllers = set.controllers;
  return conf;
}

Device::DeviceKinds MIDIDevice::kinds() const noexcept
{
  const auto& set
      = settings().deviceSpecificSettings.value<Protocols::MIDISpecificSettings>();
  switch(set.io)
  {
    case MIDISpecificSettings::IO::In:
      return Device::DeviceKind::MidiIn;
    case MIDISpecificSettings::IO::Out:
      return Device::DeviceKind::MidiOut;
    default:
      return {};
  }
}

bool MIDIDevice::reconnect()
{
  disconnect();

  libremidi::observer obs{{}, libremidi::observer_configuration_for(getCurrentAPI())};

  MIDISpecificSettings set
      = settings().deviceSpecificSettings.value<MIDISpecificSettings>();

  m_capas.canSerialize = !set.createWholeTree;

  // A document can name a MIDI API this machine does not have -- an ALSA
  // sequencer device opened on macOS, on Windows, or on a Linux build made
  // without ALSA. Refuse the device, with a diagnostic, and let the rest of the
  // document load: that is score's existing, non-fatal "device could not
  // connect" state, the same one an unplugged interface or a busy OSC port
  // produces.
  //
  // Deliberately not a fallback to a dummy/null backend: a MIDI device is an
  // I/O endpoint bound to a named external port, so a silent stand-in would
  // make the document look like it works while every note goes nowhere, and it
  // would rewrite the document's API on the next save. A missing backend must
  // degrade visibly.
  if(!midiApiAvailable(set.handle.api))
  {
    // get_api_display_name() is empty for a backend that is not compiled in --
    // the very case we are reporting -- so fall back to the enumerator name.
    auto apiName = libremidi::get_api_display_name(set.handle.api);
    if(apiName.empty())
      apiName = magic_enum::enum_name(set.handle.api);
    qWarning() << "MIDI device" << settings().name << "asks for the"
               << QString::fromUtf8(apiName.data(), apiName.size())
               << "API, which this build of score does not have. The device is "
                  "left disconnected; the rest of the document is unaffected. "
                  "Re-point it at one of the available MIDI APIs in the device "
                  "settings.";
    return false;
  }

  try
  {
    std::unique_ptr<ossia::net::midi::midi_protocol> proto;

    // 1. Handle matching the port_information with a real device if it makes sense
    if(!locateDevice(obs, set))
      return false;

    // 2. Create the device
    if(set.io == MIDISpecificSettings::IO::In)
    {
      auto [conf, api_conf] = makeInputConfiguration(this, set);
      proto = std::make_unique<ossia::net::midi::midi_protocol>(
          m_ctx, makeProtocolConfiguration(set), conf, api_conf);
    }
    else
    {
      auto [conf, api_conf] = makeOutputConfiguration(this, set);
      proto = std::make_unique<ossia::net::midi::midi_protocol>(
          m_ctx, makeProtocolConfiguration(set), conf, api_conf);
    }

    auto& p = *proto;

    auto dev = std::make_unique<ossia::net::midi::midi_device>(
        settings().name.toStdString(), std::move(proto));

    bool res = p.set_info(
        ossia::net::midi::midi_info{
            static_cast<ossia::net::midi::midi_info::Type>(set.io), set.handle,
            set.virtualPort});
    if(!res)
      return false;
    if(set.createWholeTree)
      dev->create_full_tree();
    m_dev = std::move(dev);
    deviceChanged(nullptr, m_dev.get());
  }
  catch(std::exception& e)
  {
    qDebug() << e.what();
  }

  return connected();
}

void MIDIDevice::disconnect()
{
  if(m_kbdfilter)
  {
    delete m_kbdfilter;
    m_kbdfilter = nullptr;
  }

  if(connected())
  {
    removeListening_impl(m_dev->get_root_node(), State::Address{m_settings.name, {}});
  }

  m_callbacks.clear();
  // The listeners of deviceChanged read the old device (the execution collects
  // from it the addresses its ports may hold): it is destroyed afterwards.
  auto old = std::move(m_dev);
  deviceChanged(old.get(), nullptr);
  old.reset();
}

QMimeData* MIDIDevice::mimeData() const
{
  auto mimeData = new QMimeData;

  State::Message mess;
  mess.address.address.device = m_settings.name;

  Mime<State::MessageList>::Serializer s{*mimeData};
  s.serialize({mess});
  return mimeData;
}

Device::Node MIDIDevice::refresh()
{
  Device::Node device_node{settings(), nullptr};

  if(!connected())
  {
    return device_node;
  }
  else
  {
    const auto& children = m_dev->get_root_node().children();
    device_node.reserve(children.size());
    for(const auto& node : children)
    {
      device_node.push_back(Device::ToDeviceExplorer(*node.get()));
    }
  }

  device_node.get<Device::DeviceSettings>().name = settings().name;
  return device_node;
}

bool MIDIDevice::isLearning() const
{
  auto& proto = static_cast<ossia::net::midi::midi_protocol&>(m_dev->get_protocol());
  return proto.learning();
}

void MIDIDevice::setLearning(bool b)
{
  if(!m_dev)
    return;
  auto& proto = static_cast<ossia::net::midi::midi_protocol&>(m_dev->get_protocol());
  auto& dev = *m_dev;
  if(b)
  {
    dev.on_node_created.connect<&DeviceInterface::nodeCreated>((DeviceInterface*)this);
    dev.on_node_removing.connect<&DeviceInterface::nodeRemoving>((DeviceInterface*)this);
    dev.on_node_renamed.connect<&DeviceInterface::nodeRenamed>((DeviceInterface*)this);
    dev.on_parameter_created.connect<&DeviceInterface::addressCreated>(
        (DeviceInterface*)this);
    dev.on_attribute_modified.connect<&DeviceInterface::addressUpdated>(
        (DeviceInterface*)this);
  }
  else
  {
    dev.on_node_created.disconnect<&DeviceInterface::nodeCreated>(
        (DeviceInterface*)this);
    dev.on_node_removing.disconnect<&DeviceInterface::nodeRemoving>(
        (DeviceInterface*)this);
    dev.on_node_renamed.disconnect<&DeviceInterface::nodeRenamed>(
        (DeviceInterface*)this);
    dev.on_parameter_created.disconnect<&DeviceInterface::addressCreated>(
        (DeviceInterface*)this);
    dev.on_attribute_modified.disconnect<&DeviceInterface::addressUpdated>(
        (DeviceInterface*)this);
  }

  proto.set_learning(b);
}
}
