#include <Process/Commands/EditPort.hpp>
#include <Process/Dataflow/Port.hpp>

#include <LocalTree/ScriptableReference.hpp>

#include <score/document/DocumentContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/path/PathSerialization.hpp>

#include <core/document/Document.hpp>
namespace Process
{

static State::AddressAccessor settled(const Port& port, State::AddressAccessor address)
{
  if(auto doc = score::IDocument::try_documentFromObject(port))
    LocalTree::settle(address, doc->context());
  return address;
}

ChangePortSettings::ChangePortSettings(
    const Process::Port& p, Device::FullAddressAccessorSettings addr)
    : m_model{p}
    , m_old{p.settings()}
    , m_new{std::move(addr)}
{
  m_new.address = settled(p, std::move(m_new.address));
}

ChangePortAddress::ChangePortAddress(const Port& port, State::AddressAccessor address)
    : PropertyCommand_T{port, settled(port, std::move(address))}
{
}

void ChangePortSettings::undo(const score::DocumentContext& ctx) const
{
  auto& m = m_model.find(ctx);
  m.setSettings(m_old);
}

void ChangePortSettings::redo(const score::DocumentContext& ctx) const
{
  auto& m = m_model.find(ctx);
  m.setSettings(m_new);
}

void ChangePortSettings::serializeImpl(DataStreamInput& s) const
{
  s << m_model << m_old << m_new << m_use;
}

void ChangePortSettings::deserializeImpl(DataStreamOutput& s)
{
  s >> m_model >> m_old >> m_new;
}

SetUpmix::SetUpmix(const Process::AudioOutlet& p, int mode, int channels)
    : m_model{p}
    , m_oldMode{p.upmixMode()}
    , m_oldChannels{p.upmixChannels()}
    , m_newMode{mode}
    , m_newChannels{channels}
{
}

void SetUpmix::undo(const score::DocumentContext& ctx) const
{
  m_model.find(ctx).setUpmix(m_oldMode, m_oldChannels);
}

void SetUpmix::redo(const score::DocumentContext& ctx) const
{
  m_model.find(ctx).setUpmix(m_newMode, m_newChannels);
}

void SetUpmix::serializeImpl(DataStreamInput& s) const
{
  s << m_model << m_oldMode << m_oldChannels << m_newMode << m_newChannels;
}

void SetUpmix::deserializeImpl(DataStreamOutput& s)
{
  s >> m_model >> m_oldMode >> m_oldChannels >> m_newMode >> m_newChannels;
}
}
