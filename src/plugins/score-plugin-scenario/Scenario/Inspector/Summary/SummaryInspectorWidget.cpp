// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "SummaryInspectorWidget.hpp"

#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/EditIntervals.hpp>
#include <Scenario/Commands/Interval/ResizeInterval.hpp>
#include <Scenario/Commands/Interval/SetMaxDuration.hpp>
#include <Scenario/Commands/Interval/SetMinDuration.hpp>
#include <Scenario/Commands/Metadata/ChangeElementColor.hpp>
#include <Scenario/Commands/Signature/SignatureCommands.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Inspector/ColorButton.hpp>
#include <Scenario/Process/ScenarioInterface.hpp>

#include <Inspector/InspectorHeader.hpp>
#include <Inspector/ObjectLink.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/InspectorSection.hpp>
#include <score/widgets/MarginLess.hpp>
#include <score/widgets/QuantificationWidget.hpp>
#include <score/widgets/TimeSpinBox.hpp>

#include <QCheckBox>
#include <QCoreApplication>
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
 * A click or Enter on "Mixed" opens the editor of the field, on the time of the
 * first object: Enter gives it to all, leaving gives nothing.
 */
class SharedTime final : public QStackedWidget
{
public:
  explicit SharedTime(const QString& none)
  {
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    m_mixed.setPlaceholderText(tr("Mixed"));
    m_mixed.setReadOnly(true);
    m_mixed.installEventFilter(this);
    m_none.setPlaceholderText(none);
    m_none.setEnabled(false);
    addWidget(&m_mixed);
    addWidget(&m_time);
    addWidget(&m_none);
  }

  void setNone() { setCurrentWidget(&m_none); }
  void setTimes(const TimeVal& first, bool mixed)
  {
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
    if(event->type() == QEvent::MouseButtonPress)
    {
      open();
      return true;
    }
    if(event->type() == QEvent::KeyPress)
    {
      const int key = static_cast<QKeyEvent*>(event)->key();
      if(key == Qt::Key_Return || key == Qt::Key_Enter || key == Qt::Key_F2)
      {
        open();
        return true;
      }
    }
    return false;
  }

  void open()
  {
    m_time.setGeometry(rect());
    setCurrentWidget(&m_time);
    // The field types its time in an editor that a double click opens
    const QPointF pos{m_time.rect().center()};
    QMouseEvent click{QEvent::MouseButtonDblClick, pos, m_time.mapToGlobal(pos),
                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier};
    QCoreApplication::sendEvent(&m_time, &click);
    auto* edit = m_time.findChild<QLineEdit*>();
    if(!edit)
      return;
    edit->setFocus();
    connect(edit, &QLineEdit::returnPressed, this, [this] { m_confirmed = true; });
    // After the field, which has told already if the time is another one
    connect(edit, &QLineEdit::editingFinished, this, [this, done = false]() mutable {
      if(std::exchange(done, true))
        return;
      if(m_time.time() == m_first)
      {
        if(m_confirmed)
          m_time.editingFinished();
        else
          setCurrentWidget(&m_mixed);
      }
      m_confirmed = false;
    });
  }

  QLineEdit m_mixed;
  QLineEdit m_none;
  TimeVal m_first{};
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
auto shared(const std::vector<QPointer<const IntervalModel>>& itvs, F&& get)
{
  std::optional<std::decay_t<decltype(get(*itvs.front()))>> first;
  bool same = true;
  for(const auto& itv : itvs)
  {
    if(!itv)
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
  show(sorted(intervals), sorted(timesyncs), sorted(events), selected);
}

SummaryInspectorWidget::~SummaryInspectorWidget() { }

template <typename F>
void SummaryInspectorWidget::edit(F&& makeCommand)
{
  Command::Macro m{new Command::EditIntervals, context()};
  bool any = false;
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
  if(any)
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
    parts.push_back(top);

    auto timing = new Inspector::Section{tr("Timing"), this};
    auto& rows = timing->rows();
    m_duration = new SharedTime{QString{}};
    m_duration->setObjectName(QStringLiteral("SharedDuration"));
    m_durationField = new Inspector::CheckedField{m_duration};
    rows.addRow(tr("Duration"), m_durationField);
    m_hasMin = new QCheckBox;
    m_hasMin->setObjectName(QStringLiteral("SharedHasMinimum"));
    m_min = new SharedTime{tr("None")};
    m_min->setObjectName(QStringLiteral("SharedMinimum"));
    m_minField = new Inspector::CheckedField{m_min};
    rows.addRow(tr("Minimum"), m_hasMin, m_minField);
    m_hasMax = new QCheckBox;
    m_hasMax->setObjectName(QStringLiteral("SharedHasMaximum"));
    m_max = new SharedTime{tr("No limit")};
    m_max->setObjectName(QStringLiteral("SharedMaximum"));
    m_maxField = new Inspector::CheckedField{m_max};
    rows.addRow(tr("Maximum"), m_hasMax, m_maxField);
    m_quantization = new score::QuantificationWidget;
    rows.addRow(tr("Quantization"), m_quantization);
    parts.push_back(timing);

    connect(&m_duration->m_time, &score::TimeSpinBox::editingFinished, this, [this] {
      if(!m_duration->edited())
        return;
      const TimeVal t = m_duration->m_time.time();
      const auto& mode = context()
                             .app.guiApplicationPlugin<ScenarioApplicationPlugin>()
                             .editionSettings();
      const auto& resizers = context().app.interfaces<IntervalResizerList>();
      edit([&](const IntervalModel& itv) -> score::Command* {
        auto* resizer = resizers.find(itv);
        if(!resizer || itv.duration.defaultDuration() == t)
          return nullptr;
        return resizer->make(itv, t, mode.expandMode(), LockMode::Free);
      });
      const bool all = std::all_of(m_intervals.begin(), m_intervals.end(), [&](auto& i) {
        return !i || i->duration.defaultDuration() == t;
      });
      if(all)
        m_durationField->accept();
      else
        m_durationField->refuse(tr("Some are limited by the objects around them."));
    });

    connect(&m_min->m_time, &score::TimeSpinBox::editingFinished, this, [this] {
      if(!m_min->edited())
        return;
      const TimeVal t = m_min->m_time.time();
      bool all = true;
      edit([&](const IntervalModel& itv) -> score::Command* {
        if(itv.duration.isRigid()
           || (itv.duration.minDuration() == t && !itv.duration.isMinNull()))
          return nullptr;
        if(t >= itv.duration.defaultDuration())
        {
          all = false;
          return nullptr;
        }
        return new Command::SetMinDuration{itv, t, false};
      });
      if(all)
        m_minField->accept();
      else
        m_minField->refuse(tr("Refused: longer than the duration."));
    });

    connect(&m_max->m_time, &score::TimeSpinBox::editingFinished, this, [this] {
      if(!m_max->edited())
        return;
      const TimeVal t = m_max->m_time.time();
      bool all = true;
      edit([&](const IntervalModel& itv) -> score::Command* {
        if(itv.duration.isRigid()
           || (itv.duration.maxDuration() == t && !itv.duration.isMaxInfinite()))
          return nullptr;
        if(t < itv.duration.defaultDuration())
        {
          all = false;
          return nullptr;
        }
        return new Command::SetMaxDuration{itv, t, false};
      });
      if(all)
        m_maxField->accept();
      else
        m_maxField->refuse(tr("Refused: shorter than the duration."));
    });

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
          [this] { modelChanged(); });
      con(itv->duration, &IntervalDurations::minDurationChanged, this,
          [this] { modelChanged(); });
      con(itv->duration, &IntervalDurations::maxDurationChanged, this,
          [this] { modelChanged(); });
      con(itv->duration, &IntervalDurations::minNullChanged, this,
          [this] { modelChanged(); });
      con(itv->duration, &IntervalDurations::maxInfiniteChanged, this,
          [this] { modelChanged(); });
      con(itv->duration, &IntervalDurations::rigidityChanged, this,
          [this] { modelChanged(); });
      con(*itv, &IntervalModel::quantizationRateChanged, this, [this] { modelChanged(); });
      con(itv->metadata(), &score::ModelMetadata::ColorChanged, this,
          [this] { modelChanged(); });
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
  auto list = [&](const QString& title, const auto& objects, auto fill) {
    if(objects.empty())
      return;
    auto section = new Inspector::Section{title, this};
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
      onlyIntervals ? tr("Selected") : tr("Intervals"), intervals,
      [&](const IntervalModel& itv, QHBoxLayout& lay, auto setDetails) {
    auto duration = time(tr("Duration"));
    lay.addWidget(duration, 1);
    auto show = [&itv, duration, setDetails] {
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
      for(const auto& p : itv.processes)
        processes.push_back(p.prettyName());
      if(!processes.empty())
        text.push_back(processes.join(QStringLiteral(", ")));
      setDetails(text.join(QLatin1Char('\n')));
    };
    show();
    auto& dur = itv.duration;
    con(dur, &IntervalDurations::defaultDurationChanged, duration, show);
    con(dur, &IntervalDurations::minDurationChanged, duration, show);
    con(dur, &IntervalDurations::maxDurationChanged, duration, show);
    con(dur, &IntervalDurations::minNullChanged, duration, show);
    con(dur, &IntervalDurations::maxInfiniteChanged, duration, show);
    con(dur, &IntervalDurations::rigidityChanged, duration, show);
  });
  list(
      tr("Syncs"), syncs,
      [](const TimeSyncModel& sync, QHBoxLayout& lay, auto setDetails) {
    auto show = [&sync, setDetails] {
      setDetails(sync.active() ? sync.expression().toString() : QString{});
    };
    show();
    con(sync, &TimeSyncModel::triggerChanged, lay.parentWidget(), show);
    con(sync, &TimeSyncModel::activeChanged, lay.parentWidget(), show);
  });
  list(
      tr("Events"), events,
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

void SummaryInspectorWidget::modelChanged()
{
  m_durationField->accept();
  m_minField->accept();
  m_maxField->accept();
  schedule();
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

void SummaryInspectorWidget::refresh()
{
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

  {
    const auto [first, same] = shared(m_intervals, [](const IntervalModel& i) {
      return i.duration.defaultDuration();
    });
    m_duration->setTimes(*first, !same);
  }

  // Only those that can have a minimum and a maximum: rigid ones have none
  std::vector<QPointer<const IntervalModel>> flexible;
  flexible.reserve(m_intervals.size());
  for(const auto& itv : m_intervals)
    if(itv && !itv->duration.isRigid())
      flexible.push_back(itv);

  auto showLimit = [&](QCheckBox& box, SharedTime& field, auto has, auto get) {
    box.setEnabled(!flexible.empty());
    const auto [first, same] = shared(flexible, has);
    const QSignalBlocker block{box};
    box.setTristate(false);
    if(!first || (same && !*first))
    {
      box.setCheckState(Qt::Unchecked);
      field.setNone();
      return;
    }
    box.setCheckState(same ? Qt::Checked : Qt::PartiallyChecked);
    const auto [time, sameTime] = shared(flexible, get);
    field.setTimes(*time, !same || !sameTime);
  };
  showLimit(
      *m_hasMin, *m_min, [](const IntervalModel& i) { return !i.duration.isMinNull(); },
      [](const IntervalModel& i) { return i.duration.minDuration(); });
  showLimit(
      *m_hasMax, *m_max,
      [](const IntervalModel& i) { return !i.duration.isMaxInfinite(); },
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
}

void SummaryInspectorWidget::update(
    const QList<const IdentifiedObjectAbstract*>& sourceElements)
{
  ossia::hash_set<const EventModel*> events;
  ossia::hash_set<const TimeSyncModel*> timesyncs;
  ossia::hash_set<const IntervalModel*> intervals;
  auto scenar = dynamic_cast<ScenarioInterface*>(sourceElements[0]->parent());
  auto addEvent = [&](const EventModel* ev) {
    if(!ev || !scenar)
      return;
    if(auto tn = scenar->findTimeSync(ev->timeSync()))
    {
      events.insert(ev);
      timesyncs.insert(tn);
    }
  };
  for(auto elt : sourceElements)
  {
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
      std::size_t(sourceElements.size()));
}
}
