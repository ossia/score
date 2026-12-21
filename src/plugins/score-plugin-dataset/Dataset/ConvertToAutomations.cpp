#include "ConvertToAutomations.hpp"

#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/ProcessMimeSerialization.hpp>

#include <Curve/Segment/PointArray/PointArraySegment.hpp>

#include <Automation/AutomationModel.hpp>
#include <Automation/Commands/InitAutomation.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <score/document/DocumentContext.hpp>

#include <ossia/math/safe_math.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <QApplication>
#include <QMessageBox>

#include <Dataset/Commands/Commands.hpp>
#include <Dataset/Model.hpp>
#include <Dataset/Playback.hpp>

#include <cmath>
#include <limits>

namespace Dataset
{
AutomationCurves automationCurves(const ProcessModel& proc)
{
  AutomationCurves res;
  res.duration = proc.duration();
  const auto& tp = proc.table();
  if(!tp || tp->rows <= 0)
    return res;
  const Table& t = *tp;
  // The rows where they play: on the calendar when the time scale is
  Rows played{t};
  played.calendar = proc.calendar();
  const auto span = Playback::computeSpan(played, proc.range());
  if(span.empty())
    return res;

  if(proc.timing() == Timing::Internal && span.dataNs > 0)
  {
    float speed = ossia::convert<float>(proc.speed().value());
    if(!(speed > 0.f))
      speed = 1.f;
    // A slow speed can stretch a long span past what a duration holds, which
    // is infinite from ossia::time_value::infinite_min: the process's
    // duration is kept then
    const double flicks = double(span.dataNs)
                          * Playback::internalFlicksPerNs(speed, proc.timeScale().ratio());
    if(flicks < double(ossia::time_value::infinite_min))
      res.duration = TimeVal{ossia::time_value{std::llround(flicks)}};
  }

  const bool step = proc.interpolation() == Interpolation::Step;
  std::vector<QPointF> stairs;
  const auto cols = proc.outputColumns();
  for(int col : cols)
  {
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
        res.empty.push_back(c.name);
      else
        res.curves.push_back(std::move(c));
    }
  }
  return res;
}

ConvertedAutomations
convertToAutomations(const ProcessModel& proc, const score::DocumentContext& ctx)
{
  ConvertedAutomations res;
  auto* interval = qobject_cast<Scenario::IntervalModel*>(proc.parent());
  if(!interval)
    return res;

  res.refused = cannotConvert(proc);
  if(!res.refused.isEmpty())
    return res;

  auto curves = automationCurves(proc);
  res.skipped = std::move(curves.skipped);
  res.empty = std::move(curves.empty);
  if(curves.curves.empty())
    return res;

  Scenario::Command::Macro m{new ConvertToAutomationsMacro, ctx};
  const auto key = Metadata<ConcreteKey_k, Automation::ProcessModel>::get();
  res.created.reserve(curves.curves.size());
  for(auto& c : curves.curves)
  {
    // A slot each: createProcessInNewSlot puts a process without the
    // PutInNewSlot flag, as an automation, in the first slot there is
    auto* p = m.createProcess(
        *interval, Process::ProcessData{key, c.name, {}},
        Scenario::newProcessPosition(*interval));
    if(!p)
      continue;
    m.addLayerInNewSlot(*interval, *p);
    auto& autom = *safe_cast<Automation::ProcessModel*>(p);
    if(autom.duration() != curves.duration)
      m.submit(new Process::SetDuration{autom, curves.duration, ExpandMode::Scale});
    m.submit(new Automation::InitAutomation{
        autom, State::AddressAccessor{}, c.min, c.max, std::move(c.segments)});
    res.created.push_back(p);
  }
  m.commit();
  return res;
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
  const auto res = convertToAutomations(*p, ctx);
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
  if(res.skipped.isEmpty() && res.empty.isEmpty())
    return;

  // Not modal: the automations are there already, this only tells what is not
  QStringList text;
  if(!res.skipped.isEmpty())
    text.push_back(QObject::tr("Skipped, not fixed-size numbers: %1")
                       .arg(res.skipped.join(QStringLiteral(", "))));
  if(!res.empty.isEmpty())
    text.push_back(QObject::tr("Skipped, no values in the rows played: %1")
                       .arg(res.empty.join(QStringLiteral(", "))));
  auto* box = new QMessageBox{
      QMessageBox::Information, title(), text.join(QStringLiteral("\n")),
      QMessageBox::Ok, qApp->activeWindow()};
  box->setAttribute(Qt::WA_DeleteOnClose);
  box->setObjectName(QStringLiteral("DatasetSkippedColumns"));
  box->open();
}
}
