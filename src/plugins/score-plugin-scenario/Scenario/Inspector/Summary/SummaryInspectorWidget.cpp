// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "SummaryInspectorWidget.hpp"

#include <Process/Process.hpp>

#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/EditIntervals.hpp>
#include <Scenario/Commands/Interval/ResizeInterval.hpp>
#include <Scenario/Commands/Interval/SetMaxDuration.hpp>
#include <Scenario/Commands/Interval/SetMinDuration.hpp>
#include <Scenario/Commands/Metadata/ChangeElementColor.hpp>
#include <Scenario/Commands/Metadata/ChangeElementLabel.hpp>
#include <Scenario/Commands/Signature/SignatureCommands.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Inspector/ColorButton.hpp>
#include <Scenario/Inspector/Scene/SceneLevelWidget.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioInterface.hpp>

#include <Inspector/InspectorHeader.hpp>
#include <Inspector/ObjectLink.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/tools/Bind.hpp>
#include <score/model/Skin.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/InspectorSection.hpp>
#include <score/widgets/MarginLess.hpp>
#include <score/widgets/QuantificationWidget.hpp>
#include <score/widgets/TimeSpinBox.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/hash_map.hpp>

#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QTimer>

#include <algorithm>
#include <optional>
#include <utility>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Scenario::SummaryInspectorWidget)
namespace Scenario
{
/**
 * @brief The time several objects have, or "Mixed".
 *
 * A click or F2 on "Mixed" opens the editor of the field, on the time of the
 * first object: Return gives it to all, leaving gives nothing.
 */
class SharedTime final : public QStackedWidget
{
public:
  SharedTime(const QString& name, const QString& none)
  {
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    m_mixed.setPlaceholderText(tr("Mixed"));
    m_mixed.setAccessibleName(name);
    m_mixed.setReadOnly(true);
    m_mixed.installEventFilter(this);
    m_time.setAccessibleName(name);
    m_none.setPlaceholderText(none);
    m_none.setEnabled(false);
    addWidget(&m_mixed);
    addWidget(&m_time);
    addWidget(&m_none);
    connect(&m_time, &score::TimeSpinBox::editorClosed, this, [this](bool confirmed) {
      if(!std::exchange(m_opened, false) || m_time.time() != m_first)
        return;
      if(confirmed)
      {
        // The time of the first one, for all: the field has nothing to tell
        m_confirmed = true;
        m_time.editingFinished();
        m_confirmed = false;
      }
      else
      {
        const bool focus = m_time.hasFocus();
        setCurrentWidget(&m_mixed);
        if(focus)
          m_mixed.setFocus();
      }
    });
  }

  void setNone() { setCurrentWidget(&m_none); }
  void setTimes(const TimeVal& first, bool mixed)
  {
    // Not under what is being typed
    if(m_opened)
      return;
    m_first = first;
    m_time.setTime(first);
    setCurrentWidget(mixed ? static_cast<QWidget*>(&m_mixed) : &m_time);
  }

  //! Whether there is a time to give to the objects
  bool edited() const { return m_confirmed || m_time.time() != m_first; }

  score::TimeSpinBox m_time;

private:
  bool eventFilter(QObject* watched, QEvent* event) override
  {
    if(watched != &m_mixed)
      return QStackedWidget::eventFilter(watched, event);
    // Not Return: it stops the playback until something is being typed
    if(event->type() == QEvent::MouseButtonPress
       || (event->type() == QEvent::KeyPress
           && static_cast<QKeyEvent*>(event)->key() == Qt::Key_F2))
    {
      m_opened = true;
      m_time.setGeometry(rect());
      setCurrentWidget(&m_time);
      m_time.openEditor(true);
      return true;
    }
    return false;
  }

  QLineEdit m_mixed;
  QLineEdit m_none;
  TimeVal m_first{};
  bool m_opened{};
  bool m_confirmed{};
};

namespace
{
template <typename Set>
auto sorted(const Set& set)
{
  std::vector<typename Set::value_type> v(set.begin(), set.end());
  std::sort(v.begin(), v.end(), [](const auto* a, const auto* b) {
    if(a->date() != b->date())
      return a->date() < b->date();
    return a->metadata().getName() < b->metadata().getName();
  });
  return v;
}

//! Reads a property of each object: the first value, and whether all have it
template <typename F>
auto shared(
    const std::vector<QPointer<const IntervalModel>>& itvs, F&& get,
    bool (*among)(const IntervalModel&) = [](const IntervalModel&) { return true; })
{
  std::optional<std::decay_t<decltype(get(*itvs.front()))>> first;
  bool same = true;
  for(const auto& itv : itvs)
  {
    if(!itv || !among(*itv))
      continue;
    if(!first)
      first = get(*itv);
    else if(!(*first == get(*itv)))
      same = false;
  }
  return std::pair{first, same};
}
}

SummaryInspectorWidget::SummaryInspectorWidget(
    const IdentifiedObjectAbstract* obj,
    const ossia::hash_set<const IntervalModel*>& intervals,
    const ossia::hash_set<const TimeSyncModel*>& timesyncs,
    const ossia::hash_set<const EventModel*>& events,
    std::size_t selected, const score::DocumentContext& context, QWidget* parent)
    : InspectorWidgetBase{*obj, context, parent, tr("Selection")}
{
  setObjectName("SummaryInspectorWidget");
  setParent(parent);
  m_selectionTimer.setSingleShot(true);
  m_selectionTimer.setInterval(40);
  connect(
      &m_selectionTimer, &QTimer::timeout, this, &SummaryInspectorWidget::showSelection);
  show(sorted(intervals), sorted(timesyncs), sorted(events), selected);
  // A colour of the skin can be another one
  score::onSkinChange(this, [this] { schedule(); });
}

SummaryInspectorWidget::~SummaryInspectorWidget() { }

Inspector::Section* SummaryInspectorWidget::section(const QString& title, Part part)
{
  // What was folded stays folded when the selection changes
  auto& folded = m_folded[std::size_t(part)];
  auto* section = new Inspector::Section{title, this};
  section->setExpanded(!folded);
  connect(section, &Inspector::Section::expandedChanged, this,
          [&folded](bool expanded) { folded = !expanded; });
  return section;
}

template <typename F>
void SummaryInspectorWidget::edit(F&& makeCommand, bool (*effective)(const Before&))
{
  Command::Macro m{new Command::EditIntervals, context()};
  bool any = false;
  Before before;
  if(effective)
  {
    before.reserve(m_intervals.size());
    for(const auto& itv : m_intervals)
      if(itv)
        before.emplace_back(itv.data(), itv->duration.defaultDuration());
  }
  for(const auto& itv : m_intervals)
  {
    if(!itv)
      continue;
    if(score::Command* cmd = makeCommand(*itv))
    {
      m.submit(cmd);
      any = true;
    }
  }
  // Not kept, it is taken back: a step that changes nothing would only clear
  // what can be redone
  if(any && (!effective || effective(before)))
    m.commit();
  // The fields that did not get what they were given show what is there
  schedule();
}

void SummaryInspectorWidget::show(
    std::vector<const IntervalModel*> intervals, std::vector<const TimeSyncModel*> syncs,
    std::vector<const EventModel*> events, std::size_t selected)
{
  for(const auto& itv : m_intervals)
    if(itv)
    {
      itv->disconnect(this);
      itv->duration.disconnect(this);
      itv->metadata().disconnect(this);
    }
  for(const auto& itv : m_listed)
    if(itv)
    {
      itv->processes.added.disconnect<&SummaryInspectorWidget::on_processes>(this);
      itv->processes.removed.disconnect<&SummaryInspectorWidget::on_processes>(this);
      for(const auto& p : itv->processes)
        p.disconnect(this);
    }
  m_rows.clear();
  m_listed.assign(intervals.begin(), intervals.end());
  for(const auto* itv : intervals)
  {
    itv->processes.added.connect<&SummaryInspectorWidget::on_processes>(this);
    itv->processes.removed.connect<&SummaryInspectorWidget::on_processes>(this);
  }
  m_intervals.clear();
  m_intervals.reserve(intervals.size());
  for(const auto* itv : intervals)
    if(!itv->graphal())
      m_intervals.push_back(itv);

  const bool onlyIntervals = selected == intervals.size();
  header().setKind(
      onlyIntervals ? tr("%1 intervals").arg(selected) : tr("%1 objects").arg(selected));
  header().setIcon(
      onlyIntervals ? QIcon{QStringLiteral(":/icons/interval.png")} : QIcon{});

  std::vector<QWidget*> parts;
  m_color = nullptr;
  // What was being typed was for the objects before
  if(m_label)
    m_label->disconnect(this);
  m_label = nullptr;
  if(!m_intervals.empty())
  {
    // Shared by the intervals. Speed is not there: it is for the performance,
    // one interval at a time.
    auto top = new Inspector::Form;
    m_color = new ColorButton;
    m_color->setObjectName(QStringLiteral("ObjectColor"));
    m_colorText = new QLabel;
    top->rows().addRow(tr("Color"), m_color, m_colorText);
    connect(m_color, &ColorButton::colorChosen, this, [this](score::ColorRef c) {
      edit([&](const IntervalModel& itv) -> score::Command* {
        if(itv.metadata().getColor() == c)
          return nullptr;
        return new Command::ChangeElementColor<IntervalModel>{itv, c};
      });
    });

    m_label = new QLineEdit;
    m_label->setObjectName(QStringLiteral("SharedLabel"));
    score::setHelp(
        m_label, tr("Label"), tr("Label\nA text shown with the object in the score."));
    top->rows().addRow(tr("Label"), m_label);
    auto setLabel = [this] {
      const QString label = m_label->text();
      m_label->setModified(false);
      edit([&](const IntervalModel& itv) -> score::Command* {
        if(itv.metadata().getLabel() == label)
          return nullptr;
        return new Command::ChangeElementLabel<IntervalModel>{itv, label};
      });
    };
    connect(m_label, &QLineEdit::returnPressed, this, setLabel);
    connect(m_label, &QLineEdit::editingFinished, this, [this, setLabel] {
      // Left without a text, those that have several labels keep them
      if(m_label->isModified()
         && !(m_label->text().isEmpty() && !m_label->placeholderText().isEmpty()))
        setLabel();
    });
    parts.push_back(top);

    auto timing = section(tr("Timing"), Part::Timing);
    auto& rows = timing->rows();
    m_duration = new SharedTime{tr("Duration"), QString{}};
    m_duration->setObjectName(QStringLiteral("SharedDuration"));
    rows.addRow(tr("Duration"), m_duration);
    m_hasMin = new QCheckBox;
    m_hasMin->setObjectName(QStringLiteral("SharedHasMinimum"));
    m_min = new SharedTime{tr("Minimum"), tr("None")};
    m_min->setObjectName(QStringLiteral("SharedMinimum"));
    rows.addRow(tr("Minimum"), m_hasMin, m_min);
    m_hasMax = new QCheckBox;
    m_hasMax->setObjectName(QStringLiteral("SharedHasMaximum"));
    m_max = new SharedTime{tr("Maximum"), tr("No limit")};
    m_max->setObjectName(QStringLiteral("SharedMaximum"));
    rows.addRow(tr("Maximum"), m_hasMax, m_max);
    m_quantization = new score::QuantificationWidget;
    rows.addRow(tr("Quantization"), m_quantization);
    m_scenes = new QComboBox;
    m_scenes->setObjectName(QStringLiteral("SharedSceneLevel"));
    fillSceneLevels(*m_scenes);
    rows.addRow(tr("Scenes"), m_scenes);
    connect(m_scenes, &QComboBox::activated, this, [this](int i) {
      setSceneLevel(m_intervals, SceneLevel(m_scenes->itemData(i).toInt()), context());
      schedule();
    });
    parts.push_back(timing);

    connect(&m_duration->m_time, &score::TimeSpinBox::editingFinished, this, [this] {
      if(!m_duration->edited())
        return;
      const TimeVal t = m_duration->m_time.time();
      const auto& mode = context()
                             .app.guiApplicationPlugin<ScenarioApplicationPlugin>()
                             .editionSettings();
      const auto& resizers = context().app.interfaces<IntervalResizerList>();
      // Intervals that start apart and end together cannot all last as long: the
      // first one sets the end, the others would move it again
      ossia::hash_set<const TimeSyncModel*> ends;
      edit([&](const IntervalModel& itv) -> score::Command* {
        if(const auto* scenario = dynamic_cast<const ScenarioInterface*>(itv.parent());
           scenario && !ends.insert(&endTimeSync(itv, *scenario)).second)
          return nullptr;
        auto* resizer = resizers.find(itv);
        if(!resizer || itv.duration.defaultDuration() == t)
          return nullptr;
        return resizer->make(itv, t, mode.expandMode(), LockMode::Free);
      }, [](const Before& before) {
        return ossia::any_of(before, [](const auto& b) {
          return b.first->duration.defaultDuration() != b.second;
        });
      });
    });

    connect(&m_min->m_time, &score::TimeSpinBox::editingFinished, this, [this] {
      if(!m_min->edited())
        return;
      const TimeVal t = m_min->m_time.time();
      edit([&](const IntervalModel& itv) -> score::Command* {
        if(itv.duration.isRigid())
          return nullptr;
        const TimeVal min = std::min(t, itv.duration.defaultDuration());
        if(itv.duration.minDuration() == min && !itv.duration.isMinNull())
          return nullptr;
        return new Command::SetMinDuration{itv, min, false};
      });
    });

    connect(&m_max->m_time, &score::TimeSpinBox::editingFinished, this, [this] {
      if(!m_max->edited())
        return;
      const TimeVal t = m_max->m_time.time();
      edit([&](const IntervalModel& itv) -> score::Command* {
        if(itv.duration.isRigid())
          return nullptr;
        const TimeVal max = std::max(t, itv.duration.defaultDuration());
        if(itv.duration.maxDuration() == max && !itv.duration.isMaxInfinite())
          return nullptr;
        return new Command::SetMaxDuration{itv, max, false};
      });
    });

    // What changed while a time was being typed was not shown
    for(auto* field : {m_duration, m_min, m_max})
      connect(&field->m_time, &score::TimeSpinBox::editorClosed, this,
              [this] { schedule(); });

    connect(m_hasMin, &QCheckBox::clicked, this, [this] {
      const bool b = m_hasMin->checkState() != Qt::Unchecked;
      edit([&](const IntervalModel& itv) -> score::Command* {
        if(itv.duration.isRigid() || itv.duration.isMinNull() == !b)
          return nullptr;
        return new Command::SetMinDuration{itv, itv.duration.minDuration(), !b};
      });
    });
    connect(m_hasMax, &QCheckBox::clicked, this, [this] {
      const bool b = m_hasMax->checkState() != Qt::Unchecked;
      edit([&](const IntervalModel& itv) -> score::Command* {
        if(itv.duration.isRigid() || itv.duration.isMaxInfinite() == !b)
          return nullptr;
        // As when it is given to one interval
        const TimeVal max
            = b ? itv.duration.defaultDuration() * 1.2 : itv.duration.maxDuration();
        return new Command::SetMaxDuration{itv, max, !b};
      });
    });
    connect(
        m_quantization, &score::QuantificationWidget::quantificationChanged, this,
        [this](double v) {
      edit([&](const IntervalModel& itv) -> score::Command* {
        if(itv.quantizationRate() == v)
          return nullptr;
        return new Command::SetIntervalQuantizationRate{itv, v};
      });
    });

    for(const auto& itv : m_intervals)
    {
      con(itv->duration, &IntervalDurations::defaultDurationChanged, this,
          [this] { schedule(); });
      con(itv->duration, &IntervalDurations::minDurationChanged, this,
          [this] { schedule(); });
      con(itv->duration, &IntervalDurations::maxDurationChanged, this,
          [this] { schedule(); });
      con(itv->duration, &IntervalDurations::minNullChanged, this,
          [this] { schedule(); });
      con(itv->duration, &IntervalDurations::maxInfiniteChanged, this,
          [this] { schedule(); });
      con(itv->duration, &IntervalDurations::rigidityChanged, this,
          [this] { schedule(); });
      con(*itv, &IntervalModel::quantizationRateChanged, this, [this] { schedule(); });
      con(*itv, &IntervalModel::scenesChanged, this, [this] { schedule(); });
      con(itv->metadata(), &score::ModelMetadata::ColorChanged, this,
          [this] { schedule(); });
      con(itv->metadata(), &score::ModelMetadata::LabelChanged, this,
          [this] { schedule(); });
    }
  }

  // The objects: each name selects it alone
  const score::SelectionDispatcher disp{context().selectionStack};
  auto time = [](const QString& what) {
    auto t = new score::TimeSpinBox;
    t->setEnabled(false);
    t->setToolTip(what);
    t->setAccessibleName(what);
    return t;
  };
  auto list = [&](const QString& title, Part part, const auto& objects, auto fill) {
    if(objects.empty())
      return;
    auto section = this->section(title, part);
    for(const auto* obj : objects)
    {
      auto row = new QWidget;
      auto lay = new score::MarginLess<QHBoxLayout>{row};
      lay->setSpacing(3);
      lay->addWidget(new Inspector::ObjectLink{obj->metadata(), *obj, disp}, 1);
      auto start = time(tr("Start"));
      start->setTime(obj->date());
      con(*obj, &std::decay_t<decltype(*obj)>::dateChanged, start,
          [start](const TimeVal& v) { start->setTime(v); });
      lay->addWidget(start, 1);
      section->rows().addRow(row);

      // What is particular to it, on a line of its own
      auto details = new QLabel;
      details->setWordWrap(true);
      details->setTextFormat(Qt::PlainText);
      details->setForegroundRole(QPalette::PlaceholderText);
      auto setDetails = [details](const QString& text) {
        details->setText(text);
        details->setVisible(!text.isEmpty());
      };
      section->rows().addRow(details);
      fill(*obj, *lay, setDetails);
    }
    parts.push_back(section);
  };
  list(
      onlyIntervals ? tr("Selected") : tr("Intervals"), Part::Intervals, intervals,
      [&](const IntervalModel& itv, QHBoxLayout& lay, auto setDetails) {
    auto duration = time(tr("Duration"));
    lay.addWidget(duration, 1);
    auto show = [this, ptr = QPointer{&itv}, duration, setDetails] {
      if(!ptr)
        return;
      auto& itv = *ptr;
      auto& dur = itv.duration;
      duration->setTime(dur.defaultDuration());
      QStringList text;
      if(!dur.isRigid())
        text.push_back(
            tr("Flexible: %1 to %2")
                .arg(dur.isMinNull() ? QStringLiteral("0") : dur.minDuration().toString())
                .arg(
                    dur.isMaxInfinite() ? QStringLiteral("∞")
                                        : dur.maxDuration().toString()));
      QStringList processes;
      processes.reserve(int(itv.processes.size()));
      for(const auto& p : itv.processes)
      {
        processes.push_back(p.prettyName());
        con(p, &Process::ProcessModel::prettyNameChanged, this,
            &SummaryInspectorWidget::schedule, Qt::UniqueConnection);
      }
      if(!processes.empty())
        text.push_back(processes.join(QStringLiteral(", ")));
      setDetails(text.join(QLatin1Char('\n')));
    };
    show();
    m_rows.push_back(show);
    auto& dur = itv.duration;
    con(dur, &IntervalDurations::defaultDurationChanged, duration, show);
    con(dur, &IntervalDurations::minDurationChanged, duration, show);
    con(dur, &IntervalDurations::maxDurationChanged, duration, show);
    con(dur, &IntervalDurations::minNullChanged, duration, show);
    con(dur, &IntervalDurations::maxInfiniteChanged, duration, show);
    con(dur, &IntervalDurations::rigidityChanged, duration, show);
  });
  list(
      tr("Syncs"), Part::Syncs, syncs,
      [](const TimeSyncModel& sync, QHBoxLayout& lay, auto setDetails) {
    auto show = [&sync, setDetails] {
      setDetails(sync.active() ? sync.expression().toString() : QString{});
    };
    show();
    con(sync, &TimeSyncModel::triggerChanged, lay.parentWidget(), show);
    con(sync, &TimeSyncModel::activeChanged, lay.parentWidget(), show);
  });
  list(
      tr("Events"), Part::Events, events,
      [](const EventModel& event, QHBoxLayout& lay, auto setDetails) {
    auto show = [&event, setDetails] {
      setDetails(event.active() ? event.condition().toString() : QString{});
    };
    show();
    con(event, &EventModel::conditionChanged, lay.parentWidget(), show);
  });

  updateAreaLayout(parts);
  refresh();
}

void SummaryInspectorWidget::schedule()
{
  if(m_pending)
    return;
  m_pending = true;
  QTimer::singleShot(0, this, [this] {
    m_pending = false;
    refresh();
  });
}

void SummaryInspectorWidget::on_processes(const Process::ProcessModel&)
{
  // Told before a process is removed: read once it is
  schedule();
}

void SummaryInspectorWidget::refresh()
{
  for(const auto& showRow : m_rows)
    showRow();
  if(!m_color)
    return;

  // Colour
  {
    const auto [first, same] = shared(m_intervals, [](const IntervalModel& i) {
      return i.metadata().getColor().getBrush().color();
    });
    if(!first)
      return;
    QColor second = *first;
    for(const auto& itv : m_intervals)
      if(itv)
        if(const auto c = itv->metadata().getColor().getBrush().color(); c != *first)
          second = c;
    m_color->setColors(*first, second);
    m_colorText->setText(same ? QString{} : tr("Mixed"));
  }

  // Not under what is being typed
  if(!m_label->isModified())
  {
    const auto [first, same] = shared(
        m_intervals, [](const IntervalModel& i) { return i.metadata().getLabel(); });
    const QString label = same ? *first : QString{};
    if(m_label->text() != label)
      m_label->setText(label);
    m_label->setPlaceholderText(same ? QString{} : tr("Mixed"));
  }

  {
    const auto [first, same] = shared(m_intervals, [](const IntervalModel& i) {
      return i.duration.defaultDuration();
    });
    m_duration->setTimes(*first, !same);
  }

  // Dragged, they stop where none of the intervals can go further
  {
    std::optional<TimeVal> shortest, longest;
    for(const auto& itv : m_intervals)
      if(itv && !itv->duration.isRigid())
      {
        const auto t = itv->duration.defaultDuration();
        shortest = std::min(shortest.value_or(t), t);
        longest = std::max(longest.value_or(t), t);
      }
    if(shortest)
    {
      m_min->m_time.setMaximumTime(*longest);
      m_max->m_time.setMinimumTime(*shortest);
    }
  }

  // Only those that can have a minimum and a maximum: rigid ones have none
  auto showLimit = [&](QCheckBox& box, SharedTime& field, auto has, auto get) {
    const auto [first, same] = shared(m_intervals, has, [](const IntervalModel& i) {
      return !i.duration.isRigid();
    });
    box.setEnabled(first.has_value());
    const QSignalBlocker block{box};
    box.setTristate(false);
    if(!first || (same && !*first))
    {
      box.setCheckState(Qt::Unchecked);
      field.setNone();
      return;
    }
    box.setCheckState(same ? Qt::Checked : Qt::PartiallyChecked);
    // Read from those that have one
    const auto [time, sameTime] = shared(m_intervals, get, has);
    field.setTimes(*time, !same || !sameTime);
  };
  showLimit(
      *m_hasMin, *m_min,
      [](const IntervalModel& i) {
    return !i.duration.isRigid() && !i.duration.isMinNull();
  },
      [](const IntervalModel& i) { return i.duration.minDuration(); });
  showLimit(
      *m_hasMax, *m_max,
      [](const IntervalModel& i) {
    return !i.duration.isRigid() && !i.duration.isMaxInfinite();
  },
      [](const IntervalModel& i) { return i.duration.maxDuration(); });

  {
    const auto [first, same] = shared(
        m_intervals, [](const IntervalModel& i) { return double(i.quantizationRate()); });
    const QSignalBlocker block{m_quantization};
    if(same)
      m_quantization->setQuantification(*first);
    else
      m_quantization->setCurrentIndex(-1);
    m_quantization->setPlaceholderText(tr("Mixed"));
  }
  {
    const auto [first, same] = shared(
        m_intervals, [](const IntervalModel& i) { return i.sceneLevel(); });
    m_scenes->setCurrentIndex(same ? m_scenes->findData(int(*first)) : -1);
    m_scenes->setPlaceholderText(tr("Mixed"));
  }
}

void SummaryInspectorWidget::update(
    const QList<const IdentifiedObjectAbstract*>& sourceElements)
{
  m_selection.assign(sourceElements.begin(), sourceElements.end());
  m_selectionTimer.start();
}

void SummaryInspectorWidget::showSelection()
{
  // Objects can be deleted in the meantime
  ossia::remove_erase_if(m_selection, [](const auto& obj) { return obj.isNull(); });
  if(m_selection.empty())
    return;

  ossia::hash_set<const EventModel*> events;
  ossia::hash_set<const TimeSyncModel*> timesyncs;
  ossia::hash_set<const IntervalModel*> intervals;
  auto scenar = dynamic_cast<ScenarioInterface*>(m_selection.front()->parent());
  auto addEvent = [&](const EventModel* ev) {
    if(!ev || !scenar)
      return;
    if(auto tn = scenar->findTimeSync(ev->timeSync()))
    {
      events.insert(ev);
      timesyncs.insert(tn);
    }
  };
  for(const auto& ptr : m_selection)
  {
    const IdentifiedObjectAbstract* elt = ptr.data();
    if(auto st = qobject_cast<const StateModel*>(elt))
      addEvent(scenar ? scenar->findEvent(st->eventId()) : nullptr);
    else if(auto ev = qobject_cast<const EventModel*>(elt))
      addEvent(ev);
    else if(auto tn = qobject_cast<const TimeSyncModel*>(elt))
      timesyncs.insert(tn);
    else if(auto cstr = qobject_cast<const IntervalModel*>(elt))
      intervals.insert(cstr);
  }
  show(
      sorted(intervals), sorted(timesyncs), sorted(events),
      m_selection.size());
}
}
