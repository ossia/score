// The files Asset Sequence plays, found from one of them: the same name but
// for its last number, in the order of the numbers.

#include <Threedim/AssetSequenceFiles.hpp>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace
{
std::vector<std::string> names(const Threedim::sequence_files& files)
{
  std::vector<std::string> out;
  for(const std::string& p : files.paths)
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
  const auto sequence = Threedim::sequenceFiles(path("smoke_1.vdb"));
  const list& files = sequence.paths;
  CHECK(sequence.numbers == std::vector<int64_t>{1, 2, 3, 5, 10});
  CHECK(Threedim::missingFrames(sequence) == "4, 6-9");
  REQUIRE(files.size() == 5);
  CHECK(files[0] == path("smoke_1.vdb"));
  for(const std::string& f : files)
    CHECK(QFileInfo::exists(QString::fromStdString(f)));

  // The number is the last one before the extension, wherever it is.
  CHECK(names(Threedim::sequenceFiles(path("shot2_take.ply")))
        == list{"shot1_take.ply", "shot2_take.ply"});

  // No number, or alone of its kind: a sequence of one.
  CHECK(Threedim::sequenceFiles(path("cloud.vdb")).paths == list{path("cloud.vdb")});
  CHECK(Threedim::sequenceFiles(path("fire_1.vdb")).paths == list{path("fire_1.vdb")});
  // Nothing to list: the name as it was given.
  CHECK(Threedim::sequenceFiles("/no/such/folder/smoke_1.vdb").paths == list{"/no/such/folder/smoke_1.vdb"});
  CHECK(Threedim::sequenceFiles("").paths.empty());
}

TEST_CASE("a sequence has one file per number", "[threedim][sequence]")
{
  QTemporaryDir tmp;
  REQUIRE(tmp.isValid());
  const QDir dir(tmp.path());
  for(const char* name :
      {"a_1.vdb", "a_01.vdb", "a_2.vdb", "a_99999999999999999.vdb", "b.vdb"})
  {
    QFile f(dir.filePath(name));
    REQUIRE(f.open(QIODevice::WriteOnly));
  }
  const auto files = [&](const char* name) {
    return Threedim::sequenceFiles(dir.filePath(name).toStdString());
  };
  using list = std::vector<std::string>;
  // The one that was chosen, else the first by name.
  CHECK(names(files("a_1.vdb")) == list{"a_1.vdb", "a_2.vdb"});
  CHECK(names(files("a_01.vdb")) == list{"a_01.vdb", "a_2.vdb"});
  CHECK(names(files("a_2.vdb")) == list{"a_01.vdb", "a_2.vdb"});
  // More digits than a time can hold is a name.
  CHECK(names(files("a_99999999999999999.vdb")) == list{"a_99999999999999999.vdb"});
  CHECK(files("b.vdb").numbers == std::vector<int64_t>{0});

  Threedim::sequence_files many;
  for(int i = 0; i < 40; i += 2)
    many.numbers.push_back(i);
  CHECK(Threedim::missingFrames(many) == "1, 3, 5, 7, 9, 11, 13, 15, ...");
  many.numbers = {5, 6, 7};
  CHECK(Threedim::missingFrames(many).empty());
}
