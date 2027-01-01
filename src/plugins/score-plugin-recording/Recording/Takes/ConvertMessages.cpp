#include "ConvertMessages.hpp"

#include <Process/Commands/Properties.hpp>
#include <Process/LayerPresenter.hpp>
#include <Process/ProcessContext.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <Automation/AutomationModel.hpp>
#include <Automation/Commands/InitAutomation.hpp>
#include <Curve/CurveModel.hpp>
#include <Curve/Segment/CurveSegmentModel.hpp>
#include <Curve/Settings/CurveSettingsModel.hpp>
#include <Messages/MessagesCommands.hpp>
#include <Messages/MessagesPresenter.hpp>
#include <Messages/MessagesView.hpp>
#include <Recording/Commands/PlaceTakes.hpp>
#include <Recording/Takes/PlaceAddressTakes.hpp>
#include <Recording/Takes/RecordedValues.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/MessageBox.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/flicks.hpp>
#include <ossia/network/common/destination_qualifiers.hpp>

#include <QApplication>
#include <QMenu>

#include <algorithm>

namespace Recording
{
namespace
{
//! Where a process reads its content from, and whether it plays, given to what
//! replaces it
void sameSettings(
    Scenario::Command::Macro& macro, const Process::ProcessModel& from,
    const Process::ProcessModel& to, TimeVal offset, bool muted = false)
{
  const auto state = muted ? Process::NodeState::Muted : from.nodeState();
  if(state != to.nodeState())
    macro.submit(new Process::SetNodeState{to, state});
  if(offset != to.startOffset())
    macro.submit(new Process::SetStartOffset{to, offset});
  if(from.loopDuration() != to.loopDuration())
    macro.submit(new Process::SetLoopDuration{to, from.loopDuration()});
  if(from.loops() != to.loops())
    macro.submit(new Process::SetLoop{to, from.loops()});
}
}

namespace
{
//! What a curve as long as the interval has of the messages
struct CurveSpan
{
  int64_t start{}; //!< The date of the messages where the curve starts
  int64_t end{};
  bool withEnd{}; //!< What is at the end itself is sent

  static CurveSpan of(const Messages::ProcessModel& process) noexcept
  {
    const int64_t length = process.duration().impl;
    const int64_t offset = process.startOffset().impl;
    const int64_t loop = process.loopDuration().impl;
    const bool wraps = process.loops() && loop <= length;
    const int64_t played = wraps ? loop : length;
    // The same dates as long as what plays fits
    if(offset + played <= length)
      return {0, length, !wraps};
    return {offset, offset + played, !wraps};
  }
  bool has(int64_t date) const noexcept
  {
    return date >= start && (withEnd ? date <= end : date < end);
  }
};

struct LaneCurves
{
  std::vector<RecordedCurve> curves;
  std::vector<int64_t> converted; //!< Places in messages()
  int leftBefore{}, leftAfter{};  //!< Those which do not play
  QString problem;
};

LaneCurves curvesOf(
    const Messages::ProcessModel& process, const Messages::Lane& lane, CurveSpan span,
    const CurveOptions& options)
{
  LaneCurves r;
  const auto& all = process.messages();
  std::vector<ValueTake::Event> events;
  std::optional<int64_t> before;
  bool playsAfter = false;
  for(int64_t i = 0; i < std::ssize(all); i++)
  {
    const auto& m = all[i];
    if(m.lane != lane.id)
      continue;
    if(m.date.impl < span.start)
    {
      r.leftBefore++;
      before = i;
    }
    else if(span.has(m.date.impl))
    {
      r.converted.push_back(i);
      events.push_back({m.date.impl - span.start, m.value});
    }
    else
    {
      r.leftAfter++;
      playsAfter |= process.isPlayed(m.date);
    }
  }
  if(before && (events.empty() || events.front().date > 0))
  {
    r.leftBefore--;
    r.converted.insert(r.converted.begin(), *before);
    events.insert(events.begin(), {0, all[*before].value});
  }
  if(playsAfter && r.leftBefore > 0)
  {
    r.problem = QObject::tr("it has messages before what plays, and others that play after the "
                            "end of the interval, where a curve ends");
    return r;
  }
  if(events.empty())
  {
    r.problem = QObject::tr("none of its messages plays in the length of the interval");
    return r;
  }

  const int components = numericComponents(events);
  if(components <= 0
     || (components > 1 && !lane.address.qualifiers.get().accessors.empty()))
  {
    r.problem = QObject::tr("a curve cannot have its values");
    return r;
  }
  const auto counts = numberCounts(events);
  r.curves.reserve(components);
  for(int c = 0; c < components; c++)
  {
    auto curve
        = curveOf(events, counts, c, 0, process.duration().impl, options);
    if(!curve)
    {
      r.problem = QObject::tr("a curve cannot have its values");
      return r;
    }
    r.curves.push_back(std::move(*curve));
  }
  return r;
}
}

ConvertedMessages messagesToAutomations(
    Scenario::Command::Macro& macro, const Scenario::IntervalModel& box,
    const Messages::ProcessModel& process, std::span<const int32_t> lanes,
    CurveOptions curves)
{
  const auto span = CurveSpan::of(process);
  ConvertedMessages result;
  std::vector<int32_t> emptied, muted;
  std::vector<int64_t> converted;
  {
    std::vector<State::Address> addresses;
    addresses.reserve(lanes.size());
    for(const int32_t id : lanes)
      if(const auto* lane = process.lane(id))
        addresses.push_back(lane->address.address);
    macro.keepValuesAround(box, addresses);
  }
  const auto keeps = [&](const Messages::Lane& lane, const QString& why) {
    result.kept.push_back(
        QObject::tr("%1: %2").arg(lane.address.toString_unsafe(), why));
  };
  for(const int32_t id : lanes)
  {
    const auto* lane = process.lane(id);
    if(!lane || lane->kind == Messages::Kind::Event)
      continue;
    auto made = curvesOf(process, *lane, span, curves);
    if(!made.problem.isEmpty())
    {
      keeps(*lane, made.problem);
      continue;
    }

    std::vector<Automation::ProcessModel*> automations;
    for(std::size_t c = 0; c < made.curves.size(); c++)
    {
      auto* proc = macro.createProcessInNewSlot(
          box, Metadata<ConcreteKey_k, Automation::ProcessModel>::get(), {},
          freeNodePosition(box, process.position()));
      if(!proc)
        break;
      auto& automation = *safe_cast<Automation::ProcessModel*>(proc);
      auto to = lane->address;
      if(made.curves.size() > 1)
        to = State::AddressAccessor{
            to.address, {uint8_t(c)}, to.qualifiers.get().unit};
      auto& curve = made.curves[c];
      macro.submit(new Automation::InitAutomation{
          automation, std::move(to), curve.min, curve.max, std::move(curve.segments)});
      sameSettings(
          macro, process, automation, TimeVal{process.startOffset().impl - span.start},
          lane->muted);
      automations.push_back(&automation);
    }
    if(automations.size() != made.curves.size())
    {
      for(const auto* a : automations)
        macro.removeProcess(box, a->id());
      continue;
    }
    result.any = true;
    const int left = made.leftBefore + made.leftAfter;
    if(left == 0)
    {
      emptied.push_back(id);
      continue;
    }
    converted.insert(converted.end(), made.converted.begin(), made.converted.end());
    // It would send the last of them when the interval starts
    if(made.leftBefore && !lane->muted)
      muted.push_back(id);
    keeps(
        *lane,
        made.leftBefore
            ? QObject::tr("%n message(s) which do not play stay, muted", nullptr, left)
            : QObject::tr("%n message(s) after the end of the curve stay", nullptr, left));
  }
  if(!result.any)
    return result;
  if(emptied.size() == process.lanes().size())
  {
    macro.removeProcess(box, process.id());
    return result;
  }
  std::ranges::sort(converted);
  auto change = Messages::setMuted(process, muted, true);
  change.removed = Messages::removeMessages(process, converted).removed;
  if(!change.empty())
    macro.submit(new Messages::EditMessages{process, std::move(change)});
  if(!emptied.empty())
    macro.submit(
        new Messages::EditMessages{process, Messages::removeLanes(process, emptied)});
  return result;
}

Messages::DatedMessages messagesOf(const Automation::ProcessModel& automation, double rate)
{
  Messages::DatedMessages r;
  const double length = double(automation.duration().impl);
  if(!(length > 0.) || automation.address().address.path.isEmpty())
    return r;
  const double min = automation.min(), range = automation.max() - min;
  const double step
      = double(ossia::flicks_per_second<int64_t>) / std::max(rate, 1e-3) / length;

  // Where a loop ends nothing is sent
  const int64_t last = automation.duration().impl - automation.loops();

  const auto send = [&](double x, double y) {
    const TimeVal date{std::clamp<int64_t>(std::llround(x * length), 0, last)};
    const ossia::value value{float(min + range * y)};
    if(!r.empty() && r.back().date == date)
    {
      r.back().message.value = value;
      if(r.size() > 1 && r[r.size() - 2].message.value == value)
        r.pop_back();
    }
    else if(r.empty() || r.back().message.value != value)
      r.push_back({date, State::Message{automation.address(), value}, {}});
  };

  for(const auto* segment : automation.curve().sortedSegments())
  {
    const auto from = segment->start(), to = segment->end();
    send(from.x(), from.y());
    for(double k = std::floor(from.x() / step) + 1.; k * step < to.x(); k++)
      send(k * step, segment->valueAt(k * step));
    send(to.x(), to.y());
  }
  return r;
}

bool canBeMessages(const Automation::ProcessModel& automation) noexcept
{
  return !automation.address().address.path.isEmpty() && !automation.tween()
         && automation.outlet->cables().empty();
}

Messages::ProcessModel* automationToMessages(
    Scenario::Command::Macro& macro, const Scenario::IntervalModel& box,
    const Automation::ProcessModel& automation, double rate)
{
  if(!canBeMessages(automation))
    return nullptr;
  const auto messages = messagesOf(automation, rate);
  if(messages.empty())
    return nullptr;
  auto* proc = macro.createProcessInNewSlot(
      box, Metadata<ConcreteKey_k, Messages::ProcessModel>::get(), {},
      automation.position());
  if(!proc)
    return nullptr;
  auto& to = *safe_cast<Messages::ProcessModel*>(proc);
  macro.submit(new Messages::EditMessages{to, Messages::addMessages(to, messages)});
  sameSettings(macro, automation, to, automation.startOffset());
  macro.removeProcess(box, automation.id());
  return &to;
}

void addConvertEntries(QMenu& menu, QPointF scenePos, const Process::LayerContext& ctx)
{
  const auto& process = ctx.presenter.model();
  const QPointer<Scenario::IntervalModel> box
      = qobject_cast<Scenario::IntervalModel*>(process.parent());
  if(!box)
    return;
  const auto& doc = ctx.context;

  if(const QPointer automation = qobject_cast<const Automation::ProcessModel*>(&process))
  {
    auto* act = menu.addAction(QObject::tr("Convert to messages"), &menu, [=, &doc] {
      if(!box || !automation)
        return;
      Scenario::Command::Macro m{new ConvertMessages, doc};
      if(automationToMessages(m, *box, *automation))
        m.commit();
    });
    act->setEnabled(canBeMessages(*automation));
    score::setHelp(
        act, QObject::tr("Replaces the automation by the values it sends to its address. "
                         "Not for a tween, which starts from the value of the moment, nor "
                         "for an automation with cables."));
    return;
  }

  auto* presenter = dynamic_cast<Messages::Presenter*>(&ctx.presenter);
  if(!presenter)
    return;
  const QPointer messages = &presenter->model();
  const auto convert = [=, &doc](std::vector<int32_t> lanes) {
    if(!box || !messages)
      return;
    Scenario::Command::Macro m{new ConvertMessages, doc};
    const auto r = messagesToAutomations(
        m, *box, *messages, lanes,
        CurveOptions::from(doc.app.settings<Curve::Settings::Model>()));
    if(r)
      m.commit();
    if(!r.kept.empty())
      score::information(
          qApp->activeWindow(), QObject::tr("Convert to automations"),
          (r ? QObject::tr("Not everything is in the curves:")
             : QObject::tr("The messages are kept:"))
              + "\n\n" + r.kept.join('\n'));
  };

  menu.addSeparator();
  const auto& view = presenter->view();
  if(const auto lane = view.laneAt(view.mapFromScene(scenePos)))
  {
    const auto& l = messages->lanes()[*lane];
    auto* act = menu.addAction(
        QObject::tr("Convert to automations: %1").arg(l.address.toString_unsafe()), &menu,
        [convert, id = l.id] { convert({id}); });
    act->setEnabled(l.kind == Messages::Kind::State);
    score::setHelp(
        act, QObject::tr("Replaces the messages of this address by a curve for each "
                         "number of its values, drawn as the Recording settings say. A "
                         "curve starts with the interval: the first value is then sent "
                         "from there, and not from the date of its message. The "
                         "messages which do not play stay."));
  }
  if(messages->lanes().size() > 1)
  {
    auto* act = menu.addAction(
        QObject::tr("Convert all to automations"), &menu, [convert, messages] {
      if(!messages)
        return;
      std::vector<int32_t> lanes;
      lanes.reserve(messages->lanes().size());
      for(const auto& l : messages->lanes())
        lanes.push_back(l.id);
      convert(std::move(lanes));
    });
    score::setHelp(
        act, QObject::tr("Replaces the messages of the addresses that hold numbers by "
                         "curves; the others stay. The first value of each is then sent from "
                         "the start of the interval."));
  }
}
}
