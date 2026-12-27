#include "LaneTargets.hpp"

#include <Process/Scene/SceneHolder.hpp>

#include <score/tools/Bind.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/math.hpp>

#include <Messages/MessagesView.hpp>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Messages::LaneTargets)

namespace Messages
{
const Process::SceneSettings*
launchedScenes(const State::AddressAccessor& addr, const score::DocumentContext& ctx)
{
  const auto* holder
      = dynamic_cast<Process::SceneHolder*>(Process::launchedHolder(addr.address, ctx));
  return holder ? holder->heldScenes() : nullptr;
}

LaneTargets::LaneTargets(
    const ProcessModel& model, const score::DocumentContext& ctx, QObject* parent)
    : QObject{parent}
    , m_model{model}
    , m_context{ctx}
{
  con(model, &ProcessModel::lanesChanged, this, &LaneTargets::refresh);
  if(auto* tree = ctx.findPlugin<LocalTree::ScriptableTreeBase>())
    connect(
        tree, &LocalTree::ScriptableTreeBase::referencesChanged, this,
        [this, model = QPointer<const ProcessModel>{&model}](QObject* referrer) {
      if(model && (!referrer || referrer == model.data()))
        refresh();
    });
  refresh();
}

LaneTargets::~LaneTargets() = default;

void LaneTargets::refresh()
{
  m_holders = std::make_unique<QObject>();
  std::vector<const QObject*> watched;
  m_targets.clear();
  m_targets.reserve(m_model.lanes().size());
  for(const auto& lane : m_model.lanes())
  {
    const auto& address = lane.address.address;
    auto& t = m_targets.emplace_back();
    t.status = LocalTree::addressStatus(address, m_context);
    t.holder = Process::launchedHolder(address, m_context);
    if(!t.holder || ossia::contains(watched, t.holder.data()))
      continue;
    watched.push_back(t.holder);
    dynamic_cast<Process::SceneHolder*>(t.holder.data())
        ->onHeldScenesChanged(*m_holders, [this] {
      readScenes();
      changed();
    });
  }
  readScenes();
  changed();
}

void LaneTargets::readScenes()
{
  for(auto& t : m_targets)
  {
    t.scenes.reset();
    if(auto* holder = dynamic_cast<Process::SceneHolder*>(t.holder.data()))
      if(const auto* scenes = holder->heldScenes())
        t.scenes = *scenes;
  }
}

bool LaneTargets::isMissing(int lane) const noexcept
{
  if(!ossia::valid_index(lane, m_targets))
    return false;
  const auto& t = m_targets[lane];
  return t.status != LocalTree::AddressStatus::Found || (t.holder && !t.scenes);
}

QString LaneTargets::problem(int lane) const
{
  if(!isMissing(lane))
    return {};
  const auto status = m_targets[lane].status;
  return status != LocalTree::AddressStatus::Found
             ? LocalTree::describe(status)
             : tr("The interval has no scenes");
}

const Process::Scene*
LaneTargets::scene(int lane, const ossia::value& v) const noexcept
{
  if(!ossia::valid_index(lane, m_targets) || !m_targets[lane].scenes)
    return nullptr;
  return m_targets[lane].scenes->find(v);
}

bool LaneTargets::isMissing(int lane, const ossia::value& v) const noexcept
{
  return isMissing(lane)
         || (ossia::valid_index(lane, m_targets) && m_targets[lane].scenes
             && !scene(lane, v));
}

QString LaneTargets::problem(int lane, const ossia::value& v) const
{
  if(auto text = problem(lane); !text.isEmpty() || !isMissing(lane, v))
    return text;
  return tr("The interval has no such scene");
}
}
