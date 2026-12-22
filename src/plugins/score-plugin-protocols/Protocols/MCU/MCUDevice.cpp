// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "MCUDevice.hpp"
#include "MCUFader.hpp"

#include <State/MessageListSerialization.hpp>

#include <Device/Protocol/DeviceSettings.hpp>

#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <Protocols/MCU/MCUSpecificSettings.hpp>
#include <Protocols/MIDIDevices/MidiDeviceDatabase.hpp>
#include <Protocols/MIDIDevices/MidiDeviceProtocol.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/serialization/MimeVisitor.hpp>

#include <ossia/network/base/device.hpp>
#include <ossia/network/context.hpp>
#include <ossia/network/generic/generic_device.hpp>
#include <ossia/protocols/midi/midi.hpp>

#include <boost/algorithm/string/trim.hpp>

#include <QDebug>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMainWindow>
#include <QMimeData>
#include <QTimer>

#include <RemoteControl/RemoteControlProvider.hpp>

#include <array>
#include <cmath>
#include <memory>
#include <stdexcept>
// clang-format off
#include <libremidi/libremidi.hpp>
#include <libremidi/backends.hpp>
#include <libremidi/configurations.hpp>
#include <libremidi/protocols/remote_control.hpp>

// clang-format on

namespace Protocols
{
class mcu_protocol
    : public QObject
    , public ossia::net::protocol_base
{
public:
  using Protocol = libremidi::remote_control_protocol;
  using Processor = libremidi::remote_control_client_processor;
  using Device = Protocol::device_type;

  static bool matchesModel(const libremidi::port_information& port, std::string_view model)
  {
    auto matches = [model](std::string_view name) { return name.find(model) != name.npos; };
    return matches(port.device_name) || matches(port.port_name)
           || matches(port.display_name) || matches(port.product);
  }

  const score::DocumentContext& doc;
  mcu_protocol(
      const score::DocumentContext& doc,
      std::shared_ptr<Process::RemoteControlInterface> rc,
      ossia::net::network_context_ptr ctx, libremidi::API api,
      const libremidi::input_port& ip, const libremidi::output_port& op)
      : doc{doc}
      , m_rc{rc}
      , m_context{ctx}
      , m_isBCF{matchesModel(ip, "BCF2000") || matchesModel(op, "BCF2000")}
      , m_hasDisplay{!m_isBCF && !matchesModel(ip, "BCR2000") && !matchesModel(op, "BCR2000")}
  {
    using hint = Process::RemoteControlInterface::ControllerHint;
    m_rings.fill(0xff); // first update must clear even an unassigned ring
    // Init the handles
    m_fader_handles = m_rc->registerControllerGroup((hint)(hint::Fader), 8);
    m_f_handles = m_rc->registerControllerGroup(hint::Button_Function, 8);
    m_rec_handles = m_rc->registerControllerGroup(hint::Button_Rec, 8);
    m_mute_handles = m_rc->registerControllerGroup(hint::Button_Mute, 8);
    m_solo_handles = m_rc->registerControllerGroup(hint::Button_Solo, 8);
    m_select_handles = m_rc->registerControllerGroup(hint::Button_Select, 8);
    libremidi::output_configuration out_conf{};

    m_output = std::make_shared<libremidi::midi_out>(out_conf, api);

    libremidi::rcp_configuration conf{
        .midi_out =
            [this, ctx = m_context](libremidi::message&& msg) {
      boost::asio::post(
          ctx->context, [msg = std::move(msg), o = std::weak_ptr{m_output}]() mutable {
        if(auto out = o.lock())
        {
          out->send_message(std::move(msg));
        }
      });
    },
        .on_connected = [this](Device type) {
          m_rcp->impl.type = type;
          // Some devices discard pre-handshake feedback, including LED rings.
          for(int i = 0; i < Protocol::channel_count; ++i)
            if(m_rings[i] != 0xff)
              sendRing(i);
          if(!m_hasDisplay)
            return;
          if(m_lcd.find_first_not_of(' ') == std::string::npos)
            blank();
          else
            m_rcp->update_lcd(m_lcd);
        },
        .on_command = [this](Protocol::mixer_command cmd, bool pressed) {
          on_command(cmd, pressed);
        },
        .on_control = [this](Protocol::mixer_control ctl, int v) { on_control(ctl, v); },
        .on_fader = [this](uint8_t channel, uint16_t v) { on_fader(channel, v); }};
    m_rcp = std::make_unique<Processor>(std::move(conf));

    libremidi::input_configuration in_conf{};
    in_conf.ignore_sysex = !m_hasDisplay && !m_isBCF;
    // The processor and its handshake state belong to the GUI thread, as do
    // discovery, the LCD buffer and the controls. Stop the input before teardown.
    in_conf.on_message = [this](const libremidi::message& msg) {
      QMetaObject::invokeMethod(
          this, [this, msg] { m_rcp->on_midi(msg); }, Qt::QueuedConnection);
    };
    m_input = std::make_unique<libremidi::midi_in>(in_conf, api);
    if(m_output->open_port(op) != stdx::error{} || m_input->open_port(ip) != stdx::error{})
      throw std::runtime_error{"Cannot open MIDI control surface ports"};

    // Registration can publish a selection immediately. Deliver it once the
    // returned handles are installed, even if the handshake is still pending.
    using Interface = Process::RemoteControlInterface;
    if(m_hasDisplay)
    {
      QObject::connect(
          m_rc.get(), &Interface::controlNameChanged, this,
          &mcu_protocol::on_control_name_changed, Qt::QueuedConnection);
      QObject::connect(
          m_rc.get(), &Interface::transportChanged, this, &mcu_protocol::on_transport_changed);
    }
    // Displayless controllers still have motors and encoder rings.
    QObject::connect(
        m_rc.get(), &Interface::controlValueChanged, this,
        &mcu_protocol::on_control_value_changed, Qt::QueuedConnection);
    QObject::connect(
        m_rc.get(), &Interface::controlIndicatorChanged, this,
        &mcu_protocol::on_indicator_changed, Qt::QueuedConnection);
    m_knob_handles
        = m_rc->registerControllerGroup((hint)(hint::Knob | hint::MapControls), 8);

    if(m_isBCF)
    {
      // The BCF2000 answers the Logic Control query even without an LCD.
      // Don't gate input or feedback on it: other emulations may not answer.
      m_rcp->impl.type = Device::logic_control;
      m_rcp->device_query();
    }
    else if(m_hasDisplay)
    {
      // TouchMCU does not handshake. Keep feedback on MCU (0x14) unless a
      // real surface confirms a different ID. Probe each variant only once.
      m_rcp->device_query();
      probe(300, Device::mackie_control_xt);
      probe(600, Device::logic_control_xt);
      probe(900, Device::logic_control);
    }
  }

  void probe(int delay, Device type)
  {
    QTimer::singleShot(delay, this, [this, type] {
      if(m_rcp->current_state == Processor::waiting_for_query)
        m_rcp->configuration.midi_out(Protocol{type}.device_query());
    });
  }

  ~mcu_protocol()
  {
    m_input.reset();
    auto& remote_controls
        = score::AppContext().interfaces<Process::RemoteControlProviderList>();

    if(!remote_controls.empty())
    {
      remote_controls.begin()->release(this->doc, this->m_rc);
    }
  }

  static constexpr const char blank_lcd_0[] = {" .*^ welcome to ossia score ^*. "};
  void blank()
  {
    m_rcp->update_lcd(m_lcd);

    QTimer::singleShot(
        40, this, [this, i = -int64_t(strlen(blank_lcd_0))] { blank(i); });
  }
  void blank(int i)
  {
    if(m_lcd.find_first_not_of(' ') != std::string::npos)
      return;
    std::string_view txt = blank_lcd_0;
    if(i < 0)
      txt = txt.substr(-i);
    else if(i > (56 - (int64_t)strlen(blank_lcd_0)))
      txt = txt.substr(0, 56 - i);
    m_rcp->update_lcd(txt, std::clamp(i, 0, 56));
    if(i++ < 56)
      QTimer::singleShot(40, this, [this, i] { blank(i); });
  }

  void display(int pos, std::string text)
  {
    boost::algorithm::trim(text);
    if(text.size() > 7)
      text.resize(7);
    text.insert(0, (7 - text.size()) / 2, ' ');
    text.resize(7, ' ');
    m_lcd.replace(pos, 7, text);
    m_rcp->update_lcd(text, pos);
  }

  void on_control_name_changed(
      Process::RemoteControlInterface::ControllerHandle index, QString name)
  {
    const int idx = ossia::index_in_container(m_knob_handles, index);
    if(idx != -1)
      display(idx * 7, name.toStdString());
  }

  void on_control_value_changed(
      Process::RemoteControlInterface::ControllerHandle index, const ossia::value& v)
  {
    // Fader handles are separate from the process bank. No motor target is
    // produced until a provider (e.g. the mixer) publishes one on that handle.
    const int channel = ossia::index_in_container(m_fader_handles, index);
    if(channel >= 0)
    {
      if(auto* value = v.target<float>())
        if(auto target = m_faders[channel].feedback(*value))
          m_rcp->fader(channel, *target);
      return;
    }
    if(!m_hasDisplay)
      return;
    const int idx = ossia::index_in_container(m_knob_handles, index);
    if(idx == -1)
      return;
    if(v.get_type() == ossia::val_type::IMPULSE)
      display(idx * 7 + 56, "Bang");
    else
      display(idx * 7 + 56, v.valid() ? ossia::convert<std::string>(v) : std::string{});
  }

  void sendRing(int idx)
  {
    m_rcp->vpot(idx, false, Protocol::led_ring_mode::mode_0, m_rings[idx]);
  }

  void on_indicator_changed(
      Process::RemoteControlInterface::ControllerHandle handle, double value,
      double low, double high)
  {
    const int idx = ossia::index_in_container(m_knob_handles, handle);
    if(idx < 0)
      return;
    // Single LED: 1..11 is the arc, 0 turns the ring off.
    uint8_t led = 0;
    if(ossia::safe_isfinite(value) && ossia::safe_isfinite(low)
       && ossia::safe_isfinite(high) && low < high)
    {
      const double fraction = (std::clamp(value, low, high) - low) / (high - low);
      if(ossia::safe_isfinite(fraction))
        led = 1 + std::lround(10. * fraction);
    }
    if(m_rings[idx] != led)
    {
      m_rings[idx] = led;
      sendRing(idx);
    }
  }

  void on_transport_changed(ossia::time_value t, double b, double q, double s, double ss)
  {
    if(m_lastTime == t.impl)
      return;
    m_lastTime = t.impl;
    const double one_hour_in_ms = 3600 * 1000;
    const double one_minute_in_ms = 60000;
    const double one_second_in_ms = 1000;
    int64_t ms = t.impl / ossia::flicks_per_millisecond<double>;
    int64_t hours = ms / one_hour_in_ms;
    ms -= hours * one_hour_in_ms;
    int64_t minutes = ms / one_minute_in_ms;
    ms -= minutes * one_minute_in_ms;
    int64_t seconds = ms / one_second_in_ms;
    ms -= seconds * one_second_in_ms;

    this->m_rcp->update_timecode(hours, minutes, seconds, ms);
  }

  void on_command(libremidi::remote_control_protocol::mixer_command cmd, bool pressed)
  {
    auto act = pressed ? Process::RemoteControlInterface::ControllerAction::Press
                       : Process::RemoteControlInterface::ControllerAction::Release;
    using rcp = libremidi::remote_control_protocol::mixer_command;
    switch(cmd)
    {
      case rcp::vpot_click_0:
      case rcp::vpot_click_1:
      case rcp::vpot_click_2:
      case rcp::vpot_click_3:
      case rcp::vpot_click_4:
      case rcp::vpot_click_5:
      case rcp::vpot_click_6:
      case rcp::vpot_click_7:
        if(pressed)
          m_rc->setControl(m_knob_handles[int(cmd) - int(rcp::vpot_click_0)], ossia::impulse{});
        break;

      case rcp::rec_0:
        m_rc->setControl(m_rec_handles[0], pressed);
        break;
      case rcp::rec_1:
        m_rc->setControl(m_rec_handles[1], pressed);
        break;
      case rcp::rec_2:
        m_rc->setControl(m_rec_handles[2], pressed);
        break;
      case rcp::rec_3:
        m_rc->setControl(m_rec_handles[3], pressed);
        break;
      case rcp::rec_4:
        m_rc->setControl(m_rec_handles[4], pressed);
        break;
      case rcp::rec_5:
        m_rc->setControl(m_rec_handles[5], pressed);
        break;
      case rcp::rec_6:
        m_rc->setControl(m_rec_handles[6], pressed);
        break;
      case rcp::rec_7:
        m_rc->setControl(m_rec_handles[7], pressed);
        break;

      case rcp::solo_0:
        m_rc->setControl(m_solo_handles[0], pressed);
        break;
      case rcp::solo_1:
        m_rc->setControl(m_solo_handles[1], pressed);
        break;
      case rcp::solo_2:
        m_rc->setControl(m_solo_handles[2], pressed);
        break;
      case rcp::solo_3:
        m_rc->setControl(m_solo_handles[3], pressed);
        break;
      case rcp::solo_4:
        m_rc->setControl(m_solo_handles[4], pressed);
        break;
      case rcp::solo_5:
        m_rc->setControl(m_solo_handles[5], pressed);
        break;
      case rcp::solo_6:
        m_rc->setControl(m_solo_handles[6], pressed);
        break;
      case rcp::solo_7:
        m_rc->setControl(m_solo_handles[7], pressed);
        break;

      case rcp::mute_0:
        m_rc->setControl(m_mute_handles[0], pressed);
        break;
      case rcp::mute_1:
        m_rc->setControl(m_mute_handles[1], pressed);
        break;
      case rcp::mute_2:
        m_rc->setControl(m_mute_handles[2], pressed);
        break;
      case rcp::mute_3:
        m_rc->setControl(m_mute_handles[3], pressed);
        break;
      case rcp::mute_4:
        m_rc->setControl(m_mute_handles[4], pressed);
        break;
      case rcp::mute_5:
        m_rc->setControl(m_mute_handles[5], pressed);
        break;
      case rcp::mute_6:
        m_rc->setControl(m_mute_handles[6], pressed);
        break;
      case rcp::mute_7:
        m_rc->setControl(m_mute_handles[7], pressed);
        break;

      case rcp::sel_0:
        m_rc->setControl(m_select_handles[0], pressed);
        break;
      case rcp::sel_1:
        m_rc->setControl(m_select_handles[1], pressed);
        break;
      case rcp::sel_2:
        m_rc->setControl(m_select_handles[2], pressed);
        break;
      case rcp::sel_3:
        m_rc->setControl(m_select_handles[3], pressed);
        break;
      case rcp::sel_4:
        m_rc->setControl(m_select_handles[4], pressed);
        break;
      case rcp::sel_5:
        m_rc->setControl(m_select_handles[5], pressed);
        break;
      case rcp::sel_6:
        m_rc->setControl(m_select_handles[6], pressed);
        break;
      case rcp::sel_7:
        m_rc->setControl(m_select_handles[7], pressed);
        break;

      // TODO metering

      case rcp::assign_track:
        break;
      case rcp::assign_send:
        break;
      case rcp::assign_pan:
        break;
      case rcp::assign_plugin:
        break;
      case rcp::assign_eq:
        break;
      case rcp::assign_instrument:
        break;

      case rcp::bank_left:
        m_rc->prevBank(act);
        break;
      case rcp::bank_right:
        m_rc->nextBank(act);
        break;
      case rcp::channel_left:
        m_rc->prevChannel(act);
        break;
      case rcp::channel_right:
        m_rc->nextChannel(act);
        break;
      case rcp::flip:
        break;
      case rcp::global:
        break;

      case rcp::name_value_button:
        break;
      case rcp::smpte_beats_button:
        break;

      case rcp::f1:
        m_rc->setControl(m_f_handles[0], pressed);
        break;
      case rcp::f2:
        m_rc->setControl(m_f_handles[1], pressed);
        break;
      case rcp::f3:
        m_rc->setControl(m_f_handles[2], pressed);
        break;
      case rcp::f4:
        m_rc->setControl(m_f_handles[3], pressed);
        break;
      case rcp::f5:
        m_rc->setControl(m_f_handles[4], pressed);
        break;
      case rcp::f6:
        m_rc->setControl(m_f_handles[5], pressed);
        break;
      case rcp::f7:
        m_rc->setControl(m_f_handles[6], pressed);
        break;
      case rcp::f8:
        m_rc->setControl(m_f_handles[7], pressed);
        break;

      case rcp::midi_tracks:
        break;
      case rcp::inputs:
        break;
      case rcp::audio_tracks:
        break;
      case rcp::audio_instruments:
        break;
      case rcp::aux:
        break;
      case rcp::busses:
        break;
      case rcp::outputs:
        break;
      case rcp::user:
        break;

      case rcp::shift:
        m_shift = pressed;
        break;
      case rcp::option:
        m_option = pressed;
        break;
      case rcp::control:
        m_control = pressed;
        break;
      case rcp::alt:
        m_alt = pressed;
        break;

      case rcp::save:
        m_rc->save(act);
        break;
      case rcp::undo:
        // This can remove the device, hence this surface and the queue that is
        // being read: run it once the input is handled.
        QMetaObject::invokeMethod(
            m_rc.get(), [rc = m_rc.get(), act] { rc->undo(act); }, Qt::QueuedConnection);
        break;
      case rcp::cancel:
        m_rc->cancel(act);
        break;
      case rcp::enter:
        m_rc->enter(act);
        break;

      case rcp::markers:
        break;
      case rcp::nudge:
        break;
      case rcp::cycle:
        break;
      case rcp::drop:
        break;
      case rcp::replace:
        break;
      case rcp::click:
        break;
      case rcp::solo:
        m_rc->solo(act);
        break;

      case rcp::rewind:
        break;
      case rcp::forward:
        break;
      case rcp::stop:
        m_rc->stop(act);
        break;
      case rcp::play:
        m_rc->play(act);
        break;
      case rcp::record:
        m_rc->record(act);
        break;

      case rcp::up:
        m_rc->up(act);
        break;
      case rcp::down:
        m_rc->down(act);
        break;
      case rcp::left:
        m_rc->left(act);
        break;
      case rcp::right:
        m_rc->right(act);
        break;
      case rcp::zoom: {
        if(!pressed)
          break;
        double zoom_amount = m_shift ? -0.5 : 0.5;
        if(m_control)
          zoom_amount /= 10.;
        m_rc->zoom(zoom_amount, 0.);
        break;
      }
      case rcp::scrub:
        m_scrub = pressed;
        break;

      case rcp::user_switch_1:
        break;
      case rcp::user_switch_2:
        break;

      case rcp::fader_touched_0:
      case rcp::fader_touched_1:
      case rcp::fader_touched_2:
      case rcp::fader_touched_3:
      case rcp::fader_touched_4:
      case rcp::fader_touched_5:
      case rcp::fader_touched_6:
      case rcp::fader_touched_7:
      case rcp::fader_touched_master: {
        const int channel = int(cmd) - int(rcp::fader_touched_0);
        if(auto target = m_faders[channel].touch(pressed))
          m_rcp->fader(channel, *target);
        break;
      }

      case rcp::smpte_led:
        break;
      case rcp::beats_led:
        break;
      case rcp::rude_solo_led:
        break;

      case rcp::relay_click:
        break;
    }
  }

  void on_control(libremidi::remote_control_protocol::mixer_control cmd, int v)
  {
    auto knob_to_speed = [](int v) {
      if(v >= 0 && v <= 64)
        return 1.f;
      else
        return -1.f;
    };
    using rcp = libremidi::remote_control_protocol::mixer_control;
    switch(cmd)
    {
      case rcp::vpot_rotation_0:
        m_rc->offsetControl(m_knob_handles[0], knob_to_speed(v));
        break;
      case rcp::vpot_rotation_1:
        m_rc->offsetControl(m_knob_handles[1], knob_to_speed(v));
        break;
      case rcp::vpot_rotation_2:
        m_rc->offsetControl(m_knob_handles[2], knob_to_speed(v));
        break;
      case rcp::vpot_rotation_3:
        m_rc->offsetControl(m_knob_handles[3], knob_to_speed(v));
        break;
      case rcp::vpot_rotation_4:
        m_rc->offsetControl(m_knob_handles[4], knob_to_speed(v));
        break;
      case rcp::vpot_rotation_5:
        m_rc->offsetControl(m_knob_handles[5], knob_to_speed(v));
        break;
      case rcp::vpot_rotation_6:
        m_rc->offsetControl(m_knob_handles[6], knob_to_speed(v));
        break;
      case rcp::vpot_rotation_7:
        m_rc->offsetControl(m_knob_handles[7], knob_to_speed(v));
        break;
      case rcp::external_control:
        // FIXME ??
        break;
      case rcp::jog_wheel: {
        float speed = knob_to_speed(v);
        if(m_control)
          speed /= 10.;

        if(m_scrub)
        {
          m_rc->scrub(speed);
        }
        else
        {
          if(m_shift)
            m_rc->scroll(0., speed);
          else
            m_rc->scroll(speed, 0.);
        }
      }
        break;
        default:
          break;
    }
  }

  void on_fader(uint8_t channel, uint16_t v)
  {
    // The client processor reports a zero-based channel, not a fader enum.
    if(channel >= m_faders.size())
      return;
    const float position = m_faders[channel].moved(v);
    if(channel < m_fader_handles.size())
      m_rc->setControl(m_fader_handles[channel], position);
  }
  std::shared_ptr<Process::RemoteControlInterface> m_rc;
  ossia::net::network_context_ptr m_context;
  std::shared_ptr<libremidi::midi_out> m_output;
  std::unique_ptr<Processor> m_rcp;
  std::unique_ptr<libremidi::midi_in> m_input;
  const bool m_isBCF;
  const bool m_hasDisplay;
  int64_t m_lastTime{-1};

  bool m_shift{};
  bool m_alt{};
  bool m_option{};
  bool m_control{};
  bool m_scrub{};
  std::array<MCUFader, Protocol::channel_count + 1> m_faders{}; // plus master
  std::array<uint8_t, Protocol::channel_count> m_rings{};

  std::vector<Process::RemoteControlInterface::ControllerHandle> m_knob_handles;
  std::string m_lcd = std::string(112, ' ');
  std::vector<Process::RemoteControlInterface::ControllerHandle> m_fader_handles;
  std::vector<Process::RemoteControlInterface::ControllerHandle> m_f_handles;
  std::vector<Process::RemoteControlInterface::ControllerHandle> m_rec_handles;
  std::vector<Process::RemoteControlInterface::ControllerHandle> m_mute_handles;
  std::vector<Process::RemoteControlInterface::ControllerHandle> m_solo_handles;
  std::vector<Process::RemoteControlInterface::ControllerHandle> m_select_handles;

  bool pull(ossia::net::parameter_base&) override { return true; }
  bool push(const ossia::net::parameter_base&, const ossia::value& v) override
  {
    return true;
  }
  bool push_raw(const ossia::net::full_parameter_data&) override { return true; }
  bool observe(ossia::net::parameter_base&, bool) override { return true; }
  bool update(ossia::net::node_base& node_base) override { return true; }
};

MCUDevice::MCUDevice(
    const Device::DeviceSettings& settings, const ossia::net::network_context_ptr& ctx,
    const score::DocumentContext& doc)
    : OwningDeviceInterface{settings}
    , m_ctx{ctx}
    , m_doc{doc}
{
  using namespace ossia;

  const auto set = settings.deviceSpecificSettings.value<MCUSpecificSettings>();
  m_capas.canRefreshTree = true;
  m_capas.canSerialize = false;
  m_capas.hasCallbacks = false;
  m_capas.canRenameNode = false;
  m_capas.canSetProperties = false;
  m_capas.canLearn = true;

  /*
   * The tree is values, but the port under it is a MIDI cable: a level of the
   * tree can be given to a MIDI port and carry the raw stream of the channel
   * it stands for, alongside the controls read out of the same messages.
   * @see ossia::net::midi::midi_stream
   */
  if(set.mode == MCUSpecificSettings::MidiDeviceMap)
    m_capas.nodeKinds = Device::NodeKind::Value | Device::NodeKind::MidiIn
                        | Device::NodeKind::MidiOut;
}

MCUDevice::~MCUDevice() { }

//! The surface drives the controls of the document, not addresses, so this
//! device has no node tree.
std::unique_ptr<ossia::net::protocol_base> MCUDevice::makeMCUProtocol(
    const MCUSpecificSettings& set)
{
  auto& remote_controls
      = this->m_doc.app.interfaces<Process::RemoteControlProviderList>();

  if(remote_controls.empty() || set.input_handle.empty() || set.output_handle.empty())
    return {};

  auto rc = remote_controls.begin()->make(this->m_doc);
  if(!rc)
    return {};

  try
  {
    return std::make_unique<mcu_protocol>(
        this->m_doc, rc, this->m_ctx, set.api, set.input_handle[0], set.output_handle[0]);
  }
  catch(...)
  {
    remote_controls.begin()->release(m_doc, rc);
    throw;
  }
}

//! @see Protocols/MIDIDevices/MidiDeviceProtocol.hpp
std::unique_ptr<ossia::net::protocol_base>
MCUDevice::makeMidiDeviceMapProtocol(const MCUSpecificSettings& set)
{
  if(set.maps.empty())
  {
    qWarning() << "MIDI Controller" << settings().name << "has no device map selected.";
    return {};
  }

  // Likewise on connection: a score naming a description can be opened before
  // the package that carries it is installed, and reconnecting must find it.
  MIDIDevices::Database::instance().refreshIfStale();

  MIDIDevices::ProtocolSettings conf;
  conf.api = set.api;
  if(!set.input_handle.empty())
    conf.input = set.input_handle[0];
  if(!set.output_handle.empty())
    conf.output = set.output_handle[0];

  for(const auto& slot : set.maps)
  {
    if(const auto expanded = MIDIDevices::genericChannel(slot.map))
    {
      conf.generic.push_back({slot.channel, *expanded});
      continue;
    }

    const auto* entry = MIDIDevices::Database::instance().find(slot.map);
    if(!entry)
    {
      // The package is a separate download, so a score can arrive on a machine
      // without it. One missing description does not take the others with it.
      qWarning() << "MIDI Controller" << settings().name << ": the device map"
                 << slot.map
                 << "is not in the library. Install the \"MIDI device maps\" "
                    "package to get it; the rest of the document is unaffected.";
      continue;
    }

    auto map = MIDIDevices::Database::load(*entry);
    if(!map)
    {
      qWarning() << "MIDI Controller" << settings().name
                 << ": nothing could be read from the device map" << slot.map;
      continue;
    }

    conf.devices.push_back({std::move(*map), slot.channel, slot.level});
  }

  if(conf.devices.empty() && conf.generic.empty())
  {
    qWarning() << "MIDI Controller" << settings().name
               << ": none of its device maps could be read.";
    return {};
  }

  return MIDIDevices::makeProtocol(std::move(conf));
}

bool MCUDevice::reconnect()
{
  disconnect();

  try
  {
    MCUSpecificSettings set
        = settings().deviceSpecificSettings.value<MCUSpecificSettings>();

    std::unique_ptr<ossia::net::protocol_base> proto;
    switch(set.mode)
    {
      case MCUSpecificSettings::MidiDeviceMap:
        proto = makeMidiDeviceMapProtocol(set);
        break;
      case MCUSpecificSettings::MCU:
        proto = makeMCUProtocol(set);
        break;
    }

    if(proto)
    {
      m_dev = std::make_unique<ossia::net::generic_device>(
          std::move(proto), settings().name.toStdString());
    }

    deviceChanged(nullptr, m_dev.get());
  }
  catch(std::exception& e)
  {
    // Named and a warning: the usual cause is a missing MIDI port, which is
    // the user's to fix and is not reported anywhere else.
    qWarning() << "MIDI Controller" << settings().name << "could not connect:"
               << e.what();
  }
  catch(...)
  {
    qWarning() << "MIDI Controller" << settings().name << "could not connect.";
  }
  m_capas.canSerialize = false;

  return connected();
}

void MCUDevice::disconnect()
{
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
}
