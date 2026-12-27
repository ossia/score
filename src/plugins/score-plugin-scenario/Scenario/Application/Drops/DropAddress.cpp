#include "DropAddress.hpp"

#include <State/MessageListSerialization.hpp>
#include <State/Relation.hpp>

#include <Device/Address/AddressSettings.hpp>
#include <Device/Node/NodeListMimeSerialization.hpp>

#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortItem.hpp>
#include <Process/ProcessMimeSerialization.hpp>
#include <Process/Scene/Scene.hpp>

#include <Scenario/Application/Drops/DropLayerInInterval.hpp>
#include <Scenario/Commands/Scene/SceneCommands.hpp>
#include <Scenario/Commands/State/SnapshotProcess.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/serialization/MimeVisitor.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/math/safe_math.hpp>
#include <ossia/network/domain/domain.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <QCoreApplication>
#include <QMainWindow>
#include <QMimeData>
#include <QStatusTipEvent>
#include <QTimer>

namespace Scenario
{
//! /1/on/64 and /1/off/64: their value is the velocity, which stays
static bool isNote(const State::Address& a)
{
  const auto& p = a.path;
  if(p.size() < 3)
    return false;
  const auto number = [](const QString& s, int max) {
    bool ok{};
    const int i = s.toInt(&ok);
    return ok && i >= 0 && i <= max;
  };
  const auto& what = p[p.size() - 2];
  return (what == QLatin1String("on") || what == QLatin1String("off"))
         && number(p[p.size() - 1], 127) && number(p[p.size() - 3], 16);
}

static std::optional<State::Relation>
comparison(const State::Address& address, const Device::AddressSettingsCommon& settings)
{
  using ossia::expressions::comparator;
  const State::AddressAccessor acc{address};
  switch(settings.value.get_type())
  {
    case ossia::val_type::BOOL:
      return State::Relation{acc, comparator::EQUAL, ossia::value{true}};
    case ossia::val_type::INT:
    case ossia::val_type::FLOAT:
      break;
    default:
      return std::nullopt;
  }

  double middle = 0.;
  const auto& domain = settings.domain.get();
  const auto min = domain.get_min(), max = domain.get_max();
  if(min.valid() && max.valid())
  {
    const double m = 0.5 * (ossia::convert<double>(min) + ossia::convert<double>(max));
    if(ossia::safe_isfinite(m))
      middle = m;
  }
  if(settings.value.get_type() == ossia::val_type::INT)
    return State::Relation{acc, comparator::GREATER, ossia::value{int(middle)}};
  return State::Relation{acc, comparator::GREATER, ossia::value{float(middle)}};
}

State::Expression
triggerFor(const State::Address& address, const Device::AddressSettingsCommon& settings)
{
  const auto relation
      = isNote(address) ? std::nullopt : comparison(address, settings);
  const auto text = relation ? State::toString(*relation)
                             : State::toString(State::Pulse{address});
  return State::parseExpression("{" + text + "}").value_or(State::Expression{});
}

std::optional<State::Expression> draggedTrigger(const QMimeData& mime)
{
  if(!mime.hasFormat(score::mime::nodelist()))
    return std::nullopt;
  Mime<Device::FreeNodeList>::Deserializer des{mime};
  for(const auto& [address, node] : des.deserialize())
  {
    const auto settings = node.target<Device::AddressSettings>();
    if(!settings || !settings->value.valid() || address.device.isEmpty())
      continue;
    if(auto e = triggerFor(address, *settings); e.hasChildren())
      return e;
  }
  return std::nullopt;
}

bool canDropExpression(const QMimeData& mime)
{
  return mime.hasFormat(score::mime::messagelist());
}

std::optional<State::Expression> droppedExpression(const QMimeData& mime)
{
  if(auto e = draggedTrigger(mime))
    return e;
  Mime<State::MessageList>::Deserializer des{mime};
  const State::MessageList messages = des.deserialize();
  if(messages.empty())
    return std::nullopt;
  return State::parseExpression(
      "{" + State::toString(State::Pulse{messages[0].address.address}) + "}");
}

static State::MessageList draggedMessages(const QMimeData& mime)
{
  Mime<State::MessageList>::Deserializer des{mime};
  State::MessageList res = des.deserialize();
  // Some devices give their name alone
  ossia::remove_erase_if(res, [](const State::Message& m) {
    return m.address.address.path.isEmpty() || !m.value.valid();
  });
  return res;
}

bool canDropInSceneState(const QMimeData& mime)
{
  if(mime.hasFormat(score::mime::messagelist()))
    return !draggedMessages(mime).empty();
  return mime.hasFormat(score::mime::port()) || mime.hasFormat(score::mime::layerdata());
}

bool dropInSceneState(
    const IntervalModel& interval, const Id<Process::Scene>& id, const QMimeData& mime,
    const score::DocumentContext& ctx)
{
  const auto scenes = interval.scenes();
  const auto scene = scenes ? scenes->find(id) : nullptr;
  if(!scene)
    return false;
  if(mime.hasFormat(score::mime::messagelist()))
  {
    const auto added = draggedMessages(mime);
    if(added.empty())
      return false;
    auto messages = scene->messages;
    for(const auto& m : added)
    {
      auto it = ossia::find_if(
          messages, [&](const State::Message& r) { return r.address == m.address; });
      if(it != messages.end())
        it->value = m.value;
      else
        messages.push_back(m);
    }
    CommandDispatcher<>{ctx.commandStack}.submit(
        new Command::SetSceneMessages{interval, id, std::move(messages)});
    return true;
  }

  // The controls that are not published yet become so in the same undo step
  if(mime.hasFormat(score::mime::port()))
  {
    auto item = Dataflow::PortItem::clickedPort;
    auto control
        = item ? qobject_cast<const Process::ControlInlet*>(&item->port()) : nullptr;
    if(!control || score::IDocument::try_documentFromObject(*control) != &ctx.document)
      return false;
    Command::snapshotControlInScene(interval, id, *control, ctx);
    return true;
  }
  if(mime.hasFormat(score::mime::layerdata()))
  {
    const auto processes
        = draggedProcesses(readJson(mime.data(score::mime::layerdata())), ctx);
    if(processes.empty())
      return false;
    Command::snapshotProcessesInScene(interval, id, processes, ctx);
    return true;
  }
  return false;
}

void setSceneTrigger(
    const IntervalModel& interval, const Id<Process::Scene>& id,
    State::Expression trigger)
{
  const auto scenes = interval.scenes();
  const auto scene = scenes ? scenes->find(id) : nullptr;
  if(!scene || (scene->triggerActive && State::identical(scene->trigger, trigger)))
    return;
  const auto& ctx = interval.context();
  const auto name = Process::sceneText(*scenes, id);
  const auto before = scene->trigger;
  CommandDispatcher<>{ctx.commandStack}.submit(
      new Command::SetSceneTrigger{interval, id, trigger});
  showTriggerSet(name, before, trigger, ctx);
}

void showTriggerSet(
    const QString& name, const State::Expression& before, const State::Expression& now,
    const score::DocumentContext& ctx)
{
  auto* win = ctx.app.mainWindow;
  if(!win)
    return;
  // It is shown as rich text
  const auto shown = [](const State::Expression& e) {
    return e.toString().trimmed().toHtmlEscaped();
  };
  const auto scene = name.toHtmlEscaped();
  // Just enabled: it never fires
  const auto isEmpty = [](const State::Expression& e) {
    return !e.hasChildren() || e == State::defaultFalseExpression();
  };
  const auto text
      = !now.hasChildren() ? QObject::tr("%1 has no trigger anymore").arg(scene)
        : isEmpty(now)
            ? QObject::tr("%1 is launched by nothing yet: choose an address").arg(scene)
        : !isEmpty(before)
            ? QObject::tr("%1 is now launched by %2\nIt was by %3")
                  .arg(scene, shown(now), shown(before))
            : QObject::tr("%1 is now launched by %2").arg(scene, shown(now));
  // What is under the mouse tells its own help when the drag ends
  QTimer::singleShot(50, win, [win, text] {
    QStatusTipEvent ev{text};
    QCoreApplication::sendEvent(win, &ev);
  });
}
}
