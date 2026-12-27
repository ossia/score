#include "TriggerMark.hpp"

#include <Process/Style/GridStyle.hpp>
#include <Process/Style/ScenarioStyle.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <LocalTree/ScriptableReference.hpp>

#include <score/document/DocumentContext.hpp>
#include <score/model/Skin.hpp>

#include <QObject>
#include <QPainter>

#include <algorithm>
#include <cmath>

namespace Scenario
{
static std::optional<std::pair<State::Address, LocalTree::AddressStatus>>
missingAddress(const State::Expression& e, const score::DocumentContext& ctx)
{
  std::optional<std::pair<State::Address, LocalTree::AddressStatus>> res;
  LocalTree::forEachAddress(e, [&](const State::AddressAccessor& a) {
    if(res)
      return;
    if(const auto s = LocalTree::addressStatus(a.address, ctx);
       s != LocalTree::AddressStatus::Found)
      res.emplace(a.address, s);
  });
  return res;
}

TriggerLook triggerLook(
    const State::Expression& trigger, Process::TriggerState state,
    const score::DocumentContext& ctx)
{
  if(!trigger.hasChildren())
    return TriggerLook::None;
  switch(state)
  {
    case Process::TriggerState::Armed:
      return TriggerLook::Armed;
    case Process::TriggerState::Fired:
      return TriggerLook::Fired;
    case Process::TriggerState::Broken:
      return TriggerLook::Broken;
    case Process::TriggerState::Idle:
      break;
  }
  return missingAddress(trigger, ctx) ? TriggerLook::Broken : TriggerLook::Set;
}

TriggerLook triggerLook(const IntervalModel& interval, const Process::Scene& scene)
{
  if(!scene.launchedByTrigger())
    return TriggerLook::None;
  const auto& states = interval.triggerStates();
  const auto it = states.find(scene.id.val());
  return triggerLook(
      scene.trigger, it != states.end() ? it->second : Process::TriggerState::Idle,
      interval.context());
}

TriggerLook triggerLook(const IntervalModel& interval)
{
  auto res = TriggerLook::None;
  if(const auto s = interval.scenes())
    for(const auto& scene : s->scenes)
    {
      const auto look = triggerLook(interval, scene);
      if(look == TriggerLook::Fired)
        return look;
      res = std::max(res, look);
    }
  return res;
}

void onTriggerAddressesChanged(
    const score::DocumentContext& ctx, const QObject& receiver,
    std::function<void(const QObject*)> f)
{
  if(auto tree = ctx.findPlugin<LocalTree::ScriptableTreeBase>())
    QObject::connect(
        tree, &LocalTree::ScriptableTreeBase::referencesChanged, &receiver,
        [f = std::move(f)](QObject* o) { f(o); });
}

QString triggerHelp(
    const State::Expression& trigger, TriggerLook look, const score::DocumentContext& ctx)
{
  if(look == TriggerLook::None)
    return {};
  if(trigger == State::defaultFalseExpression())
    return QObject::tr("Trigger: nothing yet, choose an address");
  auto res = QObject::tr("Trigger: %1").arg(trigger.toString());
  if(look == TriggerLook::Broken)
  {
    if(const auto missing = missingAddress(trigger, ctx))
      res += QStringLiteral("\n%1: %2").arg(
          missing->first.toString(), LocalTree::describe(missing->second));
    else
      res += '\n' + QObject::tr("It does not work: one of its addresses is not there");
  }
  return res;
}

void paintTriggerMark(QPainter& p, QPointF center, TriggerLook look)
{
  if(look == TriggerLook::None)
    return;
  const auto& skin = score::Skin::instance();
  const auto& grid = Process::GridStyle::instance();
  const QColor on = Process::Style::instance().EventPending().main.brush.color();

  const double x = std::floor(center.x()) + 0.5, y = std::round(center.y() - 5.5);
  p.save();
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setPen(Qt::NoPen);
  QColor c = on;
  switch(look)
  {
    case TriggerLook::Set:
      c = Process::mix(grid.background, on, 0.6);
      break;
    case TriggerLook::Fired:
      p.setBrush(on);
      p.drawRoundedRect(QRectF{x - 6.5, y - 2., 13., 15.}, 2., 2.);
      c = grid.background;
      break;
    case TriggerLook::Broken:
      c = skin.Warn3.main.brush.color();
      break;
    default:
      break;
  }
  p.setBrush(c);
  p.setRenderHint(QPainter::Antialiasing, false);
  p.fillRect(QRectF{x - 4.5, y, 9., 2.}, c);
  p.fillRect(QRectF{x - 0.5, y, 1., 11.}, c);
  p.setRenderHint(QPainter::Antialiasing, true);
  const QPointF funnel[3]{{x - 3.5, y + 4.}, {x + 3.5, y + 4.}, {x, y + 8.5}};
  p.drawPolygon(funnel, 3);
  if(look == TriggerLook::Broken)
  {
    p.setPen(QPen{grid.background, 3.});
    p.drawLine(QPointF{x - 5., y + 10.}, QPointF{x + 5., y + 1.});
    p.setPen(QPen{c, 1.3});
    p.drawLine(QPointF{x - 5., y + 10.}, QPointF{x + 5., y + 1.});
  }
  p.restore();
}
}
