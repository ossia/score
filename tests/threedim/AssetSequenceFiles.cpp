// The files Asset Sequence plays, found from one of them: the same name but
// for its last number, in the order of the numbers.

#include <Threedim/AssetSequenceFiles.hpp>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

namespace
{
std::vector<std::string> names(const std::vector<std::string>& paths)
{
  std::vector<std::string> out;
  for(const std::string& p : paths)
    out.push_back(QFileInfo(QString::fromStdString(p)).fileName().toStdString());
  return out;
}
}

TEST_CASE("a numbered sequence is found from any of its files", "[threedim][sequence]")
{
  QTemporaryDir tmp;
  REQUIRE(tmp.isValid());
  const QDir dir(tmp.path());
  const auto touch = [&](const char* name) {
    QFile f(dir.filePath(name));
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write("x");
  };
  const auto path = [&](const char* name) { return dir.filePath(name).toStdString(); };
  using list = std::vector<std::string>;

  for(const char* name :
      {"smoke_10.vdb", "smoke_2.vdb", "smoke_1.vdb", "smoke_0003.vdb", "smoke_5.VDB",
       // Not of the sequence: another name, another extension, no number.
       "fire_1.vdb", "smoke_4.txt", "smoke_.vdb", "notes.txt", "cloud.vdb",
       "shot2_take.ply", "shot1_take.ply", "shot3_other.ply"})
    touch(name);

  // By number, not by name: 2 before 10, whatever the zeros in front.
  const list smoke{"smoke_1.vdb", "smoke_2.vdb", "smoke_0003.vdb", "smoke_5.VDB", "smoke_10.vdb"};
  CHECK(names(Threedim::sequenceFiles(path("smoke_2.vdb"))) == smoke);
  CHECK(names(Threedim::sequenceFiles(path("smoke_10.vdb"))) == smoke);
  // A frame that is not there still names its sequence.
  CHECK(names(Threedim::sequenceFiles(path("smoke_7.vdb"))) == smoke);
  // The paths are the ones of the files.
  const auto files = Threedim::sequenceFiles(path("smoke_1.vdb"));
  REQUIRE(files.size() == 5);
  CHECK(files[0] == path("smoke_1.vdb"));
  for(const std::string& f : files)
    CHECK(QFileInfo::exists(QString::fromStdString(f)));

  // The number is the last one before the extension, wherever it is.
  CHECK(names(Threedim::sequenceFiles(path("shot2_take.ply")))
        == list{"shot1_take.ply", "shot2_take.ply"});

  // No number, or alone of its kind: a sequence of one.
  CHECK(Threedim::sequenceFiles(path("cloud.vdb")) == list{path("cloud.vdb")});
  CHECK(Threedim::sequenceFiles(path("fire_1.vdb")) == list{path("fire_1.vdb")});
  // Nothing to list: the name as it was given.
  CHECK(Threedim::sequenceFiles("/no/such/folder/smoke_1.vdb") == list{"/no/such/folder/smoke_1.vdb"});
  CHECK(Threedim::sequenceFiles("").empty());
}
