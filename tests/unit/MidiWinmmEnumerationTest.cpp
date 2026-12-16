// The MIDI device browser on Windows Multimedia lists every MIDI port the OS
// has, once each, under the name the OS gives it.
//
// The ports are read independently with midiInGetDevCapsW and
// midiOutGetDevCapsW. The browser's groups (Hardware, Software, Network) each
// hold an observer restricted to one transport; a port that more than one of
// them admits is offered several times.
//
// A port the browser offers also has to be one the device can open: the
// device locates its port again with a default observer, so a port the
// browser lists but a default observer does not is offered and then refused.

#include <Device/Protocol/DeviceSettings.hpp>
#include <Device/Protocol/ProtocolFactoryInterface.hpp>
#include <Device/Protocol/ProtocolList.hpp>

#include <Protocols/MIDI/MIDIProtocolFactory.hpp>
#include <Protocols/MIDI/MIDISpecificSettings.hpp>
#include <Protocols/MIDIUtils.hpp>
#include <Protocols/Settings/Model.hpp>

#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/DeviceList.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>

#include <core/document/Document.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>

#include <catch2/catch_all.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>

#include <optional>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#include <mmsystem.h>
#endif

namespace
{
struct Listed
{
  QString group;
  Protocols::MIDISpecificSettings midi;
};

#if defined(_WIN32)
std::string utf8(const wchar_t* s)
{
  const int n = WideCharToMultiByte(CP_UTF8, 0, s, -1, nullptr, 0, nullptr, nullptr);
  if(n <= 1)
    return {};
  std::string ret(n - 1, '\0');
  WideCharToMultiByte(CP_UTF8, 0, s, -1, ret.data(), n, nullptr, nullptr);
  return ret;
}

std::vector<std::string> os_inputs()
{
  std::vector<std::string> ret;
  const UINT n = midiInGetNumDevs();
  for(UINT i = 0; i < n; i++)
  {
    MIDIINCAPSW caps{};
    REQUIRE(midiInGetDevCapsW(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR);
    ret.push_back(utf8(caps.szPname));
  }
  return ret;
}

std::vector<std::string> os_outputs()
{
  std::vector<std::string> ret;
  const UINT n = midiOutGetNumDevs();
  for(UINT i = 0; i < n; i++)
  {
    MIDIOUTCAPSW caps{};
    REQUIRE(midiOutGetDevCapsW(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR);
    ret.push_back(utf8(caps.szPname));
  }
  return ret;
}
#endif

std::vector<Listed>
browse(const Device::ProtocolFactory& factory, const score::DocumentContext& ctx)
{
  std::vector<Listed> listed;
  const auto record = [&](const QString& group, const Device::DeviceSettings& s) {
    if(auto midi = s.deviceSpecificSettings.value<Protocols::MIDISpecificSettings>();
       midi.handle.api == libremidi::API::WINDOWS_MM)
      listed.push_back({group, midi});
  };

  auto enumerators = factory.getEnumerators(ctx);
  for(auto& [group, e] : enumerators)
  {
    QObject::connect(
        e, &Device::DeviceEnumerator::deviceAdded, e,
        [&record, group](const QString&, const Device::DeviceSettings& s) {
      record(group, s);
    });
    e->enumerate([&record, group](const QString&, const Device::DeviceSettings& s) {
      record(group, s);
    });
  }

  QElapsedTimer t;
  t.start();
  while(t.elapsed() < 1000)
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

  for(auto& [group, e] : enumerators)
    delete e;
  return listed;
}

void check_listed_once(
    const char* direction, const std::vector<std::string>& os,
    const std::vector<Listed>& listed)
{
  for(std::size_t i = 0; i < os.size(); i++)
  {
    QStringList groups;
    for(auto& l : listed)
    {
      if(l.midi.handle.port != i)
        continue;
      groups.push_back(l.group);
      CHECK(l.midi.handle.port_name == os[i]);
    }
    INFO(direction << " " << i << " '" << os[i] << "' listed under: "
                   << groups.join(", ").toStdString());
    CHECK(groups.size() == 1);
  }

  for(auto& l : listed)
  {
    INFO(direction << " listed port " << l.midi.handle.port << " '"
                   << l.midi.handle.port_name << "' that the OS does not have");
    CHECK(l.midi.handle.port < os.size());
  }
}
}

TEST_CASE(
    "the MIDI device browser lists each Windows Multimedia port once, as the OS "
    "names it",
    "[unit][midi][protocols]")
{
#if !defined(_WIN32)
  SKIP("Windows Multimedia is only on Windows");
#else
  const auto inputs = os_inputs();
  const auto outputs = os_outputs();
  if(inputs.empty() && outputs.empty())
    SKIP("this machine has no Windows Multimedia MIDI port");

  std::vector<Listed> listed_in, listed_out;
  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto& settings = ctx.settings<Protocols::Settings::Model>();
    const QString previous = settings.getMidiAPI();
    settings.setMidiAPI("MME");
    REQUIRE(Protocols::getCurrentAPI() == libremidi::API::WINDOWS_MM);

    score::Document* doc = score::test::new_document(ctx);
    REQUIRE(doc != nullptr);

    auto& protocols = ctx.interfaces<Device::ProtocolFactoryList>();
    auto in = protocols.get(Protocols::MIDIInputProtocolFactory::static_concreteKey());
    auto out = protocols.get(Protocols::MIDIOutputProtocolFactory::static_concreteKey());
    REQUIRE(in);
    REQUIRE(out);

    listed_in = browse(*in, doc->context());
    listed_out = browse(*out, doc->context());

    settings.setMidiAPI(previous);
  });

  check_listed_once("input", inputs, listed_in);
  check_listed_once("output", outputs, listed_out);
#endif
}

TEST_CASE(
    "a software synthesizer the MIDI device browser lists connects when added",
    "[unit][midi][protocols]")
{
#if !defined(_WIN32)
  SKIP("Windows Multimedia is only on Windows");
#else
  std::optional<UINT> synth;
  for(UINT i = 0, n = midiOutGetNumDevs(); i < n && !synth; i++)
  {
    MIDIOUTCAPSW caps{};
    if(midiOutGetDevCapsW(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR
       && caps.wTechnology == MOD_SWSYNTH)
      synth = i;
  }
  if(!synth)
    SKIP("this machine has no Windows Multimedia software synthesizer");

  bool listed = false;
  bool present = false;
  bool connected = false;
  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    auto& settings = ctx.settings<Protocols::Settings::Model>();
    const QString previous = settings.getMidiAPI();
    settings.setMidiAPI("MME");

    score::Document* doc = score::test::new_document(ctx);
    REQUIRE(doc != nullptr);

    auto& protocols = ctx.interfaces<Device::ProtocolFactoryList>();
    auto out = protocols.get(Protocols::MIDIOutputProtocolFactory::static_concreteKey());
    REQUIRE(out);

    Device::DeviceSettings set;
    for(auto& l : browse(*out, doc->context()))
    {
      if(l.midi.handle.port == *synth)
      {
        listed = true;
        set.name = QStringLiteral("Synth");
        set.protocol = out->concreteKey();
        set.deviceSpecificSettings = QVariant::fromValue(l.midi);
        break;
      }
    }

    if(listed)
    {
      auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
      CommandDispatcher<>{doc->context().commandStack}.submit(
          new Explorer::Command::LoadDevice{plug, set});
      QCoreApplication::processEvents();
      for(auto& dev : plug.list().devices())
      {
        if(dev->settings().name == set.name)
        {
          present = true;
          connected = dev->connected();
        }
      }
    }

    settings.setMidiAPI(previous);
  });

  REQUIRE(listed);
  CHECK(present);
  CHECK(connected);
#endif
}
