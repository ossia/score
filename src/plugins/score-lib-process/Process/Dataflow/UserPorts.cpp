#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortFactory.hpp>
#include <Process/Dataflow/UserPorts.hpp>

#include <score/application/ApplicationContext.hpp>

namespace Process
{
UserPorts::~UserPorts() = default;

std::vector<UserPorts::NewPort> UserPorts::newPorts(bool input) const
{
  std::vector<NewPort> res;
  for(const auto type :
      {PortType::Audio, PortType::Midi, PortType::Message, PortType::Texture,
       PortType::Geometry})
    if(canAdd(input, type))
      res.push_back(
          {portTypeKey(type), [this, input, type] { return makeAdd(input, type, {}); }});
  return res;
}

bool UserPorts::setPropagates(const Outlet&, bool, const score::DocumentContext&) const
{
  return false;
}

QString UserPorts::whyKept(const Port&) const
{
  return {};
}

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

Port* makePort(
    bool input, PortType type, const QString& name, Id<Port> id, QObject* parent)
{
  switch(type)
  {
    case PortType::Audio:
      return input ? static_cast<Port*>(new AudioInlet{name, id, parent})
                   : new AudioOutlet{name, id, parent};
    case PortType::Midi:
      return input ? static_cast<Port*>(new MidiInlet{name, id, parent})
                   : new MidiOutlet{name, id, parent};
    case PortType::Message:
      return input ? static_cast<Port*>(new ValueInlet{name, id, parent})
                   : new ValueOutlet{name, id, parent};
    default:
      break;
  }
  for(auto& factory : score::AppContext().interfaces<PortFactoryList>())
    if(auto port = factory.makePort(input, type, name, id, parent))
      return port;
  return nullptr;
}
}
