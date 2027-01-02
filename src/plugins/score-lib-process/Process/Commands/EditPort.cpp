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

static AddressUse useOf(const Port& port)
{
  auto inlet = qobject_cast<const Inlet*>(&port);
  return inlet ? inlet->addressUse() : AddressUse::On;
}

static void restoreUse(Port& port, AddressUse use)
{
  if(auto inlet = qobject_cast<Inlet*>(&port))
    inlet->setAddressUse(use);
}

ChangePortSettings::ChangePortSettings(
    const Process::Port& p, Device::FullAddressAccessorSettings addr)
    : m_model{p}
    , m_old{p.settings()}
    , m_new{std::move(addr)}
    , m_use{useOf(p)}
{
  m_new.address = settled(p, std::move(m_new.address));
}

ChangePortAddress::ChangePortAddress(const Port& port, State::AddressAccessor address)
    : m_port{port}
    , m_old{port.address()}
    , m_new{settled(port, std::move(address))}
    , m_use{useOf(port)}
{
}

void ChangePortAddress::update(const Port& port, State::AddressAccessor address)
{
  m_new = settled(port, std::move(address));
}

void ChangePortAddress::undo(const score::DocumentContext& ctx) const
{
  auto& port = m_port.find(ctx);
  port.setAddress(m_old);
  restoreUse(port, m_use);
}

void ChangePortAddress::redo(const score::DocumentContext& ctx) const
{
  m_port.find(ctx).setAddress(m_new);
}

void ChangePortAddress::serializeImpl(DataStreamInput& s) const
{
  s << m_port << m_old << m_new << m_use;
}

void ChangePortAddress::deserializeImpl(DataStreamOutput& s)
{
  s >> m_port >> m_old >> m_new >> m_use;
}

SetAddressEnabled::SetAddressEnabled(const Inlet& inlet, bool enabled)
    : SetAddressEnabled{inlet, enabled ? AddressUse::On : AddressUse::Off}
{
}

SetAddressEnabled::SetAddressEnabled(const Inlet& inlet, AddressUse use)
    : m_inlet{inlet}
    , m_old{inlet.addressUse()}
    , m_new{use}
{
}

void SetAddressEnabled::undo(const score::DocumentContext& ctx) const
{
  m_inlet.find(ctx).setAddressUse(m_old);
}

void SetAddressEnabled::redo(const score::DocumentContext& ctx) const
{
  m_inlet.find(ctx).setAddressUse(m_new);
}

void SetAddressEnabled::serializeImpl(DataStreamInput& s) const
{
  s << m_inlet << m_old << m_new;
}

void SetAddressEnabled::deserializeImpl(DataStreamOutput& s)
{
  s >> m_inlet >> m_old >> m_new;
}

void ChangePortSettings::undo(const score::DocumentContext& ctx) const
{
  auto& m = m_model.find(ctx);
  m.setSettings(m_old);
  restoreUse(m, m_use);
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
  s >> m_model >> m_old >> m_new >> m_use;
}

SetSceneFollow::SetSceneFollow(const Inlet& inlet, std::optional<SceneFollow> follow)
    : m_inlet{inlet}
{
  if(auto f = inlet.savedSceneFollow())
    m_old = *f;
  update(inlet, std::move(follow));
}

SetSceneFollow::~SetSceneFollow() = default;

void SetSceneFollow::update(const Inlet&, std::optional<SceneFollow> follow)
{
  m_new = std::move(follow);
  if(!m_new)
    return;
  auto& values = m_new->values;
  for(auto it = values.begin(); it != values.end();)
    it = canFollowScenes(it->second) ? std::next(it) : values.erase(it);
  if(m_new->otherwise && !canFollowScenes(*m_new->otherwise))
    m_new->otherwise.reset();
}

void SetSceneFollow::undo(const score::DocumentContext& ctx) const
{
  m_inlet.find(ctx).setSceneFollow(m_old);
}

void SetSceneFollow::redo(const score::DocumentContext& ctx) const
{
  m_inlet.find(ctx).setSceneFollow(m_new);
}

void SetSceneFollow::serializeImpl(DataStreamInput& s) const
{
  s << m_inlet << m_old << m_new;
}

void SetSceneFollow::deserializeImpl(DataStreamOutput& s)
{
  s >> m_inlet >> m_old >> m_new;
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
