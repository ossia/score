#include "CalibrationFiles.hpp"

#include <Gfx/Calibration/Blending.hpp>
#include <Gfx/Window/CalibrationSet.hpp>

#include <ossia/math/safe_math.hpp>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <memory>
#include <mutex>

namespace Threedim
{
namespace
{
void fail(QString* error, const QString& e)
{
  if(error)
    *error = e;
}

QString fileName(const QString& path)
{
  return QFileInfo{path}.fileName();
}

//! Files written whole next to the ones they replace: commit() puts them in
//! place, the last one added after all the others, none of them is without it.
struct PendingFiles
{
  using Encode = std::function<QByteArray()>;
  std::vector<std::unique_ptr<QSaveFile>> files;
  std::vector<Encode> contents;

  void add(const QString& path, Encode e)
  {
    files.push_back(std::make_unique<QSaveFile>(path));
    contents.push_back(std::move(e));
  }

  //! `m` is used by write().
  bool add(const QString& base, const CalibrationMap& m, QString* error)
  {
    const auto& img = m.image;
    if(!img.valid())
    {
      fail(error, QStringLiteral("empty map %1").arg(base + m.suffix));
      return false;
    }
    if(img.channels == 1 || img.channels == 3)
    {
      add(base + m.suffix, [&img] { return score::gfx::encodePFM(img); });
      return true;
    }
    if(img.channels != 4)
    {
      fail(error, QStringLiteral("a PFM holds 1 or 3 channels"));
      return false;
    }
    if(m.suffix.compare(".xyz.pfm", Qt::CaseInsensitive) != 0)
    {
      fail(error, QStringLiteral("a 4-channel map is an .xyz.pfm"));
      return false;
    }
    add(base + QStringLiteral(".xyz.pfm"),
        [&img] { return score::gfx::encodePFM(img, 0, 3); });
    add(base + QStringLiteral(".valid.pfm"),
        [&img] { return score::gfx::encodePFM(img, 3, 1); });
    return true;
  }

  bool write(QString* error)
  {
    return each(files.size(), error, [&](std::size_t i) {
      auto& f = *files[i];
      const QByteArray bytes = contents[i]();
      return f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size() && f.flush();
    });
  }

  bool commit(QString* error)
  {
    if(files.empty())
      return true;
    return each(
               files.size() - 1, error,
               [&](std::size_t i) { return files[i]->commit(); })
           && (files.back()->commit()
               || (fail(
                       error,
                       QStringLiteral("cannot write %1").arg(files.back()->fileName())),
                   false));
  }

private:
  template <typename F>
  bool each(std::size_t n, QString* error, F&& f)
  {
    std::vector<uint8_t> done(n, 0);
    score::gfx::blend::detail::parallelFor(int(n), 0, [&](int i) { done[i] = f(i); });
    for(std::size_t i = 0; i < n; i++)
      if(!done[i])
      {
        fail(error, QStringLiteral("cannot write %1").arg(files[i]->fileName()));
        return false;
      }
    return true;
  }
};
}

const QStringList& photometricSuffixes()
{
  static const QStringList suffixes{
      QStringLiteral(".lum.pfm"),      QStringLiteral(".black.pfm"),
      QStringLiteral(".crf.json"),     QStringLiteral(".response.json"),
      QStringLiteral(".response.cube"), QStringLiteral(".comp.json"),
      QStringLiteral(".comp0.pfm"),    QStringLiteral(".comp1.pfm"),
      QStringLiteral(".comp2.pfm"),    QStringLiteral(".compoffset.pfm")};
  return suffixes;
}

bool writeCalibrationMap(const QString& base, const CalibrationMap& m, QString* error)
{
  PendingFiles pending;
  return pending.add(base, m, error) && pending.write(error) && pending.commit(error);
}

namespace
{
std::vector<float> readRGB(const QString& path, int w, int h)
{
  if(path.isEmpty())
    return {};
  auto img = score::gfx::readPFM(path);
  if(!img.valid() || img.width != w || img.height != h)
    return {};
  if(img.channels == 3)
    return std::move(img.data);
  std::vector<float> out(std::size_t(w) * h * 3);
  for(std::size_t i = 0; i < std::size_t(w) * h; i++)
    for(int c = 0; c < 3; c++)
      out[i * 3 + c] = img.data[i * img.channels];
  return out;
}

score::gfx::FloatImage image(std::vector<float> data, int w, int h, int channels)
{
  score::gfx::FloatImage img;
  img.width = w;
  img.height = h;
  img.channels = channels;
  img.data = std::move(data);
  return img;
}
}

bool writeJsonFile(const QString& path, const QJsonObject& o, QString* error)
{
  QSaveFile f{path};
  const QByteArray bytes = QJsonDocument(o).toJson();
  if(!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size() || !f.commit())
  {
    fail(error, QStringLiteral("cannot write %1").arg(path));
    return false;
  }
  return true;
}

std::optional<QJsonObject> parseJsonFile(const QString& path, QString* error)
{
  QFile f{path};
  if(!f.open(QIODevice::ReadOnly))
  {
    fail(error, QStringLiteral("cannot read %1").arg(path));
    return std::nullopt;
  }
  QJsonParseError pe{};
  const auto doc = QJsonDocument::fromJson(f.readAll(), &pe);
  if(pe.error != QJsonParseError::NoError || !doc.isObject())
  {
    fail(
        error, QStringLiteral("%1 is not a JSON object: %2").arg(path, pe.errorString()));
    return std::nullopt;
  }
  return doc.object();
}

bool listCalibrationFiles(const QString& base, const QStringList& names, QString* error)
{
  const QString jsonPath = base + QStringLiteral(".json");
  auto o = parseJsonFile(jsonPath, error);
  if(!o)
    return false;
  auto files = o->value(QStringLiteral("files")).toArray();
  // Without a list the files on disk are in use: they stay so.
  if(!o->value(QStringLiteral("files")).isArray())
    for(const auto& s :
        QStringList{".xyz.pfm", ".valid.pfm", ".alpha.pfm", ".beta.pfm", ".warp.pfm",
                    ".warp.valid.pfm", ".points.pfm", ".points.valid.pfm"}
            + photometricSuffixes())
      if(QFileInfo{base + s}.isFile())
        files.append(fileName(base + s));
  for(const QString& name : names)
    if(!files.contains(name))
      files.append(name);
  o->insert(QStringLiteral("files"), files);
  return writeJsonFile(jsonPath, *o, error);
}

bool forgetCalibrationFiles(const QString& base, const QStringList& names, QString* error)
{
  const QString dir = QFileInfo{base}.absolutePath();
  const QString jsonPath = base + QStringLiteral(".json");
  QStringList listed;
  if(QFile::exists(jsonPath))
  {
    auto o = parseJsonFile(jsonPath, error);
    if(!o)
      return false;
    QJsonArray kept;
    for(const auto& f : o->value(QStringLiteral("files")).toArray())
      if(names.contains(f.toString()))
        listed.push_back(f.toString());
      else
        kept.append(f);
    if(!listed.isEmpty())
    {
      o->insert(QStringLiteral("files"), kept);
      if(!writeJsonFile(jsonPath, *o, error))
        return false;
    }
  }
  for(const QString& name : listed)
    QFile::remove(QDir{dir}.filePath(name));
  return true;
}

QJsonObject readJsonFile(const QString& path, QString* error)
{
  QFile f{path};
  if(!f.open(QIODevice::ReadOnly))
  {
    fail(error, QStringLiteral("cannot read %1").arg(path));
    return {};
  }
  const auto doc = QJsonDocument::fromJson(f.readAll());
  if(!doc.isObject())
    fail(error, QStringLiteral("%1 is not a JSON object").arg(path));
  return doc.object();
}

bool writeCalibration(const CalibrationWrite& w, QString* error)
{
  if(w.base.isEmpty())
  {
    fail(error, QStringLiteral("no file name"));
    return false;
  }
  // Saves of one calibration from two processes: each merges the whole name.json.
  static std::mutex mutex;
  std::lock_guard lock{mutex};
  const QString jsonPath = w.base + QStringLiteral(".json");
  const bool exists = QFileInfo{jsonPath}.isFile();
  if(exists && w.createOnly)
  {
    fail(error, QStringLiteral("%1 exists").arg(jsonPath));
    return false;
  }
  QString unread;
  QJsonObject o = exists ? readJsonFile(jsonPath, &unread) : QJsonObject{};
  if(!unread.isEmpty())
  {
    fail(error, unread);
    return false;
  }
  for(const auto& m : w.maps)
  {
    const int ow = o.value("width").toInt(), oh = o.value("height").toInt();
    if(ow > 0 && oh > 0 && (m.image.width != ow || m.image.height != oh))
    {
      fail(
          error, QStringLiteral("%1 is a %2 x %3 projector, the map is %4 x %5")
                     .arg(jsonPath)
                     .arg(ow)
                     .arg(oh)
                     .arg(m.image.width)
                     .arg(m.image.height));
      return false;
    }
  }

  PendingFiles pending;
  QStringList files;
  for(const auto& m : w.maps)
    if(!pending.add(w.base, m, error))
      return false;
  for(const auto& f : pending.files)
    files.push_back(fileName(f->fileName()));
  for(const auto& f : w.files)
  {
    pending.add(w.base + f.suffix, [&f] { return f.bytes; });
    files.push_back(fileName(w.base + f.suffix));
  }
  QStringList inUse;
  if(const auto listed = o.value("files"); listed.isArray())
    for(const auto& v : listed.toArray())
      inUse.push_back(v.toString());
  else
    for(const auto& s : w.keepListed)
      if(!s.isEmpty() && QFileInfo{w.base + s}.isFile())
        inUse.push_back(fileName(w.base + s));
  for(const QString& name : inUse)
  {
    if(files.contains(name, Qt::CaseInsensitive))
      continue;
    for(const auto& s : w.keepListed)
      if(name.endsWith(s, Qt::CaseInsensitive))
      {
        files.push_back(name);
        break;
      }
  }

  for(const auto& k : w.removeKeys)
    o.remove(k);
  for(auto it = w.fields.begin(); it != w.fields.end(); ++it)
    o[it.key()] = it.value();
  if(!w.maps.empty())
  {
    o["width"] = w.maps.front().image.width;
    o["height"] = w.maps.front().image.height;
  }
  o["files"] = QJsonArray::fromStringList(files);
  // The blend maps of another run do not go with these files.
  o["run"] = QUuid::createUuid().toString(QUuid::WithoutBraces);
  pending.add(jsonPath, [&o] { return QJsonDocument(o).toJson(); });
  return pending.write(error) && pending.commit(error);
}

QString calibrationMapFile(const QString& base, const QString& suffix)
{
  if(base.isEmpty())
    return {};
  if(const auto listing = Gfx::calibrationListing(base))
  {
    const QString dir = QFileInfo{base + QStringLiteral(".json")}.absolutePath();
    const QString own = fileName(base) + suffix, ownPrefix = fileName(base) + '.';
    QString found;
    for(const auto& name : *listing)
    {
      const QString file = fileName(name);
      if(file.compare(own, Qt::CaseInsensitive) == 0)
      {
        found = name;
        break;
      }
      if(found.isEmpty() && file.endsWith(suffix, Qt::CaseInsensitive)
         && !file.startsWith(ownPrefix, Qt::CaseInsensitive))
        found = name;
    }
    if(found.isEmpty())
      return {};
    const QString path = QFileInfo{found}.isAbsolute() ? found : dir + '/' + found;
    return QFileInfo{path}.isFile() ? path : QString{};
  }
  const QString path = base + suffix;
  return QFileInfo{path}.isFile() ? path : QString{};
}

CalibrationFile loadCalibration(const QString& path)
{
  CalibrationFile c;
  c.base = Gfx::calibrationBase(path);
  if(c.base.isEmpty())
  {
    c.error = QStringLiteral("no calibration file");
    return c;
  }
  c.json = readJsonFile(c.base + QStringLiteral(".json"));

  const QString xyzFile = calibrationMapFile(c.base, QStringLiteral(".xyz.pfm"));
  if(xyzFile.isEmpty())
  {
    c.error = QStringLiteral("no XYZ map for %1").arg(c.base);
    return c;
  }
  QString err;
  const auto xyz = score::gfx::readPFM(xyzFile, &err);
  if(!xyz.valid() || xyz.channels != 3)
  {
    c.error = QStringLiteral("cannot read %1%2")
                  .arg(xyzFile, err.isEmpty() ? QString{} : ": " + err);
    return c;
  }
  auto rgba = score::gfx::toRGBA(xyz);
  const QString validFile = calibrationMapFile(c.base, QStringLiteral(".valid.pfm"));
  if(!validFile.isEmpty())
  {
    const auto valid = score::gfx::readPFM(validFile);
    if(!valid.valid() || valid.width != xyz.width || valid.height != xyz.height)
    {
      c.error = QStringLiteral("%1 does not match %2").arg(validFile, xyzFile);
      return c;
    }
    score::gfx::blend::detail::parallelRows(xyz.height, 0, [&](int from, int to) {
      for(std::size_t i = std::size_t(from) * xyz.width; i < std::size_t(to) * xyz.width;
          i++)
        rgba.data[i * 4 + 3] = valid.data[i * valid.channels];
    });
  }
  const int jw = c.json.value("width").toInt(), jh = c.json.value("height").toInt();
  if(jw > 0 && jh > 0 && (jw != xyz.width || jh != xyz.height))
  {
    c.error = QStringLiteral("%1 is %2 x %3, %4.json says %5 x %6")
                  .arg(xyzFile)
                  .arg(xyz.width)
                  .arg(xyz.height)
                  .arg(c.base)
                  .arg(jw)
                  .arg(jh);
    return c;
  }
  c.width = xyz.width;
  c.height = xyz.height;
  c.xyz = std::move(rgba.data);

  c.viewerMode = c.json.value("mode").toString() == "viewer";
  const auto k = c.json.value("intrinsics").toArray();
  for(int i = 0; i < 4 && i < k.size(); i++)
    c.intrinsics[i] = float(k[i].toDouble());
  const auto p = c.json.value("worldFromProjector").toArray();
  if(p.size() == 16)
  {
    for(int i = 0; i < 16; i++)
      c.pose[i] = float(p[i].toDouble());
    c.hasPose = true;
  }
  if(const auto cam = c.json.value("camera").toObject(); !cam.isEmpty())
  {
    CalibrationCamera cc;
    const auto ck = cam.value("intrinsics").toArray();
    for(int i = 0; i < 4 && i < ck.size(); i++)
      cc.intrinsics[i] = float(ck[i].toDouble());
    cc.width = cam.value("width").toInt();
    cc.height = cam.value("height").toInt();
    cc.lens.model = CameraLens::fromName(cam.value("lens").toString().toStdString());
    const auto lk = cam.value("k").toArray();
    for(int i = 0; i < 5 && i < lk.size(); i++)
      cc.lens.k[i] = lk[i].toDouble();
    c.camera = cc;
  }
  for(const auto& pl : c.json.value("planes").toArray())
    if(const auto a = pl.toArray(); a.size() == 4)
      c.planes.push_back(
          {float(a[0].toDouble()), float(a[1].toDouble()), float(a[2].toDouble()),
           float(a[3].toDouble())});
  c.projectorIndex = c.json.value("projectorIndex").toInt(-1);
  c.screen = c.json.value("display").toString() == QLatin1String("screen");
  score::gfx::blend::detail::parallelFor(2, 0, [&](int i) {
    (i == 0 ? c.lum : c.black) = readRGB(
        calibrationMapFile(
            c.base, i == 0 ? QStringLiteral(".lum.pfm") : QStringLiteral(".black.pfm")),
        c.width, c.height);
  });
  return c;
}

CalibrationWrite calibrationWrite(CalibrationFile c)
{
  CalibrationWrite w;
  w.base = c.base;
  w.maps.push_back(
      {QStringLiteral(".xyz.pfm"), image(std::move(c.xyz), c.width, c.height, 4)});
  if(!c.lum.empty())
    w.maps.push_back(
        {QStringLiteral(".lum.pfm"), image(std::move(c.lum), c.width, c.height, 3)});
  if(!c.black.empty())
    w.maps.push_back(
        {QStringLiteral(".black.pfm"), image(std::move(c.black), c.width, c.height, 3)});
  w.fields = c.json;
  w.fields.remove("files");
  w.fields["mode"] = c.viewerMode ? "viewer" : c.json.value("mode").toString("depth");
  QJsonArray k, pose;
  if(c.intrinsics[0] > 0.f && c.intrinsics[1] > 0.f)
  {
    for(float v : c.intrinsics)
      k.append(v);
    w.fields["intrinsics"] = k;
  }
  else
  {
    w.fields.remove("intrinsics");
    w.removeKeys.push_back("intrinsics");
  }
  if(c.hasPose)
  {
    for(float v : c.pose)
      pose.append(v);
    w.fields["worldFromProjector"] = pose;
  }
  else
  {
    w.fields.remove("worldFromProjector");
    w.removeKeys.push_back("worldFromProjector");
  }
  if(c.camera)
  {
    const auto& cam = *c.camera;
    QJsonObject o;
    o["intrinsics"] = QJsonArray{
        cam.intrinsics[0], cam.intrinsics[1], cam.intrinsics[2], cam.intrinsics[3]};
    o["width"] = cam.width;
    o["height"] = cam.height;
    o["lens"] = QString::fromLatin1(CameraLens::name(cam.lens.model));
    QJsonArray lk;
    for(double v : cam.lens.k)
      lk.append(v);
    o["k"] = lk;
    w.fields["camera"] = o;
  }
  if(!c.planes.empty())
  {
    QJsonArray planes;
    for(const auto& pl : c.planes)
      planes.append(QJsonArray{pl[0], pl[1], pl[2], pl[3]});
    w.fields["planes"] = planes;
  }
  if(c.projectorIndex >= 0)
    w.fields["projectorIndex"] = c.projectorIndex;
  w.fields["display"] = c.screen ? "screen" : "projector";
  w.keepListed = photometricSuffixes();
  return w;
}

bool saveCalibration(const CalibrationFile& c, QString* error)
{
  if(!c.ok())
  {
    fail(error, QStringLiteral("no XYZ map to save"));
    return false;
  }
  return writeCalibration(calibrationWrite(c), error);
}

QString calibrationSetRenamed(const QString& base, const QString& tag)
{
  const auto index = Gfx::projectorSuffix(base);
  return base.left(base.size() - index.size()) + tag + index;
}

std::vector<std::string> splitPaths(std::string_view list)
{
  return splitEntries(list, list.find('\n') != list.npos ? "\n" : ";|");
}

std::vector<std::string> splitEntries(std::string_view list, std::string_view separators)
{
  std::vector<std::string> out;
  std::string cur;
  auto flush = [&] {
    while(!cur.empty() && (cur.back() == ' ' || cur.back() == '\t' || cur.back() == '\r'))
      cur.pop_back();
    std::size_t b = 0;
    while(b < cur.size() && (cur[b] == ' ' || cur[b] == '\t'))
      b++;
    if(b < cur.size())
      out.push_back(cur.substr(b));
    cur.clear();
  };
  for(char ch : list)
  {
    if(separators.find(ch) != separators.npos)
      flush();
    else
      cur.push_back(ch);
  }
  flush();
  return out;
}

std::optional<std::vector<float>> parseNumbers(std::string_view list)
{
  std::vector<float> out;
  std::string cur;
  bool ok = true;
  auto flush = [&] {
    if(cur.empty())
      return;
    char* end{};
    const float v = std::strtof(cur.c_str(), &end);
    if(end != cur.c_str() + cur.size() || !ossia::safe_isfinite(v))
      ok = false;
    else
      out.push_back(v);
    cur.clear();
  };
  for(char ch : list)
  {
    if(ch == ',' || ch == ';' || ch == ' ' || ch == '\n' || ch == '\t' || ch == '\r')
      flush();
    else
      cur.push_back(ch);
  }
  flush();
  if(!ok)
    return std::nullopt;
  return out;
}
}
