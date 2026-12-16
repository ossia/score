#pragma once
#include <libremidi/api.hpp>

#include <QString>
#include <QStringList>

#include <vector>

namespace Protocols::Settings
{
std::vector<libremidi::API> selectableMidiApis();
QString midiApiName(libremidi::API api);
QStringList midiApiNames();
libremidi::API midiApiFromName(const QString& name);
}
