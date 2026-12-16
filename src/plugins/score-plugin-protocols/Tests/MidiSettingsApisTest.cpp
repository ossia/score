#include <Protocols/Settings/MidiApis.hpp>

#include <libremidi/libremidi.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>

using namespace Protocols::Settings;

namespace
{
QStringList expectedNames()
{
  QStringList names;
  for(auto api : libremidi::available_apis())
  {
    if(!libremidi::is_midi1(api))
      continue;
    if(api == libremidi::API::KEYBOARD || api == libremidi::API::NETWORK
       || api == libremidi::API::RAW_IO || api == libremidi::API::DUMMY)
      continue;
    const auto n = libremidi::get_api_display_name(api);
    names.push_back(QString::fromUtf8(n.data(), n.size()));
  }
  if(names.empty())
    names.push_back(QStringLiteral("Dummy"));
  return names;
}

bool isAvailable(libremidi::API api)
{
  const auto apis = libremidi::available_apis();
  return std::find(apis.begin(), apis.end(), api) != apis.end();
}

void checkFallback(const QString& saved)
{
  INFO("saved setting: " << saved.toStdString());
  const auto api = midiApiFromName(saved);
  CHECK(isAvailable(api));
  CHECK(midiApiNames().contains(midiApiName(api)));
  if(isAvailable(libremidi::midi1::default_api()))
    CHECK(api == libremidi::midi1::default_api());
}
}

TEST_CASE("MIDI API settings list exactly the available APIs", "[protocols][midi]")
{
  const auto names = midiApiNames();
  INFO("listed: " << names.join(", ").toStdString());
  INFO("expected: " << expectedNames().join(", ").toStdString());
  CHECK(names == expectedNames());

  for(const auto& name : names)
  {
    const auto api = midiApiFromName(name);
    CHECK(isAvailable(api));
    CHECK(midiApiName(api) == name);
  }
}

TEST_CASE("MIDI API settings fall back from unavailable APIs", "[protocols][midi]")
{
  if(!isAvailable(libremidi::API::WINDOWS_UWP))
  {
    checkFallback(QStringLiteral("UWP"));
    checkFallback(QStringLiteral("Windows UWP"));
  }
  if(!isAvailable(libremidi::API::JACK_MIDI))
    checkFallback(QStringLiteral("JACK"));
  if(!isAvailable(libremidi::API::COREMIDI))
    checkFallback(QStringLiteral("CoreMidi"));
  if(!isAvailable(libremidi::API::WINDOWS_MM))
    checkFallback(QStringLiteral("MME"));
  if(!isAvailable(libremidi::API::ALSA_SEQ))
    checkFallback(QStringLiteral("ALSA (sequencer)"));
  checkFallback(QStringLiteral("Computer keyboard"));
  checkFallback(QStringLiteral("Not a MIDI API"));
  checkFallback(QString{});
}
