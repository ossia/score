#include <Curve/CurveModel.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/Tempo/TempoProcess.hpp>

#include <Media/Tempo.hpp>

#include <score/document/DocumentContext.hpp>

#include <ossia/detail/flicks.hpp>

namespace Media
{

static double getRootTempo(const QObject& obj) noexcept
{
  auto& ctx = score::IDocument::documentContext(obj);
  auto& root_itv = ctx.model<Scenario::ScenarioDocumentModel>().baseInterval();
  double speed = root_itv.duration.speed();
  return speed * ossia::root_tempo;
}

static constexpr double tempoCurveToTempo(double t) noexcept
{
  return Scenario::TempoProcess::min
         + t * (Scenario::TempoProcess::max - Scenario::TempoProcess::min);
}

double tempoAtStartDate(const Process::ProcessModel& m) noexcept
{
  double tempo = [&] {
    auto parent = m.parent();
    while(parent)
    {
      if(auto itv = qobject_cast<Scenario::IntervalModel*>(parent))
      {
        auto [tempo_itv, lastFound, delta] = Scenario::closestParentWithTempo(itv);
        // A tempo curve replaces the inherited clock. The speed of its
        // interval and each interval below it still multiply that clock,
        // just as time_interval::tick_impl does for token_request::tempo.
        double speed = 1.;
        for(const QObject* p = itv; p; p = p->parent())
        {
          if(auto* interval = qobject_cast<const Scenario::IntervalModel*>(p))
          {
            speed *= interval->duration.speed();
            if(interval == tempo_itv)
              break;
          }
        }
        if(tempo_itv)
        {
          auto& process = *tempo_itv->tempoCurve();
          const auto dur = process.duration();
          const double pos = dur > TimeVal::zero() ? double(delta.impl) / dur.impl : 0.;
          if(auto value = process.curve().valueAt(pos))
            return speed * tempoCurveToTempo(*value);
        }
        return speed * ossia::root_tempo;
      }
      else
      {
        parent = parent->parent();
      }
    }

    return getRootTempo(m);
  }();

  if(tempo > 0.1)
    return tempo;
  else
    return ossia::root_tempo;
}

}
