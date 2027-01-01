#include "LauncherInspector.hpp"

#include <Process/Style/Pixmaps.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>
#include <Scenario/Inspector/Scene/SceneSettingsWidget.hpp>
#include <Scenario/Inspector/Scene/ScenesWidget.hpp>

#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/Inspector/ClipsInspector.hpp>
#include <Clips/Launcher/Operations.hpp>

#include <Inspector/InspectorLayout.hpp>
#include <Inspector/InspectorWidgetBase.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/graphics/widgets/QGraphicsNoteChooser.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/QuantificationWidget.hpp>
#include <score/widgets/TextLabel.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/math.hpp>

#include <QCheckBox>
#include <QCoreApplication>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStatusTipEvent>
#include <QTimer>

#include <algorithm>
#include <initializer_list>

namespace Clips::Launcher
{
namespace
{
//! "C2 36". Either can be typed, and what was not typed follows.
class NoteSpinBox final : public QSpinBox
{
public:
  explicit NoteSpinBox(QWidget* parent)
      : QSpinBox{parent}
  {
    setRange(0, 127);
    setKeyboardTracking(false);
  }

private:
  [[nodiscard]] std::optional<int> parse(const QString& text) const
  {
    const auto words = QStringView{text}.split(u' ', Qt::SkipEmptyParts);
    if(words.empty())
      return std::nullopt;
    std::optional<int> named, number;
    bool ok{};
    if(const int n = words.back().toInt(&ok); ok && n >= 0 && n <= 127)
      number = n;
    for(int n = 0; n < 128 && !named; n++)
      if(words.front().compare(score::noteName(n), Qt::CaseInsensitive) == 0)
        named = n;
    return named && (!number || number == value()) ? named : number;
  }
  QString textFromValue(int n) const override
  {
    return QStringLiteral("%1 %2").arg(score::noteName(n)).arg(n);
  }
  int valueFromText(const QString& text) const override
  {
    return parse(text).value_or(value());
  }
  QValidator::State validate(QString& text, int&) const override
  {
    return parse(text) ? QValidator::Acceptable : QValidator::Intermediate;
  }
};

class LauncherClipFields final : public ClipFields<LauncherClip>
{
public:
  LauncherClipFields(Clips clips, const Scenario::IntervalInspectorParts& parts)
      : ClipFields{std::move(clips), parts}
  {
    m_lay = &parts.timing.rows();
    addTimingRows();
    if(parts.addIntervalRows)
      parts.addIntervalRows();
    addSection(tr("Launch"), parts.sections)->setObjectName(QStringLiteral("Launch"));
    addLaunch();
    addExpressions(parts.sections);
    addCondition(parts.sections);
    addFades(parts.sections);
    addVolume(parts.sections);
    addMuteButton(tr("Mute\nThe clip is launched, but silent"));

    con(launcher(), &Model::clipsChanged, this, [this] { showClip(); });
    Scenario::onScenesChanged(launcher(), *this, [this] { showClip(); });
    con(launcher(), &Model::triggerStatesChanged, this, [this] { showStates(); });
    showClip();
  }

private:
  [[nodiscard]] const Model& launcher() const
  {
    return *safe_cast<const Model*>(first()->parent());
  }

  //! "Bass Verse (Bass, Verse)"
  [[nodiscard]] QString described(const LauncherClip& clip) const
  {
    const auto& lanes = launcher().lanes();
    const auto lane = ossia::find_if(
        lanes, [&](const Lane& l) { return l.id == clip.lane(); });
    const auto src = Scenario::closestParentWithScenes(launcher());
    const auto scene = src ? src.settings->find(clip.scene()) : nullptr;
    const QString where[]{
        lane != lanes.end() ? laneName(lanes, *lane) : QString{},
        scene ? Process::sceneText(*src.settings, scene->id) : QString{}};
    const auto& name = clip.metadata().getName();
    if(where[1].isEmpty())
      return where[0].isEmpty() ? name : tr("%1 (%2)").arg(name, where[0]);
    return tr("%1 (%2, %3)").arg(name, where[0], where[1]);
  }

  void addLaunch()
  {
    using Launch = Command::SetClipsLaunch;
    m_mode = choiceRow(
        tr("When pressed"),
        tr("Retrigger: starts, again if it plays. Trigger: starts, and goes on if it "
           "plays. Toggle: starts, then stops. Gate: plays as long as it is held."));
    m_mode->addItems(launchModes());
    for(int i = 0; i < m_mode->count(); i++)
      m_mode->setItemData(i, launchModeHelp(LaunchMode(i)), Qt::ToolTipRole);
    connect(m_mode, &QComboBox::highlighted, this, [this](int i) {
      QStatusTipEvent ev{m_mode->itemData(i, Qt::ToolTipRole).toString()};
      QCoreApplication::sendEvent(m_mode, &ev);
    });
    connect(m_mode, &QComboBox::currentIndexChanged, this, [this](int i) {
      if(i >= 0)
        change<Launch>([=](auto& p) { p.launch.mode = LaunchMode(i); });
    });

    m_quantization = choiceRow(
        tr("Quantization"), tr("What a launch of this clip waits for"));
    m_quantization->addItem(parentQuantization(*first()));
    m_quantization->addItem(tr("End of the clip which plays"));
    for(const auto& [name, rate] : quantizations())
      m_quantization->addItem(score::quantizationIcon(rate), name, rate);
    connect(m_quantization, &QComboBox::currentIndexChanged, this, [this](int i) {
      if(i < 0)
        return;
      change<Launch>([&](auto& p) {
        p.launch.atClipEnd = i == 1;
        if(i == 0)
          p.launch.quantization.reset();
        else if(i > 1)
          p.launch.quantization = m_quantization->itemData(i).toDouble();
      });
    });

    m_late = row(
        tr("Tolerance"), new SharedSpinBox<QSpinBox>{-1, 2000, &m_inspector},
        tr("A launch this late after its time starts at once, already in position, "
           "instead of waiting for the next one"));
    m_late->setLowestText(tr("Parent"));
    m_late->setSuffix(tr(" ms"));
    m_late->onEdited(context(), this, [this](int v) {
      change<Launch>([=](auto& p) {
        if(v < 0)
          p.launch.lateTolerance.reset();
        else
          p.launch.lateTolerance = std::chrono::milliseconds{v};
      });
    });

    m_legato = checkRow(
        tr("Legato"), tr("Starts from where the clip it replaces was"));
    connect(m_legato, &QCheckBox::clicked, this, [this](bool b) {
      change<Launch>([=](auto& p) { p.launch.legato = b; });
    });

    m_follow = choiceRow(
        tr("Follow action"), tr("What starts by itself once the clip has played"));
    for(const auto& [name, kind] : followKinds())
      m_follow->addItem(name, int(kind));
    connect(m_follow, &QComboBox::currentIndexChanged, this, [this](int i) {
      if(i >= 0)
        change<Launch>([&](auto& p) {
          p.launch.follow.kind = FollowKind(m_follow->itemData(i).toInt());
        });
    });
    m_target = choiceRow(tr("Which clip"), tr("The clip which follows"));
    connect(m_target, &QComboBox::currentIndexChanged, this, [this](int i) {
      change<Launch>([&](auto& p) {
        if(i >= 0)
          p.launch.follow.clip = Id<LauncherClip>{m_target->itemData(i).toInt()};
      });
    });
    m_loops = row(
        tr("After"), new SharedSpinBox<QSpinBox>{1, 9999, &m_inspector},
        tr("How many times the clip plays before what follows"));
    m_loops->onEdited(context(), this, [this](int v) {
      change<Launch>([=](auto& p) { p.launch.follow.loops = v; });
    });
    m_chance = row(
        tr("Chance"), new SharedSpinBox<QDoubleSpinBox>{0., 100., &m_inspector},
        tr("How likely what follows is; otherwise the clip goes on"));
    m_chance->setDecimals(0);
    m_chance->setSuffix(QStringLiteral(" %"));
    m_chance->onEdited(context(), this, [this](double v) {
      change<Launch>([=](auto& p) { p.launch.follow.chance = v / 100.; });
    });
  }

  void addExpressions(std::vector<QWidget*>& sections)
  {
    using Launch = Command::SetClipsLaunch;
    const auto expression
        = [&](const QString& title, const QString& name, const QString& help,
              LaunchTrigger LaunchSettings::*member) {
      using Widget = Scenario::ExpressionSection;
      auto w = new Widget{title, help, context(), &m_inspector};
      w->setObjectName(name);
      w->setAcceptDrops(true);
      sections.push_back(w);
      const auto set = [this, member](const State::Expression& e) {
        change<Launch>([&](auto& p) { (p.launch.*member).expression = e; });
      };
      connect(w, &Widget::enabled, this, [=] { set(State::defaultFalseExpression()); });
      connect(w, &Widget::disabled, this, [=] { set({}); });
      connect(w, &Widget::edited, this, set);
      return w;
    };
    m_trigger = expression(
        tr("Trigger"), QStringLiteral("TriggerSection"),
        tr("Launches the clip when it becomes true, as pressing it does. An address "
           "can be dropped here."),
        &LaunchSettings::trigger);
    addTriggerButton(*m_trigger);
    m_release = expression(
        tr("Release"), QStringLiteral("ReleaseSection"),
        tr("Ends a gate which the trigger began. Without it, the gate ends when the "
           "trigger is false again. The end of a MIDI note is another address: "
           "%keys:/1/on/36% impulse is released by %keys:/1/off/36% impulse."),
        &LaunchSettings::release);
  }

  //! What the execution does with the trigger
  void showStates()
  {
    if(!first())
      return;
    using enum Process::TriggerState;
    const auto& states = launcher().triggerStates();
    const auto it = states.find(first()->id().val());
    const auto state
        = m_clips.size() == 1 && it != states.end() ? it->second : Idle;
    switch(state)
    {
      case Idle:
        return m_trigger->setState(tr("Armed"));
      case Armed:
        return m_trigger->setState(tr("Waiting"), true);
      case Fired:
        return m_trigger->setState(tr("Launched"), true);
      case Broken:
        return m_trigger->setState(tr("No such address"));
    }
  }

  void show(const CellPlacement& p) override
  {
    using P = CellPlacement;
    const auto& launch = p.launch;
    showChoice(
        m_mode, int(launch.mode), same([](const P& p) { return p.launch.mode; }));
    m_quantization->setItemText(0, parentQuantization(*first()));
    const auto quantization = [this](const P& p) {
      if(p.launch.atClipEnd)
        return 1;
      if(p.launch.quantization)
        return std::max(0, m_quantization->findData(*p.launch.quantization));
      return 0;
    };
    showChoice(m_quantization, quantization(p), same(quantization));
    const auto late = [](const P& p) {
      return p.launch.lateTolerance ? int(p.launch.lateTolerance->count()) : -1;
    };
    m_late->setShared(late(p), same(late));
    showCheck(m_legato, launch.legato, same([](const P& p) { return p.launch.legato; }));

    const auto showExpression = [this](Scenario::ExpressionSection* w, auto of) {
      if(same(of))
        w->setExpression(of(m_places.front()).expression);
      else
        w->setMixed();
    };
    showExpression(m_trigger, [](const P& p) -> auto& { return p.launch.trigger; });
    showExpression(m_release, [](const P& p) -> auto& { return p.launch.release; });
    m_release->setVisible(any([](const P& p) {
      return p.launch.mode == LaunchMode::Gate && !p.launch.trigger.empty();
    }));
    showStates();

    const auto& follow = launch.follow;
    showChoice(
        m_follow, m_follow->findData(int(follow.kind)),
        same([](const P& p) { return p.launch.follow.kind; }));
    showRow(m_loops, any([](const P& p) {
      return p.launch.follow.kind != FollowKind::None
             && p.settings.end != EndMode::Stop;
    }));
    showRow(m_chance, any([](const P& p) {
      return p.launch.follow.kind != FollowKind::None;
    }));
    const bool given = any(
        [](const P& p) { return p.launch.follow.kind == FollowKind::Clip; });
    showRow(m_target, given);
    m_target->clear();
    if(given)
      for(const auto& c : launcher().clips)
        m_target->addItem(described(c), c.id().val());
    const bool target = same([](const P& p) { return p.launch.follow.clip; });
    m_target->setPlaceholderText(target ? tr("Choose a clip") : tr("Mixed"));
    showChoice(
        m_target, follow.clip ? m_target->findData(follow.clip->val()) : -1, target);
    m_loops->setSuffix(follow.loops == 1 ? tr(" loop") : tr(" loops"));
    m_loops->setShared(
        follow.loops, same([](const P& p) { return p.launch.follow.loops; }));
    m_chance->setShared(
        follow.chance * 100., same([](const P& p) { return p.launch.follow.chance; }));
  }

  QComboBox* m_mode{};
  QComboBox* m_quantization{};
  QComboBox* m_follow{};
  QComboBox* m_target{};
  SharedSpinBox<QSpinBox>* m_late{};
  Scenario::ExpressionSection* m_trigger{};
  Scenario::ExpressionSection* m_release{};
  SharedSpinBox<QSpinBox>* m_loops{};
  SharedSpinBox<QDoubleSpinBox>* m_chance{};
  QCheckBox* m_legato{};
};

const LauncherClip* launcherClipOf(const Scenario::IntervalModel& interval)
{
  const auto clip = qobject_cast<const ClipModel*>(interval.parent());
  return clip ? qobject_cast<const LauncherClip*>(clip->parent()) : nullptr;
}
}

//! For a scene that is selected with its clips, or with the launcher if it has none
static QWidget* makeSceneInspector(
    const Model& launcher, std::size_t clips, const score::DocumentContext& ctx,
    QWidget* parent)
{
  const auto& scene = launcher.shownScene();
  const auto interval = scene ? launcher.scenesInterval() : nullptr;
  if(!interval || !interval->scenes() || !interval->scenes()->find(*scene))
    return nullptr;
  std::size_t all = 0;
  for(const auto& clip : launcher.clips)
    all += clip.scene() == *scene;
  if(clips != all)
    return nullptr;
  auto w = new Inspector::InspectorWidgetBase{
      launcher, ctx, parent, QObject::tr("Scene")};
  w->setObjectName(QStringLiteral("SceneInspector"));
  w->updateAreaLayout({new Scenario::ScenesWidget{*interval, *scene, ctx, w}});
  return w;
}

QWidget* InspectorFactory::makeProcess(
    const Process::ProcessModel& process, const score::DocumentContext& ctx,
    QWidget* parent) const
{
  auto& launcher = safe_cast<const Model&>(process);
  if(const auto w = makeSceneInspector(launcher, 0, ctx, parent))
    return w;
  return wrap(
      const_cast<Process::ProcessModel&>(process), ctx,
      new InspectorWidget{launcher, ctx, nullptr}, parent);
}

QWidget* ClipInspectorFactory::make(
    const InspectedObjects& objects, const score::DocumentContext& ctx,
    QWidget* parent) const
{
  if(const auto launcher = qobject_cast<const Model*>(objects.front()->parent());
     launcher && launcher->shownScene() && ossia::all_of(objects, [&](const auto obj) {
       return static_cast<const LauncherClip*>(obj)->scene() == *launcher->shownScene();
     }))
    if(const auto w = makeSceneInspector(*launcher, objects.size(), ctx, parent))
      return w;
  return makeClipsInspector<LauncherClipFields>(
      clipsIn<LauncherClip>(objects), ctx, parent);
}

bool ClipInspectorFactory::matches(const InspectedObjects& objects) const
{
  return !objects.empty() && ossia::all_of(objects, [&](const auto obj) {
    return qobject_cast<const LauncherClip*>(obj)
           && obj->parent() == objects.front()->parent();
  });
}

bool ClipInspectorExtension::matches(const Scenario::IntervalModel& interval) const
{
  return launcherClipOf(interval);
}

QString ClipInspectorExtension::kind() const
{
  return QObject::tr("Clip");
}

void ClipInspectorExtension::setup(
    const Scenario::IntervalModel& interval,
    const Scenario::IntervalInspectorParts& parts) const
{
  new LauncherClipFields{{launcherClipOf(interval)}, parts};
}

InspectorWidget::InspectorWidget(
    const Model& launcher, const score::DocumentContext& ctx, QWidget* parent)
    : InspectorWidgetDelegate_T{launcher, parent}
    , m_context{ctx}
{
  m_form = new Inspector::Layout{this};

  auto add = new QPushButton{tr("+ Lane")};
  Process::showAsAdd(*add);
  connect(add, &QPushButton::clicked, this, [this] {
    EditBuilder e{m_context};
    addLane(e, process());
    CommandDispatcher<>{m_context.commandStack}.submit(
        new Command::EditLanes{e.finish()});
  });
  auto title = new QLabel{tr("<b>Scenes</b>")};
  m_form->addRow(title);
  new Scenario::SceneSettingsWidget{launcher, ctx, this, *m_form};
  const auto showTitle = [this, title] { title->setVisible(process().hasScenes()); };
  Scenario::onScenesChanged(launcher, *this, showTitle);
  showTitle();

  auto note = new NoteSpinBox{this};
  note->setObjectName(QStringLiteral("FirstNote"));
  score::setHelp(
      note, tr("The MIDI note which launches the first scene, from the Notes inlet. The "
               "next notes launch the next scenes, in the order of the rows."));
  note->setValue(launcher.firstNote());
  auto last = new score::LastEdit{*note, *this, m_context};
  connect(note, &QSpinBox::valueChanged, this, [this, last](int n) {
    last->set(process(), [this, n] {
      EditBuilder e{m_context};
      e.setFirstNote(process(), n);
      if(auto res = e.finish(); !res.empty())
        CommandDispatcher<>{m_context.commandStack}.submit(
            new Command::SetFirstNote{std::move(res)});
    });
  });
  con(launcher, &Model::clipsChanged, note, [this, note] {
    const QSignalBlocker b{note};
    note->setValue(process().firstNote());
  });
  m_form->addRow(tr("First note"), note);
  auto mapped = new TextLabel{this};
  mapped->setObjectName(QStringLiteral("MappedScenes"));
  mapped->setWordWrap(true);
  m_form->addRow(mapped);
  const auto showMapped = [this, mapped] {
    const int scenes = int(process().rows().size());
    const int notes = std::min(scenes, 128 - process().firstNote());
    mapped->setText(tr("%1 of %2 scenes have a note").arg(notes).arg(scenes));
    mapped->setVisible(notes < scenes);
  };
  con(launcher, &Model::clipsChanged, mapped, showMapped);
  Scenario::onScenesChanged(launcher, *mapped, showMapped);
  showMapped();

  m_form->addRow(new QLabel{tr("<b>Lanes</b>")});
  m_form->addRow(add);
  m_lanes.emplace(*m_form, *add);

  con(launcher, &Model::clipsChanged, this, [this] {
    // Not under the widget which made the change
    QTimer::singleShot(0, this, [this] { showLanes(); });
  });
  showLanes();
}

void InspectorWidget::showLanes()
{
  const auto& lanes = process().lanes();
  std::vector<int> from;
  from.reserve(lanes.size());
  std::vector<LaneRow> rows;
  rows.reserve(lanes.size());
  for(const auto& lane : lanes)
  {
    const auto it = ossia::find_if(
        m_rows, [&](const LaneRow& row) { return row.id == lane.id; });
    from.push_back(it != m_rows.end() ? int(it - m_rows.begin()) : -1);
    rows.push_back(it != m_rows.end() ? *it : LaneRow{.id = lane.id});
  }
  m_rows = std::move(rows);
  m_lanes->arrange(from, [&](int i) { addLaneRows(m_rows[i]); });
  for(std::size_t i = 0; i < lanes.size(); i++)
  {
    // Its place is said where it has no name
    const auto place = tr("Lane %1").arg(i + 1);
    m_rows[i].title->setText(place);
    m_rows[i].name->setPlaceholderText(place);
    m_rows[i].show(lanes[i]);
  }
}

void InspectorWidget::addLaneRows(LaneRow& row)
{
  const auto change = [this, id = row.id](auto f) {
    if(!process().lane(id))
      return;
    EditBuilder e{m_context};
    changeLane(e, process(), id, f);
    if(auto res = e.finish(); !res.empty())
      CommandDispatcher<>{m_context.commandStack}.submit(
          new Command::EditLanes{std::move(res)});
  };

  row.name = new QLineEdit;
  row.name->setObjectName(QStringLiteral("LaneName"));
  connect(row.name, &QLineEdit::editingFinished, this, [change, name = row.name] {
    change([&](Lane& l) { l.name = name->text(); });
  });
  row.title = m_form->addRow(QString{}, nullptr, row.name);

  row.gain = new VolumeSpinBox;
  score::setHelp(row.gain, tr("The level of the lane"));
  auto last = new score::LastEdit{*row.gain, *this, m_context};
  connect(
      row.gain, &QDoubleSpinBox::valueChanged, this,
      [this, change, last, id = row.id](double db) {
    last->set(process(), [this, change, id, db] {
      const double level = VolumeSpinBox::toGain(db);
      for(auto& row : m_rows)
        if(row.id == id && row.shown)
          row.shown->gain = level;
      change([=](Lane& l) { l.gain = level; });
    });
  });
  m_form->addRow(tr("Volume"), row.gain);

  row.ignores = new QCheckBox;
  row.ignores->setMinimumHeight(checkHeight);
  score::setHelp(
      row.ignores, tr("What the lane plays goes on when the scene changes"));
  connect(row.ignores, &QCheckBox::toggled, this, [change](bool b) {
    change([=](Lane& l) { l.ignoresScenes = b; });
  });
  m_form->addRow(tr("Ignore scenes"), row.ignores);
}

void InspectorWidget::LaneRow::show(const Lane& lane)
{
  // A field which does not change keeps what is being typed in it.
  const auto before = std::exchange(shown, lane);
  if(!before || before->name != lane.name)
    name->setText(lane.name);
  if(!before || before->gain != lane.gain)
  {
    const QSignalBlocker b{gain};
    gain->setValue(VolumeSpinBox::toDb(lane.gain));
  }
  if(!before || before->ignoresScenes != lane.ignoresScenes)
  {
    const QSignalBlocker b{ignores};
    ignores->setChecked(lane.ignoresScenes);
  }
}
}
