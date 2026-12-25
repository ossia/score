// The CSV object's reader, driven directly: a file written the way the
// recorder writes it, read back into a device's parameters.

#include <score_test/App.hpp>
#include <score_test/Document.hpp>

#include <core/document/Document.hpp>

#include <ossia/network/generic/generic_device.hpp>
#include <ossia/network/local/local.hpp>
#include <ossia/network/base/parameter_data.hpp>
#include <ossia/network/common/complex_type.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <QFile>
#include <QTemporaryDir>

#include <score/tools/ProjectFiles.hpp>

#include <AvndProcesses/DeviceRecorder.hpp>
#include <Process/ExternalFiles.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Preset.hpp>
#include <Process/ProcessList.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/Project.hpp>

#include "AllocCounter.hpp"

#include <score/tools/ThreadPool.hpp>
#include <Crousti/WorkerBinding.hpp>

#include <atomic>
#include <fstream>
#include <chrono>
#include <thread>

namespace
{
QString write(QTemporaryDir& dir, const char* text)
{
  const QString path = dir.filePath("in.csv");
  QFile f{path};
  REQUIRE(f.open(QIODevice::WriteOnly));
  f.write(text);
  return path;
}
}

TEST_CASE("CSV: reads back what the recorder writes", "[csv]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    QTemporaryDir dir;

    for(bool timestamped : {true, false})
    {
      CAPTURE(timestamped);
      const QString path = write(
          dir, timestamped ? "timestamp,/foo/a,/foo/b\n0,1.5,3\n60000,2.5,4\n"
                           : "/foo/a,/foo/b\n1.5,3\n2.5,4\n");

      avnd_tools::DeviceRecorder::player_thread p{score::pathRoots(doc->context())};
      p.filename = path.toStdString();
      p.first_is_timestamp = timestamped;
      p.setSeparator(avnd_tools::DeviceRecorder::Comma);
      auto t = p.reopen(7);
      REQUIRE(t);
      CHECK(t->generation == 7);
      CHECK(t->columns == std::vector<std::string>{"/foo/a", "/foo/b"});
      const auto& row = timestamped ? t->timed.begin()->second : t->untimed.front();
      if(timestamped)
      {
        CHECK(t->timed.size() == 2);
        CHECK(t->timed.begin()->first == 0);
        CHECK(t->timed.rbegin()->first == 60000);
      }
      else
        CHECK(t->untimed.size() == 2);
      REQUIRE(row.size() == 2);
      CHECK(ossia::convert<float>(row[0]) == 1.5f);
      CHECK(ossia::convert<int>(row[1]) == 3);
    }
  });
}

TEST_CASE("CSV: a recording plays back", "[csv]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    const std::vector<ossia::value> values{
        1.5f, 3, std::string{"hello, world"}, ossia::vec3f{1.f, 2.f, 3.f}};
    QTemporaryDir dir;
    const std::string path = dir.filePath("rec.csv").toStdString();

    for(bool timestamped : {true, false})
    {
      CAPTURE(timestamped);
      {
        avnd_tools::DeviceRecorder::recorder_thread r{score::pathRoots(doc->context())};
        r.filename = path;
        r.columns = {"/foo/a", "/foo/b", "/foo/s", "/foo/v"};
        r.setSeparator(avnd_tools::DeviceRecorder::Comma);
        r.setActive(true);
        r.write(5'000'000, values);
        r.setActive(false);
      }
      QFile f{QString::fromStdString(path)};
      REQUIRE(f.open(QIODevice::ReadOnly));
      const QByteArray written = f.readAll();
      INFO("written:\n" << written.toStdString());

      avnd_tools::DeviceRecorder::player_thread p{score::pathRoots(doc->context())};
      p.filename = path;
      p.first_is_timestamp = timestamped;
      p.setSeparator(avnd_tools::DeviceRecorder::Comma);
      auto t = p.reopen(0);
      REQUIRE(t);
      // Without the timestamp column, the time is a column of its own
      const auto& row = timestamped ? t->timed.begin()->second : t->untimed.front();
      const std::size_t first = timestamped ? 0 : 1;
      REQUIRE(row.size() == first + 4);
      CHECK(ossia::convert<float>(row[first]) == 1.5f);
      CHECK(ossia::convert<int>(row[first + 1]) == 3);
      CHECK(ossia::convert<std::string>(row[first + 2]) == "hello, world");
      CHECK(ossia::convert<ossia::vec3f>(row[first + 3]) == ossia::vec3f{1.f, 2.f, 3.f});
    }
  });
}

namespace
{
using Obj = avnd_tools::DeviceRecorder;
using Mode = Obj::mode_type;

//! The object as the binding runs it: its worker's jobs on score's task pool.
struct Rig
{
  const score::DocumentContext& ctx;
  ossia::net::generic_device dev{std::make_unique<ossia::net::multiplex_protocol>(), "dev"};
  ossia::net::parameter_base* a = ossia::create_parameter(dev.get_root_node(), "/foo/a", "float");
  ossia::net::parameter_base* b = ossia::create_parameter(dev.get_root_node(), "/foo/b", "int");
  ossia::execution_state st;
  QTemporaryDir dir;
  std::string path = dir.filePath("obj.csv").toStdString();
  std::atomic_int pending{0};
  //! While set, the jobs the object asks for wait: the pool is busy elsewhere
  bool hold{};
  std::vector<std::shared_ptr<Obj::files>> held;

  explicit Rig(const score::DocumentContext& ctx)
      : ctx{ctx}
  {
    st.register_device(&dev);
    st.apply_device_changes();
  }

  void drain()
  {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while(pending > 0 && std::chrono::steady_clock::now() < end)
      std::this_thread::yield();
    REQUIRE(pending == 0);
  }

  std::unique_ptr<Obj> make(Mode mode, bool timestamped = true, Obj::Separator sep = Obj::Comma)
  {
    auto o = std::make_unique<Obj>();
    o->inputs.separator.value = sep;
    o->ossia_document_context = &ctx;
    o->ossia_state = {&st};
    o->worker.request = [this](std::shared_ptr<Obj::files> f) {
      if(hold)
      {
        held.push_back(std::move(f));
        return;
      }
      post(std::move(f));
    };
    o->inputs.pattern.value = "/foo/*";
    o->inputs.pattern.update(*o);
    o->inputs.filename.value = path;
    o->inputs.mode.value = mode;
    o->inputs.timestamped.value = timestamped;
    o->inputs.time.value = 0.f;
    o->prepare();
    drain();
    return o;
  }

  void post(std::shared_ptr<Obj::files> f)
  {
    pending++;
    score::TaskPool::instance().post([f = std::move(f), this]() mutable {
      decltype(Obj{}.worker)::work(std::move(f));
      pending--;
    });
  }

  //! The jobs held so far run now
  void release()
  {
    hold = false;
    for(auto& f : held)
      post(std::move(f));
    held.clear();
    drain();
  }

  //! A tick, then the jobs it scheduled. Returns the allocations of the tick.
  int tick(Obj& o, int64_t ns)
  {
    halp::tick_musical tk{};
    tk.frames = 64;
    tk.position_in_nanoseconds = ns;
    int allocations{};
    {
      alloc_counter::scope count;
      o(tk);
      allocations = count.allocations();
    }
    drain();
    return allocations;
  }

  void stop(Obj& o)
  {
    o.inputs.mode.value = Mode::None;
    o.setMode();
    drain();
  }

  QByteArray written() const { return read(path); }
  static QByteArray read(const std::string& path)
  {
    QFile f{QString::fromStdString(path)};
    REQUIRE(f.open(QIODevice::ReadOnly));
    return f.readAll();
  }
};
}

// The binding runs the object's messages on score's task pool, several
// threads: the file accesses must be serialized, or the header is written
// twice, interleaved, and playback matches nothing.
TEST_CASE("CSV: the object records, then plays back", "[csv]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    Rig rig{doc->context()};
    auto& a = *rig.a;
    auto& b = *rig.b;
    {
      auto rec = rig.make(Mode::Record);
      a.push_value(1.5f);
      b.push_value(3);
      rig.tick(*rec, 0);
      a.push_value(2.5f);
      b.push_value(4);
      rig.tick(*rec, 1'000'000);
      rig.stop(*rec);
    }
    INFO("written:\n" << rig.written().toStdString());

    a.push_value(0.f);
    b.push_value(0);
    auto play = rig.make(Mode::Playback);
    rig.tick(*play, 0);
    rig.tick(*play, 1'000'000);
    // Rows are timestamped by the wall clock: either one may be played back,
    // but always as a whole
    const float av = ossia::convert<float>(a.value());
    const int bv = ossia::convert<int>(b.value());
    CHECK(((av == 1.5f && bv == 3) || (av == 2.5f && bv == 4)));
  });
}

TEST_CASE("CSV: rows play back in the order they were recorded", "[csv]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    Rig rig{doc->context()};
    {
      auto rec = rig.make(Mode::Record, false);
      for(int i = 0; i < 3; i++)
      {
        rig.a->push_value(0.5f + i);
        rig.b->push_value(10 * i);
        rig.tick(*rec, i * 1'000'000);
      }
      rig.stop(*rec);
    }
    const auto text = rig.written();
    INFO("written:\n" << text.toStdString());
    CHECK(text.startsWith("timestamp,/foo/a,/foo/b\n"));
    CHECK(text.count('\n') == 4);

    rig.a->push_value(-1.f);
    rig.b->push_value(-1);
    auto play = rig.make(Mode::Playback, false);
    for(int i = 0; i < 3; i++)
    {
      INFO("row " << i);
      rig.tick(*play, i * 1'000'000);
      CHECK(ossia::convert<float>(rig.a->value()) == 0.5f + i);
      CHECK(ossia::convert<int>(rig.b->value()) == 10 * i);
    }
  });
}

TEST_CASE("CSV: a tick queues its work without allocating", "[csv][rt]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    Rig rig{doc->context()};
    for(auto mode : {Mode::Record, Mode::Playback})
    {
      INFO("mode " << int(mode));
      auto o = rig.make(mode, false);
      // The first ticks send the nodes; the pool's queue makes its blocks
      for(int i = 0; i < 4; i++)
        rig.tick(*o, i * 1'000'000);
      for(int i = 4; i < 20; i++)
        CHECK(rig.tick(*o, i * 1'000'000) == 0);
      rig.stop(*o);
    }
  });
}

TEST_CASE("CSV: playback follows the device when its nodes change", "[csv]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    Rig rig{doc->context()};
    {
      std::ofstream f{rig.path};
      f << "/foo/a,/foo/b,/foo/c\n1.5,3,7\n";
    }
    auto play = rig.make(Mode::Loop, false);
    rig.tick(*play, 0);
    CHECK(ossia::convert<float>(rig.a->value()) == 1.5f);

    // /foo/a is made again, /foo/c appears: what plays goes to them
    auto* foo = ossia::net::find_node(rig.dev.get_root_node(), "/foo");
    REQUIRE(foo);
    foo->remove_child("a");
    auto* a = ossia::create_parameter(rig.dev.get_root_node(), "/foo/a", "float");
    auto* c = ossia::create_parameter(rig.dev.get_root_node(), "/foo/c", "int");
    rig.tick(*play, 1'000'000);
    CHECK(ossia::convert<float>(a->value()) == 1.5f);
    CHECK(ossia::convert<int>(c->value()) == 7);
    CHECK(ossia::convert<int>(rig.b->value()) == 3);
  });
}

// The file is read when the object is prepared; a parameter of one of its
// columns appears before the first tick: that tick plays to it.
TEST_CASE("CSV: a parameter made between preparing and the first tick is played", "[csv]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    Rig rig{doc->context()};
    {
      std::ofstream f{rig.path};
      f << "/foo/a,/foo/c\n1.5,7\n";
    }
    auto play = rig.make(Mode::Loop, false);
    auto* c = ossia::create_parameter(rig.dev.get_root_node(), "/foo/c", "int");
    REQUIRE(c);
    rig.tick(*play, 0);
    CHECK(ossia::convert<float>(rig.a->value()) == 1.5f);
    CHECK(ossia::convert<int>(c->value()) == 7);
  });
}

TEST_CASE("CSV: the file is one the process makes; Colon, now Comma, still loads", "[csv][upgrade]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* csv = score::test::add_process(
        *doc, QStringLiteral("7161ca22-5684-48f2-bde7-88933500a7fb"), {});
    REQUIRE(csv);
    auto inlet = [](Process::ProcessModel& p, const QString& name) {
      for(auto* in : p.inlets())
        if(auto* c = qobject_cast<Process::ControlInlet*>(in); c && c->name() == name)
          return c;
      FAIL("no inlet " << name.toStdString());
      return (Process::ControlInlet*)nullptr;
    };

    inlet(*csv, "File pattern")->setValue(std::string{"<PROJECT>:rec_%t.csv"});
    std::vector<Process::ExternalFileRef> refs;
    Process::ExternalFileMap map{[&](const Process::ExternalFileRef& r) {
      refs.push_back(r);
      return QString{};
    }};
    csv->mapExternalFiles(map);
    REQUIRE(refs.size() == 1);
    CHECK(refs[0].path == "<PROJECT>:rec_%t.csv");
    CHECK(refs[0].usage == Process::FileUsage::Output);

    auto* sep = inlet(*csv, "Separator");
    CHECK(sep->value() == ossia::value{std::string{"Comma"}});

    // A preset saved when Comma was Colon
    Process::Preset p;
    p.key.key = csv->concreteKey();
    p.data = QByteArray(R"([[)") + QByteArray::number(sep->id().val())
             + R"(,{"String":"Semicolon"},"Separator"]])";
    csv->loadPreset(p);
    CHECK(sep->value() == ossia::value{std::string{"Semicolon"}});
    p.data = QByteArray(R"([[)") + QByteArray::number(sep->id().val())
             + R"(,{"String":"Colon"},"Separator"]])";
    csv->loadPreset(p);
    CHECK(sep->value() == ossia::value{std::string{"Comma"}});

    // And a document
    sep->setValue(std::string{"Colon"});
    auto* reloaded = score::test::reload_via_json(ctx, *doc);
    REQUIRE(reloaded);
    Process::ProcessModel* r{};
    for(auto& proc : score::test::base_interval(*reloaded).processes)
      r = &proc;
    REQUIRE(r);
    CHECK(inlet(*r, "Separator")->value() == ossia::value{std::string{"Comma"}});
  });
}

namespace
{
//! The rows of a file, without its header
std::vector<std::string> rows_of(const QByteArray& text)
{
  std::vector<std::string> res;
  for(auto& line : text.split('\n'))
    if(!line.isEmpty())
      res.push_back(line.toStdString());
  if(!res.empty())
    res.erase(res.begin());
  return res;
}

void write_file(const std::string& path, std::string_view text)
{
  std::ofstream f{path, std::ios::binary | std::ios::trunc};
  f << text;
}

//! As the binding does when a control changes
template <typename Field>
void control_changed(Obj& o, Field& field)
{
  if constexpr(requires { field.update(o); })
    field.update(o);
}
}

// The pool busy: the queue fills, and the ticks after drop their rows,
// counted, still without allocating.
TEST_CASE("CSV: a tick with the queue full drops its row without allocating", "[csv][rt]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    Rig rig{doc->context()};
    for(auto mode : {Mode::Record, Mode::Loop})
    {
      INFO("mode " << int(mode));
      // Recorded over by Record
      if(mode == Mode::Loop)
        write_file(rig.path, "/foo/a\n1\n2\n");
      auto o = rig.make(mode, false);
      rig.hold = true;
      // The first ticks schedule the job, held: the queue makes its blocks
      for(int i = 0; i < 4; i++)
        rig.tick(*o, i * 1'000'000);
      const int ticks = 4 * Obj::max_pending_commands;
      int allocating = 0;
      for(int i = 4; i < ticks; i++)
        allocating += rig.tick(*o, i * 1'000'000) != 0;
      CHECK(allocating == 0);
      if(mode == Mode::Record)
      {
        CHECK(o->m_dropped_rows > 0);
        CHECK(o->m_dropped_rows < ticks);
      }
      rig.release();
      if(mode == Mode::Record)
      {
        rig.stop(*o);
        CHECK(std::ssize(rows_of(rig.written())) == ticks - o->m_dropped_rows);
      }
      else
      {
        rig.tick(*o, ticks * 1'000'000);
        const float v = ossia::convert<float>(rig.a->value());
        CHECK((v == 1.f || v == 2.f));
        rig.stop(*o);
      }
    }
  });
}

// The pool writes a row later than the tick that asked for it: the row has
// the values and the time of its tick.
TEST_CASE("CSV: a row holds the values and time of its tick", "[csv]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    Rig rig{doc->context()};
    {
      auto rec = rig.make(Mode::Record);
      rig.hold = true;
      for(int i = 1; i <= 3; i++)
      {
        rig.a->push_value(float(i));
        rig.b->push_value(10 * i);
        rig.tick(*rec, (i - 1) * 7'000'000);
      }
      rig.release();
      rig.stop(*rec);
    }
    const auto text = rig.written();
    INFO("written:\n" << text.toStdString());
    CHECK(text.startsWith("timestamp,/foo/a,/foo/b\n"));
    CHECK(rows_of(text) == std::vector<std::string>{"0,1,10", "7,2,20", "14,3,30"});
  });
}

// The pool only gets values: a parameter removed before it writes is not
// read by it.
TEST_CASE("CSV: a parameter removed before the pool writes its row", "[csv]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    Rig rig{doc->context()};
    {
      auto rec = rig.make(Mode::Record);
      rig.hold = true;
      rig.a->push_value(1.5f);
      rig.b->push_value(3);
      rig.tick(*rec, 0);
      // The parameter goes, its node stays: the device signals no node change
      rig.b->get_node().remove_parameter();
      rig.b = nullptr;
      rig.release();
      rig.a->push_value(2.5f);
      rig.tick(*rec, 1'000'000);
      rig.stop(*rec);
    }
    const auto text = rig.written();
    INFO("written:\n" << text.toStdString());
    CHECK(rows_of(text) == std::vector<std::string>{"0,1.5,3", "1,2.5,"});

    // Playback: the parameter of a column goes while it plays
    write_file(rig.path, "/foo/a,/foo/b\n1,2\n3,4\n");
    auto* bnode = ossia::net::find_node(rig.dev.get_root_node(), "/foo/b");
    REQUIRE(bnode);
    auto* b = bnode->create_parameter(ossia::val_type::INT);
    auto play = rig.make(Mode::Playback, false);
    rig.tick(*play, 0);
    CHECK(ossia::convert<int>(b->value()) == 2);
    b->get_node().remove_parameter();
    rig.tick(*play, 1'000'000);
    CHECK(ossia::convert<float>(rig.a->value()) == 3.f);
  });
}

// More rows than the queue holds, then another file: the change of file is
// not lost with the rows that did not fit.
TEST_CASE("CSV: a full queue loses rows, not a change of file", "[csv]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    Rig rig{doc->context()};
    const std::string other = rig.dir.filePath("other.csv").toStdString();
    {
      auto rec = rig.make(Mode::Record);
      rig.hold = true;
      int t = 0;
      // The queue holds at least max_pending_commands: some of these do not fit
      for(; t < 4 * Obj::max_pending_commands; t++)
        rig.tick(*rec, t * 1'000'000);
      rec->inputs.filename.value = other;
      control_changed(*rec, rec->inputs.filename);
      rig.release();
      for(int k = 0; k < 3; k++, t++)
      {
        rig.a->push_value(float(k));
        rig.tick(*rec, t * 1'000'000);
      }
      rig.stop(*rec);
    }
    const auto first = rows_of(rig.written());
    CHECK(first.size() > 0);
    CHECK(first.size() < std::size_t(4 * Obj::max_pending_commands));

    REQUIRE(QFile::exists(QString::fromStdString(other)));
    const auto text = Rig::read(other);
    INFO("other:\n" << text.toStdString());
    CHECK(text.startsWith("timestamp,/foo/a,/foo/b\n"));
    const auto rows = rows_of(text);
    REQUIRE(rows.size() >= 1);
    CHECK(rows.back().starts_with(std::to_string(rows.size() - 1) + ",2,"));
  });
}

// A change of file waits for room in a full queue; a change of mode after
// it, on the same file, still has the new file read.
TEST_CASE("CSV: a change of file waiting for room is kept by a change of mode", "[csv]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    Rig rig{doc->context()};
    const std::string other = rig.dir.filePath("other.csv").toStdString();
    write_file(other, "timestamp,/foo/a\n0,5\n1000,6\n");
    auto o = rig.make(Mode::Record);
    rig.hold = true;
    int t = 0;
    // The queue holds at least max_pending_commands: some of these do not fit
    for(; t < 4 * Obj::max_pending_commands; t++)
      rig.tick(*o, t * 1'000'000);
    // Playback of another file, which waits; then Loop of the same file
    o->inputs.filename.value = other;
    o->inputs.mode.value = Mode::Playback;
    o->setMode();
    o->inputs.mode.value = Mode::Loop;
    o->setMode();
    rig.release();
    rig.a->push_value(-1.f);
    for(int k = 0; k < 4; k++, t++)
      rig.tick(*o, t * 1'000'000);
    const float v = ossia::convert<float>(rig.a->value());
    INFO("/foo/a: " << v);
    CHECK((v == 5.f || v == 6.f));
  });
}

namespace
{
//! Keeps every thread of score's task pool busy until released
struct BusyPool
{
  std::atomic_int started{0};
  std::atomic_bool done{false};
  static constexpr int threads = 4;
  BusyPool()
  {
    for(int i = 0; i < threads; i++)
      score::TaskPool::instance().post([this] {
        started++;
        while(!done)
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
        started--;
      });
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while(started < threads && std::chrono::steady_clock::now() < end)
      std::this_thread::yield();
    REQUIRE(started == threads);
  }
  void release()
  {
    done = true;
    while(started > 0)
      std::this_thread::yield();
  }
  ~BusyPool() { release(); }
};

struct NoDelivery
{
  struct job
  {
    template <typename F>
    void operator()(F&&)
    {
    }
  };
  job begin() { return {}; }
};
}

// With the binding's worker: the rows ticked before the process is removed,
// while the pool is busy, are still written.
TEST_CASE("CSV: rows queued before the object goes away are written", "[csv]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    Rig rig{doc->context()};
    {
      BusyPool busy;
      auto o = std::make_shared<Obj>();
      o->ossia_document_context = &doc->context();
      o->ossia_state = {&rig.st};
      oscr::bind_worker(*o, std::weak_ptr<Obj>{o}, NoDelivery{});
      o->inputs.pattern.value = "/foo/*";
      o->inputs.pattern.update(*o);
      o->inputs.filename.value = rig.path;
      o->inputs.mode.value = Mode::Record;
      o->inputs.time.value = 0.f;
      o->prepare();
      for(int i = 0; i < 3; i++)
      {
        rig.a->push_value(float(i));
        halp::tick_musical tk{};
        tk.frames = 64;
        tk.position_in_nanoseconds = i * 1'000'000;
        (*o)(tk);
      }
      o.reset();
      busy.release();
    }
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    std::size_t rows{};
    while(std::chrono::steady_clock::now() < end)
    {
      if(QFile::exists(QString::fromStdString(rig.path)))
        if((rows = rows_of(rig.written()).size()) == 3)
          break;
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    CHECK(rows == 3);
  });
}

// Playback starts again from the first row of each file it opens, and plays
// nothing of a file it cannot open.
TEST_CASE("CSV: each file played starts from its first row", "[csv]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    Rig rig{doc->context()};
    write_file(rig.path, "/foo/a\n1\n2\n");
    auto play = rig.make(Mode::Playback, false);
    rig.tick(*play, 0);
    CHECK(ossia::convert<float>(rig.a->value()) == 1.f);

    // A file that is not there: nothing of the previous one plays
    play->inputs.filename.value = rig.dir.filePath("missing.csv").toStdString();
    control_changed(*play, play->inputs.filename);
    rig.drain();
    rig.a->push_value(-1.f);
    rig.tick(*play, 1'000'000);
    rig.tick(*play, 2'000'000);
    CHECK(ossia::convert<float>(rig.a->value()) == -1.f);

    // Back to the first, played to its end, then another
    play->inputs.filename.value = rig.path;
    control_changed(*play, play->inputs.filename);
    rig.drain();
    for(int i = 3; i < 6; i++)
      rig.tick(*play, i * 1'000'000);
    CHECK(ossia::convert<float>(rig.a->value()) == 2.f);

    const std::string other = rig.dir.filePath("other.csv").toStdString();
    write_file(other, "/foo/a\n5\n6\n");
    play->inputs.filename.value = other;
    control_changed(*play, play->inputs.filename);
    rig.drain();
    rig.tick(*play, 6'000'000);
    CHECK(ossia::convert<float>(rig.a->value()) == 5.f);
  });
}

// The rows play at the time of the timeline: the row of a time plays at that
// time, the last one included, looping or not.
TEST_CASE("CSV: a timestamped row plays at its time", "[csv]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    Rig rig{doc->context()};
    write_file(rig.path, "timestamp,/foo/a\n0,1\n30,2\n60,3\n");
    for(auto mode : {Mode::Playback, Mode::Loop})
    {
      INFO("mode " << int(mode));
      auto play = rig.make(mode, true);
      rig.tick(*play, 0);
      CHECK(ossia::convert<float>(rig.a->value()) == 1.f);
      rig.tick(*play, 29'000'000);
      CHECK(ossia::convert<float>(rig.a->value()) == 1.f);
      rig.tick(*play, 30'000'000);
      CHECK(ossia::convert<float>(rig.a->value()) == 2.f);
      rig.tick(*play, 60'000'000);
      CHECK(ossia::convert<float>(rig.a->value()) == 3.f);
      rig.tick(*play, 75'000'000);
      CHECK(ossia::convert<float>(rig.a->value()) == (mode == Mode::Loop ? 1.f : 3.f));
    }
  });
}

// The separator or the timestamp column changed while it plays: the file is
// read again with them.
TEST_CASE("CSV: a format change reads the file again", "[csv]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    Rig rig{doc->context()};
    write_file(rig.path, "/foo/a;/foo/b\n1.5;3\n");
    rig.a->push_value(0.f);
    auto play = rig.make(Mode::Loop, false, Obj::Comma);
    rig.tick(*play, 0);
    CHECK(ossia::convert<float>(rig.a->value()) == 0.f);

    play->inputs.separator.value = Obj::Semicolon;
    control_changed(*play, play->inputs.separator);
    rig.drain();
    rig.tick(*play, 1'000'000);
    CHECK(ossia::convert<float>(rig.a->value()) == 1.5f);
    CHECK(ossia::convert<int>(rig.b->value()) == 3);

    // The first column becomes the time: /foo/a is no column anymore
    write_file(rig.path, "/foo/b;/foo/a\n0;7\n");
    play->inputs.timestamped.value = true;
    control_changed(*play, play->inputs.timestamped);
    rig.drain();
    rig.tick(*play, 2'000'000);
    CHECK(ossia::convert<float>(rig.a->value()) == 7.f);
  });
}

// A setting of the playback changed while it records: the file goes on.
TEST_CASE("CSV: the recording goes on when a playback setting changes", "[csv]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    Rig rig{doc->context()};
    {
      auto rec = rig.make(Mode::Record);
      rig.tick(*rec, 0);
      rig.tick(*rec, 1'000'000);
      rec->inputs.timestamped.value = false;
      control_changed(*rec, rec->inputs.timestamped);
      rig.drain();
      rig.tick(*rec, 2'000'000);
      rig.stop(*rec);
    }
    const auto text = rig.written();
    INFO("written:\n" << text.toStdString());
    CHECK(rows_of(text).size() == 3);
  });
}

// Each separator: a text holding it, quotes and a list with a text in it are
// written as one field each, and read back as they were.
TEST_CASE("CSV: fields are quoted for the separator chosen", "[csv]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    for(auto [sep, c] : {std::pair{Obj::Comma, ','}, std::pair{Obj::Semicolon, ';'},
                         std::pair{Obj::Pipe, '|'}})
    {
      INFO("separator " << c);
      Rig rig{doc->context()};
      auto* s = ossia::create_parameter(rig.dev.get_root_node(), "/foo/s", "string");
      auto* l = ossia::create_parameter(rig.dev.get_root_node(), "/foo/l", "list");
      const std::string text = std::string{"x"} + c + "y";
      const ossia::value list
          = std::vector<ossia::value>{1, std::string{"u"} + c + "\"v\""};
      {
        auto rec = rig.make(Mode::Record, true, sep);
        rig.a->push_value(1.5f);
        rig.b->push_value(3);
        s->push_value(text);
        l->push_value(list);
        rig.tick(*rec, 0);
        rig.stop(*rec);
      }
      const auto written = rig.written();
      INFO("written:\n" << written.toStdString());
      std::string header = "timestamp";
      for(auto addr : {"/foo/a", "/foo/b", "/foo/l", "/foo/s"})
        (header += c) += addr;
      CHECK(written.startsWith(QByteArray::fromStdString(header + "\n")));
      const auto rows = rows_of(written);
      REQUIRE(rows.size() == 1);
      std::string row = "0";
      (row += c) += "1.5";
      (row += c) += "3";
      (row += c) += std::string{"\"[1, \"\"u"} + c + "\\\"\"v\\\"\"\"\"]\"";
      (row += c) += std::string{"\"x"} + c + "y\"";
      CHECK(rows[0] == row);

      rig.a->push_value(0.f);
      rig.b->push_value(0);
      s->push_value(std::string{});
      l->push_value(std::vector<ossia::value>{});
      auto play = rig.make(Mode::Playback, true, sep);
      rig.tick(*play, 0);
      CHECK(ossia::convert<float>(rig.a->value()) == 1.5f);
      CHECK(ossia::convert<int>(rig.b->value()) == 3);
      CHECK(s->value() == ossia::value{text});
      CHECK(l->value() == list);
    }
  });
}

// Files of one line, or whose first line is empty, played by the object on
// score's task pool: nothing plays, and a file read afterwards plays.
TEST_CASE("CSV: the object plays a file without rows, then one with", "[csv]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& app) {
    auto doc = score::test::new_document(app);
    REQUIRE(doc);
    for(auto text : {"timestamp,/foo/a", "\n0,1\n", "timestamp,/foo/a\n"})
    {
      INFO("file: " << text);
      Rig rig{doc->context()};
      write_file(rig.path, text);
      rig.a->push_value(-1.f);
      auto play = rig.make(Mode::Playback, true);
      rig.tick(*play, 0);
      rig.tick(*play, 1'000'000);
      CHECK(ossia::convert<float>(rig.a->value()) == -1.f);

      const std::string other = rig.dir.filePath("other.csv").toStdString();
      write_file(other, "timestamp,/foo/a\n0,4\n");
      play->inputs.filename.value = other;
      control_changed(*play, play->inputs.filename);
      rig.drain();
      rig.tick(*play, 2'000'000);
      CHECK(ossia::convert<float>(rig.a->value()) == 4.f);
    }
  });
}
