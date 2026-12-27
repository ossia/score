#include "ClipInspector.hpp"

#include <Scenario/Inspector/Interval/SpeedSlider.hpp>

#include <Clips/Inspector/ClipsInspector.hpp>
#include <Clips/Track/TrackClip.hpp>

#include <score/tools/Bind.hpp>

#include <QSpinBox>
#include <QTimer>

namespace Clips
{
namespace
{
class TrackClipInspector final : public ClipsInspector<TrackClip>
{
public:
  TrackClipInspector(Clips clips, const score::DocumentContext& ctx, QWidget* parent)
      : ClipsInspector{std::move(clips), ctx, parent}
  {
    setObjectName("Clip");
    addSection(tr("Content"));
    timeRow<Command::MoveClips>(
        tr("Start"), tr("Where the clip is on the track. Several clips move together."),
        0, [](const Placement& p) { return p.start; },
        [](Placement& p, TimeVal t) { p.start = t; });
    addContentRows();

    m_layer = row(
        tr("Layer"), new SharedSpinBox<QSpinBox>{-9999, 9999, this},
        tr("Clips of a higher layer are drawn, and their images composed, above"));
    m_layer->onEdited(context(), this, [this](int v) {
      change<Command::SetClipsLayer>([=](Placement& p) { p.layer = v; });
    });

    addMuteButton(tr("Mute\nThe clip is not played"));

    // One edit changes them all.
    m_changed = new QTimer{this};
    m_changed->setSingleShot(true);
    connect(m_changed, &QTimer::timeout, this, [this] { showClip(); });
    if(m_clips.size() == 1)
    {
      auto speed = new Scenario::SpeedWidget{true, true, this};
      speed->setInterval(first()->content());
      m_lay->addRow(tr("Speed"), speed);
    }

    for(const auto& clip : m_clips)
      connect(
          clip, &TrackClip::placementChanged, m_changed, qOverload<>(&QTimer::start));
    showClip();
    updateAreaLayout(m_sections);
  }

private:
  void show(const Placement& p) override
  {
    m_layer->setShared(p.layer, same([](const Placement& p) { return p.layer; }));
  }

  SharedSpinBox<QSpinBox>* m_layer{};
  QTimer* m_changed{};
};
}

QWidget* ClipInspectorFactory::make(
    const InspectedObjects& objects, const score::DocumentContext& ctx,
    QWidget* parent) const
{
  return new TrackClipInspector{clipsIn<TrackClip>(objects), ctx, parent};
}

bool ClipInspectorFactory::matches(const InspectedObjects& objects) const
{
  return !objects.empty() && ossia::all_of(objects, [](const auto obj) {
    return qobject_cast<const TrackClip*>(obj);
  });
}
}
