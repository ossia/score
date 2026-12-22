#include "CalibrationPlan.hpp"


#include <Gfx/Window/CalibrationSet.hpp>
#include <Threedim/StructuredLight.hpp>
#include <Threedim/CalibrationFiles.hpp>

#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <cmath>
#include <numeric>
#include <utility>

namespace Threedim
{
namespace
{
QString tr(const char* s)
{
  return QCoreApplication::translate("Threedim::CalibrationPlan", s);
}

std::vector<int> everyOutput(const Gfx::WindowSettings& ws)
{
  std::vector<int> all(ws.outputs.size());
  std::iota(all.begin(), all.end(), 0);
  return all;
}
}

CalibrationPlan planCalibration(
    const Gfx::WindowSettings& ws, const QString& base, const std::vector<int>& outputs,
    int minStripe, int phaseSteps)
{
  constexpr std::size_t maxProjectors = 16;
  CalibrationPlan p;
  if(ws.mode == Gfx::WindowMode::MultiWindow)
    for(int i : outputs)
      if(i >= 0 && i < (int)ws.outputs.size())
        p.outputs.push_back(i);
  if(p.outputs.empty())
  {
    p.warnings.push_back(tr("the device is not a multi-window device with outputs"));
    return p;
  }
  if(p.outputs.size() > maxProjectors)
  {
    p.warnings.push_back(
        tr("a run takes 16 projectors: output %1 and the later ones are left out")
            .arg(p.outputs[maxProjectors] + 1));
    p.outputs.resize(maxProjectors);
  }
  p.projectors = int(p.outputs.size());
  const int first = p.outputs[0];
  p.projectorSize = ws.outputs[first].windowSize;
  const QString setBase = Gfx::calibrationSetBase(base);
  for(int i : p.outputs)
  {
    const auto& o = ws.outputs[i];
    p.names.push_back(Gfx::calibrationSetName(setBase, i));
    if(o.windowSize != p.projectorSize && p.error.isEmpty())
      p.error = tr("output %1 is %2x%3 and output %4 %5x%6: the patterns of a run have one "
                   "size, calibrate them in separate runs (Outputs)")
                    .arg(i + 1)
                    .arg(o.windowSize.width())
                    .arg(o.windowSize.height())
                    .arg(first + 1)
                    .arg(p.projectorSize.width())
                    .arg(p.projectorSize.height());
    if(o.rotation != 0 || o.mirrorX || o.mirrorY)
      p.warnings.push_back(tr("output %1 is rotated or mirrored: turned off when a warp or "
                              "points map is assigned to it, which already includes it")
                               .arg(i + 1));
  }
  auto seq = sl::GraySequence::make(
      std::max(1, p.projectorSize.width()), std::max(1, p.projectorSize.height()),
      minStripe);
  if(phaseSteps > 0)
    seq.enablePhase(phaseSteps, 0, 2.2f);
  p.patternsPerProjector = seq.count();
  return p;
}

CalibrationPlan planCalibration(
    const Gfx::WindowSettings& ws, const QString& base, int minStripe, int phaseSteps)
{
  return planCalibration(ws, base, everyOutput(ws), minStripe, phaseSteps);
}

std::vector<int> parseOutputSelection(const QString& text, int count)
{
  std::vector<int> out;
  for(const auto& part : splitEntries(text.toStdString(), " \t\r\n,;"))
  {
    const auto range = QString::fromStdString(part).split('-');
    bool ok1 = false, ok2 = true;
    const qlonglong a = range[0].toLongLong(&ok1);
    const qlonglong b = range.size() > 1 ? range[1].toLongLong(&ok2) : a;
    if(!ok1 || !ok2 || range.size() > 2 || count <= 0)
      continue;
    const qlonglong lo = std::max<qlonglong>(1, std::min(a, b));
    const qlonglong hi = std::min<qlonglong>(count, std::max(a, b));
    for(qlonglong i = lo; i <= hi; i++)
      if(std::find(out.begin(), out.end(), int(i - 1)) == out.end())
        out.push_back(int(i - 1));
  }
  if(out.empty())
    for(int i = 0; i < count; i++)
      out.push_back(i);
  std::sort(out.begin(), out.end());
  return out;
}

Gfx::WindowSettings assignCalibrations(
    Gfx::WindowSettings ws, const QStringList& names, qint64 sinceMs, QStringList* notes)
{
  const auto outputs = everyOutput(ws);
  return assignCalibrations(std::move(ws), names, sinceMs, outputs, notes);
}

Gfx::WindowSettings assignCalibrations(
    Gfx::WindowSettings ws, const QStringList& names, qint64 sinceMs,
    const std::vector<int>& outputs, QStringList* notes)
{
  for(int k = 0; k < (int)outputs.size() && k < names.size(); k++)
  {
    const int i = outputs[k];
    if(i < 0 || i >= (int)ws.outputs.size())
      continue;
    auto& o = ws.outputs[i];
    QStringList off;
    if(o.blendLeft.width > 0.f || o.blendRight.width > 0.f || o.blendTop.width > 0.f
       || o.blendBottom.width > 0.f)
      off.push_back(tr("edge blends"));
    if(!o.cornerWarp.isIdentity())
      off.push_back(tr("corner pin"));
    o.blendLeft = o.blendRight = o.blendTop = o.blendBottom = {};
    o.cornerWarp = {};

    const auto old = std::exchange(o.maps, {});
    const QString oldBase = Gfx::calibrationBase(old.calibration);
    Gfx::applyCalibration(o.maps, names[k] + QStringLiteral(".json"));
    bool byHand = false;
    for(const auto& slot : Gfx::calibrationFileSlots())
    {
      const QString& before = old.*slot.member;
      QString& f = o.maps.*slot.member;
      const bool users
          = !before.isEmpty() && !Gfx::isCalibrationFileOf(before, oldBase, slot);
      if(!slot.listed)
      {
        if(users)
          f = before;
        continue;
      }
      byHand |= users;
      if(const QFileInfo fi{f};
         !f.isEmpty() && fi.lastModified().toMSecsSinceEpoch() + 1000 < sinceMs)
        f.clear();
    }
    if(byHand)
      off.push_back(tr("maps set by hand"));
    if(old.blendSpace != o.maps.blendSpace)
      off.push_back(tr("blend space"));
    // The patterns were shown without them: the warp or points map has them.
    const bool points = !o.maps.points.isEmpty()
                        && ws.canvas.projection == Gfx::CanvasProjection::Equirectangular;
    if((!o.maps.warp.isEmpty() || points)
       && (o.rotation != 0 || o.mirrorX || o.mirrorY))
    {
      off.push_back(tr("rotation and mirror"));
      o.rotation = 0;
      o.mirrorX = o.mirrorY = false;
    }
    o.color.linearBlend = true;
    if(notes && !off.isEmpty())
      notes->push_back(tr("output %1: %2 turned off, the calibration replaces them")
                           .arg(i + 1)
                           .arg(off.join(QStringLiteral(", "))));
  }
  return ws;
}

double estimateCaptureMs(const CalibrationPlan& plan, const CaptureTiming& t)
{
  const double frame = t.settleMs
                       + (std::max(1, t.latencyFrames) - 1 + std::max(1, t.framesToAverage))
                             * t.cameraFrameMs;
  double ms = 0.;
  for(int k = 0; k < plan.projectors; k++)
  {
    const int extra = k < int(t.extraFrames.size()) ? t.extraFrames[k] : 0;
    const int changes = k < int(t.exposureChanges.size()) ? t.exposureChanges[k] : 0;
    // The white, the black and what measures the lag are waited for.
    const int ahead = t.overlapReads > 0 ? std::max(0, plan.patternsPerProjector - 2) : 0;
    const int phases = std::min(ahead, t.phasePatterns);
    if(ahead > 0)
      ms += frame
            + ((ahead - phases) * t.overlapReads + phases * t.overlapPhaseReads)
                  * t.cameraFrameMs;
    ms += (plan.patternsPerProjector - ahead + extra) * frame
          + changes * std::max(0., t.exposureSettleMs - t.settleMs);
  }
  return ms;
}

double estimatePostMs(const CalibrationPlan& plan, const PostTiming& t)
{
  const double scale = double(plan.projectorSize.width()) * plan.projectorSize.height()
                       / (3840. * 2160.) * std::max(0, plan.projectors);
  double ms = 0.;
  if(t.blend)
    ms += (t.blackCompensation ? t.blackMs : t.blendMs) * scale;
  if(t.completePlanes)
    ms += t.planesMs * scale;
  return ms;
}

CalibrationReport readCalibrationResults(
    const QStringList& names, qint64 sinceMs, const std::vector<int>& outputs)
{
  CalibrationReport r;
  QStringList lines;
  for(int k = 0; k < names.size(); k++)
  {
    const QFileInfo fi{names[k] + QStringLiteral(".json")};
    if(!fi.isFile() || fi.lastModified().toMSecsSinceEpoch() + 1000 < sinceMs)
    {
      r.rms.push_back(-1.);
      r.coverage.push_back(-1.);
      continue;
    }
    QFile f{fi.filePath()};
    QJsonParseError err{};
    const auto doc = f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll(), &err)
                                                 : QJsonDocument{};
    if(err.error != QJsonParseError::NoError || !doc.isObject())
    {
      r.rms.push_back(-1.);
      r.coverage.push_back(-1.);
      continue;
    }
    const auto o = doc.object();
    r.saved++;
    r.rms.push_back(o["rms"].toDouble());
    r.coverage.push_back(o["coverage"].toDouble());
    if(o["mode"].toString() == QStringLiteral("viewer"))
      lines.push_back(tr("output %1: %2, coverage %3%")
                          .arg((k < (int)outputs.size() ? outputs[k] : k) + 1)
                          .arg(fi.fileName())
                          .arg(r.coverage.back(), 0, 'f', 1));
    else
      lines.push_back(tr("output %1: %2, RMS %3 px, coverage %4%")
                          .arg((k < (int)outputs.size() ? outputs[k] : k) + 1)
                          .arg(fi.fileName())
                          .arg(r.rms.back(), 0, 'f', 2)
                          .arg(r.coverage.back(), 0, 'f', 1));
  }
  r.text = lines.join('\n');
  return r;
}

}
