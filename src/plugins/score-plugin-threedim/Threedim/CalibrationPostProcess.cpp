#include "CalibrationPostProcess.hpp"

#include <Gfx/Graph/FloatImageIO.hpp>
#include <Threedim/CalibrationFiles.hpp>
#include <Threedim/EquirectWarp.hpp>
#include <Threedim/PlaneCompletion.hpp>
#include <Threedim/PoseRefinement.hpp>
#include <Threedim/ProjectorBlend.hpp>

#include <Gfx/Window/CalibrationSet.hpp>

#include <score/tools/ProjectFiles.hpp>
#include <score/tools/Utf8Path.hpp>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QUuid>

#include <algorithm>
#include <filesystem>
#include <mutex>

namespace Threedim
{
namespace
{
using PP = CalibrationPostProcess;

bool cancelled(const std::atomic_bool* c) noexcept
{
  return c && c->load(std::memory_order_relaxed);
}

QString jsonOf(const QString& base)
{
  return base + QStringLiteral(".json");
}

//! Held while a set is replaced or read back: a job cancelled at the last
//! moment and the next one do not meet there.
std::mutex& setMutex()
{
  static std::mutex m;
  return m;
}

const QStringList& measuredSuffixes()
{
  static const QStringList s{
      QStringLiteral(".measured.json"), QStringLiteral(".measured.xyz.pfm"),
      QStringLiteral(".measured.valid.pfm")};
  return s;
}

//! What each run or blend makes again from the maps.
const QStringList& productSuffixes()
{
  static const QStringList s{
      QStringLiteral(".points.pfm"), QStringLiteral(".points.valid.pfm"),
      QStringLiteral(".warp.pfm"),   QStringLiteral(".warp.valid.pfm"),
      QStringLiteral(".alpha.pfm"),  QStringLiteral(".beta.pfm")};
  return s;
}

bool isFileOf(const QString& file, const QString& base, const QStringList& suffixes)
{
  const QString name = QFileInfo{base}.fileName();
  return std::any_of(suffixes.begin(), suffixes.end(), [&](const QString& s) {
    return file.compare(name + s, Qt::CaseInsensitive) == 0;
  });
}

QString cleanBase(const QString& path)
{
  return QDir::cleanPath(QFileInfo{Gfx::calibrationBase(path)}.absoluteFilePath());
}

bool replaceFile(const QString& from, const QString& to, QString* error)
{
  std::error_code ec;
  std::filesystem::rename(
      score::utf8_to_path(from.toStdString()), score::utf8_to_path(to.toStdString()), ec);
  if(!ec)
    return true;
  // Another file system.
  QFile f{from};
  if(!f.open(QIODevice::ReadOnly))
  {
    if(error)
      *error = QStringLiteral("cannot read %1").arg(from);
    return false;
  }
  return score::gfx::writeFileAtomic(to, f.readAll(), error);
}

//! Calibrations being computed, each under its own name in a folder of its
//! own beside the set it goes to.
class StagedSet
{
public:
  explicit StagedSet(const QString& folder)
      : m_dir{folder + QStringLiteral("/.calibration-XXXXXX")}
  {
  }
  bool valid() const { return m_dir.isValid(); }
  QString error() const { return m_dir.errorString(); }

  //! Where to write the calibration that will replace `base`.
  QString add(const QString& base)
  {
    const QString n = QString::number(m_count++);
    QDir{m_dir.path()}.mkdir(n);
    return m_dir.filePath(n) + QLatin1Char('/') + QFileInfo{base}.fileName();
  }

  //! Files of `base` beside `staged`, sharing their contents where the file
  //! system can: every writer replaces files, none writes into one.
  static bool
  link(const QString& base, const QString& staged, const QStringList& names, QString& error)
  {
    const QDir from = QFileInfo{base}.absoluteDir(), to = QFileInfo{staged}.absoluteDir();
    for(const auto& n : names)
    {
      const QString source = QFileInfo{from.filePath(n)}.canonicalFilePath();
      if(!score::materializeFile(source, to.filePath(n), score::CopyMode::Hardlink, error)
         && !score::materializeFile(source, to.filePath(n), score::CopyMode::Copy, error))
        return false;
    }
    return true;
  }

  //! Moves the staged calibration over `base`: its maps, name.json, then
  //! name.blend.json, which must not be older. The products it no longer has
  //! are deleted, those that name.json listed.
  static bool replace(const QString& staged, const QString& base, QString* error)
  {
    const QString json = jsonOf(QFileInfo{base}.fileName());
    const QString blend = QFileInfo{base}.fileName() + QStringLiteral(".blend.json");
    const QDir from = QFileInfo{staged}.absoluteDir(), to = QFileInfo{base}.absoluteDir();
    const auto before = Gfx::calibrationListing(base);
    for(const auto& f : from.entryList(QDir::Files | QDir::Hidden))
      if(f != json && f != blend && !replaceFile(from.filePath(f), to.filePath(f), error))
        return false;
    if(!from.exists(blend))
      QFile::remove(to.filePath(blend));
    if(!replaceFile(from.filePath(json), to.filePath(json), error))
      return false;
    if(from.exists(blend) && !replaceFile(from.filePath(blend), to.filePath(blend), error))
      return false;
    forgetProducts(base, before);
    return true;
  }

  //! Moves only the blend of the staged calibration over that of `base`.
  static bool replaceBlend(const QString& staged, const QString& base, QString* error)
  {
    const auto before = Gfx::calibrationListing(base);
    for(const char* s : {".alpha.pfm", ".beta.pfm", ".blend.json"})
      if(const QString f = staged + QLatin1String(s);
         QFile::exists(f) && !replaceFile(f, base + QLatin1String(s), error))
        return false;
    forgetProducts(base, before);
    return true;
  }

private:
  static void forgetProducts(const QString& base, const std::optional<QStringList>& before)
  {
    if(!before)
      return;
    const auto after = Gfx::calibrationListing(base);
    for(const auto& f : *before)
      if((isFileOf(f, base, productSuffixes()) || isFileOf(f, base, measuredSuffixes()))
         && after && !after->contains(f, Qt::CaseInsensitive))
        QFile::remove(QFileInfo{base}.absoluteDir().filePath(f));
  }

  QTemporaryDir m_dir;
  int m_count{};
};

//! A calibration read back is saved from its name.json: what its result does
//! not hold (projector response, compensation, sequence) stays as it is.
bool saveLoaded(
    const QString& base, const QString& staged, const StructuredLightCore::Result& r,
    QString& error)
{
  CalibrationFile c;
  c.base = staged;
  c.json = readJsonFile(jsonOf(base));
  c.width = r.width;
  c.height = r.height;
  c.xyz = r.xyz;
  c.viewerMode = r.mode == StructuredLightCore::ViewerCamera;
  c.intrinsics = r.intrinsics;
  c.pose = r.pose;
  c.hasPose = r.intrinsics[0] > 0.f;
  if(r.cameraIntrinsics[0] > 0.f)
    c.camera = CalibrationCamera{r.cameraIntrinsics, r.camWidth, r.camHeight, r.lens};
  c.screen = r.screen;
  c.json["coverage"] = r.coverage;

  QStringList kept;
  const QDir dir = QFileInfo{base}.absoluteDir();
  for(const auto& f : Gfx::calibrationListing(base).value_or(QStringList{}))
    if(!isFileOf(f, base, productSuffixes()) && QFileInfo{f}.fileName() == f
       && !isFileOf(f, base, {QStringLiteral(".xyz.pfm"), QStringLiteral(".valid.pfm")})
       && QFile::exists(dir.filePath(f)))
      kept.push_back(f);
  return StagedSet::link(base, staged, kept, error) && saveCalibration(c, &error)
         && listCalibrationFiles(staged, kept, &error);
}

bool saveMeasured(
    const QString& base, const StructuredLightCore::Result& r, const MeasuredCamera& camera,
    QString& error)
{
  score::gfx::FloatImage img;
  img.width = r.width;
  img.height = r.height;
  img.channels = 4;
  img.data = r.xyz;
  if(!score::gfx::writeFloatImageSplit(base + QStringLiteral(".measured"), img, &error))
    return false;
  if(!saveMeasuredCamera(base, camera))
  {
    error = QStringLiteral("cannot write %1.measured.json").arg(base);
    return false;
  }
  return true;
}

//! Lists name.measured.* last: name.xyz.pfm and name.valid.pfm come first for
//! who looks for a suffix.
bool listMeasured(const QString& base, QString& error)
{
  QStringList names;
  for(const auto& s : measuredSuffixes())
    names.push_back(QFileInfo{base}.fileName() + s);
  return listCalibrationFiles(base, names, &error);
}

//! The blend maps of name.blend.json go with the name.json of the same run.
bool nameRun(const QString& staged, QString& error)
{
  auto json = readJsonFile(jsonOf(staged));
  json["run"] = QUuid::createUuid().toString(QUuid::WithoutBraces);
  return writeJsonFile(jsonOf(staged), json, &error);
}

void nameBlendRun(const QString& staged)
{
  const QString path = staged + QStringLiteral(".blend.json");
  const QString run = readJsonFile(jsonOf(staged))["run"].toString();
  if(run.isEmpty() || !QFile::exists(path))
    return;
  auto json = readJsonFile(path);
  json["run"] = run;
  writeJsonFile(path, json);
}

bool isMeasuredListed(const QString& base)
{
  const auto listing = Gfx::calibrationListing(base);
  return listing && std::any_of(listing->begin(), listing->end(), [&](const QString& f) {
    return isFileOf(f, base, measuredSuffixes());
  });
}
}

QString CalibrationPostProcess::label(const Options& o, int k)
{
  return QString::number((k < (int)o.outputs.size() ? o.outputs[k] : k) + 1);
}

CalibrationPostProcess::Results
CalibrationPostProcess::load(const Options& o, QStringList& log)
{
  std::lock_guard l{setMutex()};
  Results out;
  for(int i = 0; i < o.names.size(); i++)
  {
    const QString& base = o.names[i];
    out.push_back(nullptr);
    auto r = std::make_shared<StructuredLightCore::Result>(
        StructuredLightCore::loadFile(jsonOf(base)));
    if(!r->ok)
    {
      log.push_back(
          tr("Output %1: %2").arg(label(o, i), QString::fromStdString(r->status)));
      continue;
    }
    const bool viewer = r->mode == StructuredLightCore::ViewerCamera;
    if(viewer != o.viewer)
    {
      log.push_back((viewer ? tr("Output %1 was measured with a viewer camera: recompute it "
                                 "in that mode")
                            : tr("Output %1 was measured with a depth camera: recompute it "
                                 "in that mode"))
                        .arg(label(o, i)));
      continue;
    }
    if(viewer)
    {
      bool measured = false;
      if(isMeasuredListed(base))
        if(auto img = score::gfx::loadFloatImageRGBA(base + QStringLiteral(".measured.xyz.pfm"));
           img.valid() && img.width == r->width && img.height == r->height)
        {
          r->xyz = std::move(img.data);
          measured = true;
        }
      if(!measured)
        log.push_back(tr("Output %1: its measurement was not kept, recomputing from its "
                         "saved map")
                          .arg(label(o, i)));
    }
    out.back() = std::move(r);
  }
  return out;
}

RoomGeometry CalibrationPostProcess::room(const Options& o, QStringList& log)
{
  if(!o.viewer)
    return {};
  if(o.geometry == Geometry::Box)
  {
    const auto& b = o.box;
    return RoomGeometry::box(b[0], b[1], b[2], b[3], b[4], b[5]);
  }
  if(o.geometry == Geometry::Model)
  {
    QString err;
    auto g = RoomGeometry::load(o.model, &err);
    if(g.empty())
      log.push_back(tr("Room model: %1").arg(err));
    else
      log.push_back(tr("Room model: %1 triangles").arg(g.triangleCount()));
    return g;
  }
  return {};
}

CalibrationPostProcess::Measured
CalibrationPostProcess::measure(const Results& results, const Options& o)
{
  Measured m;
  const int n = std::min<int>(int(results.size()), int(o.names.size()));
  m.results.resize(n);
  m.cameras.resize(n);
  for(int i = 0; i < n; i++)
  {
    if(!results[i] || !results[i]->ok)
      continue;
    auto& r = m.results[i];
    r = *results[i];
    r.screen = o.screens;
    if(!o.viewer)
      continue;
    if(r.fromFile)
    {
      if(isMeasuredListed(o.names[i]))
        m.cameras[i] = loadMeasuredCamera(o.names[i]);
      continue;
    }
    MeasuredCamera mc;
    for(int k = 0; k < 4; k++)
      mc.intrinsics[k] = r.cameraIntrinsics[k];
    mc.lens = r.lens;
    mc.width = r.camWidth;
    mc.height = r.camHeight;
    m.cameras[i] = mc;
  }
  return m;
}

namespace
{
MeasuredCamera target(
    const MeasuredCamera& measured, const CalibrationPostProcess::Options& o,
    const CameraLens& lens)
{
  MeasuredCamera t;
  t.lens = lens;
  t.width = measured.width;
  t.height = measured.height;
  const auto& k = o.cameraIntrinsics;
  if(k[0] > 0.f && k[1] > 0.f)
    t.intrinsics = {k[0], k[1], k[2], k[3]};
  else
    t.intrinsics = CameraLens::intrinsicsFromFov(lens.model, o.fov, t.width, t.height);
  return t;
}
}

std::optional<CameraLens>
CalibrationPostProcess::estimateLens(
    const Measured& m, const Options& o, QStringList& log, const std::atomic_bool* cancel)
{
  if(!o.viewer || !o.estimateLens || !o.completePlanes)
    return std::nullopt;
  std::vector<std::vector<float>> maps;
  std::vector<std::array<int, 2>> sizes;
  int ref = -1;
  for(int i = 0; i < (int)m.results.size(); i++)
    if(m.cameras[i] && m.results[i].ok)
    {
      maps.push_back(m.results[i].xyz);
      sizes.push_back({m.results[i].width, m.results[i].height});
      if(ref < 0)
        ref = i;
    }
  if(ref < 0)
    return std::nullopt;
  const auto model = o.lens.model == CameraLens::Pinhole ? CameraLens::Distorted : o.lens.model;
  CameraLens probe;
  probe.model = model;
  const auto e = estimateRadialDistortion(
      maps, sizes, *m.cameras[ref], model, target(*m.cameras[ref], o, probe).intrinsics,
      o.worldFromCamera, cancel);
  if(!e.ok)
  {
    log.push_back(tr("Lens: not estimated: %1").arg(QString::fromStdString(e.status)));
    return std::nullopt;
  }
  CameraLens lens;
  lens.model = model;
  lens.k[0] = e.k1;
  log.push_back(tr("Lens: %1 k1 = %2 (plane residual %3 instead of %4)")
                    .arg(QString::fromLatin1(CameraLens::name(model)))
                    .arg(e.k1, 0, 'f', 4)
                    .arg(e.residual, 0, 'f', 3)
                    .arg(e.residualAtZero, 0, 'f', 3));
  return lens;
}

void CalibrationPostProcess::convertLens(Measured& m, const Options& o, const CameraLens& lens)
{
  for(int i = 0; i < (int)m.results.size(); i++)
  {
    auto& r = m.results[i];
    if(!r.ok || !m.cameras[i])
      continue;
    const auto to = target(*m.cameras[i], o, lens);
    if(!(to.lens == m.cameras[i]->lens) || to.intrinsics != m.cameras[i]->intrinsics)
      r.xyz = ::Threedim::convertLens(r.xyz, *m.cameras[i], to, o.worldFromCamera);
    for(int k = 0; k < 4; k++)
      r.cameraIntrinsics[k] = float(to.intrinsics[k]);
    r.lens = to.lens;
  }
}

void CalibrationPostProcess::align(Measured& m, const Options& o, QStringList& log)
{
  if(!o.viewer || o.anchors.empty())
    return;
  const int n = int(m.results.size());
  std::vector<std::pair<int, StructuredLightCore::Result>> earlier;
  QStringList used;
  for(const auto& a : o.anchors)
  {
    if(a.projector < 0 || a.projector >= n || !m.results[a.projector].ok)
      continue;
    auto prev = StructuredLightCore::loadFile(a.calibration);
    if(!prev.ok)
    {
      log.push_back(tr("Output %1: %2")
                        .arg(label(o, a.projector))
                        .arg(QString::fromStdString(prev.status)));
      continue;
    }
    const auto& r = m.results[a.projector];
    if(prev.width != r.width || prev.height != r.height)
    {
      log.push_back(tr("Output %1: its earlier calibration is %2x%3, not %4x%5")
                        .arg(label(o, a.projector))
                        .arg(prev.width)
                        .arg(prev.height)
                        .arg(r.width)
                        .arg(r.height));
      continue;
    }
    earlier.emplace_back(a.projector, std::move(prev));
    used.push_back(label(o, a.projector));
  }
  std::vector<std::pair<const std::vector<float>*, const std::vector<float>*>> pairs;
  for(const auto& [p, prev] : earlier)
    pairs.push_back({&m.results[p].xyz, &prev.xyz});
  const auto al = alignDirections(pairs);
  if(!al.ok)
  {
    log.push_back(tr("Not aligned: the outputs to align to share too few measured pixels "
                     "with this run"));
    return;
  }
  for(auto& r : m.results)
    if(r.ok)
      rotateDirections(r.xyz, al.rotation);
  log.push_back(tr("Aligned to the earlier calibration of output(s) %1: camera turned %2 "
                   "deg, %3' left (median over %4 of %5 pixels)")
                    .arg(used.join(QStringLiteral(", ")))
                    .arg(al.angleDeg, 0, 'f', 2)
                    .arg(al.residualArcmin, 0, 'f', 2)
                    .arg(al.inliers)
                    .arg(al.pairs));
}

void CalibrationPostProcess::completePlanes(
    Measured& m, const Options& o, QStringList& log, const std::atomic_bool* cancel)
{
  if(!o.viewer || !o.completePlanes)
    return;
  for(int i = 0; i < (int)m.results.size() && !cancelled(cancel); i++)
  {
    auto& r = m.results[i];
    if(!r.ok)
      continue;
    auto c = completeFromPlanes(r.xyz, r.width, r.height, o.planeThresholdArcmin);
    if(!c.ok)
    {
      log.push_back(tr("Output %1: not completed from planes (%2)")
                        .arg(label(o, i))
                        .arg(QString::fromStdString(c.status)));
      continue;
    }
    QStringList residuals;
    for(double a : c.medianArcmin)
      residuals.push_back(QStringLiteral("%1'").arg(a, 0, 'f', 1));
    log.push_back(tr("Output %1: %2 plane(s), median residual %3, %4% of the measured "
                     "pixels explained")
                      .arg(label(o, i))
                      .arg(int(c.homographies.size()))
                      .arg(residuals.join(QStringLiteral(" / ")))
                      .arg(c.explained * 100., 0, 'f', 1));
    r.xyz = std::move(c.directions);
    r.coverage = 100.f;
    r.status += " | completed from " + c.status;
  }
}

std::optional<std::array<float, 6>> CalibrationPostProcess::refinePose(
    const Measured& m, const RoomGeometry& room, const Options& o, QStringList& log)
{
  if(!o.viewer || room.empty() || !o.refinePose)
    return std::nullopt;
  std::vector<DirectionMap> dm;
  for(int i = 0; i < (int)m.results.size(); i++)
    if(m.results[i].ok)
      dm.push_back({&m.results[i].xyz, m.results[i].width, m.results[i].height});
  const auto fit = refineCameraPose(dm, room, o.cameraPosition, o.cameraRotation, true);
  if(!fit.ok)
  {
    log.push_back(tr("Camera pose not refined: %1").arg(QString::fromStdString(fit.status)));
    return std::nullopt;
  }
  const auto& p = fit.position;
  const auto& q = fit.rotation;
  log.push_back(tr("Camera pose %1: position %2 %3 %4 m, rotation "
                   "%5 %6 %7 deg; projector fit %8 -> %9 px")
                    .arg(QString::fromStdString(fit.status))
                    .arg(p[0], 0, 'f', 3)
                    .arg(p[1], 0, 'f', 3)
                    .arg(p[2], 0, 'f', 3)
                    .arg(q[0], 0, 'f', 2)
                    .arg(q[1], 0, 'f', 2)
                    .arg(q[2], 0, 'f', 2)
                    .arg(fit.residualBefore, 0, 'f', 2)
                    .arg(fit.residualAfter, 0, 'f', 2));
  if(fit.outputsPlanar > 0)
    log.push_back(tr("%1 output(s) on a single plane left out of the pose").arg(fit.outputsPlanar));
  return std::array<float, 6>{p[0], p[1], p[2], q[0], q[1], q[2]};
}

namespace
{
//! Points and warp maps of the calibrations `bases`.
void writeMaps(
    const PP::Measured& m, const std::vector<QString>& bases, const RoomGeometry& room,
    const std::array<float, 6>& pose, const PP::Options& o, QStringList& log,
    const std::atomic_bool* cancel)
{
  const std::array<float, 3> camPos{pose[0], pose[1], pose[2]};
  const std::array<float, 3> camRot{pose[3], pose[4], pose[5]};
  const bool equirect = o.viewer && o.projection == Gfx::CanvasProjection::Equirectangular;
  std::array<double, 9> R{};
  {
    const auto r = eulerRotation(camRot);
    for(int a = 0; a < 3; a++)
      for(int b = 0; b < 3; b++)
        R[a * 3 + b] = r(a, b);
  }
  int warps = 0;
  for(int i = 0; i < (int)m.results.size() && !cancelled(cancel); i++)
  {
    const auto& r = m.results[i];
    if(!r.ok)
      continue;
    const QString& base = bases[i];
    QString err;
    if(!o.viewer)
      savePointsMap(base, r.xyz, r.width, r.height, &err);
    else if(!room.empty())
    {
      const auto cast = castDirections(r.xyz, r.width, r.height, room, camPos, camRot);
      if(savePointsMap(base, cast.points, r.width, r.height, &err))
      {
        QString line = CalibrationPostProcess::tr("Output %1: %2% of the directions meet the room")
                           .arg(PP::label(o, i))
                           .arg(cast.hitFraction * 100., 0, 'f', 1);
        if(const double fit = projectorFitResidual(cast.points, r.width, r.height); fit >= 0.)
          line += CalibrationPostProcess::tr(", projector fit %1 px").arg(fit, 0, 'f', 2);
        log.push_back(line);
      }
    }
    if(!err.isEmpty())
      log.push_back(CalibrationPostProcess::tr("Output %1: points map not written (%2)").arg(PP::label(o, i), err));

    if(equirect)
    {
      const QRectF src = i < int(o.sourceRects.size()) ? o.sourceRects[i] : QRectF{0, 0, 1, 1};
      const auto w = equirectWarp(
          r.xyz, r.width, r.height, src, room.empty() ? nullptr : &R);
      err.clear();
      if(saveEquirectWarp(base, w, &err))
        warps++;
      else if(w.enclosesPole)
        log.push_back(CalibrationPostProcess::tr("Output %1 goes round the canvas's pole: no warp map; give the room "
                         "(box or model) for its points map")
                          .arg(PP::label(o, i)));
      else
        log.push_back(CalibrationPostProcess::tr("Output %1: warp map not written (%2)").arg(PP::label(o, i), err));
    }
  }
  if(warps > 0)
    log.push_back(CalibrationPostProcess::tr("Equirectangular warp maps written: %1").arg(warps));
}

//! The blend over the staged calibrations and those of the other outputs,
//! which it stages into `others` (base -> staged base).
bool blendCalibrations(
    StagedSet& stage, const PP::Measured& m, const std::vector<QString>& bases,
    const PP::Options& o, std::vector<std::pair<QString, QString>>& others,
    QString& status, QStringList& log)
{
  QStringList names, blended;
  for(const auto& n : o.names)
    names.push_back(cleanBase(jsonOf(n)));
  for(const auto& c : o.blendCalibrations)
    blended.push_back(cleanBase(c));
  if(blended.isEmpty())
    blended = names;
  blended.removeDuplicates();

  ProjectorBlendMaps::Job job;
  for(const QString& base : blended)
  {
    if(const int k = int(names.indexOf(base)); k >= 0)
    {
      if(k < (int)m.results.size() && m.results[k].ok)
        job.paths.push_back(jsonOf(bases[k]).toStdString());
      continue;
    }
    const auto listing = Gfx::calibrationListing(base);
    QStringList files;
    for(const char* s : {".json", ".xyz.pfm", ".valid.pfm", ".lum.pfm", ".black.pfm"})
    {
      const QString f = QFileInfo{base}.fileName() + QLatin1String(s);
      if(QFile::exists(base + QLatin1String(s))
         && (f == jsonOf(QFileInfo{base}.fileName()) || !listing
             || listing->contains(f, Qt::CaseInsensitive)))
        files.push_back(f);
    }
    const QString staged = stage.add(base);
    QString err;
    if(!files.contains(QFileInfo{base}.fileName() + QStringLiteral(".xyz.pfm")))
      log.push_back(CalibrationPostProcess::tr("%1 has no map: the blend leaves it out").arg(base));
    else if(!StagedSet::link(base, staged, files, err))
      log.push_back(CalibrationPostProcess::tr("%1: the blend leaves it out (%2)").arg(base, err));
    else
    {
      others.emplace_back(base, staged);
      job.paths.push_back(jsonOf(staged).toStdString());
    }
  }
  job.settings.ramp = {0.f};
  job.settings.exponent = {1.f};
  job.settings.blackCompensation = o.blackCompensation;
  const auto b = ProjectorBlendMaps::run(job);
  for(const auto& path : job.paths)
    nameBlendRun(cleanBase(QString::fromStdString(path)));
  status = QString::fromStdString(b.status);
  log.push_back(CalibrationPostProcess::tr("Projector Blend Maps: %1").arg(status));
  return b.ok;
}
}

CalibrationPostProcess::Outcome CalibrationPostProcess::run(
    const Results& results, const Options& o, const std::atomic_bool* cancel,
    std::atomic<float>* progress)
{
  Outcome out;
  float done = 0.f;
  auto stopped = [&] {
    if(progress)
      progress->store(done += 0.125f, std::memory_order_relaxed);
    if(!cancelled(cancel))
      return false;
    out.status = tr("Aborted");
    out.log.push_back(out.status);
    return true;
  };
  if(stopped())
    return out;
  auto m = measure(results, o);
  const int n = int(m.results.size());
  auto usable = [&] {
    return std::any_of(m.results.begin(), m.results.end(), [](const auto& r) { return r.ok; });
  };
  if(!usable())
  {
    out.status = tr("No output has a measurement: nothing was changed");
    return out;
  }
  const QString folder = QFileInfo{o.names[0]}.absolutePath();
  QDir{}.mkpath(folder);
  StagedSet stage{folder};
  if(!stage.valid())
  {
    out.status = tr("Cannot write in %1: %2").arg(folder, stage.error());
    return out;
  }
  std::vector<QString> bases(n);
  auto drop = [&](int i, const QString& err) {
    out.log.push_back(tr("Output %1: cannot write %2 (%3)")
                          .arg(label(o, i), jsonOf(o.names[i]), err));
    m.results[i].ok = false;
  };
  for(int i = 0; i < n; i++)
    if(const auto& r = m.results[i]; r.ok)
    {
      bases[i] = stage.add(o.names[i]);
      QString err;
      if(m.cameras[i] && !r.fromFile && !saveMeasured(bases[i], r, *m.cameras[i], err))
        drop(i, err);
    }

  const auto g = room(o, out.log);
  if(o.viewer)
  {
    out.lens = estimateLens(m, o, out.log, cancel);
    if(stopped())
      return out;
    convertLens(m, o, out.lens ? *out.lens : o.lens);
    align(m, o, out.log);
  }
  if(stopped())
    return out;
  completePlanes(m, o, out.log, cancel);
  if(stopped())
    return out;
  for(int i = 0; i < n; i++)
  {
    const auto& r = m.results[i];
    if(!r.ok)
      continue;
    QString err;
    const bool saved
        = r.fromFile ? saveLoaded(o.names[i], bases[i], r, err)
                     : StructuredLightCore::saveFile(jsonOf(bases[i]), r, &err)
                           && (!m.cameras[i] || listMeasured(bases[i], err));
    if(!saved || !nameRun(bases[i], err))
      drop(i, err);
  }
  if(!usable())
  {
    out.status = tr("No calibration could be written: nothing was changed");
    return out;
  }
  out.pose = refinePose(m, g, o, out.log);
  const auto& p = o.cameraPosition;
  const auto& q = o.cameraRotation;
  const std::array<float, 6> pose
      = out.pose ? *out.pose : std::array<float, 6>{p[0], p[1], p[2], q[0], q[1], q[2]};
  if(stopped())
    return out;
  writeMaps(m, bases, g, pose, o, out.log, cancel);
  if(stopped())
    return out;
  std::vector<std::pair<QString, QString>> others;
  QString blendStatus;
  const bool blended
      = !o.blend || o.screens
        || blendCalibrations(stage, m, bases, o, others, blendStatus, out.log);

  {
    std::lock_guard l{setMutex()};
    if(stopped())
      return out;
    for(int i = 0; i < n; i++)
      if(m.results[i].ok)
      {
        QString err;
        if(StagedSet::replace(bases[i], o.names[i], &err))
          out.written.push_back(i);
        else
          drop(i, err);
      }
    if(blended)
      for(const auto& [base, staged] : others)
        if(QString err; !StagedSet::replaceBlend(staged, base, &err))
          out.log.push_back(tr("%1: its blend is not updated (%2)").arg(base, err));
  }
  if(progress)
    progress->store(1.f, std::memory_order_relaxed);
  out.ok = !out.written.empty();
  if(!out.ok)
    out.status = tr("No calibration could be written");
  else if(!blended)
    out.status = tr("Done, without blend maps: %1").arg(blendStatus);
  else
    out.status = tr("Done");
  return out;
}
}
