// Threedim/CalibrationFiles: one reader and writer of name.json and its maps,
// with the "files" semantics of the multi-window outputs.

#include <Gfx/Window/CalibrationSet.hpp>
#include <Threedim/CalibrationFiles.hpp>
#include <Threedim/CalibrationJobs.hpp>

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>

#include <stdexcept>
#include <thread>

using namespace Threedim;

namespace
{
score::gfx::FloatImage map(int w, int h, int channels, float base)
{
  score::gfx::FloatImage img;
  img.width = w;
  img.height = h;
  img.channels = channels;
  img.data.resize(std::size_t(w) * h * channels);
  for(std::size_t i = 0; i < img.data.size(); i++)
    img.data[i] = base + float(i);
  if(channels == 4)
    for(std::size_t i = 3; i < img.data.size(); i += 4)
      img.data[i] = (i / 4) % 2 ? 1.f : 0.f;
  return img;
}

QStringList listed(const QString& json)
{
  QStringList out;
  for(const auto& v : readJsonFile(json).value("files").toArray())
    out.push_back(v.toString());
  return out;
}

void writeRaw(const QString& path, const QByteArray& b)
{
  QFile f{path};
  REQUIRE(f.open(QIODevice::WriteOnly));
  f.write(b);
}
}

TEST_CASE("a calibration write lists the maps it wrote", "[threedim][calibration][files]")
{
  QTemporaryDir dir;
  const QString base = dir.filePath("room_p1");
  CalibrationWrite w;
  w.base = base;
  w.maps.push_back({".xyz.pfm", map(4, 3, 4, 0.f)});
  w.maps.push_back({".lum.pfm", map(4, 3, 3, 10.f)});
  w.fields["mode"] = "depth";
  QString err;
  REQUIRE(writeCalibration(w, &err));
  CHECK(
      listed(base + ".json")
      == QStringList{"room_p1.xyz.pfm", "room_p1.valid.pfm", "room_p1.lum.pfm"});
  const auto o = readJsonFile(base + ".json");
  CHECK(o["width"].toInt() == 4);
  CHECK(o["height"].toInt() == 3);
  CHECK(o["mode"].toString() == "depth");
  CHECK(Gfx::calibrationListing(base) == listed(base + ".json"));

  const auto c = loadCalibration(base + ".json");
  INFO(c.error.toStdString());
  REQUIRE(c.ok());
  CHECK(c.xyz == map(4, 3, 4, 0.f).data);
  CHECK(c.lum == map(4, 3, 3, 10.f).data);
}

TEST_CASE("a calibration write merges, refuses, never clobbers", "[threedim][calibration][files]")
{
  QTemporaryDir dir;
  const QString base = dir.filePath("p");
  CalibrationWrite first;
  first.base = base;
  first.maps = {{".xyz.pfm", map(4, 3, 4, 0.f)}, {".lum.pfm", map(4, 3, 3, 1.f)}};
  first.fields["intrinsics"] = QJsonArray{1000, 1000, 2, 1.5};
  first.fields["note"] = "kept";
  REQUIRE(writeCalibration(first));

  SECTION("create only")
  {
    CalibrationWrite again = first;
    again.createOnly = true;
    QString err;
    CHECK_FALSE(writeCalibration(again, &err));
    CHECK(err.contains("exists"));
  }
  SECTION("another projector size")
  {
    CalibrationWrite bigger;
    bigger.base = base;
    bigger.maps = {{".xyz.pfm", map(8, 6, 4, 5.f)}};
    QString err;
    CHECK_FALSE(writeCalibration(bigger, &err));
    CHECK(err.contains("4 x 3"));
    CHECK(loadCalibration(base).xyz == map(4, 3, 4, 0.f).data);
  }
  SECTION("merge keeps the keys, and only the files it is told to")
  {
    CalibrationWrite geometry;
    geometry.base = base;
    geometry.maps = {{".xyz.pfm", map(4, 3, 4, 7.f)}};
    geometry.fields["rms"] = 0.5;
    REQUIRE(writeCalibration(geometry));
    const auto o = readJsonFile(base + ".json");
    CHECK(o["note"].toString() == "kept");
    CHECK(o["intrinsics"].toArray().size() == 4);
    CHECK(o["rms"].toDouble() == 0.5);
    CHECK(listed(base + ".json") == QStringList{"p.xyz.pfm", "p.valid.pfm"});
    CHECK(loadCalibration(base).lum.empty());

    geometry.keepListed = {".lum.pfm"};
    REQUIRE(writeCalibration(first));
    REQUIRE(writeCalibration(geometry));
    CHECK(listed(base + ".json") == QStringList{"p.xyz.pfm", "p.valid.pfm", "p.lum.pfm"});
  }
  SECTION("a name.json that does not parse is left alone")
  {
    const QByteArray typo = R"({"width": 4, "height": 3, "camera": {"width": 10},})";
    writeRaw(base + ".json", typo);
    CalibrationWrite geometry;
    geometry.base = base;
    geometry.maps = {{".xyz.pfm", map(4, 3, 4, 7.f)}};
    QString err;
    CHECK_FALSE(writeCalibration(geometry, &err));
    CHECK(err.contains("p.json"));
    QFile f{base + ".json"};
    REQUIRE(f.open(QIODevice::ReadOnly));
    CHECK(f.readAll() == typo);
    CHECK(score::gfx::readPFM(base + ".valid.pfm").valid());
    CHECK(score::gfx::readPFM(base + ".xyz.pfm").data[0] == 0.f);
  }
  SECTION("a map that cannot be written leaves every file as it was")
  {
    CalibrationWrite bad;
    bad.base = base;
    bad.maps = {{".xyz.pfm", map(4, 3, 4, 7.f)}, {".lum.pfm", map(4, 3, 2, 7.f)}};
    CHECK_FALSE(writeCalibration(bad));
    CHECK(loadCalibration(base).xyz == map(4, 3, 4, 0.f).data);
    CHECK(loadCalibration(base).lum == map(4, 3, 3, 1.f).data);
    CHECK(QDir{dir.path()}.entryList(QDir::Files).size() == 4);

    CalibrationWrite noDir;
    noDir.base = base;
    noDir.files = {{".response.json", "{}"}, {"_missing/x.json", "{}"}};
    CHECK_FALSE(writeCalibration(noDir));
    CHECK_FALSE(QFile::exists(base + ".response.json"));
  }
  SECTION("name.json is replaced as a whole")
  {
    QByteArray before;
    {
      QFile f{base + ".json"};
      REQUIRE(f.open(QIODevice::ReadOnly));
      before = f.readAll();
    }
    QFile reader{base + ".json"};
    REQUIRE(reader.open(QIODevice::ReadOnly));
    CalibrationWrite note;
    note.base = base;
    note.fields["note"] = "changed";
    REQUIRE(writeCalibration(note));
    CHECK(reader.readAll() == before);
    CHECK(readJsonFile(base + ".json")["note"].toString() == "changed");
  }
}

TEST_CASE("a calibration reads only the files it lists", "[threedim][calibration][files]")
{
  QTemporaryDir dir;
  const QString base = dir.filePath("p");
  REQUIRE(score::gfx::writeFloatImageSplit(base, map(4, 3, 4, 0.f)));
  REQUIRE(score::gfx::writePFM(base + ".lum.pfm", map(4, 3, 3, 1.f)));

  SECTION("no name.json: the files on disk")
  {
    const auto c = loadCalibration(base + ".xyz.pfm");
    REQUIRE(c.ok());
    CHECK(c.lum == map(4, 3, 3, 1.f).data);
    CHECK_FALSE(c.hasPose);
  }
  SECTION("a stale lum.pfm the json does not list")
  {
    writeRaw(
        base + ".json",
        R"({"files": ["p.xyz.pfm", "p.valid.pfm"], "width": 4, "height": 3})");
    const auto c = loadCalibration(base);
    REQUIRE(c.ok());
    CHECK(c.lum.empty());
  }
  SECTION("a stale xyz.pfm the json does not list")
  {
    writeRaw(base + ".json", R"({"files": ["p.lum.pfm"]})");
    const auto c = loadCalibration(base);
    CHECK_FALSE(c.ok());
    CHECK(c.error.contains("no XYZ map"));
  }
  SECTION("an XYZ map of another size than name.json says")
  {
    writeRaw(base + ".json", R"({"files": ["p.xyz.pfm"], "width": 8, "height": 3})");
    const auto c = loadCalibration(base);
    CHECK_FALSE(c.ok());
  }
  SECTION("the files of the other products are not its maps")
  {
    REQUIRE(score::gfx::writeFloatImageSplit(dir.filePath("p.measured"), map(4, 3, 4, 9.f)));
    REQUIRE(score::gfx::writePFM(base + ".points.valid.pfm", map(4, 3, 1, 50.f)));
    writeRaw(
        base + ".json",
        R"({"files": ["p.measured.xyz.pfm", "p.measured.valid.pfm", "p.points.valid.pfm",
                      "p.xyz.pfm", "p.valid.pfm"]})");
    CHECK(loadCalibration(base).xyz == map(4, 3, 4, 0.f).data);
    writeRaw(base + ".json", R"({"files": ["p.points.valid.pfm", "p.xyz.pfm"]})");
    CHECK(calibrationMapFile(base, ".valid.pfm").isEmpty());
  }
  SECTION("the listed names, relative to name.json")
  {
    QDir{dir.path()}.mkdir("maps");
    REQUIRE(score::gfx::writeFloatImageSplit(dir.filePath("maps/other"), map(4, 3, 4, 3.f)));
    writeRaw(
        base + ".json",
        R"({"files": ["maps/other.xyz.pfm", "maps/other.valid.pfm"],
            "intrinsics": [100, 101, 2, 1], "mode": "viewer",
            "worldFromProjector": [1,0,0,0, 0,1,0,0, 0,0,1,0, 5,6,7,1]})");
    const auto c = loadCalibration(base);
    REQUIRE(c.ok());
    CHECK(c.xyz == map(4, 3, 4, 3.f).data);
    CHECK(c.hasModel());
    CHECK(c.viewerMode);
    CHECK(c.pose[12] == 5.f);
    CHECK(c.intrinsics[1] == 101.f);
  }
}

TEST_CASE("each calibration write is a new run", "[threedim][calibration][files]")
{
  QTemporaryDir dir;
  CalibrationWrite w;
  w.base = dir.filePath("r");
  w.maps = {{".xyz.pfm", map(4, 3, 4, 0.f)}};
  REQUIRE(writeCalibration(w));
  const auto first = readJsonFile(w.base + ".json")["run"].toString();
  CHECK_FALSE(first.isEmpty());
  w.fields["run"] = first;
  REQUIRE(writeCalibration(w));
  const auto second = readJsonFile(w.base + ".json")["run"].toString();
  CHECK_FALSE(second.isEmpty());
  CHECK(second != first);
}

TEST_CASE("the first list of a calibration holds the maps in use", "[threedim][calibration][files]")
{
  QTemporaryDir dir;
  const QString base = dir.filePath("u");
  REQUIRE(score::gfx::writePFM(base + ".lum.pfm", map(4, 3, 3, 1.f)));
  REQUIRE(score::gfx::writePFM(base + ".alpha.pfm", map(4, 3, 1, 1.f)));
  writeRaw(base + ".json", R"({"width": 4, "height": 3})");
  CalibrationWrite w;
  w.base = base;
  w.maps = {{".xyz.pfm", map(4, 3, 4, 0.f)}};
  w.keepListed = {".lum.pfm", ".black.pfm"};
  REQUIRE(writeCalibration(w));
  CHECK(listed(base + ".json") == QStringList{"u.xyz.pfm", "u.valid.pfm", "u.lum.pfm"});
  CHECK(loadCalibration(base).lum == map(4, 3, 3, 1.f).data);
}

TEST_CASE("files added to a calibration without a list do not hide the others", "[threedim][calibration][files]")
{
  QTemporaryDir dir;
  const QString base = dir.filePath("u");
  REQUIRE(score::gfx::writePFM(base + ".xyz.pfm", map(4, 3, 3, 1.f)));
  REQUIRE(score::gfx::writePFM(base + ".alpha.pfm", map(4, 3, 1, 1.f)));
  REQUIRE(score::gfx::writePFM(base + ".warp.pfm", map(4, 3, 3, 1.f)));
  writeRaw(base + ".json", R"({"width": 4, "height": 3})");
  REQUIRE(listCalibrationFiles(base, {"u.warp.pfm"}));
  CHECK(listed(base + ".json") == QStringList{"u.xyz.pfm", "u.alpha.pfm", "u.warp.pfm"});
}

TEST_CASE("a saved calibration keeps its json and lists its maps", "[threedim][calibration][files]")
{
  QTemporaryDir dir;
  CalibrationFile c;
  c.base = dir.filePath("room_p2");
  c.width = 4;
  c.height = 3;
  c.xyz = map(4, 3, 4, 0.f).data;
  c.black = map(4, 3, 3, 0.5f).data;
  c.intrinsics = {100, 100, 1.5, 1};
  c.hasPose = true;
  c.pose[13] = 2.f;
  c.json["sequence"] = "gray";
  REQUIRE(saveCalibration(c));
  const auto r = loadCalibration(c.base);
  REQUIRE(r.ok());
  CHECK(r.xyz == c.xyz);
  CHECK(r.black == c.black);
  CHECK(r.pose == c.pose);
  CHECK(r.json["sequence"].toString() == "gray");
  CHECK(r.json["mode"].toString() == "depth");

  c.hasPose = false;
  c.intrinsics = {};
  REQUIRE(saveCalibration(c));
  const auto noModel = loadCalibration(c.base);
  REQUIRE(noModel.ok());
  CHECK_FALSE(noModel.hasPose);
  CHECK(noModel.intrinsics[0] == 0.f);
  CHECK(noModel.black == c.black);
}

TEST_CASE("forgetting files deletes only the listed ones", "[threedim][calibration][files]")
{
  QTemporaryDir dir;
  const QString base = dir.filePath("room");
  const QStringList names{"room.warp.pfm", "room.points.pfm"};
  for(const auto& n : names)
    writeRaw(dir.filePath(n), "x");
  CHECK(forgetCalibrationFiles(base, names));
  CHECK(QFile::exists(dir.filePath("room.warp.pfm")));

  writeRaw(base + ".json", R"({"files": ["room.xyz.pfm", "room.points.pfm"]})");
  CHECK(forgetCalibrationFiles(base, names));
  CHECK(QFile::exists(dir.filePath("room.warp.pfm")));
  CHECK_FALSE(QFile::exists(dir.filePath("room.points.pfm")));
  CHECK(listed(base + ".json") == QStringList{"room.xyz.pfm"});
}

TEST_CASE("a renamed calibration stays in its set", "[threedim][calibration][files]")
{
  CHECK(calibrationSetRenamed("/a/room_p2", "_reg") == "/a/room_reg_p2");
  CHECK(calibrationSetRenamed("/a/room", "_reg") == "/a/room_reg");
  CHECK(Gfx::calibrationSetBase(calibrationSetRenamed("/a/room_p2", "_reg")) == "/a/room_reg");
  CHECK(Gfx::calibrationSetName("/a/room_reg", 2) == calibrationSetRenamed("/a/room_p2", "_reg"));
}

TEST_CASE("number lists refuse what is not a finite number", "[threedim][calibration][files]")
{
  CHECK(parseNumbers("1, 2.5;-3  4e1") == std::vector<float>{1.f, 2.5f, -3.f, 40.f});
  CHECK(parseNumbers("") == std::vector<float>{});
  CHECK_FALSE(parseNumbers("1 nan 2"));
  CHECK_FALSE(parseNumbers("1 inf"));
  CHECK_FALSE(parseNumbers("1 2x"));
  CHECK(splitPaths(" a.json ;b.json| c d.json ") == std::vector<std::string>{"a.json", "b.json", "c d.json"});
  CHECK(splitPaths("a;1.json\r\n b|2.json\n") == std::vector<std::string>{"a;1.json", "b|2.json"});
}

TEST_CASE("the latest calibration job wins, for every object", "[threedim][calibration]")
{
  CalibrationJobs<int> jobs;
  const auto first = jobs.start(), second = jobs.start(), third = jobs.start();
  uint64_t a{}, b{};
  CHECK_FALSE(jobs.fresh(a));

  std::thread{[&] {
    jobs.finish(second, 2);
    jobs.finish(first, 1);
  }}.join();
  CHECK(jobs.busy());
  const auto shown = jobs.fresh(a);
  REQUIRE(shown);
  CHECK(*shown == 2);
  CHECK_FALSE(jobs.fresh(a));

  jobs.finish(third, 3);
  CHECK_FALSE(jobs.busy());
  CHECK(*jobs.fresh(a) == 3);
  CHECK(*jobs.fresh(b) == 3);
  CHECK(jobs.announce(a));
  CHECK_FALSE(jobs.announce(b));
}

TEST_CASE("a calibration job that throws finishes with a failure", "[threedim][calibration]")
{
  struct Result
  {
    bool ok{};
    std::string status;
  };
  CalibrationJobs<Result> jobs;
  const auto id = jobs.start();
  jobs.finish(id, calibrationJobResult([]() -> Result { throw std::runtime_error("no memory"); }));
  CHECK_FALSE(jobs.busy());
  uint64_t seen{};
  const auto r = jobs.fresh(seen);
  REQUIRE(r);
  CHECK_FALSE(r->ok);
  CHECK(r->status == "Failed: no memory");
}
