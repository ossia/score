#include <Protocols/Settings/MidiApis.hpp>
#include <Protocols/Settings/Model.hpp>
namespace Protocols::Settings
{
MidiAPI::operator QStringList() const
{
  return midiApiNames();
}

namespace Parameters
{
SETTINGS_PARAMETER_IMPL(MidiAPI){
    QStringLiteral("Protocols/MidiAPI"), QString{}};

static auto list()
{
  return std::tie(MidiAPI);
}
}

Model::Model(
    const UuidKey<score::SettingsDelegateFactory>& k, QSettings& set,
    const score::ApplicationContext& ctx)
    : score::SettingsDelegateModel{k, nullptr}
{
  score::setupDefaultSettings(set, Parameters::list(), *this);
  m_MidiAPI = midiApiName(midiApiFromName(m_MidiAPI));
}

libremidi::API Model::getMidiApiAsEnum() const noexcept
{
  return midiApiFromName(m_MidiAPI);
}

SCORE_SETTINGS_PARAMETER_CPP(QString, Model, MidiAPI)
}
