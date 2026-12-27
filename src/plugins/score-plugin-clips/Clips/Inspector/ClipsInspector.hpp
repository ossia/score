#pragma once
#include <Process/TimeValueSerialization.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Inspector/Expression/ExpressionSection.hpp>
#include <Scenario/Inspector/Interval/IntervalInspectorParts.hpp>
#include <Scenario/Inspector/Interval/IntervalInspectorWidget.hpp>

#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/Commands/Operations.hpp>
#include <Clips/Inspector/VolumeSpinBox.hpp>
#include <Dataflow/UserPorts.hpp>

#include <Inspector/InspectorHeader.hpp>
#include <Inspector/InspectorLayout.hpp>
#include <Inspector/InspectorWidgetBase.hpp>
#include <Inspector/InspectorWidgetFactoryInterface.hpp>
#include <Inspector/InspectorWidgetList.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/model/Skin.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/InspectorSection.hpp>
#include <score/widgets/LastEdit.hpp>
#include <score/widgets/SetIcons.hpp>
#include <score/widgets/TimeSpinBox.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QCheckBox>
#include <QComboBox>
#include <QPointer>
#include <QHBoxLayout>
#include <QSignalBlocker>
#include <QToolButton>

#include <functional>
#include <limits>
#include <vector>

namespace Clips
{
//! The rows of the check boxes are as high as the others.
constexpr int checkHeight = 22;

//! A number of several objects, for which it is not always the same: then it says
//! so, and the arrows start from the one of the first.
template <typename Box>
class SharedSpinBox final : public Box
{
public:
  using Value = decltype(std::declval<const Box&>().value());
  SharedSpinBox(Value min, Value max, QWidget* parent)
      : Box{parent}
      , m_minimum{min}
  {
    Box::setRange(min, max);
    Box::setKeyboardTracking(false);
  }

  //! What is said of the lowest value
  void setLowestText(const QString& text)
  {
    m_lowest = text;
    Box::setSpecialValueText(text);
  }

  void setShared(Value value, bool same)
  {
    const QSignalBlocker b{this};
    m_first = value;
    Box::setSpecialValueText(same ? m_lowest : QObject::tr("Mixed"));
    Box::setMinimum(same ? m_minimum : m_minimum - 1);
    Box::setValue(same ? value : Box::minimum());
  }

  //! F is given what the user asks for.
  template <typename F>
  void onEdited(const score::DocumentContext& ctx, QObject* receiver, F f)
  {
    auto last = new score::LastEdit{*this, *receiver, ctx};
    QObject::connect(this, &Box::valueChanged, receiver, [=, this](Value v) {
      if(v >= m_minimum)
        last->set(*receiver, [f, v] { f(v); });
    });
  }

  void stepBy(int steps) override
  {
    if(Box::minimum() < m_minimum && Box::value() < m_minimum)
      Box::setValue(std::max<Value>(m_minimum, m_first + steps * Box::singleStep()));
    else
      Box::stepBy(steps);
  }

private:
  QString m_lowest;
  Value m_minimum{};
  Value m_first{};
};

/**
 * @brief The fields of a clip, or of all those which are selected.
 *
 * It shows what they have in common, and changes them all. The sections go in the
 * inspector of the interval of the clip, or in one of their own for several clips.
 */
template <typename Clip>
class ClipFields : public QObject
{
public:
  using Clips = std::vector<QPointer<const Clip>>;

protected:
  using Place = std::decay_t<decltype(std::declval<const Clip&>().placement())>;

  ClipFields(Clips clips, const Scenario::IntervalInspectorParts& parts)
      : QObject{&parts.inspector}
      , m_clips{std::move(clips)}
      , m_context{parts.context}
      , m_inspector{parts.inspector}
      , m_output{parts.output}
  {
  }

  [[nodiscard]] const score::DocumentContext& context() const noexcept
  {
    return m_context;
  }

  //! Null once it is removed
  [[nodiscard]] const Clip* first() const noexcept { return m_clips.front(); }

  template <typename Cmd>
  void change(const std::function<void(Place&)>& f)
  {
    changeEach<Cmd>([&f](Place& p, const ClipModel&) { f(p); });
  }

  template <typename Cmd>
  void changeEach(const std::function<void(Place&, const ClipModel&)>& f)
  {
    if(m_showing)
      return;
    EditBuilder edit{context()};
    for(const auto& clip : m_clips)
    {
      if(!clip)
        continue;
      auto p = clip->placement();
      f(p, clip->clip());
      edit.place(*clip, p);
    }
    if(auto res = edit.finish(); !res.empty())
      CommandDispatcher<>{context().commandStack}.submit(new Cmd{std::move(res)});
    // What was asked for may not be possible
    showClip();
  }

  void showClip()
  {
    m_places.clear();
    m_places.reserve(m_clips.size());
    std::vector<ContentLoop> loops;
    loops.reserve(m_clips.size());
    for(const auto& clip : m_clips)
      if(clip)
      {
        m_places.push_back(clip->placement());
        loops.push_back(clip->clip().loop());
      }
    if(!first())
      return;
    m_showing = true;
    const auto& p = m_places.front();
    m_gain->setShared(
        VolumeSpinBox::toDb(p.settings.gain), same([](const Place& p) { return p.settings.gain; }));
    showChoice(
        m_end, int(p.settings.end), same([](const Place& p) { return p.settings.end; }));
    for(const auto& [box, value] : m_times)
    {
      box->setTime(value(p));
      box->setPlaceholder(same(value) ? QString{} : tr("Mixed"));
    }
    showLoops(loops);
    if(m_mute)
    {
      m_mute->setIcon(makeIcon(
          allMuted() ? QStringLiteral(":/icons/process_mute_28_on.png")
                     : QStringLiteral(":/icons/process_run_28_on.png")));
      m_mute->setChecked(!allMuted());
      m_mute->setAccessibleName(
          allMuted()                          ? tr("Muted")
          : any([](const Place& p) { return p.muted; }) ? tr("Mixed")
                                              : tr("On"));
    }
    show(p);
    m_showing = false;
  }

  template <typename F>
  [[nodiscard]] bool same(F value) const
  {
    return ossia::all_of(m_places, [&, first = value(m_places.front())](const Place& p) {
      return value(p) == first;
    });
  }
  [[nodiscard]] bool allMuted() const
  {
    return ossia::all_of(m_places, [](const Place& p) { return p.muted; });
  }
  template <typename F>
  [[nodiscard]] bool any(F f) const
  {
    return ossia::any_of(m_places, f);
  }

  //! Nothing is chosen if it is not the same for all.
  static void showChoice(QComboBox* box, int index, bool same)
  {
    box->setCurrentIndex(same ? index : -1);
  }
  static void showCheck(QCheckBox* box, bool checked, bool same)
  {
    box->setTristate(!same);
    box->setCheckState(
        !same     ? Qt::PartiallyChecked
        : checked ? Qt::Checked
                  : Qt::Unchecked);
  }

  QComboBox* choiceRow(const QString& name, const QString& help)
  {
    auto box = row(name, new QComboBox{&m_inspector}, help);
    box->setPlaceholderText(tr("Mixed"));
    return box;
  }

  //! With the values that the clips have in common
  virtual void show(const Place& p) = 0;

  //! The panel says how wide it is, not the longest of the choices.
  template <typename T>
  T* row(const QString& name, T* widget, const QString& help)
  {
    widget->setMinimumWidth(40);
    widget->setSizePolicy(QSizePolicy::Ignored, widget->sizePolicy().verticalPolicy());
    score::setHelp(widget, help);
    m_lay->addRow(name, widget);
    return widget;
  }

  //! The rows that are added go in it from now on.
  Inspector::Section*
  addSection(const QString& title, std::vector<QWidget*>& sections)
  {
    auto section = new Inspector::Section{title, &m_inspector};
    m_lay = &section->rows();
    sections.push_back(section);
    return section;
  }

  //! In the header
  QToolButton* button(const QString& name, const QIcon& icon, const QString& help)
  {
    auto b = new QToolButton{&m_inspector};
    b->setObjectName(name);
    b->setIcon(icon);
    b->setAutoRaise(true);
    score::setSkinIconSize(b, 28);
    score::setHelp(b, help);
    m_inspector.header().buttons()->addWidget(b);
    return b;
  }

  //! The icons that the inspector of a state has in its header
  void addTriggerButton(auto& section)
  {
    section.setButton(*button(
        QStringLiteral("TriggerButton"),
        makeIcons(
            QStringLiteral(":/icons/trigger_on.png"),
            QStringLiteral(":/icons/trigger_hover.png"),
            QStringLiteral(":/icons/trigger_off.png"),
            QStringLiteral(":/icons/trigger_disabled.png")),
        tr("Trigger")));
  }
  void addConditionButton(Scenario::ExpressionSection& section)
  {
    section.setButton(*button(
        QStringLiteral("ConditionButton"),
        makeIcons(
            QStringLiteral(":/icons/condition_on.png"),
            QStringLiteral(":/icons/condition_hover.png"),
            QStringLiteral(":/icons/condition_off.png"),
            QStringLiteral(":/icons/condition_disabled.png")),
        tr("Condition")));
  }

  //! As the button of a process: on, or muted
  void addMuteButton(const QString& help)
  {
    m_mute = button(QStringLiteral("Muted"), {}, help);
    m_mute->setCheckable(true);
    connect(m_mute, &QToolButton::clicked, this, [this] {
      const bool mute = !allMuted();
      change<Command::MuteClips>([=](Place& p) { p.muted = mute; });
    });
  }

  QCheckBox* checkRow(const QString& name, const QString& help)
  {
    auto box = row(name, new QCheckBox{&m_inspector}, help);
    box->setMinimumHeight(checkHeight);
    return box;
  }

  //! Only what does something
  static void showRow(QWidget* widget, bool shown)
  {
    if(const auto parent = widget->parentWidget())
      if(const auto form = qobject_cast<QFormLayout*>(parent->layout()))
        form->setRowVisible(widget, shown);
  }

  template <typename Cmd>
  auto timeRow(
      const QString& name, const QString& help, int64_t minimum,
      TimeVal (*value)(const Place&), void (*set)(Place&, TimeVal))
  {
    auto box = row(name, new score::TimeSpinBox, help);
    box->setMinimumTime(ossia::time_value{minimum});
    connect(box, &score::TimeSpinBox::editingFinished, this, [=, this] {
      // Going through the fields does not make the clips the same.
      const TimeVal t{box->time()};
      const auto clip = first();
      if(!clip || box->hasPlaceholder()
         || (t == value(clip->placement()) && same(value)))
        return;
      const TimeVal by = t - value(clip->placement());
      if constexpr(std::is_same_v<Cmd, Command::MoveClips>)
        change<Cmd>([&](Place& p) { set(p, value(p) + by); });
      else
        change<Cmd>([&](Place& p) { set(p, t); });
    });
    m_times.push_back({box, value});
    return box;
  }

  //! Start is the first one for a clip of a track.
  void addTimingRows()
  {
    m_length = timeRow<Command::TrimClips>(
        tr("Length"), tr("How much of its content is played, or loops"), 0,
        [](const Place& p) { return p.settings.length; }, [](Place& p, TimeVal t) {
      if constexpr(requires { trimmedEnd(p, t); })
        p = trimmedEnd(p, p.start + t);
      else
        p.settings.length = t;
    });
    timeRow<Command::SlipClips>(
        tr("Content start"), tr("Where the clip starts in its content"),
        std::numeric_limits<int64_t>::min() / 4,
        [](const Place& p) { return p.settings.contentStart; },
        [](Place& p, TimeVal t) { p.settings.contentStart = t; });

    m_end = choiceRow(
        tr("At the end"), tr("When its content ends, whether the clip stops, starts "
                             "again or stays there"));
    // In the order of EndMode
    m_end->addItems({tr("Stop"), tr("Loop"), tr("Hold")});
    connect(m_end, &QComboBox::currentIndexChanged, this, [this](int i) {
      if(i >= 0)
        changeEach<Command::SetClipsEnd>([=](Place& p, const ClipModel& clip) {
          if(EndMode(i) == EndMode::Loop)
            clip.startLooping(p.settings);
          else
            p.settings.end = EndMode(i);
        });
    });
    m_loopStart = loopRow(
        tr("Loop start"), tr("In the content: what is before plays once"), 0,
        &ContentLoop::start, [](ContentLoop l, TimeVal t) {
      return ContentLoop{t, t + l.length()};
    });
    m_loopLength = loopRow(
        tr("Loop length"), tr("How much of the content plays again"), 1,
        &ContentLoop::length, [](ContentLoop l, TimeVal t) {
      return ContentLoop{l.start, l.start + t};
    });
  }

  void addFades(std::vector<QWidget*>& sections)
  {
    m_fades = addSection(tr("Fades"), sections);
    timeRow<Command::FadeClips>(
        tr("Fade in"), tr("When the clip starts"), 0,
        [](const Place& p) { return p.settings.fadeIn; },
        [](Place& p, TimeVal t) { p.settings.setFadeIn(t); });
    timeRow<Command::FadeClips>(
        tr("Fade out"),
        std::is_same_v<Clip, TrackClip> ? tr("Before the clip ends")
                                        : tr("Once the clip is stopped or replaced"),
        0, [](const Place& p) { return p.settings.fadeOut; },
        [](Place& p, TimeVal t) { p.settings.setFadeOut(t); });
  }

  //! One clip has the gain of its audio output, unless it only plays pictures: then
  //! there is this instead.
  void addVolume(std::vector<QWidget*>& sections)
  {
    if(m_clips.size() == 1)
      m_level = addSection(tr("Output"), sections);
    else
      m_lay = &m_output.rows();
    m_gain = row(
        tr("Volume"), new SharedSpinBox<VolumeSpinBox>{
                          VolumeSpinBox::silence, VolumeSpinBox::loudest, &m_inspector},
        tr("The level of the clip"));
    m_gain->onEdited(context(), this, [this](double db) {
      const double gain = VolumeSpinBox::toGain(db);
      change<Command::SetClipsGain>([=](Place& p) { p.settings.gain = gain; });
    });
    for(const auto& clip : m_clips)
      con(clip->clip(), &ClipModel::contentChanged, this, &ClipFields::showFades);
    showFades();
  }

  //! Of what the clip starts with
  void addCondition(std::vector<QWidget*>& sections)
  {
    if(m_clips.size() != 1)
      return;
    auto section = Scenario::makeConditionSection(
        first()->clip().startEvent(),
        tr("The clip only plays if this is true when it starts."), context(),
        &m_inspector);
    addConditionButton(*section);
    sections.push_back(section);
  }

  Clips m_clips;
  const score::DocumentContext& m_context;
  Inspector::InspectorWidgetBase& m_inspector;
  Inspector::Section& m_output;
  Inspector::Layout* m_lay{};
  //! Of the clips that are there, in their order
  std::vector<Place> m_places;
  QToolButton* m_mute{};

private:
  template <typename Value>
  score::TimeSpinBox* loopRow(
      const QString& name, const QString& help, int64_t minimum, Value value,
      ContentLoop (*set)(ContentLoop, TimeVal))
  {
    auto box = row(name, new score::TimeSpinBox, help);
    box->setMinimumTime(ossia::time_value{minimum});
    connect(box, &score::TimeSpinBox::editingFinished, this, [=, this] {
      const TimeVal t{box->time()};
      if(!first() || box->hasPlaceholder()
         || (t == std::invoke(value, first()->clip().loop()) && !m_mixedLoops))
        return;
      changeEach<Command::SetClipsLoop>([&](Place& p, const ClipModel& clip) {
        if(p.settings.end == EndMode::Loop)
          clip.setLoop(p.settings, set(clip.loop(), t));
      });
    });
    return box;
  }

  void showLoops(const std::vector<ContentLoop>& loops)
  {
    const auto show = [&](score::TimeSpinBox* box, auto value) {
      const auto shown = std::invoke(value, loops.front());
      box->setTime(shown);
      const bool same = ossia::all_of(
          loops, [&](const ContentLoop& l) { return std::invoke(value, l) == shown; });
      box->setPlaceholder(same ? QString{} : tr("Mixed"));
    };
    show(m_loopStart, &ContentLoop::start);
    show(m_loopLength, &ContentLoop::length);
    m_mixedLoops = ossia::any_of(
        loops, [&](const ContentLoop& l) { return l != loops.front(); });

    const auto looping = [](const Place& p) { return p.settings.end == EndMode::Loop; };
    showRow(m_loopStart, any(looping));
    showRow(m_loopLength, any(looping));
    // A launcher plays it until it is stopped.
    if constexpr(!std::is_same_v<Clip, TrackClip>)
      showRow(m_length, any([&](const Place& p) {
        return !looping(p) || !p.settings.hasLoop();
      }));
  }

  void showFades()
  {
    const bool shown = ossia::any_of(
        m_clips, [](const auto& clip) { return clip && clip->clip().canFade(); });
    m_fades->setVisible(shown);
    const bool pictures = m_level && first() && onlyPictures(first()->clip());
    if(m_level)
      m_level->setVisible(shown && pictures);
    m_output.setVisible(shown && !pictures);
  }

  std::vector<std::pair<score::TimeSpinBox*, TimeVal (*)(const Place&)>> m_times;
  [[nodiscard]] static bool onlyPictures(const ClipModel& clip)
  {
    const auto leaves = [&](Process::PortType type) {
      return !Dataflow::outletsLeaving(clip.content(), type).empty();
    };
    return leaves(Process::PortType::Texture) && !leaves(Process::PortType::Audio);
  }

  SharedSpinBox<VolumeSpinBox>* m_gain{};
  Inspector::Section* m_level{};
  QComboBox* m_end{};
  score::TimeSpinBox* m_length{};
  score::TimeSpinBox* m_loopStart{};
  score::TimeSpinBox* m_loopLength{};
  Inspector::Section* m_fades{};
  bool m_showing{};
  bool m_mixedLoops{};
};

//! Of several clips
template <typename Fields>
class ClipsInspector final : public Inspector::InspectorWidgetBase
{
public:
  ClipsInspector(
      typename Fields::Clips clips, const score::DocumentContext& ctx, QWidget* parent)
      : InspectorWidgetBase{
            *clips.front(), ctx, parent, tr("%1 clips").arg(clips.size())}
  {
    setObjectName("Clips");
    header().setIcon(QIcon{QStringLiteral(":/icons/interval.png")});
    auto timing = new Inspector::Section{tr("Timing"), this};
    auto output = new Inspector::Section{tr("Output"), this};
    std::vector<QWidget*> sections{timing};
    new Fields{std::move(clips), {ctx, *this, *timing, sections, *output, {}}};
    sections.push_back(output);
    updateAreaLayout(sections);
  }
};

//! The inspector of the interval of a clip has the fields of the clip too.
template <typename Fields>
QWidget* makeClipsInspector(
    typename Fields::Clips clips, const score::DocumentContext& ctx, QWidget* parent)
{
  if(clips.size() == 1)
    return new Scenario::IntervalInspectorWidget{
        ctx.app.interfaces<Inspector::InspectorWidgetList>(), clips.front()->content(),
        ctx, parent};
  return new ClipsInspector<Fields>{std::move(clips), ctx, parent};
}

template <typename Clip>
std::vector<QPointer<const Clip>>
clipsIn(const Inspector::InspectorWidgetFactory::InspectedObjects& objects)
{
  std::vector<QPointer<const Clip>> clips;
  clips.reserve(objects.size());
  for(const auto obj : objects)
    clips.push_back(qobject_cast<const Clip*>(obj));
  return clips;
}
}
