#include <Process/Dataflow/UserPorts.hpp>

namespace Process
{
QString portTypeKey(PortType type)
{
  switch(type)
  {
    case PortType::Audio:
      return QStringLiteral("Audio");
    case PortType::Midi:
      return QStringLiteral("MIDI");
    case PortType::Message:
      return QStringLiteral("Value");
    case PortType::Texture:
      return QStringLiteral("Texture");
    case PortType::Geometry:
      return QStringLiteral("Geometry");
  }
  return {};
}
}
