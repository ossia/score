#include "ConvertToAutomations.hpp"

#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/ProcessMimeSerialization.hpp>

#include <Curve/Segment/PointArray/PointArraySegment.hpp>

#include <Automation/AutomationModel.hpp>
#include <Automation/Commands/InitAutomation.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddLayerInNewSlot.hpp>
#include <Scenario/Commands/Interval/Rack/Slot/AddLayerModelToSlot.hpp>
#include <Scenario/Commands/Interval/Rack/SwapSlots.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <score/command/Dispatchers/RuntimeDispatcher.hpp>
#include <score/document/DocumentContext.hpp>

#include <ossia/math/safe_math.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <QApplication>
#include <QMessageBox>
#include <QPointer>
#include <QProgressDialog>
#include <QTimer>

#include <Dataset/Commands/Commands.hpp>
#include <Dataset/Model.hpp>
#include <Dataset/Playback.hpp>
#include <Dataset/Reader.hpp>
#include <Dataset/WorkerReplies.hpp>

#include <score/tools/ThreadPool.hpp>

#include <cmath>
#include <limits>

namespace Dataset
{
AutomationSource AutomationSource::of(const ProcessModel& proc)
{
  return AutomationSource{
      .table = proc.table(),
      .calendar = proc.calendar(),
      .range = proc.range(),
      .timing = proc.timing(),
      .speed = ossia::convert<float>(proc.speed().value()),
      .timeScale = proc.timeScale().ratio(),
      .interpolation = proc.interpolation(),
      .columns = proc.outputColumns(),
      .duration = proc.duration(),
      .startOffset = proc.startOffset()};
}

AutomationCurves automationCurves(const ProcessModel& proc)
{
  return automationCurves(AutomationSource::of(proc));
}

AutomationCurves automationCurves(const AutomationSource& src, Progress* progress)
{
  AutomationCurves res;
  res.duration = src.duration;
  const auto& tp = src.table;
  if(!tp || tp->rows <= 0)
    return res;
  const Table& t = *tp;
  // The rows where they play: on the calendar when the time scale is
  Rows played{t};
  played.calendar = src.calendar;
  const auto span = Playback::computeSpan(played, src.range);
  if(span.empty())
    return res;

  if(src.timing == Timing::Internal && span.dataNs > 0)
  {
    float speed = src.speed;
    if(!(speed > 0.f))
      speed = 1.f;
    // A slow speed can stretch a long span past what a duration holds, which
    // is infinite from ossia::time_value::infinite_min: the process's
    // duration is kept then
    const double flicks
        = double(span.dataNs) * Playback::internalFlicksPerNs(speed, src.timeScale);
    if(flicks < double(ossia::time_value::infinite_min))
      res.duration = TimeVal{ossia::time_value{std::llround(flicks)}};
  }

  const bool step = src.interpolation == Interpolation::Step;
  std::vector<QPointF> stairs;
  const auto& cols = src.columns;
  // The curves to make, for the progress: a float each
  int64_t total = 0, made = 0;
  for(int col : cols)
    if(col >= 0 && col < std::ssize(t.columns) && t.columns[col].storage == Storage::Numeric)
      total += t.columns[col].width;
  if(progress)
    progress->set(0, total);
  for(int col : cols)
  {
    if(progress && progress->cancelled())
      return {};
    const auto& info = t.columns[col];
    if(info.storage != Storage::Numeric)
    {
      res.skipped.push_back(QString::fromStdString(info.name));
      continue;
    }

    double lo = info.min, hi = info.max;
    if(info.type == ossia::val_type::BOOL)
    {
      lo = 0.;
      hi = 1.;
    }
    else if(!(hi > lo))
    {
      // A constant: in the middle of the range, as the layer draws it; wider
      // where 1 is below the precision of the value
      const double pad = std::max(1., std::abs(lo) * 0x1p-20);
      lo -= pad;
      hi += pad;
    }
    const double range = hi - lo;

    for(uint32_t k = 0; k < info.width; k++)
    {
      if(progress)
      {
        if(progress->cancelled())
          return {};
        progress->set(made++, total);
      }
      const float* base = t.numericBlocks[info.offset].data() + k;
      const auto y = [&](int64_t row) {
        const float v = base[row * info.width];
        if(!ossia::safe_isfinite(v))
          return missingNumber<double>();
        return (double(v) - lo) / range;
      };

      AutomationCurve c;
      c.column = col;
      c.component = int(k);
      c.min = lo;
      c.max = hi;
      c.name = QString::fromStdString(info.name);
      if(info.width > 1)
        c.name += QStringLiteral(".%1").arg(k);

      if(span.dataNs > 0)
      {
        const double dataNs = double(span.dataNs);
        const auto at = [&](std::size_t i) {
          const int64_t row = span.first + int64_t(i);
          return QPointF{double(Playback::rowTime(played, span, row)) / dataNs, y(row)};
        };
        const std::size_t n = std::size_t(span.last - span.first + 1);
        // A boolean plays as steps whatever the interpolation
        if(step || info.type == ossia::val_type::BOOL)
        {
          // Each value plays from its row on, as the Dataset plays it; the
          // value before holds up to the abscissa just before. A vertical
          // segment would play the new value one step after the row, and
          // the last row not at all.
          stairs.clear();
          stairs.reserve(2 * n);
          for(std::size_t i = 0; i < n; i++)
          {
            const QPointF p = at(i);
            if(!ossia::safe_isfinite(p.y()))
              continue;
            // Rows at one time: the last one plays from there
            if(!stairs.empty() && p.x() <= stairs.back().x())
              stairs.pop_back();
            if(!stairs.empty() && p.y() != stairs.back().y())
            {
              const QPointF last = stairs.back();
              if(const double before = std::nextafter(p.x(), last.x()); before > last.x())
                stairs.emplace_back(before, last.y());
            }
            stairs.push_back(p);
          }
          c.segments = Curve::curveFromPoints(stairs);
        }
        else
        {
          c.segments = Curve::curveFromPoints(Curve::PointsRef::of(n, at));
        }
      }
      else
      {
        // All the rows at one time: what plays is the last valid one
        for(int64_t row = span.last; row >= span.first; row--)
          if(const double v = y(row); ossia::safe_isfinite(v))
          {
            const QPointF p{0., v};
            c.segments = Curve::curveFromPoints(std::span<const QPointF>{&p, 1});
            break;
          }
      }
      // No value in the rows played: an automation would play its default
      // curve, which is no data
      if(c.segments.empty())
      {
        res.empty.push_back(c.name);
      }
      else
      {
        res.linear = res.linear
                     || (src.interpolation == Interpolation::Cubic
                         && info.type != ossia::val_type::BOOL);
        res.curves.push_back(std::move(c));
      }
    }
  }
  return res;
}

namespace
{
//! The automations of @p curves in the interval of @p proc, as one undo step
ConvertedAutomations makeAutomations(
    const ProcessModel& proc, AutomationCurves curves, const score::DocumentContext& ctx)
{
  ConvertedAutomations res;
  auto* interval = qobject_cast<Scenario::IntervalModel*>(proc.parent());
  if(!interval)
    return res;
  res.skipped = std::move(curves.skipped);
  res.empty = std::move(curves.empty);
  res.linear = curves.linear;
  if(curves.curves.empty())
    return res;

  Scenario::Command::Macro m{new ConvertToAutomationsMacro, ctx};
  score::Dispatcher_T disp{m};
  const auto key = Metadata<ConcreteKey_k, Automation::ProcessModel>::get();
  res.created.reserve(curves.curves.size());
  std::optional<int> shared;
  for(auto& c : curves.curves)
  {
    auto* p = m.createProcess(
        *interval, Process::ProcessData{key, c.name, {}},
        Scenario::newProcessPosition(*interval));
    if(!p)
      continue;
    // Under the slots of the interval, which hold the Dataset
    placeAutomation(*interval, *p, AutomationSlots::Each, shared, disp);
    setupAutomation(*p, std::move(c), curves.duration, disp);
    // From where the Dataset starts, as it plays
    if(proc.startOffset() != TimeVal{})
      disp.submit(new Process::SetStartOffset{*p, proc.startOffset()});
    res.created.push_back(p);
  }
  m.commit();
  return res;
}

//! A conversion on a worker: its progress dialog, and where the curves come
//! back. A child of the process, gone with it, and with it the replies.
class Conversion final : public QObject
{
public:
  Conversion(ProcessModel& proc, const score::DocumentContext& ctx,
             std::function<void(const ConvertedAutomations&)> done)
      : QObject{&proc}
      , m_proc{proc}
      , m_ctx{ctx}
      , m_source{AutomationSource::of(proc)}
      , m_done{std::move(done)}
  {
    if(qobject_cast<QApplication*>(qApp))
    {
      m_dialog = new QProgressDialog{
          QObject::tr("Making the automations of %1...").arg(proc.prettyName()),
          QObject::tr("Cancel"), 0, 1000, qApp->activeWindow()};
      m_dialog->setAttribute(Qt::WA_DeleteOnClose);
      m_dialog->setObjectName(QStringLiteral("DatasetConverting"));
      m_dialog->setWindowTitle(QObject::tr("Convert to automations"));
      m_dialog->setMinimumDuration(300);
      m_dialog->setValue(0);
      QObject::connect(m_dialog, &QProgressDialog::canceled, this, [this] {
        m_progress->cancel = true;
      });
      m_poll.setInterval(50);
      QObject::connect(&m_poll, &QTimer::timeout, this, [this] {
        const int64_t total = m_progress->total.load(std::memory_order_relaxed);
        const int64_t done = m_progress->done.load(std::memory_order_relaxed);
        if(m_dialog && total > 0)
          m_dialog->setValue(int(1000 * done / total));
      });
      m_poll.start();
    }
    score::TaskPool::instance().post(
        [src = std::make_shared<const AutomationSource>(m_source), progress = m_progress,
         reply = m_replies.handle(), this] {
      try
      {
        auto curves
            = std::make_shared<AutomationCurves>(automationCurves(*src, progress.get()));
        reply.post([this, curves] { finish(std::move(*curves)); });
      }
      catch(...)
      {
        reply.post([this, why = exceptionText(std::current_exception())] {
          finish({}, why);
        });
      }
    });
  }
  ~Conversion() override
  {
    m_progress->cancel = true;
    if(m_dialog)
      m_dialog->close();
  }

private:
  //! @p failed: why the curves could not be made
  void finish(AutomationCurves curves, const QString& failed = {})
  {
    m_poll.stop();
    const bool cancelled = m_progress->cancelled();
    // Closed, a progress dialog says it is cancelled
    if(m_dialog)
    {
      m_dialog->disconnect(this);
      m_dialog->close();
    }
    ConvertedAutomations res;
    if(!failed.isEmpty())
      res.refused = failed;
    else if(cancelled)
      res.refused = QObject::tr("Cancelled");
    // Edited meanwhile: the curves are not of what is there now
    else if(!(AutomationSource::of(m_proc) == m_source))
      res.refused = QObject::tr("The process changed while its automations were made");
    else
      res = makeAutomations(m_proc, std::move(curves), m_ctx);
    if(m_done)
      m_done(res);
    deleteLater();
  }

  ProcessModel& m_proc;
  const score::DocumentContext& m_ctx;
  AutomationSource m_source;
  std::function<void(const ConvertedAutomations&)> m_done;
  std::shared_ptr<Progress> m_progress{std::make_shared<Progress>()};
  QPointer<QProgressDialog> m_dialog;
  QTimer m_poll;
  // Last: closed first, before what a reply would use
  WorkerReplies m_replies{this};
};
}

ConvertedAutomations
convertToAutomations(const ProcessModel& proc, const score::DocumentContext& ctx)
{
  ConvertedAutomations res;
  if(!qobject_cast<Scenario::IntervalModel*>(proc.parent()))
    return res;
  res.refused = cannotConvert(proc);
  if(!res.refused.isEmpty())
    return res;
  return makeAutomations(proc, automationCurves(proc), ctx);
}

void convertToAutomationsOnWorker(
    ProcessModel& proc, const score::DocumentContext& ctx,
    std::function<void(const ConvertedAutomations&)> done)
{
  ConvertedAutomations res;
  if(qobject_cast<Scenario::IntervalModel*>(proc.parent()))
    res.refused = cannotConvert(proc);
  if(!qobject_cast<Scenario::IntervalModel*>(proc.parent()) || !res.refused.isEmpty())
  {
    if(done)
      done(res);
    return;
  }
  new Conversion{proc, ctx, std::move(done)};
}

void setupAutomation(
    Process::ProcessModel& p, AutomationCurve c, const TimeVal& duration,
    score::Dispatcher& disp)
{
  auto& autom = *safe_cast<Automation::ProcessModel*>(&p);
  if(autom.duration() != duration)
    disp.submit(new Process::SetDuration{autom, duration, ExpandMode::Scale});
  disp.submit(new Automation::InitAutomation{
      autom, State::AddressAccessor{}, c.min, c.max, std::move(c.segments)});
}

void placeAutomation(
    const Scenario::IntervalModel& interval, const Process::ProcessModel& automation,
    AutomationSlots slots, std::optional<int>& shared, score::Dispatcher& disp)
{
  const auto& rack = interval.smallView();
  const int count = int(rack.size());
  int slot = -1;
  for(int i = 0; i < count && slot < 0; i++)
    if(ossia::contains(rack[i].processes, automation.id()))
      slot = i;

  if(slots == AutomationSlots::Each)
  {
    // createProcessInNewSlot puts a process without the PutInNewSlot flag,
    // as an automation, in the first slot there is: out of it, to the end
    if(slot < 0)
      disp.submit(new Scenario::Command::AddLayerInNewSlot{interval, automation.id()});
    else if(rack[slot].processes.size() > 1
            && rack[slot].frontProcess == automation.id())
      disp.submit(new Scenario::Command::MoveLayerInNewSlot{interval, slot, count});
    return;
  }

  if(slot >= 0)
  {
    if(!shared)
      shared = slot;
  }
  else if(shared && *shared < count)
  {
    disp.submit(new Scenario::Command::AddLayerModelToSlot{
        Scenario::SlotPath{interval, *shared}, automation});
  }
  else
  {
    disp.submit(new Scenario::Command::AddLayerInNewSlot{interval, automation.id()});
    shared = count;
  }
}

QString cannotConvert(const ProcessModel& proc)
{
  // Its rows are not in memory, and as many points would not be either
  if(proc.stream())
    return QObject::tr("Streamed data cannot be converted to automations");
  return {};
}

QString ConvertToAutomations::title() const noexcept
{
  return QObject::tr("Convert to automations");
}

UuidKey<Process::ProcessModel> ConvertToAutomations::target() const noexcept
{
  return Metadata<ConcreteKey_k, ProcessModel>::get();
}

void ConvertToAutomations::apply(
    Process::ProcessModel& proc, const score::DocumentContext& ctx)
{
  auto* p = qobject_cast<ProcessModel*>(&proc);
  if(!p)
    return;
  convertToAutomationsOnWorker(*p, ctx, [this](const ConvertedAutomations& res) {
    report(res);
  });
}

void ConvertToAutomations::report(const ConvertedAutomations& res) const
{
  if(!qobject_cast<QApplication*>(qApp))
    return;
  if(!res.refused.isEmpty())
  {
    auto* box = new QMessageBox{
        QMessageBox::Information, title(), res.refused, QMessageBox::Ok,
        qApp->activeWindow()};
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setObjectName(QStringLiteral("DatasetCannotConvert"));
    box->open();
    return;
  }
  if(res.skipped.isEmpty() && res.empty.isEmpty() && !res.linear)
    return;

  // Not modal: the automations are there already, this only tells what is not
  QStringList text;
  if(!res.skipped.isEmpty())
    text.push_back(QObject::tr("Skipped, not fixed-size numbers: %1")
                       .arg(res.skipped.join(QStringLiteral(", "))));
  if(!res.empty.isEmpty())
    text.push_back(QObject::tr("Skipped, no values in the rows played: %1")
                       .arg(res.empty.join(QStringLiteral(", "))));
  if(res.linear)
    text.push_back(QObject::tr(
        "Cubic interpolation: the automations go in straight lines from row to row"));
  auto* box = new QMessageBox{
      QMessageBox::Information, title(), text.join(QStringLiteral("\n")),
      QMessageBox::Ok, qApp->activeWindow()};
  box->setAttribute(Qt::WA_DeleteOnClose);
  box->setObjectName(QStringLiteral("DatasetSkippedColumns"));
  box->open();
}
}
