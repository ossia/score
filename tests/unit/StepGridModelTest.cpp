// The blocks of a step grid's lanes, and how a grid is saved.

#include <Process/StepGrid/ShownPattern.hpp>
#include <Process/StepGrid/StepFields.hpp>
#include <Process/StepGrid/StepGrid.hpp>

#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>

#include <limits>

using namespace Process;
namespace
{
std::string text(const StepGrid& p, const StepLane& l)
{
  std::string s;
  for(int i = 0; i < laneLength(p, l); i++)
    s += "-12"[int(stepState(p, l, i))];
  return s;
}

struct fixture
{
  StepGrid p;
  StepLane& l;
  explicit fixture(std::string_view steps)
      : p{{int(steps.size()), 16}, {}, {}}
      , l{p.lane(5)}
  {
    for(std::size_t i = 0; i < steps.size(); i++)
      l.steps[i] = StepState(steps[i] == '-' ? 0 : steps[i] - '0');
  }
  std::string str() const { return text(p, l); }
};
}

TEST_CASE("step blocks: drawn over others", "[step]")
{
  fixture f{"1222--12"};
  CHECK(drawBlock(f.p, f.l, 4, 2));
  CHECK(f.str() == "12122-12");
  CHECK(drawBlock(f.p, f.l, 0, 0));
  // What was the end of the block stands alone.
  CHECK(f.str() == "11122-12");
  CHECK(!drawBlock(f.p, f.l, 0, 0));
}

TEST_CASE("step blocks: one step after the other", "[step]")
{
  using enum StepState;
  fixture f{"12--122-"};
  f.l.trigs[4].chance = 0.5f;
  // The cut block keeps what decides for it.
  CHECK(setStep(f.p, f.l, 4, Off));
  CHECK(f.str() == "12---12-");
  CHECK(f.l.trigs[5].chance == 0.5f);
  CHECK(!setStep(f.p, f.l, 4, Off));
  // As it was when it is lit again
  CHECK(setStep(f.p, f.l, 4, On));
  CHECK(f.str() == "12--112-");
  CHECK(f.l.trigs[4].chance == 0.5f);
  CHECK(setStep(f.p, f.l, 5, Tie));
  CHECK(f.str() == "12--122-");
  CHECK(!setStep(f.p, f.l, 5, Tie));
  CHECK(setStep(f.p, f.l, 6, On));
  CHECK(f.str() == "12--121-");
  CHECK(f.l.trigs[6].chance == 0.5f);
  // Tied to nothing
  CHECK(setStep(f.p, f.l, 3, Tie));
  CHECK(f.str() == "12-1121-");
  CHECK(!setStep(f.p, f.l, 0, Tie));
  CHECK(!setStep(f.p, f.l, 8, On));
  CHECK(!setStep(f.p, f.l, -1, On));
}

TEST_CASE("step blocks: split and joined", "[step]")
{
  fixture f{"-1222---"};
  CHECK(splitBlock(f.p, f.l, 3));
  CHECK(f.str() == "-1212---");
  CHECK(!splitBlock(f.p, f.l, 3));
  CHECK(joinBlock(f.p, f.l, 3));
  CHECK(f.str() == "-1222---");
  CHECK(!joinBlock(f.p, f.l, 1));
  CHECK(eraseSteps(f.p, f.l, 2, 2));
  CHECK(f.str() == "-1-12---");
}

TEST_CASE("step blocks: each step keeps its own ratchet and timing", "[step]")
{
  fixture f{"-1222---"};
  const StepTrig head{
      .velocity = 0.25f,
      .velocityRandom = 0.5f,
      .offset = 0.25f,
      .gate = 0.5f,
      .chance = 0.75f,
      .condition = StepCondition::Cycle,
      .cycleA = 2,
      .cycleB = 3,
      .ratchet = 2};
  const StepTrig own{
      .offset = -0.25f,
      .offsetRandom = 0.125f,
      .gate = 0.75f,
      .gateRandom = 0.25f,
      .pace = 0.5f,
      .ratchet = 3};
  // What it plays as the start of a block
  StepTrig started = own;
  started.velocity = head.velocity;
  started.velocityRandom = head.velocityRandom;
  started.chance = head.chance;
  started.condition = head.condition;
  started.cycleA = head.cycleA;
  started.cycleB = head.cycleB;
  f.l.trigs[1] = head;
  f.l.trigs[3] = own;

  SECTION("split, then joined again")
  {
    const auto before = f.l;
    CHECK(splitBlock(f.p, f.l, 3));
    CHECK(f.l.trigs[1] == head);
    CHECK(f.l.trigs[3] == started);
    CHECK(joinBlock(f.p, f.l, 3));
    CHECK(f.l == before);
  }
  SECTION("cut by what is drawn, stretched or erased before it")
  {
    SECTION("drawn") { CHECK(drawBlock(f.p, f.l, 2, 2)); }
    SECTION("erased") { CHECK(eraseSteps(f.p, f.l, 2, 2)); }
    SECTION("rotated")
    {
      CHECK(rotateSteps(f.p, f.l, -3));
      CHECK(f.l.trigs[0] == started);
      CHECK(rotateSteps(f.p, f.l, 3));
    }
    CHECK(f.l.trigs[3] == started);
  }
  SECTION("copied from its middle")
  {
    const auto copy = copySteps(f.p, f.l, 3, 2);
    REQUIRE(copy.trigs.size() == 2);
    CHECK(copy.trigs[0] == started);
  }
  SECTION("pasted before it")
  {
    StepLane off;
    off.length = 1;
    off.steps.resize(1);
    off.trigs.resize(1);
    CHECK(pasteSteps(f.p, f.l, off, 2));
    CHECK(f.l.trigs[3] == started);
  }
}

TEST_CASE("step grid: saved and loaded", "[step]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    StepGrid p;
    p.name = "Break";
    p.length = 12;
    p.division = 8;
    auto& a = p.lane(7);
    a.length = 5;
    drawBlock(p, a, 1, 3);
    a.trigs[1] = {
        .chance = 0.25f, .condition = StepCondition::Cycle, .cycleA = 2, .cycleB = 3};
    a.trigs[2] = {
        .velocity = 0.5f,
        .velocityRandom = 0.25f,
        .offset = -0.25f,
        .offsetRandom = 0.125f,
        .gate = 0.75f,
        .gateRandom = 0.5f,
        .pace = -0.5f,
        .ratchet = 5};
    a.randomPerHit = TimingPerHit | GatePerHit;
    p.lane(2).division = 32;
    normalize(p);

    CHECK(DataStreamWriter::unmarshall<StepGrid>(DataStreamReader::marshall(p)) == p);
    CHECK(fromJson<StepGrid>(toJson(p)) == p);

    // Not named, no key.
    p.name.clear();
    CHECK(!toJson(p).contains("Name"));
  });
}

TEST_CASE("step grid: anything loaded is brought into range", "[step]")
{
  StepGrid p;
  p.length = 100000;
  p.division = -3;
  p.lanes.resize(300);
  p.lanes[0].length = 9999;
  p.lanes[0].trigs.resize(1);
  p.lanes[0].trigs[0].chance = std::numeric_limits<float>::quiet_NaN();
  p.lanes[0].trigs[0].cycleB = 0;
  p.lanes[0].trigs[0].ratchet = 0;
  p.lanes[0].trigs[0].offset = -3.f;
  p.lanes[0].trigs[0].gate = std::numeric_limits<float>::infinity();
  normalize(p);
  CHECK(p.length == StepGrid::maxLength);
  CHECK(p.division == 1);
  CHECK(int(p.lanes.size()) == StepGrid::maxLanes);
  CHECK(int(p.lanes[0].steps.size()) == StepGrid::maxLength);
  CHECK(p.lanes[0].trigs[0] == StepTrig{.offset = -0.5f, .cycleB = 1});
}

TEST_CASE("step blocks: moved around the loop with their settings", "[step]")
{
  fixture f{"12--1-"};
  f.l.trigs[0].ratchet = 3;
  CHECK(rotateSteps(f.p, f.l, 1));
  CHECK(f.str() == "-12--1");
  CHECK(f.l.trigs[1].ratchet == 3);
  CHECK(rotateSteps(f.p, f.l, -1));
  CHECK(f.str() == "12--1-");
  // A block does not go over the end: it is cut there.
  CHECK(rotateSteps(f.p, f.l, -1));
  CHECK(f.str() == "1--1-1");
  CHECK(!rotateSteps(f.p, f.l, 6));
}

TEST_CASE("step blocks: generated over others", "[step]")
{
  fixture f{"12--12--"};
  SECTION("instead of them")
  {
    CHECK(euclideanSteps(f.p, f.l, 4, 0));
    CHECK(f.str() == "1-1-1-1-");
    CHECK(!euclideanSteps(f.p, f.l, 4, 0));
  }
  SECTION("with them")
  {
    CHECK(euclideanSteps(f.p, f.l, 4, 0, StepCombine::Add));
    CHECK(f.str() == "121-121-");
  }
  SECTION("those of them that meet")
  {
    CHECK(euclideanSteps(f.p, f.l, 1, 0, StepCombine::Mask));
    CHECK(f.str() == "1-------");
  }
}

TEST_CASE("step blocks: copied and pasted", "[step]")
{
  fixture f{"122-1---"};
  f.l.trigs[0].velocity = 0.5f;
  // From the middle of a block: a block of its own, as the whole one was.
  const auto copy = copySteps(f.p, f.l, 1, 4);
  CHECK(copy.steps == std::vector{StepState::On, StepState::Tie, StepState::Off, StepState::On});
  CHECK(copy.trigs[0].velocity == 0.5f);

  CHECK(pasteSteps(f.p, f.l, copy, 6));
  CHECK(f.str() == "-11-1-12");
  CHECK(f.l.trigs[6].velocity == 0.5f);
  CHECK(!pasteSteps(f.p, f.l, copy, 8));
  CHECK(!pasteSteps(f.p, f.l, {}, 0));
}

TEST_CASE("step fields: read, written and shown within their range", "[step]")
{
  std::mt19937 rng{1};
  for(auto f :
      {StepField::Velocity, StepField::VelocityRandom, StepField::Chance,
       StepField::Offset, StepField::OffsetRandom, StepField::Gate,
       StepField::GateRandom, StepField::Ratchet, StepField::Pace})
  {
    INFO(fieldName(f).toStdString());
    const auto range = fieldRange(f);
    StepTrig t;
    setStepField(t, f, range.max + 10.f);
    CHECK(stepField(t, f) == range.max);
    setStepField(t, f, range.min - 10.f);
    CHECK(stepField(t, f) == range.min);
    CHECK(!fieldText(f, range.max).isEmpty());
    for(int i = 0; i < 50; i++)
    {
      const float v = anyFieldValue(f, rng);
      CHECK((v >= range.min && v <= range.max));
    }
  }
}

TEST_CASE("the pattern that is shown stays the same when the others change, with scenes", "[step]")
{
  struct pattern
  {
    Id<Process::StepPattern> id;
  };
  const auto list = [](std::initializer_list<int> ids) {
    std::vector<pattern> res;
    for(int i : ids)
      res.push_back({Id<Process::StepPattern>{i}});
    return res;
  };
  int told = 0;
  ShownPattern p{[&](int) { told++; }};
  p.setPatterns(list({1, 2, 3}), true);
  p.show(2);
  CHECK(told == 1);
  p.setPatterns(list({2, 3}), true);
  CHECK(p.index() == 1);
  p.setPatterns(list({3, 4, 2}), true);
  CHECK(p.index() == 0);

  // Gone, then back
  p.setPatterns(list({4, 2}), true);
  CHECK(p.index() == 0);
  p.setPatterns(list({4, 2, 3}), true);
  CHECK(p.index() == 2);

  // Another one takes its place, or was there before it was added
  p.showOnceGone(1);
  p.setPatterns(list({4, 2}), true);
  CHECK(p.index() == 1);
  p.setPatterns(list({4, 2, 3}), true);
  CHECK(p.index() == 2);
  p.show(0);
  p.setPatterns(list({4, 2, 3, 5}), true);
  p.showAdded(3);
  p.setPatterns(list({2, 4, 3}), true);
  CHECK(p.index() == 1);
  p.setPatterns(list({2, 4, 3, 5}), true);
  CHECK(p.index() == 3);

  // What waits for the end of a gesture is the same one too
  {
    const auto held = p.hold();
    p.follow(0);
    p.setPatterns(list({4, 3, 5, 2}), true);
    CHECK(p.index() == 2);
  }
  CHECK(p.index() == 3);

  // A list of its own: the place stays
  p.show(1);
  p.setPatterns(list({4, 6, 3, 5, 2}), false);
  CHECK(p.index() == 1);
  p.setPatterns(list({3, 5, 2}), false);
  CHECK(p.index() == 1);
  // The one shown before an addition, once it is undone
  p.show(0);
  p.setPatterns(list({3, 5, 2, 7}), false);
  p.showAdded(3);
  p.setPatterns(list({3, 5, 2}), false);
  CHECK(p.index(3) == 0);
  // Scenes since then
  p.show(2);
  p.setPatterns(list({5, 2}), true);
  CHECK(p.index() == 1);
}

TEST_CASE("the pattern that is shown stays the same while it is held", "[step]")
{
  std::vector<int> told;
  std::optional<ShownPattern> p{std::in_place, [&](int n) { told.push_back(n); }};
  p->follow(1);
  CHECK(p->index() == 1);
  auto a = p->hold(), b = p->hold();
  p->follow(2);
  p->follow(3);
  a.reset();
  CHECK(p->index() == 1);
  b.reset();
  CHECK(p->index() == 3);
  CHECK(told == std::vector{1, 3});

  // What the user asked for is what stays
  a = p->hold();
  p->follow(1);
  p->show(4);
  CHECK(p->index() == 4);
  a.reset();
  CHECK(p->index() == 4);

  p->follow(5);
  CHECK(p->index() == 5);

  a = p->hold();
  p->follow(6);
  p.reset();
  a.reset();
  CHECK(told == std::vector{1, 3, 4, 5});
}
