#include "ClipInspector.hpp"

#include <Scenario/Commands/TimeSync/TriggerCommandFactory/TriggerCommandFactoryList.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Inspector/TimeSync/TriggerInspectorWidget.hpp>

#include <Clips/Inspector/ClipsInspector.hpp>
#include <Clips/Track/TrackClip.hpp>

#include <score/tools/Bind.hpp>

#include <QSpinBox>
#include <QTimer>

namespace Clips
{
namespace
{
class TrackClipFields final : public ClipFields<TrackClip>
{
public:
  TrackClipFields(Clips clips, const Scenario::IntervalInspectorParts& parts)
      : ClipFields{std::move(clips), parts}
  {
    m_lay = &parts.timing.rows();
    timeRow<Command::MoveClips>(
        tr("Start"), tr("Where the clip is on the track. Several clips move together."),
        0, [](const Placement& p) { return p.start; },
        [](Placement& p, TimeVal t) { p.start = t; });
    addTimingRows();
    if(parts.addIntervalRows)
      parts.addIntervalRows();

    m_layer = row(
        tr("Layer"), new SharedSpinBox<QSpinBox>{-9999, 9999, &m_inspector},
        tr("Clips of a higher layer are drawn, and their images composed, above"));
    m_layer->onEdited(context(), this, [this](int v) {
      change<Command::SetClipsLayer>([=](Placement& p) { p.layer = v; });
    });

    if(m_clips.size() == 1)
    {
      const auto& sync = first()->clip().startTimeSync();
      auto trigger = new Scenario::TriggerInspectorWidget{
          context(),
          context().app.interfaces<Scenario::Command::TriggerCommandFactoryList>(), sync,
          &m_inspector};
      trigger->setObjectName(QStringLiteral("TriggerSection"));
      trigger->updateExpression(sync.expression());
      addTriggerButton(*trigger);
      parts.sections.push_back(trigger);
    }
    addCondition(parts.sections);
    addFades(parts.sections);
    addVolume(parts.sections);
    addMuteButton(tr("Mute\nThe clip is not played"));

    // One edit changes them all.
    m_changed = new QTimer{this};
    m_changed->setSingleShot(true);
    connect(m_changed, &QTimer::timeout, this, [this] { showClip(); });
    for(const auto& clip : m_clips)
      connect(
          clip, &TrackClip::placementChanged, m_changed, qOverload<>(&QTimer::start));
    showClip();
  }

private:
  void show(const Placement& p) override
  {
    m_layer->setShared(p.layer, same([](const Placement& p) { return p.layer; }));
  }

  SharedSpinBox<QSpinBox>* m_layer{};
  QTimer* m_changed{};
};

const TrackClip* trackClipOf(const Scenario::IntervalModel& interval)
{
  const auto clip = qobject_cast<const ClipModel*>(interval.parent());
  return clip ? qobject_cast<const TrackClip*>(clip->parent()) : nullptr;
}
}

QWidget* ClipInspectorFactory::make(
    const InspectedObjects& objects, const score::DocumentContext& ctx,
    QWidget* parent) const
{
  return makeClipsInspector<TrackClipFields>(clipsIn<TrackClip>(objects), ctx, parent);
}

bool ClipInspectorFactory::matches(const InspectedObjects& objects) const
{
  return !objects.empty() && ossia::all_of(objects, [](const auto obj) {
    return qobject_cast<const TrackClip*>(obj);
  });
}

bool ClipInspectorExtension::matches(const Scenario::IntervalModel& interval) const
{
  return trackClipOf(interval);
}

QString ClipInspectorExtension::kind() const
{
  return QObject::tr("Clip");
}

void ClipInspectorExtension::setup(
    const Scenario::IntervalModel& interval,
    const Scenario::IntervalInspectorParts& parts) const
{
  new TrackClipFields{{trackClipOf(interval)}, parts};
}
}
