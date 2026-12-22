#include "Schematic.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortType.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessFactory.hpp>
#include <Process/ProcessList.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/model/Skin.hpp>

#include <QPainter>

namespace Process
{

namespace
{
const LayerFactory* layerFactory(const ProcessModel& proc)
{
  // By its key first: findDefaultFactory goes through every factory
  const auto& factories = score::GUIAppContext().interfaces<LayerFactoryList>();
  const LayerFactory* fac
      = factories.score::InterfaceList<LayerFactory>::get(proc.concreteKey());
  if(!fac || !fac->matches(proc))
    fac = factories.findDefaultFactory(proc);
  return fac;
}
}

QColor schematicColor(const ProcessModel& proc)
{
  const auto fac = layerFactory(proc);
  return fac ? fac->schematicColor(proc) : outputColor(proc);
}

QRectF schematicDataRect(
    const ProcessModel& proc, const QRectF& rect, const TimeVal& duration)
{
  if(duration <= TimeVal::zero())
    return rect;
  const double perUnit = rect.width() / double(duration.impl);
  return {
      rect.left() - proc.startOffset().impl * perUnit, rect.top(),
      proc.duration().impl * perUnit, rect.height()};
}

QColor outputColor(const ProcessModel& proc)
{
  // What it makes, in order of what tells the most: a sound, a picture,
  // notes, else values
  PortType type = PortType::Message;
  bool found = false;
  for(const PortType t : {PortType::Audio, PortType::Texture, PortType::Midi,
                          PortType::Geometry})
  {
    for(const Outlet* out : proc.outlets())
      if(out->type() == t)
      {
        type = t;
        found = true;
        break;
      }
    if(found)
      break;
  }
  return portBrush(type).color();
}

void paintSchematicBlock(QPainter& p, const ProcessModel& proc, const QRectF& rect)
{
  QColor c = schematicColor(proc);
  QColor fill = c;
  fill.setAlphaF(0.30);
  p.fillRect(rect, fill);
  // Its start, as a slot's edge
  p.fillRect(QRectF{rect.left(), rect.top(), rect.width(), std::min(1., rect.height())}, c);
}

void paintSchematic(
    QPainter& p, const ProcessModel& proc, const QRectF& rect,
    const TimeVal& intervalDuration)
{
  if(rect.width() <= 0. || rect.height() <= 0. || intervalDuration <= TimeVal::zero())
    return;

  const auto fac = layerFactory(proc);

  p.save();
  p.setClipRect(rect, Qt::IntersectClip);
  // Once per loop when it loops, else across the interval
  const TimeVal loop = proc.loopDuration();
  const bool loops = proc.loops() && loop > TimeVal::zero() && loop < intervalDuration;
  const double period
      = loops ? rect.width() * (loop.impl / double(intervalDuration.impl)) : rect.width();
  // Bounded: a tiny loop over a long interval is drawn as one block
  if(loops && period < 2.)
  {
    paintSchematicBlock(p, proc, rect);
  }
  else
  {
    for(double x = rect.left(); x < rect.right(); x += period)
    {
      const QRectF r{x, rect.top(), period, rect.height()};
      if(fac)
        fac->paintSchematic(p, proc, r, loops ? loop : intervalDuration);
      else
        paintSchematicBlock(p, proc, r);
      if(!loops)
        break;
    }
  }
  p.restore();
}
}
