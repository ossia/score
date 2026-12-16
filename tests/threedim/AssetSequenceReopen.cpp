// Asset Sequence and its file port run again: with the file it already
// plays, the frame on screen stays; with a file of another sequence, the
// output is cleared until a frame of the new one is parsed.

#include <Threedim/AssetSequence.hpp>

#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <tuple>
#include <vector>

namespace
{
using Threedim::AssetSequence;

// What the sequence asked its worker for, done when the test says.
struct Worker
{
  AssetSequence& seq;
  std::vector<std::tuple<std::string, int, uint32_t>> asked;

  explicit Worker(AssetSequence& s)
      : seq{s}
  {
    seq.worker.request = [this](std::string path, int frame, uint32_t generation) {
      asked.emplace_back(std::move(path), frame, generation);
    };
  }

  int frames() const
  {
    int n = 0;
    for(const auto& job : asked)
      n += std::get<1>(job) != AssetSequence::worker::list;
    return n;
  }

  void run()
  {
    const auto jobs = std::move(asked);
    asked.clear();
    for(const auto& [path, frame, generation] : jobs)
      if(auto apply = AssetSequence::worker::work(path, frame, generation))
        apply(seq);
  }
};

void open(AssetSequence& seq, const std::string& path)
{
  const halp::text_file_view tv{.bytes = {}, .filename = path};
  auto apply = AssetSequence::ins::file_t::process(tv);
  REQUIRE(apply);
  apply(seq);
}

struct Folder
{
  QTemporaryDir tmp;
  std::string write(const char* name)
  {
    const QString path = QDir(tmp.path()).filePath(name);
    QFile f(path);
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write("v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");
    return path.toStdString();
  }
};

// Lists the folder, parses what the first tick asks for, shows it.
void play(AssetSequence& seq, Worker& worker)
{
  worker.run();
  seq();
  worker.run();
  seq();
}
}

TEST_CASE("Asset Sequence keeps its frame when its file is set again", "[threedim][sequence]")
{
  Folder folder;
  REQUIRE(folder.tmp.isValid());
  const std::string first = folder.write("tri_1.obj");
  folder.write("tri_2.obj");

  AssetSequence seq;
  Worker worker{seq};
  open(seq, first);
  play(seq, worker);
  REQUIRE(seq.m_files.size() == 2);
  REQUIRE(seq.outputs.scene_out.scene.state);
  const auto shown = seq.m_shown_state;
  REQUIRE(shown);
  REQUIRE(worker.asked.empty());

  // The same file again, as when the renderers are made again: nothing to
  // wait for, the frame is there.
  open(seq, first);
  seq();
  CHECK(seq.outputs.scene_out.scene.state);
  CHECK(seq.m_shown_state == shown);
  CHECK(worker.frames() == 0);

  // The folder is listed again, and as it did not change no file is parsed
  // again.
  worker.run();
  seq();
  CHECK(seq.m_files.size() == 2);
  CHECK(seq.outputs.scene_out.scene.state);
  CHECK(seq.m_shown_state == shown);
  CHECK(worker.frames() == 0);
}

TEST_CASE("Asset Sequence set again with its file finds the new files of the folder", "[threedim][sequence]")
{
  Folder folder;
  REQUIRE(folder.tmp.isValid());
  const std::string first = folder.write("tri_1.obj");
  folder.write("tri_2.obj");

  AssetSequence seq;
  Worker worker{seq};
  open(seq, first);
  play(seq, worker);
  REQUIRE(seq.m_files.size() == 2);
  REQUIRE(seq.outputs.scene_out.scene.state);

  folder.write("tri_3.obj");
  open(seq, first);
  worker.run();
  CHECK(seq.m_files.size() == 3);
  // What was on screen stays until a frame of the new list is parsed.
  seq();
  CHECK(seq.outputs.scene_out.scene.state);
  CHECK(worker.frames() > 0);
  worker.run();
  seq();
  CHECK(seq.outputs.scene_out.scene.state);
}

TEST_CASE("Asset Sequence set to another sequence shows nothing of the previous one", "[threedim][sequence]")
{
  Folder folder;
  REQUIRE(folder.tmp.isValid());
  const std::string first = folder.write("tri_1.obj");
  const std::string other = folder.write("quad_1.obj");

  AssetSequence seq;
  Worker worker{seq};
  open(seq, first);
  play(seq, worker);
  REQUIRE(seq.outputs.scene_out.scene.state);

  open(seq, other);
  seq();
  CHECK(seq.outputs.scene_out.scene.state == nullptr);
  play(seq, worker);
  CHECK(seq.outputs.scene_out.scene.state);
}
