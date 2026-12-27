#pragma once
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortFactory.hpp>
#include <Process/Dataflow/PortSerialization.hpp>

#include <Explorer/Explorer/DeviceExplorerModel.hpp>

#include <ControlSurface/CommandFactory.hpp>
#include <ControlSurface/Process.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/AggregateCommand.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/plugins/SerializableHelpers.hpp>
#include <score/plugins/SerializableInterface.hpp>
#include <score/serialization/MapSerialization.hpp>
#include <score/tools/IdentifierGeneration.hpp>

namespace ControlSurface
{

class AddControlMacro final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(CommandFactoryName(), AddControlMacro, "Add controls")
};

class AddControl : public score::Command
{
  SCORE_COMMAND_DECL(CommandFactoryName(), AddControl, "Add a control")
public:
  AddControl(
      const score::DocumentContext& ctx, Id<Process::Port> id, const Model& proc,
      const State::Message& p)
      : m_model{proc}
      , m_id{std::move(id)}
      , m_addr{Explorer::makeFullAddressAccessorSettings(p.address, ctx, 0., 1., 0.5)}
  {
    m_addr.value = p.value;
  }

  void undo(const score::DocumentContext& ctx) const override
  {
    auto& proc = m_model.find(ctx);
    proc.removeControl(m_id);
  }

  void redo(const score::DocumentContext& ctx) const override
  {
    auto& proc = m_model.find(ctx);
    proc.addControl(m_id, m_addr);
  }

private:
  void serializeImpl(DataStreamInput& s) const override
  {
    s << m_model << m_id << m_addr;
  }

  void deserializeImpl(DataStreamOutput& s) override { s >> m_model >> m_id >> m_addr; }

  Path<Model> m_model;
  Id<Process::Port> m_id;
  Device::FullAddressAccessorSettings m_addr;
};

class RemoveControl : public score::Command
{
  SCORE_COMMAND_DECL(CommandFactoryName(), RemoveControl, "Remove a control")
public:
  RemoveControl(const Model& proc, const Process::Port& p)
      : m_model{proc}
      , m_id{p.id()}
      , m_addr{proc.outputAddresses().at(p.id().val())}
  {
    DataStreamReader s{&m_data};
    Process::save_port(s, p);
  }

  void undo(const score::DocumentContext& ctx) const override
  {
    auto& proc = m_model.find(ctx);

    auto& cl = ctx.app.components.interfaces<Process::PortFactoryList>();
    Process::Port* ctl = deserialize_interface(cl, DataStreamWriter{m_data}, &proc);

    proc.setupControl(safe_cast<Process::ControlInlet*>(ctl), m_addr);
  }

  void redo(const score::DocumentContext& ctx) const override
  {
    auto& proc = m_model.find(ctx);
    proc.removeControl(m_id);
  }

private:
  void serializeImpl(DataStreamInput& s) const override
  {
    s << m_model << m_id << m_data;
  }

  void deserializeImpl(DataStreamOutput& s) override { s >> m_model >> m_id >> m_data; }

  Path<Model> m_model;
  Id<Process::Port> m_id;
  State::AddressAccessor m_addr;
  QByteArray m_data;
};

class ChangeControlAddresses final : public score::Command
{
  SCORE_COMMAND_DECL(
      CommandFactoryName(), ChangeControlAddresses, "Change the addresses of controls")
public:
  ChangeControlAddresses(const Model& proc, Model::address_map addresses)
      : m_model{proc}
      , m_old{proc.outputAddresses()}
      , m_new{std::move(addresses)}
  {
  }

  void undo(const score::DocumentContext& ctx) const override
  {
    m_model.find(ctx).setOutputAddresses(m_old);
  }

  void redo(const score::DocumentContext& ctx) const override
  {
    m_model.find(ctx).setOutputAddresses(m_new);
  }

private:
  void serializeImpl(DataStreamInput& s) const override
  {
    s << m_model << m_old << m_new;
  }

  void deserializeImpl(DataStreamOutput& s) override { s >> m_model >> m_old >> m_new; }

  Path<Model> m_model;
  Model::address_map m_old, m_new;
};
}
