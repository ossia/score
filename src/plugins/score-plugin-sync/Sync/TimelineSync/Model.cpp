#include "Model.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortSerialization.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>

#include <score/model/path/PathSerialization.hpp>

#include <ossia/network/value/value_conversion.hpp>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Sync::TimelineSync::Model)

namespace Sync::TimelineSync
{
namespace
{
std::unique_ptr<Process::ValueInlet> makeEndpoint(QObject* parent)
{
  return std::make_unique<Process::ValueInlet>("Endpoint", Id<Process::Port>(0), parent);
}
std::unique_ptr<Process::ControlInlet> makeRole(QObject* parent)
{
  return std::make_unique<Process::ComboBox>(
      std::vector<std::pair<QString, ossia::value>>{
          {QObject::tr("Follow"), int(Role::Follow)},
          {QObject::tr("Lead"), int(Role::Lead)},
          {QObject::tr("Peer"), int(Role::Peer)}},
      int(Role::Follow), QObject::tr("Role"), Id<Process::Port>(1), parent);
}
}

Model::Model(const TimeVal& duration, const Id<Process::ProcessModel>& id, QObject* parent)
    : Process::ProcessModel{duration, id, Metadata<ObjectKey_k, ProcessModel>::get(), parent}
    , endpoint{makeEndpoint(this)}
    , roleControl{makeRole(this)}
{
  metadata().setInstanceName(*this);
  init();
}

Model::~Model() { }

void Model::init()
{
  m_inlets.push_back(endpoint.get());
  m_inlets.push_back(roleControl.get());
}

State::Address Model::endpointAddress() const
{
  return endpoint->address().address;
}

void Model::setEndpointAddress(const State::Address& a)
{
  endpoint->setAddress(State::AddressAccessor{a});
}

void Model::setClockProcess(const Path<Process::ProcessModel>& p)
{
  if(m_clockProcess == p)
    return;
  m_clockProcess = p;
  clockProcessChanged(p);
}

Role Model::role() const
{
  switch(ossia::convert<int>(roleControl->value()))
  {
    case int(Role::Lead):
      return Role::Lead;
    case int(Role::Peer):
      return Role::Peer;
    default:
      return Role::Follow;
  }
}

ossia::sync::binding_role bindingRole(Role r) noexcept
{
  switch(r)
  {
    case Role::Lead:
      return ossia::sync::binding_role::lead;
    case Role::Peer:
      return ossia::sync::binding_role::peer;
    default:
      return ossia::sync::binding_role::follow;
  }
}
double Model::offset() const
{
  return followSettings().offset;
}
}

template <>
void DataStreamReader::read(const Sync::TimelineSync::Model& proc)
{
  m_stream << *proc.endpoint << *proc.roleControl << proc.m_clockProcess;
  insertDelimiter();
}

template <>
void DataStreamWriter::write(Sync::TimelineSync::Model& proc)
{
  proc.endpoint = Process::load_value_inlet(*this, &proc);
  proc.roleControl = Process::load_control_inlet(*this, &proc);
  m_stream >> proc.m_clockProcess;
  checkDelimiter();
}

template <>
void JSONReader::read(const Sync::TimelineSync::Model& proc)
{
  obj["Endpoint"] = *proc.endpoint;
  obj["Role"] = *proc.roleControl;
  if(proc.m_clockProcess.valid())
    obj["ClockProcess"] = proc.m_clockProcess;
}

template <>
void JSONWriter::write(Sync::TimelineSync::Model& proc)
{
  {
    JSONWriter w{obj["Endpoint"]};
    proc.endpoint = Process::load_value_inlet(w, &proc);
  }
  {
    JSONWriter w{obj["Role"]};
    proc.roleControl = Process::load_control_inlet(w, &proc);
  }
  if(auto p = obj.tryGet("ClockProcess"))
    proc.m_clockProcess <<= *p;
}
