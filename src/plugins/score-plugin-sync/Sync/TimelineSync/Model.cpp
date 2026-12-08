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
std::vector<std::unique_ptr<Process::ControlInlet>> makeFollowControls(QObject* parent)
{
  std::vector<std::unique_ptr<Process::ControlInlet>> c;
  int id = 2;
  auto next = [&] { return Id<Process::Port>(id++); };
  c.push_back(std::make_unique<Process::FloatSpinBox>(
      -86400.f, 86400.f, 0.f, QObject::tr("Offset (s)"), next(), parent));
  c.push_back(std::make_unique<Process::ComboBox>(
      std::vector<std::pair<QString, ossia::value>>{
          {QObject::tr("Position and speed"), 0},
          {QObject::tr("Speed"), 1},
          {QObject::tr("Position"), 2}},
      0, QObject::tr("Drive mode"), next(), parent));
  c.push_back(std::make_unique<Process::ComboBox>(
      std::vector<std::pair<QString, ossia::value>>{
          {QObject::tr("Stall"), 0}, {QObject::tr("Zero"), 1}, {QObject::tr("Keep speed"), 2}},
      0, QObject::tr("If no clock"), next(), parent));
  c.push_back(std::make_unique<Process::FloatKnob>(
      0.001f, 10.f, 1.f, QObject::tr("Jump threshold"), next(), parent));
  c.push_back(std::make_unique<Process::FloatKnob>(
      0.f, 10.f, 0.1f, QObject::tr("Max correction"), next(), parent));
  c.push_back(std::make_unique<Process::FloatKnob>(
      0.001f, 100.f, 1.f, QObject::tr("Time constant"), next(), parent));
  c.push_back(std::make_unique<Process::FloatKnob>(
      0.f, 1.f, 0.95f, QObject::tr("Smoothing"), next(), parent));
  c.push_back(std::make_unique<Process::FloatKnob>(
      0.f, 10.f, 2.f, QObject::tr("Dead reckoning"), next(), parent));
  c.push_back(std::make_unique<Process::FloatKnob>(
      0.01f, 2.f, 0.1f, QObject::tr("Estimation window"), next(), parent));
  c.push_back(std::make_unique<Process::FloatKnob>(
      0.f, 1.f, 0.8f, QObject::tr("Filter strength"), next(), parent));
  c.push_back(std::make_unique<Process::Toggle>(false, QObject::tr("Jam sync"), next(), parent));
  return c;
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
    , followControls{makeFollowControls(this)}
{
  metadata().setInstanceName(*this);
  init();
}

Model::~Model() { }

void Model::init()
{
  m_inlets.push_back(endpoint.get());
  m_inlets.push_back(roleControl.get());
  for(auto& c : followControls)
    m_inlets.push_back(c.get());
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
ossia::sync::follow_options Model::followOptions() const
{
  using ts = ossia::sync::timecode_synchronizer;
  auto v = [this](int i) { return followControls[i]->value(); };
  auto f = [&](int i) { return ossia::convert<double>(v(i)); };
  ossia::sync::follow_options o;
  o.offset = f(0);
  o.sync.mode = ts::sync_mode(ossia::convert<int>(v(1)));
  o.sync.if_no_sync = ts::no_sync(ossia::convert<int>(v(2)));
  o.sync.jump_threshold = f(3);
  o.sync.max_speed_correction = f(4);
  o.sync.correction_time_constant = f(5);
  o.sync.smoothing = f(6);
  o.sync.dead_reckoning_timeout = f(7);
  o.sync.estimation_window = f(8);
  o.sync.filter_strength = f(9);
  o.sync.jam_sync = ossia::convert<bool>(v(10));
  return o;
}
}

template <>
void DataStreamReader::read(const Sync::TimelineSync::Model& proc)
{
  m_stream << *proc.endpoint << *proc.roleControl << proc.m_clockProcess
           << int32_t(proc.followControls.size());
  for(auto& c : proc.followControls)
    m_stream << *c;
  insertDelimiter();
}

template <>
void DataStreamWriter::write(Sync::TimelineSync::Model& proc)
{
  proc.endpoint = Process::load_value_inlet(*this, &proc);
  proc.roleControl = Process::load_control_inlet(*this, &proc);
  m_stream >> proc.m_clockProcess;
  int32_t n{};
  m_stream >> n;
  proc.followControls.clear();
  for(int32_t i = 0; i < n; i++)
    proc.followControls.push_back(Process::load_control_inlet(*this, &proc));
  checkDelimiter();
}

template <>
void JSONReader::read(const Sync::TimelineSync::Model& proc)
{
  obj["Endpoint"] = *proc.endpoint;
  obj["Role"] = *proc.roleControl;
  if(proc.m_clockProcess.valid())
    obj["ClockProcess"] = proc.m_clockProcess;
  stream.Key("Follow");
  stream.StartArray();
  for(auto& c : proc.followControls)
    readFrom(*c);
  stream.EndArray();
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
  proc.followControls.clear();
  if(auto f = obj.tryGet("Follow"); f && f->obj.IsArray())
  {
    for(const auto& c : f->toArray())
    {
      JSONWriter w{c};
      proc.followControls.push_back(Process::load_control_inlet(w, &proc));
    }
  }
  if(proc.followControls.empty())
    proc.followControls = Sync::TimelineSync::makeFollowControls(&proc);
}
