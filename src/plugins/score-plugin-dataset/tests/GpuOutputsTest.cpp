// The GPU outlets of a Dataset as a user makes them: one undo step each,
// their cables kept through other edits and undo, saved and loaded; the
// payloads packed off the GUI thread, packed again only for what changed;
// a streamed table packed around the playhead; the GPU node registered with
// the outlets while the document plays, and the row playing given to it.

#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/ExecutionCommand.hpp>
#include <Process/ExecutionSetup.hpp>

#include <Scenario/Commands/Interval/RemoveProcessFromInterval.hpp>
#include <Scenario/Document/Interval/IntervalExecution.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <Dataflow/Commands/EditConnection.hpp>
#include <Execution/BaseScenarioComponent.hpp>
#include <Execution/DocumentPlugin.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/tools/IdentifierGeneration.hpp>
#include <score/widgets/CollapsibleSection.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/dataflow/exec_state_facade.hpp>
#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/geometry_port.hpp>
#include <ossia/dataflow/texture_port.hpp>
#include <ossia/dataflow/token_request.hpp>

#include <Gfx/TexturePort.hpp>

#include <QCheckBox>
#include <QLabel>
#include <QPlainTextEdit>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSpinBox>
#include <QTableWidget>
#include <QComboBox>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QMenu>
#include <QStandardItemModel>
#include <QThread>
#include <QToolButton>

#include <Dataset/Commands/Commands.hpp>
#include <Process/Commands/EditPort.hpp>
#include <score_test/Events.hpp>

#include <QTemporaryDir>

#include "PortsSnapshot.hpp"
#include <Dataset/Executor.hpp>
#include <Dataset/GpuFeeder.hpp>
#include <Dataset/GpuOutputsEditor.hpp>
#include <Dataset/Model.hpp>
#include <Dataset/Serialization.hpp>
#include <Dataset/Stream.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Execution.hpp>
#include <score_test/Project.hpp>

#include <array>
#include <cstdlib>
#include <cstring>
#include <new>
#include <stdexcept>

using namespace Dataset;

// The frees of some objects, made by the thread that watches them: every
// operator new and delete is replaced (this file only, in this test binary).
// Not under ThreadSanitizer, whose runtime replaces them itself: the frees are
// then not counted, and their checks are skipped.
#if defined(__SANITIZE_THREAD__)
#define DATASET_TEST_COUNTS_FREES 0
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define DATASET_TEST_COUNTS_FREES 0
#endif
#endif
#if !defined(DATASET_TEST_COUNTS_FREES)
#define DATASET_TEST_COUNTS_FREES 1
#endif

namespace freed
{
inline constexpr bool counted = DATASET_TEST_COUNTS_FREES;
inline constinit thread_local bool watching = false;
inline std::array<std::atomic<const void*>, 8> watched{};
inline std::atomic<int> hits{0};

inline void note(void* p) noexcept
{
  if(!watching || !p)
    return;
  for(auto& w : watched)
    if(w.load(std::memory_order_relaxed) == p)
      hits.fetch_add(1, std::memory_order_relaxed);
}
inline void* allocate(std::size_t n) noexcept
{
  return std::malloc(n ? n : 1);
}
inline void* allocate(std::size_t n, std::align_val_t al) noexcept
{
  auto a = std::max(static_cast<std::size_t>(al), sizeof(void*));
  n = ((n ? n : 1) + a - 1) / a * a;
  return std::aligned_alloc(a, n);
}
inline void release(void* p) noexcept
{
  note(p);
  std::free(p);
}
}

#if DATASET_TEST_COUNTS_FREES
// clang-format off
void* operator new(std::size_t n)
{ if(void* p = freed::allocate(n)) return p; throw std::bad_alloc{}; }
void* operator new[](std::size_t n)
{ if(void* p = freed::allocate(n)) return p; throw std::bad_alloc{}; }
void* operator new(std::size_t n, const std::nothrow_t&) noexcept { return freed::allocate(n); }
void* operator new[](std::size_t n, const std::nothrow_t&) noexcept { return freed::allocate(n); }
void* operator new(std::size_t n, std::align_val_t al)
{ if(void* p = freed::allocate(n, al)) return p; throw std::bad_alloc{}; }
void* operator new[](std::size_t n, std::align_val_t al)
{ if(void* p = freed::allocate(n, al)) return p; throw std::bad_alloc{}; }
void* operator new(std::size_t n, std::align_val_t al, const std::nothrow_t&) noexcept
{ return freed::allocate(n, al); }
void* operator new[](std::size_t n, std::align_val_t al, const std::nothrow_t&) noexcept
{ return freed::allocate(n, al); }
void operator delete(void* p) noexcept { freed::release(p); }
void operator delete[](void* p) noexcept { freed::release(p); }
void operator delete(void* p, std::size_t) noexcept { freed::release(p); }
void operator delete[](void* p, std::size_t) noexcept { freed::release(p); }
void operator delete(void* p, const std::nothrow_t&) noexcept { freed::release(p); }
void operator delete[](void* p, const std::nothrow_t&) noexcept { freed::release(p); }
void operator delete(void* p, std::align_val_t) noexcept { freed::release(p); }
void operator delete[](void* p, std::align_val_t) noexcept { freed::release(p); }
void operator delete(void* p, std::size_t, std::align_val_t) noexcept { freed::release(p); }
void operator delete[](void* p, std::size_t, std::align_val_t) noexcept { freed::release(p); }
void operator delete(void* p, std::align_val_t, const std::nothrow_t&) noexcept { freed::release(p); }
void operator delete[](void* p, std::align_val_t, const std::nothrow_t&) noexcept { freed::release(p); }
// clang-format on
#endif

namespace
{
const QString datasetUuid = QStringLiteral("78083958-aa7c-4b96-918e-0815e7b3096a");
const QString geometryFilterUuid = QStringLiteral("27d3cc85-a4b0-4924-8fde-71c337b40f59");
const QString bufferViewUuid = QStringLiteral("4c1f7a2e-93b8-4d56-a0e1-6b2d8f3c9e14");

template <typename F>
bool waitFor(F&& pred, int ms = 10000)
{
  QElapsedTimer timer;
  timer.start();
  while(!pred() && timer.elapsed() < ms)
  {
    QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    QThread::msleep(1);
  }
  return pred();
}

//! x y z r g b, `rows` rows 10 ms apart: column k of row r is k + r
TablePtr pointsTable(int rows = 8)
{
  TableBuilder b{6};
  const char* names[]{"x", "y", "z", "r", "g", "b"};
  for(int c = 0; c < 6; c++)
    b.setName(c, names[c]);
  for(int r = 0; r < rows; r++)
  {
    b.time(int64_t(r) * 10'000'000);
    for(int c = 0; c < 6; c++)
      b.number(c, c + r, false);
    b.endRow();
  }
  return b.finalize();
}

std::vector<float> floats(const QByteArray& b)
{
  std::vector<float> v(std::size_t(b.size()) / 4);
  std::memcpy(v.data(), b.constData(), v.size() * 4);
  return v;
}

struct OutletInfo
{
  int id;
  QString name;
  Process::PortType type;
  bool operator==(const OutletInfo&) const noexcept = default;
};
std::vector<OutletInfo> outlets(const ProcessModel& p)
{
  std::vector<OutletInfo> out;
  for(auto* o : p.outlets())
    out.push_back({o->id().val(), o->name(), o->type()});
  return out;
}

Process::Outlet* outletWithId(const ProcessModel& p, int id)
{
  for(auto* o : p.outlets())
    if(o->id().val() == id)
      return o;
  return nullptr;
}

std::pair<Process::Port*, Process::Port*> ends(
    const Scenario::ScenarioDocumentModel& sm, const Id<Process::Cable>& id,
    const score::DocumentContext& ctx)
{
  auto it = sm.cables.find(id);
  if(it == sm.cables.end())
    return {};
  return {it->source().try_find(ctx), it->sink().try_find(ctx)};
}

ProcessModel* findDataset(score::Document& d)
{
  for(auto& p : score::test::base_interval(d).processes)
    if(auto dp = dynamic_cast<ProcessModel*>(&p))
      return dp;
  return nullptr;
}

//! A table of numbers read from memory as a streamed file is
struct MemorySource final : RowSource
{
  TablePtr table;
  mutable std::atomic<int64_t> reads{};
  //! The next reads that fail: return false, or throw
  mutable std::atomic<int> failures{};
  std::atomic<bool> throwing{};
  //! A read waits while it is set
  std::atomic<bool> hold{};
  bool read(int64_t first, int64_t count, Table& out, QString& error) const override
  {
    reads++;
    while(hold)
      QThread::msleep(1);
    if(failures > 0)
    {
      failures--;
      if(throwing)
        throw std::runtime_error("the disk went away");
      error = QStringLiteral("unreadable");
      return false;
    }
    prepareChunk(*table, count, out);
    for(const auto& c : table->columns)
    {
      auto& dst = out.numericBlocks[c.offset].mut();
      const auto& src = table->numericBlocks[c.offset];
      std::copy_n(src.begin() + first * c.width, count * c.width, dst.begin());
    }
    return true;
  }
};

//! The pending execution commands run as the audio thread runs them, each
//! kept afterwards as the tick hands it to the GC queue. Returns how many of
//! the outlets of @p gpu they freed: always 0 when frees are not counted.
int runExecFreeing(Execution::DocumentPlugin& plug, const ossia::graph_node* gpu)
{
  for(auto& w : freed::watched)
    w = nullptr;
  if(gpu)
  {
    std::size_t k = 0;
    for(auto* o : gpu->root_outputs())
      freed::watched[k++] = dynamic_cast<const void*>(o);
  }
  freed::hits = 0;
  std::vector<Execution::ExecutionCommand> retired;
  ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
  Execution::ExecutionCommand c;
  while(plug.context().executionQueue.try_dequeue(c))
  {
    freed::watching = true;
    c();
    freed::watching = false;
    retired.push_back(std::move(c));
  }
  ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
  const int hits = freed::hits;
  for(auto& w : freed::watched)
    w = nullptr;
  return hits;
}

GpuSource col(std::string name, int component = 0)
{
  return {GpuSource::Column, std::move(name), -1, component, 0.f};
}

//! A buffer of the columns given, one float field each, tight: what the
//! former "played columns" buffer was
GpuOutput bufferOf(int key, std::vector<std::string> columns, std::string name = "Buffer")
{
  GpuOutput o;
  o.key = key;
  o.kind = GpuOutputKind::Buffer;
  o.name = std::move(name);
  o.packing = GpuPacking::Tight;
  for(auto& c : columns)
    o.fields.push_back({c, GpuSemantic::Custom, {col(c)}, GpuScalar::F32, 0});
  return o;
}

//! Points at x y z, coloured r g b when asked
GpuOutput pointsOf(int key, bool colour = false, std::string name = "Geometry")
{
  GpuOutput o;
  o.key = key;
  o.kind = GpuOutputKind::Geometry;
  o.name = std::move(name);
  o.packing = GpuPacking::Tight;
  o.fields.push_back(
      {"", GpuSemantic::Position, {col("x"), col("y"), col("z")}, GpuScalar::F32, 0});
  if(colour)
    o.fields.push_back(
        {"", GpuSemantic::Color, {col("r"), col("g"), col("b")}, GpuScalar::F32, 0});
  return o;
}

std::vector<ResolvedOutput> resolved(const GpuOutputs& outs, const PackRows& rows)
{
  std::vector<ResolvedOutput> r;
  for(const auto& o : outs)
    r.push_back(resolveOutput(o, rows));
  return r;
}

std::pair<StreamPtr, std::shared_ptr<MemorySource>> streamOf(TablePtr t)
{
  auto src = std::make_shared<MemorySource>();
  src->table = t;
  auto s = std::make_shared<Stream>();
  s->source = src;
  s->schema = *t;
  for(auto& b : s->schema.numericBlocks)
    b = std::vector<float>{};
  return {s, src};
}
}

TEST_CASE("Dataset GPU outlets: commands, cables, save and load", "[dataset][gpu]")
{
  REQUIRE(ProcessModel::gpuAvailable());
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& sm = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
    auto& stack = doc->commandStack();
    auto* proc = dynamic_cast<ProcessModel*>(score::test::add_process(*doc, datasetUuid, {}));
    REQUIRE(proc);
    CommandDispatcher<> disp{dc.commandStack};
    disp.submit(new SetStorage{*proc, StorageMode::Embedded});
    proc->setTable(pointsTable());
    REQUIRE(proc->outlets().size() == 6);

    // A buffer: one step, a texture outlet after the columns, its id its key's
    GpuOutputs outs{bufferOf(0, {"x", "y", "z"})};
    disp.submit(new SetGpuOutputs{*proc, outs, dc});
    auto ids = outlets(*proc);
    REQUIRE(ids.size() == 7);
    CHECK(
        ids.back()
        == OutletInfo{ProcessModel::gpuOutletId(0), "Buffer", Process::PortType::Texture});
    CHECK(qobject_cast<Gfx::TextureOutlet*>(proc->outlets().back()));
    // Its description says the layout a shader reads
    CHECK(proc->outlets().back()->description().contains("12 bytes per element"));

    // A geometry after it
    outs.push_back(pointsOf(1, true));
    disp.submit(new SetGpuOutputs{*proc, outs, dc});
    ids = outlets(*proc);
    REQUIRE(ids.size() == 8);
    CHECK(
        ids.back()
        == OutletInfo{ProcessModel::gpuOutletId(1), "Geometry", Process::PortType::Geometry});
    CHECK(qobject_cast<Gfx::GeometryOutlet*>(proc->outlets().back()));
    CHECK(proc->gpuOutputs() == outs);

    // Cables to a Buffer view and a Geometry filter
    auto* view = score::test::add_process(*doc, bufferViewUuid, {});
    auto* filter = score::test::add_process(*doc, geometryFilterUuid, {});
    REQUIRE(view);
    REQUIRE(filter);
    REQUIRE(view->inlets().front()->type() == Process::PortType::Texture);
    REQUIRE(filter->inlets().front()->type() == Process::PortType::Geometry);
    const auto toView = getStrongId(sm.cables);
    disp.submit(new Dataflow::CreateCable{
        sm, toView, Process::CableType::ImmediateGlutton,
        *outletWithId(*proc, ProcessModel::gpuOutletId(0)), *view->inlets().front()});
    const auto toFilter = getStrongId(sm.cables);
    disp.submit(new Dataflow::CreateCable{
        sm, toFilter, Process::CableType::ImmediateGlutton,
        *outletWithId(*proc, ProcessModel::gpuOutletId(1)), *filter->inlets().front()});
    const auto cablesKept = [&] {
      auto [b0, b1] = ends(sm, toView, dc);
      auto [g0, g1] = ends(sm, toFilter, dc);
      return b0 && b0 == outletWithId(*proc, ProcessModel::gpuOutletId(0))
             && b1 == view->inlets().front() && g0
             && g0 == outletWithId(*proc, ProcessModel::gpuOutletId(1))
             && g1 == filter->inlets().front();
    };
    REQUIRE(cablesKept());

    // Other outlets change: the GPU ones stay last, with their cables
    const int before = stack.currentIndex();
    disp.submit(new SetSelectedColumns{*proc, std::vector<int>{0, 1, 2}, dc});
    disp.submit(new SetRowOutput{*proc, RowOutput::List, dc});
    ids = outlets(*proc);
    REQUIRE(ids.size() == 6);
    CHECK(ids[3].id == ProcessModel::rowOutletId);
    CHECK(ids[4].id == ProcessModel::gpuOutletId(0));
    CHECK(ids[5].id == ProcessModel::gpuOutletId(1));
    CHECK(cablesKept());

    // A field's type and the packing: one step, the cables stay
    auto changed = proc->gpuOutputs();
    changed[0].packing = GpuPacking::Std430;
    changed[0].fields[1].type = GpuScalar::F16;
    disp.submit(new SetGpuOutputs{*proc, changed, dc});
    CHECK(stack.currentIndex() == before + 3);
    CHECK(proc->gpuOutputs()[0].fields[1].type == GpuScalar::F16);
    CHECK(cablesKept());
    stack.undo();
    CHECK(proc->gpuOutputs()[0].packing == GpuPacking::Tight);
    CHECK(cablesKept());
    stack.redo();
    CHECK(proc->gpuOutputs() == changed);

    // Two names swapped: the cables follow the outputs, not the names
    auto swapped = proc->gpuOutputs();
    std::swap(swapped[0].name, swapped[1].name);
    disp.submit(new SetGpuOutputs{*proc, swapped, dc});
    CHECK(outletWithId(*proc, ProcessModel::gpuOutletId(0))->name() == "Geometry");
    CHECK(outletWithId(*proc, ProcessModel::gpuOutletId(0))->type() == Process::PortType::Texture);
    CHECK(cablesKept());
    stack.undo();
    CHECK(outletWithId(*proc, ProcessModel::gpuOutletId(0))->name() == "Buffer");
    CHECK(cablesKept());

    // Reordered: the outlets follow the list, the cables their outputs
    auto reordered = proc->gpuOutputs();
    std::swap(reordered[0], reordered[1]);
    disp.submit(new SetGpuOutputs{*proc, reordered, dc});
    ids = outlets(*proc);
    CHECK(ids[4].id == ProcessModel::gpuOutletId(1));
    CHECK(ids[5].id == ProcessModel::gpuOutletId(0));
    CHECK(cablesKept());
    stack.undo();

    // The buffer removed: its outlet goes with its cable, and comes back
    auto off = proc->gpuOutputs();
    off.erase(off.begin());
    disp.submit(new SetGpuOutputs{*proc, off, dc});
    CHECK(!outletWithId(*proc, ProcessModel::gpuOutletId(0)));
    CHECK(sm.cables.find(toView) == sm.cables.end());
    CHECK(view->inlets().front()->cables().empty());
    CHECK(ends(sm, toFilter, dc).first == outletWithId(*proc, ProcessModel::gpuOutletId(1)));
    stack.undo();
    CHECK(cablesKept());
    CHECK(proc->gpuOutputs() == changed);

    // A column named as a GPU outlet: the column is renamed, the GPU outlet
    // keeps its cable
    {
      TableBuilder b{2};
      b.setName(0, "Buffer");
      b.setName(1, "x");
      for(int r = 0; r < 3; r++)
      {
        b.time(r * 10'000'000);
        b.number(0, r, false);
        b.number(1, r, false);
        b.endRow();
      }
      auto old = proc->table();
      proc->setSelectedColumns({});
      proc->setTable(b.finalize());
      CHECK(outletWithId(*proc, ProcessModel::gpuOutletId(0))->name() == "Buffer");
      CHECK(outletWithId(*proc, ProcessModel::columnOutletId(0))->name() == "Buffer_2");
      CHECK(ends(sm, toView, dc).first == outletWithId(*proc, ProcessModel::gpuOutletId(0)));
      // y and z are gone: the field of x stays, the others are left out, the
      // outlets and cables are there
      CHECK(cablesKept());
      const auto r = resolveOutput(proc->gpuOutputs()[0], PackRows::of(*proc->table()));
      CHECK(r.fields.size() == 1);
      CHECK(r.dropped.size() == 2);
      CHECK(outletWithId(*proc, ProcessModel::gpuOutletId(0))
                ->description()
                .contains("4 bytes per element"));
      proc->setTable(old);
      CHECK(cablesKept());
    }

    // Saved and loaded: the outputs, the outlets and their cables
    auto saved = proc->gpuOutputs();
    saved[1].extent = GpuExtent::Window;
    saved[1].windowRows = 3;
    saved[1].primitive = GpuPrimitive::LineStrip;
    saved[1].fields[1].type = GpuScalar::UNorm8;
    saved[1].fields[1].binding = 2;
    saved[1].fields.push_back(
        {"speed", GpuSemantic::Custom,
         {{GpuSource::Time, {}, -1, 0, 0.f}, {GpuSource::Constant, {}, -1, 0, 0.25f}},
         GpuScalar::I32, 0});
    saved[0].packing = GpuPacking::Custom;
    saved[0].stride = 32;
    saved[0].fields[0].sources.push_back(col("r"));
    disp.submit(new SetGpuOutputs{*proc, saved, dc});
    REQUIRE(proc->gpuOutputs() == saved);
    for(auto* reloaded :
        {score::test::reload_via_json(ctx, *doc), score::test::reload_via_bytes(ctx, *doc)})
    {
      REQUIRE(reloaded);
      auto* back = findDataset(*reloaded);
      REQUIRE(back);
      CHECK(back->gpuOutputs() == saved);
      CHECK(outlets(*back) == outlets(*proc));
      CHECK(qobject_cast<Gfx::TextureOutlet*>(outletWithId(*back, ProcessModel::gpuOutletId(0))));
      CHECK(qobject_cast<Gfx::GeometryOutlet*>(outletWithId(*back, ProcessModel::gpuOutletId(1))));
      CHECK(outletWithId(*back, ProcessModel::gpuOutletId(0))->cables().size() == 1);
      CHECK(outletWithId(*back, ProcessModel::gpuOutletId(1))->cables().size() == 1);
    }
  });
}

// The GPU outputs added, renamed and removed, and a file changed under them:
// undone, the ports (ids, names, types, addresses) and their cables at both
// ends are as before, at once; redone, as after.
TEST_CASE(
    "Dataset GPU outlets: undo and redo give back the outlets and their cables exactly",
    "[dataset][gpu][undo]")
{
  REQUIRE(ProcessModel::gpuAvailable());
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString first = score::test::canonical(dir.path()) + "/first.csv";
    const QString second = score::test::canonical(dir.path()) + "/second.csv";
    score::test::write_file(
        first, "time,x,y,z,r,g,b\n0,1,2,3,4,5,6\n1,2,3,4,5,6,7\n");
    score::test::write_file(second, "time,x,z,r,g,b\n0,1,3,4,5,6\n1,2,4,5,6,7\n");

    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& sm = score::IDocument::get<Scenario::ScenarioDocumentModel>(*doc);
    auto& stack = doc->commandStack();
    auto* proc = dynamic_cast<ProcessModel*>(score::test::add_process(*doc, datasetUuid, {}));
    auto* other = dynamic_cast<ProcessModel*>(score::test::add_process(*doc, datasetUuid, {}));
    auto* view = score::test::add_process(*doc, bufferViewUuid, {});
    auto* filter = score::test::add_process(*doc, geometryFilterUuid, {});
    REQUIRE(proc);
    REQUIRE(other);
    REQUIRE(view);
    REQUIRE(filter);
    CommandDispatcher<> disp{dc.commandStack};
    const auto settle = [&] {
      REQUIRE(waitFor([&] {
        return proc->status() != ProcessModel::Status::Loading
               && other->status() != ProcessModel::Status::Loading;
      }));
    };
    const auto state = [&] {
      score::test::requireCablesListedAtBothEnds(sm, {proc, other, view, filter}, dc);
      return score::test::portsAndCables(sm, {proc, other, view, filter}, dc);
    };
    const auto cable = [&](Process::Port& from, Process::Port& to) {
      disp.submit(new Dataflow::CreateCable{
          sm, getStrongId(sm.cables), Process::CableType::ImmediateGlutton, from, to});
    };
    Recipe r;
    r.format = "csv";
    r.timeColumn = 0;
    for(auto* p : {proc, other})
    {
      disp.submit(new SetRecipe{*p, r});
      disp.submit(new SetSource{*p, first});
    }
    settle();

    int checked = 0;
    const auto exact = [&](const char* what, auto&& submit) {
      INFO(what);
      settle();
      const auto before = state();
      submit();
      settle();
      const auto after = state();
      CHECK(after != before);
      for(int i = 0; i < 2; i++)
      {
        stack.undo();
        CHECK(state() == before);
        settle();
        score::test::run_events_for(20);
        CHECK(state() == before);
        stack.redo();
        settle();
        score::test::run_events_for(20);
        CHECK(state() == after);
      }
      checked++;
    };

    cable(*other->outlets().front(), proc->position());
    cable(*outletWithId(*proc, ProcessModel::columnOutletId(1)), other->position());

    GpuOutputs outs{bufferOf(0, {"x", "y", "z"})};
    exact("a buffer", [&] { disp.submit(new SetGpuOutputs{*proc, outs, dc}); });
    cable(*outletWithId(*proc, ProcessModel::gpuOutletId(0)), *view->inlets().front());
    outs.push_back(pointsOf(1, true));
    exact("a geometry", [&] { disp.submit(new SetGpuOutputs{*proc, outs, dc}); });
    cable(*outletWithId(*proc, ProcessModel::gpuOutletId(1)), *filter->inlets().front());
    {
      State::AddressAccessor a;
      a.address.device = "dev";
      a.address.path = {"buffer"};
      disp.submit(new Process::ChangePortAddress{
          *outletWithId(*proc, ProcessModel::gpuOutletId(0)), a});
    }
    exact("another file, without y", [&] { disp.submit(new SetSource{*proc, second}); });
    auto renamed = outs;
    renamed[0].name = "Points";
    exact("a buffer renamed", [&] { disp.submit(new SetGpuOutputs{*proc, renamed, dc}); });
    exact("the buffer removed", [&] {
      disp.submit(new SetGpuOutputs{*proc, GpuOutputs{renamed[1]}, dc});
    });
    exact("none", [&] { disp.submit(new SetGpuOutputs{*proc, GpuOutputs{}, dc}); });
    CHECK(checked == 6);
  });
}

TEST_CASE("Dataset GPU outlets: at most 64 outputs, keys kept", "[dataset][gpu]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto* proc = dynamic_cast<ProcessModel*>(score::test::add_process(*doc, datasetUuid, {}));
    REQUIRE(proc);
    proc->setStorage(StorageMode::Embedded);
    proc->setTable(pointsTable());
    GpuOutputs outs;
    for(int i = 0; i < 70; i++)
      outs.push_back(newGpuOutput(i % 2 ? GpuOutputKind::Geometry : GpuOutputKind::Buffer, outs));
    CommandDispatcher<>{dc.commandStack}.submit(new SetGpuOutputs{*proc, outs, dc});
    REQUIRE(proc->gpuOutputs().size() == std::size_t(maxGpuOutputs));
    int gpu = 0;
    for(auto* o : proc->outlets())
      if(ProcessModel::isGpuOutlet(o->id().val()))
      {
        CHECK(o->id().val() == ProcessModel::gpuOutletId(gpu));
        gpu++;
      }
    CHECK(gpu == maxGpuOutputs);
    CHECK(!ProcessModel::isGpuOutlet(ProcessModel::gpuOutletId(maxGpuOutputs)));
    // Clear of the groups and the columns
    CHECK(ProcessModel::gpuOutletId(maxGpuOutputs - 1) < ProcessModel::columnOutletId(0));
    CHECK(ProcessModel::gpuOutletId(0) > ProcessModel::groupOutletId(maxColumnGroups - 1));

    // The editor refuses one more
    GpuOutputsEditor editor{*proc, dc, nullptr};
    auto* add = editor.findChild<QPushButton*>("gpuAddBuffer");
    REQUIRE(add);
    CHECK(!add->isEnabled());
    CHECK(add->toolTip().contains("64"));

    // A key freed is the next one's: the others keep theirs
    auto less = proc->gpuOutputs();
    less.erase(less.begin() + 10);
    CommandDispatcher<>{dc.commandStack}.submit(new SetGpuOutputs{*proc, less, dc});
    CHECK(add->isEnabled());
    add->click();
    CHECK(proc->gpuOutputs().back().key == 10);
    CHECK(proc->gpuOutputs()[10].key == 11);
  });
}

TEST_CASE("Dataset GPU outlets: the editor", "[dataset][gpu][editor]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& stack = doc->commandStack();
    auto* proc = dynamic_cast<ProcessModel*>(score::test::add_process(*doc, datasetUuid, {}));
    REQUIRE(proc);
    proc->setTable(pointsTable());

    GpuOutputsEditor editor{*proc, dc, nullptr};
    const auto child = [&]<typename T>(T*, const char* name) {
      auto* w = editor.findChild<T*>(QString::fromLatin1(name));
      REQUIRE(w);
      return w;
    };
    auto* addBuffer = child((QPushButton*){}, "gpuAddBuffer");
    auto* addGeometry = child((QPushButton*){}, "gpuAddGeometry");
    auto* list = child((QListWidget*){}, "gpuOutputList");
    auto* grid = child((QTableWidget*){}, "gpuFields");
    auto* packing = child((QComboBox*){}, "gpuPacking");
    auto* name = child((QLineEdit*){}, "gpuName");
    auto* layout = child((QPlainTextEdit*){}, "gpuLayout");
    auto* addField = child((QPushButton*){}, "gpuAddField");
    auto* removeField = child((QPushButton*){}, "gpuRemoveField");
    auto* remove = child((QPushButton*){}, "gpuRemove");
    CHECK(list->count() == 0);
    CHECK(!child((QWidget*){}, "gpuName")->isEnabled());

    // The grid's columns: the numbers of the table, then the time and index
    const auto columnOf = [&](const QString& header) {
      for(int c = 0; c < grid->columnCount(); c++)
        if(grid->horizontalHeaderItem(c) && grid->horizontalHeaderItem(c)->text() == header)
          return c;
      return -1;
    };
    REQUIRE(grid->columnCount() == GpuOutputsEditor::FirstSourceColumn + 6 + 2);

    // A buffer: one step, std430, one field without columns
    int index = stack.currentIndex();
    addBuffer->click();
    CHECK(stack.currentIndex() == ++index);
    REQUIRE(proc->gpuOutputs().size() == 1);
    CHECK(proc->gpuOutputs()[0].packing == GpuPacking::Std430);
    CHECK(list->count() == 1);
    CHECK(list->currentRow() == 0);
    // Its field has no column yet: left out, a warning icon, why in its tooltip
    CHECK(!list->item(0)->icon().isNull());
    CHECK(list->item(0)->toolTip().contains("No column chosen"));
    CHECK(addBuffer->text() == "Add buffer");
    REQUIRE(grid->rowCount() == 1);
    CHECK(grid->isColumnHidden(GpuOutputsEditor::SemanticColumn));
    CHECK(layout->toPlainText().contains("No column chosen") == false);
    CHECK(grid->item(0, GpuOutputsEditor::NameColumn)->toolTip().contains("No column chosen"));

    // Columns y, z, then x clicked: one step each, in that order
    for(const char* c : {"y", "z", "x"})
    {
      Q_EMIT grid->cellClicked(0, columnOf(c));
      CHECK(stack.currentIndex() == ++index);
    }
    const auto sources = [&](int output, int field) {
      std::vector<std::string> names;
      for(const auto& s : proc->gpuOutputs()[output].fields[field].sources)
        names.push_back(s.kind == GpuSource::Column ? s.column : "<other>");
      return names;
    };
    CHECK(sources(0, 0) == std::vector<std::string>{"y", "z", "x"});
    CHECK(grid->item(0, columnOf("x"))->text() == "3");
    CHECK(grid->item(0, columnOf("y"))->text() == "1");
    CHECK(grid->item(0, columnOf("r"))->text().isEmpty());
    // x typed first: moved there
    grid->item(0, columnOf("x"))->setText("1");
    CHECK(stack.currentIndex() == ++index);
    CHECK(sources(0, 0) == std::vector<std::string>{"x", "y", "z"});
    // y clicked again: taken out
    Q_EMIT grid->cellClicked(0, columnOf("y"));
    CHECK(stack.currentIndex() == ++index);
    CHECK(sources(0, 0) == std::vector<std::string>{"x", "z"});
    // The time, last
    Q_EMIT grid->cellClicked(0, columnOf("time"));
    CHECK(proc->gpuOutputs()[0].fields[0].sources.back().kind == GpuSource::Time);
    index = stack.currentIndex();
    CHECK(layout->toPlainText().contains("vec3"));
    CHECK(layout->toPlainText().contains("struct Buffer"));
    CHECK(list->item(0)->text() == "Buffer (16 B)");
    // Selectable, to copy the struct
    CHECK(layout->isReadOnly());
    CHECK(layout->textInteractionFlags().testFlag(Qt::TextSelectableByMouse));

    // The type, the binding, the packing: one step each
    auto* type = child((QComboBox*){}, "gpuType0");
    type->setCurrentIndex(int(GpuScalar::U32));
    CHECK(stack.currentIndex() == ++index);
    CHECK(proc->gpuOutputs()[0].fields[0].type == GpuScalar::U32);
    CHECK(layout->toPlainText().contains("uvec3"));
    packing->setCurrentIndex(int(GpuPacking::Std140));
    CHECK(stack.currentIndex() == ++index);
    CHECK(proc->gpuOutputs()[0].packing == GpuPacking::Std140);
    auto* binding = child((QSpinBox*){}, "gpuBinding0");
    binding->setValue(2);
    Q_EMIT binding->editingFinished();
    CHECK(stack.currentIndex() == ++index);
    CHECK(proc->gpuOutputs()[0].fields[0].binding == 2);

    // A second field, named; then removed
    addField->click();
    CHECK(stack.currentIndex() == ++index);
    REQUIRE(grid->rowCount() == 2);
    grid->item(1, GpuOutputsEditor::NameColumn)->setText("speed");
    CHECK(stack.currentIndex() == ++index);
    CHECK(proc->gpuOutputs()[0].fields[1].name == "speed");
    grid->setCurrentCell(1, GpuOutputsEditor::NameColumn);
    removeField->click();
    CHECK(stack.currentIndex() == ++index);
    CHECK(proc->gpuOutputs()[0].fields.size() == 1);

    // Renamed: one step, its outlet too
    name->setText("points");
    Q_EMIT name->editingFinished();
    CHECK(stack.currentIndex() == ++index);
    CHECK(proc->gpuOutputs()[0].name == "points");
    CHECK(outletWithId(*proc, ProcessModel::gpuOutletId(0))->name() == "points");

    // Undo comes back to the editor
    stack.undo();
    CHECK(name->text() == "Buffer");
    stack.redo();

    // A geometry: tight, a position field, the semantic shown; 1 to 4
    // components
    addGeometry->click();
    CHECK(stack.currentIndex() == ++index);
    REQUIRE(proc->gpuOutputs().size() == 2);
    CHECK(list->currentRow() == 1);
    CHECK(proc->gpuOutputs()[1].packing == GpuPacking::Tight);
    CHECK(!grid->isColumnHidden(GpuOutputsEditor::SemanticColumn));
    CHECK(child((QComboBox*){}, "gpuSemantic0")->currentIndex() == int(GpuSemantic::Position));
    for(const char* c : {"x", "y", "z", "r"})
      Q_EMIT grid->cellClicked(0, columnOf(c));
    CHECK(sources(1, 0) == std::vector<std::string>{"x", "y", "z", "r"});
    CHECK(!(grid->item(0, columnOf("g"))->flags() & Qt::ItemIsEnabled));
    const int full = stack.currentIndex();
    editor.toggle(0, columnOf("g"));
    CHECK(stack.currentIndex() == full);
    CHECK(proc->gpuOutputs()[1].fields[0].sources.size() == 4);

    // With DATASET_SCREEN_DIR set: the editor
    if(const QByteArray dir = qgetenv("DATASET_SCREEN_DIR"); !dir.isEmpty())
    {
      editor.resize(900, 520);
      editor.show();
      QCoreApplication::processEvents();
      editor.grab().save(QString::fromUtf8(dir) + "/gpu-outputs-editor.png");
      editor.hide();
    }

    // The first one shown again, then removed: one step, the other shown
    list->setCurrentRow(0);
    CHECK(name->text() == "points");
    remove->click();
    CHECK(stack.currentIndex() == full + 1);
    REQUIRE(proc->gpuOutputs().size() == 1);
    CHECK(proc->gpuOutputs()[0].kind == GpuOutputKind::Geometry);
    CHECK(list->currentRow() == 0);

    // A column gone: the field is left out and says why, nothing crashes
    {
      TableBuilder b{2};
      b.setName(0, "x");
      b.setName(1, "y");
      for(int r = 0; r < 3; r++)
      {
        b.time(r * 10'000'000);
        b.number(0, r, false);
        b.number(1, r, false);
        b.endRow();
      }
      proc->setTable(b.finalize());
    }
    CHECK(grid->columnCount() == GpuOutputsEditor::FirstSourceColumn + 2 + 2);
    CHECK(grid->item(0, GpuOutputsEditor::NameColumn)->toolTip().contains("z"));
    CHECK(layout->toPlainText().contains("No field has columns"));
    // The warning as an icon, why in its tooltip; the text plain
    CHECK(!list->item(0)->icon().isNull());
    CHECK(list->item(0)->toolTip().contains("z"));
    CHECK(list->item(0)->text() == "Geometry");
    // With DATASET_SCREEN_DIR set: the list with its warning
    if(const QByteArray dir = qgetenv("DATASET_SCREEN_DIR"); !dir.isEmpty())
    {
      editor.resize(900, 520);
      editor.show();
      QCoreApplication::processEvents();
      editor.grab().save(QString::fromUtf8(dir) + "/gpu-outputs-warning.png");
      editor.hide();
    }

    // Streamed: all the rows cannot be chosen
    auto [stream, src] = streamOf(pointsTable(100));
    proc->setStream(stream);
    auto* extent = child((QComboBox*){}, "gpuExtent");
    auto* model = qobject_cast<QStandardItemModel*>(extent->model());
    REQUIRE(model);
    CHECK(!model->item(0)->isEnabled());
    CHECK(model->item(0)->toolTip() == streamedExtentText());
  });
}

TEST_CASE(
    "Dataset GPU outlets: rows starting from the row playing, chosen, saved and loaded",
    "[dataset][gpu][editor]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto& stack = doc->commandStack();
    auto* proc = dynamic_cast<ProcessModel*>(score::test::add_process(*doc, datasetUuid, {}));
    REQUIRE(proc);
    CommandDispatcher<>{dc.commandStack}.submit(new SetStorage{*proc, StorageMode::Embedded});
    proc->setTable(pointsTable());

    GpuOutputsEditor editor{*proc, dc, nullptr};
    auto* addBuffer = editor.findChild<QPushButton*>("gpuAddBuffer");
    auto* addGeometry = editor.findChild<QPushButton*>("gpuAddGeometry");
    auto* list = editor.findChild<QListWidget*>("gpuOutputList");
    auto* extent = editor.findChild<QComboBox*>("gpuExtent");
    auto* window = editor.findChild<QSpinBox*>("gpuWindow");
    REQUIRE(addBuffer);
    REQUIRE(addGeometry);
    REQUIRE(list);
    REQUIRE(extent);
    REQUIRE(window);

    // Last of the Rows choices, for a buffer as for a geometry
    const int from = extent->findData(int(GpuExtent::From));
    REQUIRE(from == 3);
    CHECK(extent->itemText(from) == "Starting from current row");
    CHECK(extent->itemData(from, Qt::ToolTipRole).toString().contains("missing"));
    auto* items = qobject_cast<QStandardItemModel*>(extent->model());
    REQUIRE(items);

    addBuffer->click();
    CHECK(items->item(from)->isEnabled());
    int index = stack.currentIndex();
    extent->setCurrentIndex(from);
    CHECK(stack.currentIndex() == ++index);
    CHECK(proc->gpuOutputs()[0].extent == GpuExtent::From);
    CHECK(proc->gpuOutputs()[0].windowRows == 1024);
    // How many: the count of rows, at least one for a buffer
    CHECK(!window->isHidden());
    CHECK(window->minimum() == 1);
    window->setValue(3);
    Q_EMIT window->editingFinished();
    CHECK(stack.currentIndex() == ++index);
    CHECK(proc->gpuOutputs()[0].windowRows == 3);
    // Undone and redone, the editor with it
    stack.undo();
    stack.undo();
    CHECK(proc->gpuOutputs()[0].extent == GpuExtent::All);
    CHECK(extent->currentIndex() == 0);
    CHECK(window->isHidden());
    stack.redo();
    stack.redo();
    CHECK(extent->currentIndex() == from);
    CHECK(window->value() == 3);

    // A geometry: 0 rows is up to the end
    addGeometry->click();
    REQUIRE(list->currentRow() == 1);
    CHECK(items->item(from)->isEnabled());
    extent->setCurrentIndex(from);
    CHECK(proc->gpuOutputs()[1].extent == GpuExtent::From);
    CHECK(window->minimum() == 0);
    CHECK(window->specialValueText() == "All");

    // Saved and loaded
    const auto saved = proc->gpuOutputs();
    for(auto* reloaded :
        {score::test::reload_via_json(ctx, *doc), score::test::reload_via_bytes(ctx, *doc)})
    {
      REQUIRE(reloaded);
      auto* back = findDataset(*reloaded);
      REQUIRE(back);
      CHECK(back->gpuOutputs() == saved);
      CHECK(back->gpuOutputs()[0].extent == GpuExtent::From);
      CHECK(back->gpuOutputs()[0].windowRows == 3);
    }

    // Streamed: chosen too, at least a row
    auto [stream, src] = streamOf(pointsTable(100));
    proc->setStream(stream);
    CHECK(items->item(from)->isEnabled());
    CHECK(window->minimum() == 1);
  });

  // Documents saved before: their extents as they were, an unknown one All
  const auto readExtents = [](const char* json) {
    rapidjson::Document d;
    d.Parse(json);
    std::vector<std::pair<GpuExtent, int>> out;
    for(const auto& o : readGpuOutputs(d))
      out.push_back({o.extent, o.windowRows});
    return out;
  };
  CHECK(
      readExtents(R"([{"Key":0,"Kind":0,"Name":"a","Extent":0,"Window":5},
                      {"Key":1,"Kind":1,"Name":"b","Extent":1,"Window":0},
                      {"Key":2,"Kind":0,"Name":"c","Extent":2,"Window":7},
                      {"Key":3,"Kind":0,"Name":"d"}])")
      == std::vector<std::pair<GpuExtent, int>>{
          {GpuExtent::All, 5},
          {GpuExtent::Trail, 0},
          {GpuExtent::Window, 7},
          {GpuExtent::All, 1024}});
  CHECK(
      readExtents(R"([{"Key":0,"Kind":0,"Name":"a","Extent":3,"Window":5},
                      {"Key":1,"Kind":0,"Name":"b","Extent":4,"Window":5},
                      {"Key":2,"Kind":0,"Name":"c","Extent":-1,"Window":5}])")
      == std::vector<std::pair<GpuExtent, int>>{
          {GpuExtent::From, 5}, {GpuExtent::All, 5}, {GpuExtent::All, 5}});
}

TEST_CASE("Dataset GPU outlets: payloads packed off the GUI thread", "[dataset][gpu]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    auto feed = std::make_shared<GpuFeed>();
    GpuFeeder feeder{feed};
    auto t = pointsTable();
    const auto rows = PackRows::of(*t);
    GpuOutputs outs{bufferOf(0, {"x", "y"}), pointsOf(1, true)};

    feeder.set(t, {}, resolved(outs, rows));
    CHECK(feeder.busy());
    REQUIRE(waitFor([&] { return feeder.published() == 1; }));
    GpuPayloadPtr p;
    REQUIRE(feed->payload.consume(p));
    REQUIRE(p);
    CHECK(p->version == 1);
    REQUIRE(p->outputs.size() == 2);
    REQUIRE(p->outputs[0]);
    REQUIRE(p->outputs[1]);
    CHECK(p->outputs[0]->kind == GpuOutputKind::Buffer);
    CHECK(floats(p->outputs[0]->bytes)[2] == 1.f);
    CHECK(p->outputs[1]->vertexCount() == 8);
    // Each pack its serial
    CHECK(p->outputs[0]->serial != 0);
    CHECK(p->outputs[1]->serial != p->outputs[0]->serial);
    const auto firstBuffer = p->outputs[0];
    const auto firstGeometry = p->outputs[1];

    // The same again: nothing packed, nothing published
    feeder.set(t, {}, resolved(outs, rows));
    CHECK(!feeder.busy());
    CHECK(feeder.jobs() == 1);

    // The geometry only: the buffer is the one packed before
    outs[1].primitive = GpuPrimitive::LineStrip;
    feeder.set(t, {}, resolved(outs, rows));
    REQUIRE(waitFor([&] { return feeder.published() == 2; }));
    REQUIRE(feed->payload.consume(p));
    CHECK(p->version == 2);
    CHECK(p->outputs[0] == firstBuffer);
    CHECK(p->outputs[1] != firstGeometry);
    CHECK(p->outputs[1]->primitive == GpuPrimitive::LineStrip);

    // Another output added before them: the two there are kept where they go
    GpuOutputs three{bufferOf(2, {"z"}, "z"), outs[0], outs[1]};
    feeder.set(t, {}, resolved(three, rows));
    REQUIRE(waitFor([&] { return feeder.published() == 3; }));
    const auto kept = p;
    REQUIRE(feed->payload.consume(p));
    REQUIRE(p->outputs.size() == 3);
    CHECK(floats(p->outputs[0]->bytes)[0] == 2.f);
    CHECK(p->outputs[1] == kept->outputs[0]);
    CHECK(p->outputs[2] == kept->outputs[1]);

    // Another table: packed again
    auto t2 = pointsTable(4);
    const auto rows2 = PackRows::of(*t2);
    feeder.set(t2, {}, resolved(outs, rows2));
    REQUIRE(waitFor([&] { return feeder.published() == 4; }));
    REQUIRE(feed->payload.consume(p));
    CHECK(p->outputs[0] != firstBuffer);
    CHECK(p->outputs[0]->rows == 4);

    // Two changes before the worker is done: only the last one is published
    feeder.set(t, {}, resolved(outs, rows));
    feeder.set(t2, {}, resolved({outs[0]}, rows2));
    REQUIRE(waitFor([&] { return !feeder.busy(); }));
    QThread::msleep(50);
    QCoreApplication::processEvents();
    CHECK(feeder.published() == 5);
    REQUIRE(feed->payload.consume(p));
    REQUIRE(p->outputs.size() == 1);
    CHECK(p->outputs[0]->rows == 4);
  });
}

TEST_CASE("Dataset GPU outlets: a streamed table, around the playhead", "[dataset][gpu][stream]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    auto t = pointsTable(20000);
    auto [stream, src] = streamOf(t);
    auto feed = std::make_shared<GpuFeed>();
    GpuFeeder feeder{feed};
    const PackRows schema{
        &stream->schema.columns, nullptr, 0, stream->schema.time.get(),
        stream->schema.rate, stream->schema.rows};
    GpuOutput g = pointsOf(0);
    // All the rows is a window there
    g.extent = GpuExtent::All;
    g.windowRows = 100;
    feed->playhead = 5000;
    feeder.set({}, stream, resolved({g}, schema));
    REQUIRE(waitFor([&] { return feeder.published() == 1; }));
    CHECK(src->reads == 1);
    // The window and as many rows each side
    CHECK(feeder.coverage() == RowSpan{4848, 5154});
    GpuPayloadPtr p;
    REQUIRE(feed->payload.consume(p));
    REQUIRE(p->outputs.size() == 1);
    REQUIRE(p->outputs[0]);
    CHECK(p->outputs[0]->extent == GpuExtent::Window);
    CHECK(p->tableRows == 20000);
    CHECK(p->outputs[0]->firstRow == 4848);
    CHECK(p->outputs[0]->vertexCount() == 5154 - 4848);
    // Vertex 0 is row 4848: x = 0 + 4848
    CHECK(floats(p->outputs[0]->bytes)[0] == 4848.f);

    // Within it: nothing read
    feed->playhead = 5010;
    feeder.poll();
    CHECK(!feeder.busy());
    CHECK(src->reads == 1);

    // Out of it: the next rows
    feed->playhead = 6000;
    feeder.poll();
    CHECK(feeder.busy());
    REQUIRE(waitFor([&] { return feeder.published() == 2; }));
    CHECK(src->reads == 2);
    CHECK(feeder.coverage().first <= 5950);
    CHECK(feeder.coverage().end >= 6050);
    REQUIRE(feed->payload.consume(p));
    const auto& g2 = *p->outputs[0];
    const auto d = drawRange(g2, extentRows(g2.extent, 6000, g2.windowRows, p->tableRows));
    CHECK(d.count == 100);
    CHECK(floats(g2.bytes)[d.first * 3] == 5950.f);
  });
}

TEST_CASE("Dataset GPU outlets: a streamed read that fails is read again", "[dataset][gpu][stream]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    auto t = pointsTable(20000);
    auto [stream, src] = streamOf(t);
    auto feed = std::make_shared<GpuFeed>();
    GpuFeeder feeder{feed};
    const PackRows schema{
        &stream->schema.columns, nullptr, 0, stream->schema.time.get(),
        stream->schema.rate, stream->schema.rows};
    GpuOutput g = pointsOf(0);
    g.extent = GpuExtent::Window;
    g.windowRows = 100;
    const auto polled = [&](int64_t n) {
      return waitFor([&] {
        feeder.poll();
        return feeder.published() >= n;
      });
    };
    const auto firstX = [&](const GpuPayloadPtr& p) {
      return p && !p->outputs.empty() && p->outputs[0] && !p->outputs[0]->bytes.isEmpty()
                 ? floats(p->outputs[0]->bytes)[0]
                 : -1.f;
    };

    // Two reads fail: nothing is published for them, the rows are read again
    feed->playhead = 5000;
    src->failures = 2;
    feeder.set({}, stream, resolved({g}, schema));
    REQUIRE(waitFor([&] { return feeder.failed() == 1 && !feeder.busy(); }));
    CHECK(feeder.published() == 0);
    CHECK(feeder.coverage() == RowSpan{0, 0});
    CHECK(feeder.error() == "unreadable");
    REQUIRE(polled(1));
    GpuPayloadPtr p;
    REQUIRE(feed->payload.consume(p));
    CHECK(firstX(p) == 4848.f);
    CHECK(feeder.coverage() == RowSpan{4848, 5154});
    CHECK(src->reads == 3);

    // A read throws: the payload there stays, the rows are read again
    CHECK(feeder.error().isEmpty());
    src->throwing = true;
    src->failures = 1;
    feed->playhead = 6000;
    feeder.poll();
    REQUIRE(waitFor([&] { return feeder.failed() == 3 && !feeder.busy(); }));
    CHECK(feeder.error() == "the disk went away");
    CHECK(feeder.coverage() == RowSpan{4848, 5154});
    CHECK(feeder.published() == 1);
    REQUIRE(polled(2));
    REQUIRE(feed->payload.consume(p));
    CHECK(firstX(p) == 5850.f);
    CHECK(src->reads == 5);
    CHECK(feeder.error().isEmpty());
  });
}

TEST_CASE("Dataset GPU outlets: changes while packing are packed once", "[dataset][gpu][stream]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    auto t = pointsTable(20000);
    auto [stream, src] = streamOf(t);
    auto feed = std::make_shared<GpuFeed>();
    GpuFeeder feeder{feed};
    const PackRows schema{
        &stream->schema.columns, nullptr, 0, stream->schema.time.get(),
        stream->schema.rate, stream->schema.rows};
    GpuOutput g = pointsOf(0);
    g.extent = GpuExtent::Window;
    g.windowRows = 100;
    feed->playhead = 5000;

    // A slow read; a slider moved 20 times meanwhile
    src->hold = true;
    feeder.set({}, stream, resolved({g}, schema));
    REQUIRE(waitFor([&] { return src->reads == 1; }));
    for(int k = 1; k <= 20; k++)
    {
      g.windowRows = 100 + k;
      feeder.set({}, stream, resolved({g}, schema));
    }
    CHECK(feeder.jobs() == 1);
    src->hold = false;

    // The last change only is read and packed
    REQUIRE(waitFor([&] { return feeder.published() >= 1 && !feeder.busy(); }));
    QThread::msleep(100);
    QCoreApplication::processEvents();
    CHECK(feeder.jobs() == 2);
    CHECK(src->reads == 2);
    CHECK(feeder.published() == 1);
    GpuPayloadPtr p;
    REQUIRE(feed->payload.consume(p));
    CHECK(p->outputs[0]->windowRows == 120);

    // A table in memory: the same
    auto t2 = pointsTable(50000);
    const auto rows = PackRows::of(*t2);
    GpuOutput b = bufferOf(0, {"x", "y", "z"});
    b.extent = GpuExtent::Window;
    GpuFeeder memory{feed};
    for(int k = 0; k < 20; k++)
    {
      b.windowRows = 100 + k;
      memory.set(t2, {}, resolved({b}, rows));
    }
    CHECK(memory.jobs() <= 2);
    REQUIRE(waitFor([&] { return memory.published() >= 1 && !memory.busy(); }));
    QThread::msleep(100);
    QCoreApplication::processEvents();
    CHECK(memory.published() == 1);
    REQUIRE(feed->payload.consume(p));
    CHECK(p->outputs[0]->windowRows == 119);
  });
}

TEST_CASE("Dataset GPU outlets: the GPU node while playing", "[dataset][gpu][execution]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& dc = doc->context();
    auto* proc = dynamic_cast<ProcessModel*>(score::test::add_process(*doc, datasetUuid, {}));
    REQUIRE(proc);
    proc->setStorage(StorageMode::Embedded);
    proc->setTiming(Timing::Internal);
    proc->setTable(pointsTable());
    auto g = pointsOf(1);
    g.extent = GpuExtent::Trail;
    proc->setGpuOutputs({bufferOf(0, {"x", "y", "z"}), g});
    REQUIRE(proc->outlets().size() == 8);

    auto& plug = dc.plugin<Execution::DocumentPlugin>();
    plug.reload(true, score::test::base_interval(*doc));
    score::test::run_exec(plug);
    REQUIRE(plug.baseScenario());
    plug.contextData()->execState->bufferSize = 512;
    plug.contextData()->execState->sampleRate = 48000;
    plug.contextData()->execState->modelToSamplesRatio = 48000. / 705'600'000.;
    const auto component = [&] {
      auto& procs = plug.baseScenario()->baseInterval().processes();
      auto it = procs.find(proc->id());
      REQUIRE(it != procs.end());
      auto e = std::dynamic_pointer_cast<Executor>(it->second);
      REQUIRE(e);
      return e;
    };

    const auto checkGpu = [&](std::size_t n) {
      auto e = component();
      auto gpu = e->gpuNode();
      REQUIRE(gpu);
      REQUIRE(gpu->root_outputs().size() == n);
      auto main = std::dynamic_pointer_cast<dataset_node>(e->node);
      REQUIRE(main);
      CHECK(main->root_outputs().size() == proc->outlets().size() - n);
      // Each GPU outlet is registered with the GPU node's outlet of its rank
      auto& setup = plug.context().setup;
      std::size_t k = 0;
      for(auto* o : proc->outlets())
      {
        if(!ProcessModel::isGpuOutlet(o->id().val()))
          continue;
        auto it = setup.outlets.find(o);
        REQUIRE(it != setup.outlets.end());
        CHECK(it->second.first == gpu);
        CHECK(it->second.second == gpu->root_outputs()[k]);
        if(o->type() == Process::PortType::Texture)
        {
          CHECK(it->second.second->which() == ossia::texture_port::which);
          CHECK(qobject_cast<Gfx::TextureOutlet*>(o)->nodeId >= 0);
        }
        else
          CHECK(it->second.second->which() == ossia::geometry_port::which);
        k++;
      }
      CHECK(k == n);
      // The process gives its tokens to both nodes
      CHECK(e->OSSIAProcess().gpu == gpu);
    };
    checkGpu(2);

    // The payload comes, packed on a worker
    auto e = component();
    REQUIRE(e->gpuFeeder());
    REQUIRE(waitFor([&] { return e->gpuFeeder()->published() >= 1; }));

    // The row playing goes to the GPU side
    auto main = std::dynamic_pointer_cast<dataset_node>(e->node);
    const auto& feed = e->gpuFeeder()->feed();
    CHECK(feed->playhead == -1);
    constexpr int64_t flicksPerSample = 705'600'000 / 48000;
    ossia::token_request t{
        ossia::time_value{0}, ossia::time_value{1500 * flicksPerSample},
        ossia::time_value{100 * 705'600'000LL}, ossia::time_value{0}, 1.,
        ossia::time_signature{4, 4}, 120.};
    static_cast<ossia::graph_node&>(*main).run(
        t, ossia::exec_state_facade{plug.contextData()->execState.get()});
    // 1500 samples: 31.25 ms, row 3
    CHECK(feed->playhead == 3);

    // A field changed: the same GPU node, the buffer not packed again
    {
      const auto gpu = component()->gpuNode();
      const auto packs = e->gpuFeeder()->published();
      const GpuPayloadPtr before = e->gpuFeeder()->last();
      REQUIRE(before);
      auto edited = proc->gpuOutputs();
      edited[1].fields[0].type = GpuScalar::F16;
      CommandDispatcher<>{dc.commandStack}.submit(new SetGpuOutputs{*proc, edited, dc});
      score::test::run_exec(plug);
      CHECK(component()->gpuNode() == gpu);
      REQUIRE(waitFor([&] { return e->gpuFeeder()->published() > packs; }));
      const GpuPayloadPtr after = e->gpuFeeder()->last();
      CHECK(after->outputs[0] == before->outputs[0]);
      CHECK(after->outputs[1] != before->outputs[1]);
      CHECK(after->outputs[1]->attributes[0].format == ossia::geometry::attribute::half3);
      checkGpu(2);
    }

    // The geometry removed: a GPU node of one outlet, the main node
    // unchanged in its outlets
    auto noGeometry = proc->gpuOutputs();
    noGeometry.pop_back();
    CommandDispatcher<>{dc.commandStack}.submit(new SetGpuOutputs{*proc, noGeometry, dc});
    score::test::run_exec(plug);
    REQUIRE(proc->outlets().size() == 7);
    checkGpu(1);
    // The new main node is given the feed too
    main = std::dynamic_pointer_cast<dataset_node>(component()->node);
    static_cast<ossia::graph_node&>(*main).run(
        ossia::token_request{
            ossia::time_value{0}, ossia::time_value{3000 * flicksPerSample},
            ossia::time_value{100 * 705'600'000LL}, ossia::time_value{0}, 1.,
            ossia::time_signature{4, 4}, 120.},
        ossia::exec_state_facade{plug.contextData()->execState.get()});
    CHECK(feed->playhead == 6);

    // No GPU outlet: no GPU node
    CommandDispatcher<>{dc.commandStack}.submit(new SetGpuOutputs{*proc, {}, dc});
    score::test::run_exec(plug);
    CHECK(!component()->gpuNode());
    CHECK(!component()->OSSIAProcess().gpu);
    CHECK(proc->outlets().size() == 6);

    plug.clear();
  });
}

namespace
{
//! A Dataset with a buffer and a geometry, playing, its payload published
struct PlayingGpu
{
  score::Document* doc{};
  ProcessModel* proc{};
  Execution::DocumentPlugin* plug{};
  Id<Process::ProcessModel> id;

  std::shared_ptr<Executor> component() const
  {
    auto& procs = plug->baseScenario()->baseInterval().processes();
    auto it = procs.find(id);
    return it != procs.end() ? std::dynamic_pointer_cast<Executor>(it->second)
                             : std::shared_ptr<Executor>{};
  }
};

PlayingGpu playGpu(const score::GUIApplicationContext& ctx)
{
  PlayingGpu r;
  r.doc = score::test::new_document(ctx);
  REQUIRE(r.doc);
  r.proc = dynamic_cast<ProcessModel*>(score::test::add_process(*r.doc, datasetUuid, {}));
  REQUIRE(r.proc);
  r.proc->setStorage(StorageMode::Embedded);
  r.proc->setTiming(Timing::Internal);
  r.proc->setTable(pointsTable());
  r.proc->setGpuOutputs({bufferOf(0, {"x", "y", "z"}), pointsOf(1)});
  r.id = r.proc->id();

  r.plug = &r.doc->context().plugin<Execution::DocumentPlugin>();
  r.plug->reload(true, score::test::base_interval(*r.doc));
  score::test::run_exec(*r.plug);
  REQUIRE(r.plug->baseScenario());
  REQUIRE(r.component());
  REQUIRE(waitFor([&] { return r.component()->gpuFeeder()->published() >= 1; }));
  REQUIRE(r.component()->gpuNode());
  return r;
}
}

TEST_CASE(
    "Dataset GPU outlets: removed while playing, freed off the audio thread",
    "[dataset][gpu][execution][rt]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto r = playGpu(ctx);
    auto& dc = r.doc->context();
    CommandDispatcher<> disp{dc.commandStack};

    // The geometry off: a new GPU node; the outlets of the old one are not
    // freed by the commands that remove it
    const auto gpu = r.component()->gpuNode();
    auto noGeometry = r.proc->gpuOutputs();
    noGeometry.pop_back();
    disp.submit(new SetGpuOutputs{*r.proc, noGeometry, dc});
    {
      const int freedOnAudio = runExecFreeing(*r.plug, gpu.get());
      if(freed::counted)
        CHECK(freedOnAudio == 0);
    }
    const auto gpu2 = r.component()->gpuNode();
    REQUIRE(gpu2);
    CHECK(gpu2 != gpu);

    // The process removed while playing: neither
    disp.submit(new Scenario::Command::RemoveProcessFromInterval{
        score::test::base_interval(*r.doc), r.id});
    {
      const int freedOnAudio = runExecFreeing(*r.plug, gpu2.get());
      if(freed::counted)
        CHECK(freedOnAudio == 0);
    }
    CHECK(!r.component());

    r.plug->clear();
  });
}

TEST_CASE(
    "Dataset GPU outlets: another outlet changed while playing keeps the GPU node",
    "[dataset][gpu][execution]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto r = playGpu(ctx);
    auto& dc = r.doc->context();
    const auto gpu = r.component()->gpuNode();

    // Not a GPU outlet: the GPU node, whose GpuNode has the payload already,
    // stays, its outlets registered with it
    CommandDispatcher<>{dc.commandStack}.submit(new SetRowIndexOutput{*r.proc, true, dc});
    {
      const int freedOnAudio = runExecFreeing(*r.plug, gpu.get());
      if(freed::counted)
        CHECK(freedOnAudio == 0);
    }
    CHECK(r.component()->gpuNode() == gpu);
    CHECK(r.component()->OSSIAProcess().gpu == gpu);
    int registered = 0;
    for(auto* o : r.proc->outlets())
      if(ProcessModel::isGpuOutlet(o->id().val()))
      {
        auto it = r.plug->context().setup.outlets.find(o);
        REQUIRE(it != r.plug->context().setup.outlets.end());
        CHECK(it->second.first == gpu);
        registered++;
      }
    CHECK(registered == 2);

    r.plug->clear();
  });
}

// A .npy of a sample per column, or a spectrum: thousands of numbers a row
TEST_CASE("Dataset GPU outlets: the editor of a very wide table", "[dataset][gpu][editor]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* proc = dynamic_cast<ProcessModel*>(score::test::add_process(*doc, datasetUuid, {}));
    REQUIRE(proc);
    auto t = std::make_shared<Table>();
    t->rows = 2;
    t->time = {0, 1'000'000'000};
    ColumnInfo info;
    info.name = "samples";
    info.storage = Storage::Numeric;
    info.type = ossia::val_type::LIST;
    info.width = 65536;
    info.offset = 0;
    t->columns.push_back(info);
    t->numericBlocks.emplace_back(std::vector<float>(2 * 65536, 1.f));
    proc->setTable(t);
    QElapsedTimer timer;
    timer.start();
    GpuOutputsEditor editor{*proc, doc->context(), nullptr};
    const auto ms = timer.elapsed();
    INFO(ms << " ms");
    CHECK(ms < 300);
  });
}
