#pragma once
#include <Gfx/Graph/WarpImport.hpp>
#include <Gfx/Window/WindowSettings.hpp>

#include <score/tools/ProjectFiles.hpp>

#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <ctre.hpp>

#include <algorithm>
#include <functional>
#include <initializer_list>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace Gfx
{
//! An output-stage file found next to a calibration `name` (`name` + one of the
//! suffixes): the first suffix that exists wins.
struct CalibrationFileSlot
{
  QString OutputMaps::* member;
  std::vector<QString> suffixes;
  //! Written by a calibration process, which then lists it (calibrationListing).
  bool listed{true};
};

//! In the order of the bits of OutputMaps::off, which is saved: append only.
inline const std::vector<CalibrationFileSlot>& calibrationFileSlots()
{
  static const std::vector<CalibrationFileSlot> slots{
      {&OutputMaps::alpha, {QStringLiteral(".alpha.pfm")}},
      {&OutputMaps::beta, {QStringLiteral(".beta.pfm")}},
      {&OutputMaps::lut, {QStringLiteral(".cube"), QStringLiteral(".lut.cube")}, false},
      {&OutputMaps::response, {QStringLiteral(".response.json")}},
      {&OutputMaps::compensation, {QStringLiteral(".comp.json")}},
      {&OutputMaps::warp, {QStringLiteral(".warp.pfm")}},
      {&OutputMaps::points, {QStringLiteral(".points.pfm")}}};
  return slots;
}

//! `dir/name` of any file of a calibration: name.json, name.xyz.pfm,
//! name.alpha.pfm, ... or the bare name. The first suffix that fits is taken
//! off: those that end with another one come before it.
inline QString calibrationBase(const QString& path)
{
  if(path.isEmpty())
    return {};
  static const QString suffixes[]{
      QStringLiteral(".measured.xyz.pfm"), QStringLiteral(".measured.valid.pfm"),
      QStringLiteral(".measured.json"),
      QStringLiteral(".comp0.pfm"),  QStringLiteral(".comp1.pfm"),
      QStringLiteral(".comp2.pfm"),  QStringLiteral(".compoffset.pfm"),
      QStringLiteral(".warp.valid.pfm"), QStringLiteral(".warp.pfm"),
      QStringLiteral(".points.valid.pfm"), QStringLiteral(".points.pfm"),
      QStringLiteral(".blend.json"), QStringLiteral(".response.json"),
      QStringLiteral(".comp.json"),  QStringLiteral(".crf.json"),
      QStringLiteral(".json"),       QStringLiteral(".response.cube"),
      QStringLiteral(".xyz.pfm"),    QStringLiteral(".valid.pfm"),
      QStringLiteral(".alpha.pfm"),  QStringLiteral(".beta.pfm"),
      QStringLiteral(".lum.pfm"),    QStringLiteral(".black.pfm"),
      QStringLiteral(".lut.cube"),   QStringLiteral(".cube"),
      QStringLiteral(".pfm")};
  QString p = QDir::fromNativeSeparators(path);
  for(const auto& s : suffixes)
    if(p.endsWith(s, Qt::CaseInsensitive))
      return p.left(p.size() - s.size());
  return p;
}

//! Projector k (0 based) of a calibration set saved under `base`:
//! `base`, `base_p1`, `base_p2`, ... as Structured Light Calibration names them.
inline QString calibrationSetName(const QString& base, int k)
{
  return k <= 0 ? base : base + QStringLiteral("_p") + QString::number(k);
}

//! The "_p<number>" that ends the name of a set's other projectors, or nothing.
inline QString projectorSuffix(const QString& base)
{
  const std::u16string_view name{
      reinterpret_cast<const char16_t*>(base.utf16()), std::size_t(base.size())};
  const auto m = ctre::search<"_p[0-9]+$">(name);
  return m ? base.right(qsizetype(m.size())) : QString{};
}

//! The first projector's name of the set any member `path` belongs to.
inline QString calibrationSetBase(const QString& path)
{
  const QString base = calibrationBase(path);
  return base.left(base.size() - projectorSuffix(base).size());
}

//! The file names the last run of the calibration `base` wrote: the "files" of
//! name.json, and the alphaMap / betaMap of a name.blend.json with the same
//! "run" id (at least as recent, for a name.json without one). Empty when
//! name.json lists nothing: then any file on disk counts.
inline std::optional<QStringList> calibrationListing(const QString& base)
{
  if(base.isEmpty())
    return {};
  QFile f{base + QStringLiteral(".json")};
  if(!f.open(QIODevice::ReadOnly))
    return {};
  const auto o = QJsonDocument::fromJson(f.readAll()).object();
  const auto files = o.value(QStringLiteral("files"));
  if(!files.isArray())
    return {};
  QStringList out;
  for(const auto& v : files.toArray())
    out.push_back(v.toString());
  if(QFile b{base + QStringLiteral(".blend.json")}; b.open(QIODevice::ReadOnly))
  {
    const auto bo = QJsonDocument::fromJson(b.readAll()).object();
    const auto run = o.value(QStringLiteral("run")).toString();
    const bool same = run.isEmpty()
                          ? QFileInfo{b}.lastModified() >= QFileInfo{f}.lastModified()
                          : bo.value(QStringLiteral("run")).toString() == run;
    if(same)
      for(const char* k : {"alphaMap", "betaMap"})
        if(const auto v = bo.value(QLatin1String(k)).toString(); !v.isEmpty())
          out.push_back(v);
  }
  return out;
}

inline QString findCalibrationFile(
    const QString& base, const CalibrationFileSlot& slot,
    const std::optional<QStringList>& listing = {})
{
  if(base.isEmpty())
    return {};
  for(const auto& s : slot.suffixes)
    if(QFileInfo f{base + s}; f.isFile())
    {
      if(slot.listed && listing && !listing->contains(f.fileName(), Qt::CaseInsensitive))
        continue;
      return f.filePath();
    }
  return {};
}

//! Logs why a slot does not take the file it had, or could have had.
inline void warnCalibrationFile(const QString& file, const QString& base)
{
  if(QFileInfo{file}.isFile())
    qWarning().noquote() << QStringLiteral(
                                "Calibration %1: ignoring %2, which its last run did not "
                                "write (it is not listed)")
                                .arg(base, file);
  else
    qWarning().noquote()
        << QStringLiteral("Calibration %1: cannot find %2").arg(base, file);
}

inline bool isCalibrationFileOf(
    const QString& file, const QString& base, const CalibrationFileSlot& slot)
{
  if(file.isEmpty() || base.isEmpty())
    return false;
  const QString f = QDir::fromNativeSeparators(file);
  if(!f.startsWith(base))
    return false;
  for(const auto& s : slot.suffixes)
    if(f.size() == base.size() + s.size() && f.endsWith(s, Qt::CaseInsensitive))
      return true;
  return false;
}

//! Whether anything of a calibration `base` exists on disk.
inline bool calibrationExists(const QString& base)
{
  if(base.isEmpty())
    return false;
  if(QFileInfo{base + ".json"}.isFile() || QFileInfo{base + ".xyz.pfm"}.isFile())
    return true;
  for(const auto& slot : calibrationFileSlots())
    if(!findCalibrationFile(base, slot).isEmpty())
      return true;
  return false;
}

//! Points `m` at the calibration of `path` and fills every slot that has a
//! file for it, among those its last run wrote (calibrationListing). A slot without a file is cleared when it held the previous
//! calibration's file, kept otherwise. An empty path detaches the calibration.
//! Slots turned off are on again.
//! Returns the number of files assigned.
inline int applyCalibration(OutputMaps& m, const QString& path)
{
  const QString oldBase = calibrationBase(m.calibration);
  const QString base = calibrationBase(path);
  m.calibration = base.isEmpty() ? QString{} : base + QStringLiteral(".json");
  m.off = 0;
  const auto listing = calibrationListing(base);
  int n = 0;
  for(const auto& slot : calibrationFileSlots())
  {
    QString& v = m.*slot.member;
    if(const QString f = findCalibrationFile(base, slot, listing); !f.isEmpty())
    {
      v = f;
      n++;
      continue;
    }
    if(const QString ignored = findCalibrationFile(base, slot); !ignored.isEmpty())
      warnCalibrationFile(ignored, base);
    if(isCalibrationFileOf(v, oldBase, slot))
      v.clear();
  }
  return n;
}

//! Sets the file of a slot by hand. An empty path turns the slot off for as long
//! as the calibration of `m` stays.
inline void setMapFile(OutputMaps& m, QString OutputMaps::* member, const QString& path)
{
  const auto& slots = calibrationFileSlots();
  const auto it = std::find_if(
      slots.begin(), slots.end(), [&](const auto& s) { return s.member == member; });
  if(it != slots.end())
  {
    const int bit = 1 << int(it - slots.begin());
    m.off = path.isEmpty() && !m.calibration.isEmpty() ? m.off | bit : m.off & ~bit;
  }
  m.*member = path;
}

//! Re-resolves the slots that follow the calibration of `m` (empty, or
//! holding a file of that calibration): a file that appeared is filled in, one
//! that disappeared is cleared. Slots set to another file or turned off are
//! left alone.
//! Returns whether `m` changed.
inline bool refreshCalibration(OutputMaps& m)
{
  const QString base = calibrationBase(m.calibration);
  if(base.isEmpty())
    return false;
  bool changed = false;
  const auto listing = calibrationListing(base);
  int bit = 1;
  for(const auto& slot : calibrationFileSlots())
  {
    QString& v = m.*slot.member;
    const bool off = m.off & std::exchange(bit, bit << 1);
    if(off || (!v.isEmpty() && !isCalibrationFileOf(v, base, slot)))
      continue;
    const QString f = findCalibrationFile(base, slot, listing);
    if(f != v)
    {
      if(f.isEmpty())
        warnCalibrationFile(v, base);
      v = f;
      changed = true;
    }
  }
  return changed;
}

//! `m` with every file located against `roots`, as score::locateFilePath does.
inline OutputMaps locatedMaps(OutputMaps m, const score::PathRoots& roots)
{
  for(QString* f : {&m.warp, &m.alpha, &m.beta, &m.lut, &m.response, &m.compensation,
                    &m.points, &m.calibration})
    if(!f->isEmpty())
      *f = score::locateFilePath(*f, roots);
  return m;
}

//! `m` with every file under a root as a <PROJECT>: / <LIBRARY>: path, as
//! score::relativizeFilePath does; an MPCDI region stays attached to its archive.
inline OutputMaps relativizedMaps(OutputMaps m, const score::PathRoots& roots)
{
  for(QString* f : {&m.warp, &m.alpha, &m.beta, &m.lut, &m.response, &m.compensation,
                    &m.points, &m.calibration})
  {
    if(f->isEmpty())
      continue;
    const QString archive = score::gfx::mapArchivePath(*f);
    *f = score::relativizeFilePath(archive, roots) + f->mid(archive.size());
  }
  return m;
}

//! The files of `m` that cannot be found, as "name: path" lines.
inline QStringList missingMapFiles(const OutputMaps& m, const score::PathRoots& roots)
{
  QStringList out;
  const std::pair<const char*, const QString*> fields[]{
      {"Calibration", &m.calibration}, {"UV warp", &m.warp},
      {"Alpha", &m.alpha},             {"Beta", &m.beta},
      {"Colour LUT", &m.lut},          {"Response", &m.response},
      {"Compensation", &m.compensation}, {"Points", &m.points}};
  for(const auto& [name, f] : fields)
  {
    if(f->isEmpty())
      continue;
    const QString path = score::gfx::mapArchivePath(score::locateFilePath(*f, roots));
    if(!QFileInfo{path}.isFile())
      out.push_back(QStringLiteral("%1: %2").arg(QLatin1String(name), path));
  }
  return out;
}

//! The files `m` reads, in a fixed order.
inline QStringList mapFiles(const OutputMaps& m)
{
  QStringList out;
  for(const QString* f :
      {&m.warp, &m.alpha, &m.beta, &m.lut, &m.response, &m.compensation, &m.points})
    if(!f->isEmpty())
      out.push_back(*f);
  return out;
}

//! Changes when any file `m` reads is modified, re-created or removed.
inline QString mapsSignature(const OutputMaps& m)
{
  QString s;
  for(const auto& f : mapFiles(m))
    s += score::gfx::mapFileStamp(f) + QLatin1Char(';');
  return s;
}

//! Watches calibration files through their folders too, so that re-created
//! files are seen; calls back once events have stopped for `delayMs`.
class CalibrationWatcher
{
public:
  explicit CalibrationWatcher(std::function<void()> onChanged, int delayMs = 300)
      : m_onChanged{std::move(onChanged)}
  {
    m_timer.setSingleShot(true);
    m_timer.setInterval(delayMs);
    QObject::connect(&m_timer, &QTimer::timeout, &m_timer, [this] {
      if(m_onChanged)
        m_onChanged();
    });
    auto kick = [this](const QString&) { m_timer.start(); };
    QObject::connect(&m_watcher, &QFileSystemWatcher::fileChanged, &m_timer, kick);
    QObject::connect(&m_watcher, &QFileSystemWatcher::directoryChanged, &m_timer, kick);
  }

  //! Watches exactly `files`, those that do not exist yet included, through
  //! their folders, or the nearest one that exists.
  void setFiles(const QStringList& files)
  {
    QStringList want, dirs;
    for(const auto& f : files)
    {
      if(f.isEmpty())
        continue;
      const QFileInfo fi{f};
      if(fi.isFile())
        want.push_back(fi.absoluteFilePath());
      QString d = fi.absolutePath();
      while(!QFileInfo{d}.isDir())
      {
        const QString parent = QFileInfo{d}.absolutePath();
        if(parent == d)
          break;
        d = parent;
      }
      if(QFileInfo{d}.isDir() && !dirs.contains(d))
        dirs.push_back(d);
    }
    want += dirs;
    const QStringList have = m_watcher.files() + m_watcher.directories();
    QStringList stale;
    for(const auto& h : have)
      if(!want.contains(h))
        stale.push_back(h);
    if(!stale.isEmpty())
      m_watcher.removePaths(stale);
    QStringList add;
    for(const auto& w : want)
      if(!have.contains(w))
        add.push_back(w);
    if(!add.isEmpty())
      m_watcher.addPaths(add);
  }

  QStringList watched() const { return m_watcher.files() + m_watcher.directories(); }

private:
  QFileSystemWatcher m_watcher;
  QTimer m_timer;
  std::function<void()> m_onChanged;
};

//! What a device watches for `maps`: the files they read and those their
//! calibrations may gain.
inline QStringList watchedCalibrationFiles(const std::vector<OutputMaps>& maps)
{
  QStringList out;
  for(const auto& m : maps)
  {
    for(const auto& f : mapFiles(m))
    {
      out.push_back(score::gfx::mapArchivePath(f));
      out += score::gfx::mapCompanionFiles(f);
    }
    if(const QString base = calibrationBase(m.calibration); !base.isEmpty())
    {
      out.push_back(base + QStringLiteral(".json"));
      out.push_back(base + QStringLiteral(".blend.json"));
      for(const auto& slot : calibrationFileSlots())
        for(const auto& s : slot.suffixes)
          out.push_back(base + s);
    }
  }
  return out;
}
}
