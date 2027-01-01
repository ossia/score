// Asset Sequence and its file port run again: with the file it already
// plays, the frame on screen stays; with a file of another sequence, the
// output is cleared until a frame of the new one is parsed. And the files it
// asks for, by the numbers in their names.

#include <Crousti/GpuUtils.hpp>
#include <Crousti/WorkerBinding.hpp>
#include <Threedim/AssetSequence.hpp>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <string>
#include <tuple>
#include <utility>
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
    seq.worker.request = [this](std::string path, int frame, uint32_t generation,
                                Threedim::load_counter::shared) {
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

  // The files asked for, without their folder, in order.
  std::vector<std::string> names() const
  {
    std::vector<std::string> out;
    for(const auto& [path, frame, generation] : asked)
      if(frame != AssetSequence::worker::list)
        out.push_back(QFileInfo(QString::fromStdString(path)).fileName().toStdString());
    return out;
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

// Lists the folder, parses all that is asked for, shows it.
void play(AssetSequence& seq, Worker& worker)
{
  do
  {
    worker.run();
    seq();
  } while(!worker.asked.empty());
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
  REQUIRE(seq.m_files.paths.size() == 2);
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
  CHECK(seq.m_files.paths.size() == 2);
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
  REQUIRE(seq.m_files.paths.size() == 2);
  REQUIRE(seq.outputs.scene_out.scene.state);

  folder.write("tri_3.obj");
  open(seq, first);
  worker.run();
  CHECK(seq.m_files.paths.size() == 3);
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

TEST_CASE("Asset Sequence whose file is taken away shows nothing", "[threedim][sequence]")
{
  Folder folder;
  REQUIRE(folder.tmp.isValid());
  const std::string first = folder.write("tri_1.obj");

  AssetSequence seq;
  Worker worker{seq};
  open(seq, first);
  play(seq, worker);
  REQUIRE(seq.outputs.scene_out.scene.state);
  const uint32_t generation = seq.m_generation.latest();

  open(seq, "");
  play(seq, worker);
  CHECK(seq.outputs.scene_out.scene.state == nullptr);
  CHECK(seq.m_files.paths.empty());
  CHECK(seq.m_generation.latest() != generation);

  open(seq, first);
  play(seq, worker);
  CHECK(seq.outputs.scene_out.scene.state);
}

TEST_CASE("Asset Sequence starts at the number of a file", "[threedim][sequence]")
{
  Folder folder;
  REQUIRE(folder.tmp.isValid());
  const std::string first = folder.write("tri_1001.obj");
  for(const char* name : {"tri_1002.obj", "tri_1003.obj", "tri_1004.obj"})
    folder.write(name);

  const auto shownFirst = [&](int start, bool loop) {
    AssetSequence seq;
    Worker worker{seq};
    seq.inputs.start.value = start;
    seq.inputs.loop.value = loop;
    seq.inputs.ahead.value = 0;
    open(seq, first);
    worker.run();
    seq();
    const auto names = worker.names();
    return names.size() == 1 ? names[0] : std::string{};
  };
  for(bool loop : {true, false})
  {
    CAPTURE(loop);
    CHECK(shownFirst(1001, loop) == "tri_1001.obj");
    CHECK(shownFirst(1003, loop) == "tri_1003.obj");
    // Not in the sequence: its nearest end.
    CHECK(shownFirst(0, loop) == "tri_1001.obj");
    CHECK(shownFirst(5000, loop) == "tri_1004.obj");
  }
}

TEST_CASE("Asset Sequence stays on time after a missing file", "[threedim][sequence]")
{
  Folder folder;
  REQUIRE(folder.tmp.isValid());
  const std::string first = folder.write("tri_1.obj");
  folder.write("tri_2.obj");
  folder.write("tri_4.obj");
  // Not an OBJ: a file that cannot be read holds the frame before it too.
  {
    QFile f(QDir(folder.tmp.path()).filePath("tri_5.obj"));
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write("nothing");
  }
  folder.write("tri_6.obj");

  AssetSequence seq;
  Worker worker{seq};
  seq.inputs.rate.value = 10.f;
  seq.inputs.ahead.value = 1;
  open(seq, first);
  worker.run();
  // The middle of each frame of time, from number 1 to number 6, then again.
  const int expected[]{1, 2, 2, 4, 4, 6, 1, 2, 2, 4};
  for(int t = 0; t < 10; t++)
  {
    CAPTURE(t);
    seq.process_time = (t + 0.5) / 10.;
    for(int i = 0; i < 3; i++)
    {
      seq();
      worker.run();
    }
    REQUIRE(seq.m_shown >= 0);
    CHECK(seq.m_files.numbers[seq.m_shown] == expected[t]);
  }
}

TEST_CASE("each frame of a stepped render shows its own file", "[threedim][sequence]")
{
  Folder folder;
  REQUIRE(folder.tmp.isValid());
  const std::string first = folder.write("tri_1.obj");
  for(const char* name : {"tri_2.obj", "tri_3.obj", "tri_4.obj", "tri_5.obj"})
    folder.write(name);

  // As the nodes of the graph run the object.
  oscr::GpuWorker host;
  auto seq = std::make_shared<AssetSequence>();
  host.initWorker(seq);
  seq->inputs.rate.value = 10.f;
  for(int ahead : {0, 2})
  {
    CAPTURE(ahead);
    seq->inputs.ahead.value = ahead;
    open(*seq, "");
    open(*seq, first);
    // Played, then a jump back.
    for(int t : {0, 1, 2, 3, 4, 1, 2})
    {
      CAPTURE(t);
      host.drainWorker(true);
      seq->process_time = (t + 0.5) / 10.;
      host.settleRequests(*seq, true);
      (*seq)();
      CHECK(seq->m_shown == t);
      CHECK(seq->outputs.scene_out.scene.state);
    }
  }
}

TEST_CASE("the parses of a sequence that was replaced are given up", "[threedim][sequence]")
{
  Folder folder;
  REQUIRE(folder.tmp.isValid());
  const std::string first = folder.write("tri_1.obj");
  const std::string other = folder.write("quad_1.obj");

  AssetSequence seq;
  Worker worker{seq};
  open(seq, first);
  const auto latest = seq.m_generation.share();
  const uint32_t generation = seq.m_generation.latest();
  CHECK(Threedim::loadAssetFile(first, generation, latest.get()).scene);
  open(seq, other);
  CHECK_FALSE(Threedim::loadAssetFile(first, generation, latest.get()).scene);
}

TEST_CASE("Asset Sequence does not hold the threads of the program", "[threedim][sequence]")
{
  CHECK(&oscr::worker_pool<decltype(AssetSequence::worker)>() == &score::TaskPool::longTasks());
  CHECK(&score::TaskPool::longTasks() != &score::TaskPool::instance());
}
