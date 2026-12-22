#include "CalibrationRegistration.hpp"

#include <Gfx/Calibration/ProjectorModel.hpp>
#include <Gfx/Calibration/Registration.hpp>

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QSaveFile>

#include <cstdio>

namespace Threedim
{
namespace reg = score::gfx::registration;
namespace procam = score::gfx::procam;

namespace
{
//! Copies the files that hold the projector's light and colours, which do not
//! move with it, except the maps saveCalibration writes, and lists them.
bool copyPhotometricFiles(const QString& from, const QString& to, QString* error)
{
  const QByteArray oldName = '"' + QFileInfo{from}.fileName().toUtf8() + '.';
  const QByteArray newName = '"' + QFileInfo{to}.fileName().toUtf8() + '.';
  const QString jsonPath = to + QStringLiteral(".json");
  auto o = readJsonFile(jsonPath);
  auto files = o["files"].toArray();
  for(const QString& suffix : photometricSuffixes())
  {
    if(suffix == QLatin1String(".lum.pfm") || suffix == QLatin1String(".black.pfm"))
      continue;
    const QString source = calibrationMapFile(from, suffix);
    if(source.isEmpty())
      continue;
    QFile in{source};
    QSaveFile out{to + suffix};
    if(!in.open(QIODevice::ReadOnly) || !out.open(QIODevice::WriteOnly))
    {
      *error = QStringLiteral("cannot copy %1").arg(source);
      return false;
    }
    QByteArray bytes = in.readAll();
    if(suffix.endsWith(QLatin1String(".json")))
      bytes.replace(oldName, newName);
    if(out.write(bytes) != bytes.size() || !out.commit())
    {
      *error = QStringLiteral("cannot write %1").arg(out.fileName());
      return false;
    }
    if(const QString name = QFileInfo{out.fileName()}.fileName(); !files.contains(name))
      files.append(name);
  }
  if(files == o["files"].toArray())
    return true;
  o["files"] = files;
  return writeJsonFile(jsonPath, o, error);
}

QJsonObject renamedFiles(QJsonObject o, const QString& from, const QString& to)
{
  const QString oldName = QFileInfo{from}.fileName() + '.';
  const QString newName = QFileInfo{to}.fileName() + '.';
  for(auto it = o.begin(); it != o.end(); ++it)
    if(const QString v = it.value().toString(); v.startsWith(oldName))
      it.value() = QString(newName + v.mid(oldName.size()));
  return o;
}
}

RegisterCalibrations::Result RegisterCalibrations::solve(
    const CalibrationFile& a, const CalibrationFile& b, double threshold, bool allowScale,
    int step)
{
  Result r;
  if(!a.ok() || !b.ok())
  {
    r.status = "Failed: " + (a.ok() ? b.error : a.error).toStdString();
    return r;
  }
  if(a.width != b.width || a.height != b.height)
  {
    r.status = "Failed: the two calibrations of the shared projector differ in size";
    return r;
  }
  if(a.viewerMode || b.viewerMode)
  {
    r.status = "Failed: viewer-camera direction maps carry no position to register";
    return r;
  }
  step = std::max(1, step);
  std::vector<reg::Vec3> x, y;
  for(int v = 0; v < a.height; v += step)
    for(int u = 0; u < a.width; u += step)
    {
      const std::size_t i = (std::size_t(v) * a.width + u) * 4;
      if(a.xyz[i + 3] <= 0.f || b.xyz[i + 3] <= 0.f)
        continue;
      x.emplace_back(b.xyz[i], b.xyz[i + 1], b.xyz[i + 2]);
      y.emplace_back(a.xyz[i], a.xyz[i + 1], a.xyz[i + 2]);
    }
  r.correspondences = int(x.size());
  const auto res = reg::ransac(x, y, threshold, allowScale);
  if(!res.ok)
  {
    r.status = "Failed: " + res.error + " (" + std::to_string(x.size())
               + " pixels lit in both)";
    return r;
  }
  r.transform = procam::toColumnMajor(res.transform.matrix());
  r.rms = res.rms;
  r.scale = res.transform.scale;
  r.inliers = res.inliers;
  r.ok = true;
  char buf[200];
  std::snprintf(
      buf, sizeof(buf), "Registered: %d / %d pixels within %.3f m, RMS %.4f m, scale %.4f",
      res.inliers, int(x.size()), threshold, res.rms, res.transform.scale);
  r.status = buf;
  return r;
}

void RegisterCalibrations::apply(CalibrationFile& c, const std::array<float, 16>& transform)
{
  const Eigen::Matrix4d T = procam::fromColumnMajor(transform);
  const Eigen::Matrix3d sR = T.topLeftCorner<3, 3>();
  const double s = std::cbrt(std::max(1e-300, sR.determinant()));
  const Eigen::Matrix3d R = sR / s;
  const Eigen::Vector3d t = T.topRightCorner<3, 1>();
  for(std::size_t i = 0; i + 3 < c.xyz.size(); i += 4)
  {
    if(c.xyz[i + 3] <= 0.f)
      continue;
    const Eigen::Vector3d p(c.xyz[i], c.xyz[i + 1], c.xyz[i + 2]);
    const Eigen::Vector3d q = c.viewerMode ? Eigen::Vector3d(R * p) : Eigen::Vector3d(sR * p + t);
    c.xyz[i] = float(q.x());
    c.xyz[i + 1] = float(q.y());
    c.xyz[i + 2] = float(q.z());
  }
  if(c.hasPose)
  {
    Eigen::Matrix4d P = procam::fromColumnMajor(c.pose);
    Eigen::Matrix4d Q = Eigen::Matrix4d::Identity();
    Q.topLeftCorner<3, 3>() = R * P.topLeftCorner<3, 3>();
    Q.topRightCorner<3, 1>() = sR * P.topRightCorner<3, 1>() + t;
    c.pose = procam::toColumnMajor(Q);
  }
  if(c.viewerMode)
    return;

  // x y z at `at` in `a`.
  auto movePoint = [&](QJsonArray& a, int at) {
    const Eigen::Vector3d q
        = sR * Eigen::Vector3d(a[at].toDouble(), a[at + 1].toDouble(), a[at + 2].toDouble())
          + t;
    for(int i = 0; i < 3; i++)
      a[at + i] = q[i];
  };
  if(auto viewer = c.json["viewer"].toArray(); viewer.size() == 3)
  {
    movePoint(viewer, 0);
    c.json["viewer"] = viewer;
  }
  if(auto points = c.json["points"].toArray(); !points.isEmpty())
  {
    for(int i = 0; i < points.size(); i++)
      if(auto p = points[i].toArray(); p.size() >= 5)
      {
        movePoint(p, 2);
        points[i] = p;
      }
    c.json["points"] = points;
  }
  if(auto planes = c.json["planes"].toArray(); !planes.isEmpty())
  {
    for(int i = 0; i < planes.size(); i++)
      if(const auto pl = planes[i].toArray(); pl.size() == 4)
      {
        const Eigen::Vector3d n
            = R * Eigen::Vector3d(pl[0].toDouble(), pl[1].toDouble(), pl[2].toDouble());
        planes[i] = QJsonArray{n.x(), n.y(), n.z(), s * pl[3].toDouble() - n.dot(t)};
      }
    c.json["planes"] = planes;
  }
  for(auto& pl : c.planes)
  {
    const Eigen::Vector3d n = R * Eigen::Vector3d(pl[0], pl[1], pl[2]);
    pl = {float(n.x()), float(n.y()), float(n.z()), float(s * pl[3] - n.dot(t))};
  }
}

RegisterCalibrations::Outcome RegisterCalibrations::run(const Job& job)
{
  Outcome o;
  const QString tag = QString::fromStdString(job.suffix).trimmed();
  if(tag.isEmpty())
  {
    o.status = o.result.status = "Failed: the moved calibrations need a Name tag";
    return o;
  }
  const auto a = loadCalibration(QString::fromStdString(job.reference));
  const auto b = loadCalibration(QString::fromStdString(job.other));
  o.result = solve(a, b, job.threshold, job.allowScale, job.step);
  o.status = o.result.status;
  if(!o.result.ok)
    return o;
  std::string failed;
  for(const auto& path : splitPaths(job.move))
  {
    auto c = loadCalibration(QString::fromStdString(path));
    if(!c.ok())
    {
      failed += (failed.empty() ? "" : "; ") + c.error.toStdString();
      continue;
    }
    apply(c, o.result.transform);
    const QString from = c.base;
    c.base = calibrationSetRenamed(c.base, tag);
    if(const auto p = c.json["photometric"].toObject(); !p.isEmpty())
      c.json["photometric"] = renamedFiles(p, from, c.base);
    c.json["registeredWith"] = QString::fromStdString(job.reference);
    QString err;
    if(!saveCalibration(c, &err) || !copyPhotometricFiles(from, c.base, &err))
    {
      failed += (failed.empty() ? "" : "; ") + err.toStdString();
      continue;
    }
    o.written.push_back(QString(c.base + ".xyz.pfm").toStdString());
  }
  o.status += "; " + std::to_string(o.written.size()) + " written";
  if(!failed.empty())
    o.status += ", not written: " + failed;
  return o;
}

void RegisterCalibrations::worker::work(
    std::weak_ptr<Jobs> jobs, uint64_t id, std::shared_ptr<const Job> job)
{
  auto o = calibrationJobResult([&] { return run(*job); });
  if(auto j = jobs.lock())
    j->finish(id, std::move(o));
}

void RegisterCalibrations::operator()()
{
  outputs.done.value.reset();
  if(auto o = m_jobs->fresh(m_seen))
  {
    outputs.status.value = o->status;
    if(o->result.ok)
    {
      outputs.transform.value = o->result.transform;
      outputs.rms.value = float(o->result.rms);
      outputs.inliers.value = o->result.inliers;
      outputs.written.value = o->written;
      outputs.done.value = halp::impulse{};
    }
  }
  if(!inputs.run)
    return;
  if(m_jobs->busy())
  {
    outputs.status.value = "Failed: the previous registration is not done";
    return;
  }
  auto job = std::make_shared<Job>();
  job->reference = inputs.reference.value;
  job->other = inputs.other.value;
  job->move = inputs.move.value;
  job->suffix = inputs.suffix.value;
  job->threshold = inputs.threshold.value;
  job->allowScale = inputs.scale.value;
  job->step = inputs.step.value;
  outputs.status.value = "Registering";
  worker.request(m_jobs, m_jobs->start(), std::move(job));
}
}
