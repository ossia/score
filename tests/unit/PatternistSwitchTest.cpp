// Where in the tick the Pattern inlet changes the pattern, and the names the
// patterns carry.

#include <Process/Dataflow/Port.hpp>
#include <Process/ProcessList.hpp>

#include <score/model/EntitySerialization.hpp>
#include <score/plugins/SerializableHelpers.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <score/serialization/VisitorCommon.hpp>

#include <Scenario/Commands/Interval/AddOnlyProcessToInterval.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>

#include <ossia/dataflow/exec_state_facade.hpp>
#include <ossia/dataflow/execution_state.hpp>

#include <Patternist/PatternController.hpp>
#include <Patternist/PatternModel.hpp>
#include <Patternist/PatternNode.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

#include "AllocCounter.hpp"

namespace
{
using namespace Patternist;

struct note_on
{
  int64_t sample{};
  int note{};
  bool operator==(const note_on&) const noexcept = default;
};

//! 120 BPM at 48000 Hz, in buffers of 512 frames: a quarter is 24000 samples.
struct player
{
  pattern_node node;
  ossia::execution_state st;
  int64_t sample{};
  static constexpr int frames = 512;
  static constexpr double per_quarter = 24000.;

  player()
  {
    st.bufferSize = frames;
    st.sampleRate = 48000;
    // Every pattern strikes its own note on each 1/64: every 1500 samples.
    for(uint8_t note : {40, 50, 60})
    {
      Pattern p;
      p.length = 4;
      p.division = 64;
      p.lanes.push_back(Lane{std::vector<Note>(4, Note::Note), note});
      normalize(p);
      node.patterns.push_back(p);
    }
    node.set_switch_rate(0.f);
    node.out->messages.reserve(256);
  }

  void ask(int pattern, int64_t at) { node.pattern_select->write_value(pattern, at); }

  //! The part [from; to[ of the buffer.
  void run(int from = 0, int to = frames)
  {
    ossia::token_request tk{
        ossia::time_value{sample + from},
        ossia::time_value{sample + to},
        ossia::time_value{1000000000},
        ossia::time_value{from},
        1.,
        ossia::time_signature{4, 4},
        120.};
    tk.start_sample = from;
    tk.length_sample = to - from;
    tk.musical_start_position = (sample + from) / per_quarter;
    tk.musical_end_position = (sample + to) / per_quarter;
    tk.musical_start_last_bar = std::floor(tk.musical_start_position / 4.) * 4.;
    tk.musical_end_last_bar = std::floor(tk.musical_end_position / 4.) * 4.;
    static_cast<ossia::graph_node&>(node).run(tk, {&st});
  }

  std::vector<note_on> finish()
  {
    std::vector<note_on> res;
    for(const auto& m : node.out->messages)
      if(cmidi2_ump_get_status_code(m.data) == CMIDI2_STATUS_NOTE_ON)
        res.push_back(
            {sample + m.timestamp, int(cmidi2_ump_get_midi2_note_note(m.data))});
    node.out->messages.clear();
    node.pattern_select->clear();
    static_cast<ossia::graph_node&>(node).begin_execution();
    sample += frames;
    return res;
  }

  std::vector<note_on> buffer()
  {
    run();
    return finish();
  }
};
}

TEST_CASE("patternist: a pattern changes at the sample it is asked", "[midi][pattern]")
{
  player p;
  // The third buffer holds the step at 1500: sample 476.
  p.buffer();
  p.buffer();

  SECTION("just before a step: the step is the new pattern's")
  {
    p.ask(1, 475);
    CHECK(p.buffer() == std::vector<note_on>{{1500, 50}});
  }
  SECTION("on the step")
  {
    p.ask(1, 476);
    CHECK(p.buffer() == std::vector<note_on>{{1500, 50}});
  }
  SECTION("after it: the step was the old pattern's, not the new one's")
  {
    p.ask(1, 488);
    p.run();
    const auto& msgs = p.node.out->messages;
    REQUIRE(!msgs.empty());
    // The note of the pattern that leaves is released where it does.
    CHECK(cmidi2_ump_get_status_code(msgs.back().data) == CMIDI2_STATUS_NOTE_OFF);
    CHECK(msgs.back().timestamp == 488);
    CHECK(p.finish() == std::vector<note_on>{{1500, 40}});
    CHECK(p.node.current_pattern == 1);
  }
  SECTION("twice in a buffer")
  {
    p.ask(2, 480);
    p.ask(1, 100);
    CHECK(p.buffer() == std::vector<note_on>{{1500, 50}});
    CHECK(p.node.current_pattern == 2);
  }
}

TEST_CASE("patternist: a change waits for the rate from where it is asked", "[midi][pattern]")
{
  player p;
  // A switch at each 1/64, which are the steps.
  p.node.set_switch_rate(64.f);
  p.buffer();
  p.buffer();

  SECTION("asked before the point")
  {
    p.ask(1, 300);
    CHECK(p.buffer() == std::vector<note_on>{{1500, 50}});
  }
  SECTION("asked past it: the next point, not the one gone by")
  {
    p.ask(1, 488);
    CHECK(p.buffer() == std::vector<note_on>{{1500, 40}});
    CHECK(p.node.current_pattern == 0);
    p.buffer();
    p.buffer();
    // 3000 = 5 * 512 + 440
    CHECK(p.buffer() == std::vector<note_on>{{3000, 50}});
  }
}

TEST_CASE("patternist: a pattern asked by a scene is not quantized again", "[midi][pattern]")
{
  player p;
  p.node.set_switch_rate(1.f);
  const auto ask = [&p](int pattern, int64_t at) {
    p.ask(pattern, at);
    p.node.pattern_select->set_exact(at);
  };

  SECTION("while playing")
  {
    p.buffer();
    p.buffer();
    ask(1, 300);
    CHECK(p.buffer() == std::vector<note_on>{{1500, 50}});
  }
  SECTION("on its first sample, it starts with the scene's")
  {
    ask(2, 0);
    CHECK(p.buffer() == std::vector<note_on>{{0, 60}});
  }
  SECTION("a click after it waits for the rate")
  {
    p.buffer();
    ask(1, 300);
    p.buffer();
    CHECK(p.node.current_pattern == 1);
    p.node.request_pattern(2);
    CHECK(p.buffer() == std::vector<note_on>{{1500, 50}});
    CHECK(p.node.current_pattern == 1);
    CHECK(p.node.pending_pattern == 2);
  }
}

TEST_CASE("patternist: a buffer cut in ticks changes the pattern once", "[midi][pattern]")
{
  player p;
  p.buffer();
  p.buffer();

  SECTION("asked in the second part")
  {
    p.ask(1, 480);
    p.run(0, 256);
    CHECK(p.node.current_pattern == 0);
    p.run(256, 512);
    CHECK(p.finish() == std::vector<note_on>{{1500, 40}});
    CHECK(p.node.current_pattern == 1);
  }
  SECTION("asked in each part")
  {
    p.ask(1, 100);
    p.ask(2, 480);
    p.run(0, 256);
    CHECK(p.node.current_pattern == 1);
    p.run(256, 512);
    CHECK(p.finish() == std::vector<note_on>{{1500, 50}});
    CHECK(p.node.current_pattern == 2);
  }
  SECTION("quantized, asked in the first part: once at its point")
  {
    p.node.set_switch_rate(64.f);
    p.ask(1, 100);
    p.run(0, 256);
    CHECK(p.node.current_pattern == 0);
    p.run(256, 512);
    CHECK(p.finish() == std::vector<note_on>{{1500, 50}});
    p.buffer();
    CHECK(p.node.current_pattern == 1);
  }
  SECTION("asked past the only part played: from the next buffer")
  {
    p.ask(1, 480);
    p.run(0, 256);
    p.finish();
    p.buffer();
    CHECK(p.node.current_pattern == 1);
  }
}

TEST_CASE("patternist: pattern changes do not allocate", "[midi][pattern]")
{
  player p;
  p.buffer();
  for(int i = 0; i < 40; i++)
    p.ask(i % 3, i * 10);
  p.node.accent_out->get_data().reserve(16);
  int n = 0;
  {
    alloc_counter::scope s;
    p.run();
    n = s.allocations();
  }
  CHECK(n == 0);
  CHECK(p.node.current_pattern == 0);
}

TEST_CASE("patternist: patterns have names", "[midi][pattern]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& itv = score::test::base_interval(*doc);
    auto* cmd = new Scenario::Command::AddOnlyProcessToInterval{
        itv, Metadata<ConcreteKey_k, Patternist::ProcessModel>::get(), QString{},
        QPointF{}};
    CommandDispatcher<>{doc->context().commandStack}.submit(cmd);
    auto& proc = safe_cast<Patternist::ProcessModel&>(itv.processes.at(cmd->processId()));

    auto& pl = ctx.interfaces<Process::ProcessFactoryList>();
    const auto json = [&] {
      JSONReader r;
      r.readFrom(static_cast<const Process::ProcessModel&>(proc));
      return r.toByteArray();
    };
    const auto unnamed = json();
    CHECK(!unnamed.contains("\"Name\":"));

    Controller c{proc, doc->context(), nullptr};
    c.renamePattern("  Verse ");
    CHECK(proc.patterns()[0].name == "Verse");
    const auto named = json();
    CHECK(named.contains("\"Name\":\"Verse\""));

    // The copy is another pattern.
    c.duplicatePattern();
    REQUIRE(proc.patterns().size() == 2);
    CHECK(proc.patterns()[0].name == "Verse");
    CHECK(proc.patterns()[1].name.isEmpty());
    doc->commandStack().undo();

    {
      const auto jdoc = readJson(named);
      JSONWriter w{jdoc};
      auto clone = deserialize_interface(pl, w, doc->context(), &proc);
      REQUIRE(clone);
      CHECK(static_cast<Patternist::ProcessModel*>(clone)->patterns() == proc.patterns());
      delete clone;
    }
    {
      const auto bin = score::marshall<DataStream>(static_cast<const Process::ProcessModel&>(proc));
      DataStreamWriter w{bin};
      auto clone = deserialize_interface(pl, w, doc->context(), &proc);
      REQUIRE(clone);
      CHECK(static_cast<Patternist::ProcessModel*>(clone)->patterns() == proc.patterns());
      delete clone;
    }

    doc->commandStack().undo();
    CHECK(proc.patterns()[0].name.isEmpty());
    CHECK(json() == unnamed);
  });
}
