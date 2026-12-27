#pragma once
#include <Process/TimeValueSerialization.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Inspector/MetadataWidget.hpp>

#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/Commands/Operations.hpp>
#include <Clips/Inspector/VolumeSpinBox.hpp>

#include <Inspector/InspectorHeader.hpp>
#include <Inspector/InspectorLayout.hpp>
#include <Inspector/InspectorWidgetBase.hpp>
#include <Inspector/InspectorWidgetFactoryInterface.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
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
 * @brief The inspector of a clip, or of all those which are selected.
 *
 * It shows what they have in common, and changes them all.
 */
template <typename Clip>
class ClipsInspector : public Inspector::InspectorWidgetBase
{
protected:
  using Place = std::decay_t<decltype(std::declval<const Clip&>().placement())>;
  using Clips = std::vector<QPointer<const Clip>>;

  ClipsInspector(Clips clips, const score::DocumentContext& ctx, QWidget* parent)
      : InspectorWidgetBase{
            *clips.front(), ctx, parent,
            clips.size() == 1 ? tr("Clip") : tr("%1 clips").arg(clips.size())}
      , m_clips{std::move(clips)}
  {
    header().setIcon(QIcon{QStringLiteral(":/icons/interval.png")});
    if(m_clips.size() > 1)
      return;

    auto& content = m_clips.front()->content();
    const auto showName = [this](const QString& name) { header().setDetail(name); };
    showName(content.metadata().getName());
    connect(&content.metadata(), &score::ModelMetadata::NameChanged, this, showName);
    auto meta = new Scenario::MetadataWidget{
        content.metadata(), ctx.commandStack, &content, this};
    meta->setupConnections(content);
    addHeader(meta);

    auto open = button(
        QStringLiteral("Open"),
        makeIcons(
            QStringLiteral(":/icons/fullview_on.png"),
            QStringLiteral(":/icons/fullview_hover.png"),
            QStringLiteral(":/icons/fullview_off.png"),
            QStringLiteral(":/icons/fullview_off.png")),
        tr("Full view\nShow and edit what the clip plays"));
    connect(open, &QToolButton::clicked, this, [this] {
      using namespace Scenario;
      const auto clip = m_clips.front();
      if(auto doc
         = score::IDocument::try_get<ScenarioDocumentPresenter>(context().document);
         doc && clip)
        doc->setDisplayedInterval(&clip->content());
    });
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
    auto box = row(name, new QComboBox{this}, help);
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
  void addSection(const QString& title)
  {
    auto section = new Inspector::Section{title, this};
    m_lay = &section->rows();
    m_sections.push_back(section);
  }

  //! In the header
  QToolButton* button(const QString& name, const QIcon& icon, const QString& help)
  {
    auto b = new QToolButton{this};
    b->setObjectName(name);
    b->setIcon(icon);
    b->setAutoRaise(true);
    score::setSkinIconSize(b, 28);
    score::setHelp(b, help);
    header().buttons()->addWidget(b);
    return b;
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
    auto box = row(name, new QCheckBox{this}, help);
    box->setMinimumHeight(checkHeight);
    return box;
  }

  //! Only what does something
  void showRow(QWidget* widget, bool shown)
  {
    widget->setVisible(shown);
    const auto form = widget->parentWidget()
                          ? qobject_cast<QFormLayout*>(widget->parentWidget()->layout())
                          : nullptr;
    if(auto label = form ? form->labelForField(widget) : nullptr)
      label->setVisible(shown);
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

  void addContentRows()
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
    m_fadeIn = timeRow<Command::FadeClips>(
        tr("Fade in"), tr("When the clip starts"), 0,
        [](const Place& p) { return p.settings.fadeIn; },
        [](Place& p, TimeVal t) { p.settings.setFadeIn(t); });
    m_fadeOut = timeRow<Command::FadeClips>(
        tr("Fade out"),
        std::is_same_v<Clip, TrackClip> ? tr("Before the clip ends")
                                        : tr("Once the clip is stopped or replaced"),
        0, [](const Place& p) { return p.settings.fadeOut; },
        [](Place& p, TimeVal t) { p.settings.setFadeOut(t); });

    m_gain = row(
        tr("Volume"), new SharedSpinBox<VolumeSpinBox>{
                          VolumeSpinBox::silence, VolumeSpinBox::loudest, this},
        tr("The level of the clip"));
    m_gain->onEdited(context(), this, [this](double db) {
      const double gain = VolumeSpinBox::toGain(db);
      change<Command::SetClipsGain>([=](Place& p) { p.settings.gain = gain; });
    });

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

    for(const auto& clip : m_clips)
      con(clip->clip(), &ClipModel::contentChanged, this, &ClipsInspector::showFades);
    showFades();
  }

  Clips m_clips;
  Inspector::Layout* m_lay{};
  std::vector<QWidget*> m_sections;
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
    for(QWidget* widget : std::initializer_list<QWidget*>{m_fadeIn, m_fadeOut, m_gain})
      showRow(widget, shown);
  }

  std::vector<std::pair<score::TimeSpinBox*, TimeVal (*)(const Place&)>> m_times;
  std::vector<Place> m_places;
  SharedSpinBox<VolumeSpinBox>* m_gain{};
  QComboBox* m_end{};
  score::TimeSpinBox* m_length{};
  score::TimeSpinBox* m_loopStart{};
  score::TimeSpinBox* m_loopLength{};
  score::TimeSpinBox* m_fadeIn{};
  score::TimeSpinBox* m_fadeOut{};
  bool m_showing{};
  bool m_mixedLoops{};
};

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
