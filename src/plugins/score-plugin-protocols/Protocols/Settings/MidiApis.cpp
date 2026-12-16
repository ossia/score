#include <Protocols/Settings/MidiApis.hpp>

#include <algorithm>

namespace Protocols::Settings
{
std::vector<libremidi::API> selectableMidiApis()
{
  std::vector<libremidi::API> apis;
  for(auto api : libremidi::available_apis())
  {
    switch(api)
    {
      case libremidi::API::KEYBOARD:
      case libremidi::API::NETWORK:
      case libremidi::API::RAW_IO:
      case libremidi::API::DUMMY:
        break;
      default:
        apis.push_back(api);
        break;
    }
  }
  if(apis.empty())
    apis.push_back(libremidi::API::DUMMY);
  return apis;
}

QString midiApiName(libremidi::API api)
{
  const auto name = libremidi::get_api_display_name(api);
  return QString::fromUtf8(name.data(), static_cast<qsizetype>(name.size()));
}

QStringList midiApiNames()
{
  QStringList names;
  for(auto api : selectableMidiApis())
    names.push_back(midiApiName(api));
  return names;
}

static libremidi::API legacyMidiApi(const QString& name)
{
  if(name == QLatin1String("MME"))
    return libremidi::API::WINDOWS_MM;
  if(name == QLatin1String("UWP"))
    return libremidi::API::WINDOWS_UWP;
  if(name == QLatin1String("CoreMidi"))
    return libremidi::API::COREMIDI;
  if(name == QLatin1String("Emscripten"))
    return libremidi::API::WEBMIDI;
  return libremidi::API::UNSPECIFIED;
}

libremidi::API midiApiFromName(const QString& name)
{
  const auto apis = selectableMidiApis();
  const auto legacy = legacyMidiApi(name);
  for(auto api : apis)
    if(api == legacy || midiApiName(api) == name)
      return api;

  const auto def = libremidi::midi1::default_api();
  if(std::find(apis.begin(), apis.end(), def) != apis.end())
    return def;
  return apis.front();
}
}
