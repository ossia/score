// Signal display: every value it receives in a tick reaches its view, at the
// time and position of its frame, through the Avendish binding and a cable;
// the view keeps a bounded timeline of them.

#include <Ui/SignalDisplay.hpp>

#include <Process/Dataflow/NodeItem.hpp>
#include <Process/DocumentPlugin.hpp>
#include <Process/Focus/FocusDispatcher.hpp>
#include <Process/LayerPresenter.hpp>
#include <Process/LayerView.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessContext.hpp>
#include <Process/ProcessList.hpp>

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Project.hpp>

#include <core/document/Document.hpp>

#include <QGraphicsRectItem>
#include <QGraphicsScene>

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/graph/graph_interface.hpp>

#include <avnd/binding/ossia/data_node.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace
{
using SD = Ui::SignalDisplay::Node;
constexpr double flicks = 705600000.;
constexpr double rate = 48000.;
constexpr int frames = 512;
// The parent interval: 100 seconds
constexpr int64_t parent = int64_t(flicks) * 100;

struct Source final : ossia::nonowning_graph_node
{
  ossia::value_outlet out;
  //! Value, frame in the tick
  std::vector<std::pair<ossia::value, int64_t>> next;
  Source() { m_outlets.push_back(&out); }
  std::string label() const noexcept override { return "signal display source"; }
  void run(const ossia::token_request&, ossia::exec_state_facade) noexcept override
  {
    for(const auto& [v, ts] : next)
      out->write_value(v, ts);
  }
};

struct Sink final : ossia::nonowning_graph_node
{
  ossia::value_inlet in;
  std::vector<ossia::value> received;
  Sink() { m_inlets.push_back(&in); }
  std::string label() const noexcept override { return "signal display sink"; }
  void run(const ossia::token_request&, ossia::exec_state_facade) noexcept override
  {
    for(const auto& v : in.data.get_data())
      received.push_back(v.value);
  }
};

struct Graph
{
  ossia::execution_state state;
  std::shared_ptr<Source> src = std::make_shared<Source>();
  std::shared_ptr<Sink> sink = std::make_shared<Sink>();
  std::shared_ptr<oscr::safe_node<SD>> sd;
  std::shared_ptr<ossia::graph_interface> graph = ossia::make_graph({});
  int64_t date{};

  Graph()
  {
    state.sampleRate = rate;
    state.bufferSize = frames;
    state.modelToSamplesRatio = rate / flicks;
    state.samplesToModelRatio = flicks / rate;
    sd = std::make_shared<oscr::safe_node<SD>>(frames, rate, 1);
    sd->finish_init();
    sd->audio_configuration_changed(ossia::exec_state_facade{&state});
    sd->impl.effect.monitor->viewers = 1;
    graph->add_node(src);
    graph->add_node(sd);
    graph->add_node(sink);
    graph->connect(graph->allocate_edge(
        ossia::immediate_glutton_connection{}, &src->out, sd->root_inputs()[0], src, sd));
    graph->connect(graph->allocate_edge(
        ossia::immediate_glutton_connection{}, sd->root_outputs()[0], &sink->in, sd,
        sink));
  }

  SD& node() { return sd->impl.effect; }

  void tick()
  {
    ossia::token_request tk;
    tk.start_sample = 0;
    tk.length_sample = frames;
    tk.prev_date.impl = date;
    date += int64_t(frames * flicks / rate);
    tk.date.impl = date;
    tk.parent_duration.impl = parent;
    src->request(tk);
    sd->request(tk);
    sink->request(tk);
    state.samples_since_start += frames;
    graph->state(state);
    state.commit();
  }

  std::vector<Ui::SignalDisplay::Sample> drained()
  {
    std::vector<Ui::SignalDisplay::Sample> v;
    node().monitor->samples.drain([&](const auto& s) { v.push_back(s); });
    return v;
  }
};

//! Position in the parent interval of a frame, as the ticks above lay them
double positionOf(int64_t sample)
{
  return double(int64_t(frames * flicks / rate)) * double(sample) / frames / parent;
}
}

TEST_CASE(
    "Signal display: every value of a tick, each at its own time",
    "[ui][signal_display]")
{
  // 1 kHz messages, 512-frame ticks at 48 kHz: ten messages a tick, with a
  // peak of 10 at frame 192 of the fourth tick
  Graph g;
  constexpr int ticks = 10, per_tick = 10, step = 48;
  for(int t = 0; t < ticks; t++)
  {
    g.src->next.clear();
    for(int i = 0; i < per_tick; i++)
    {
      const float v = (t == 3 && i == 4) ? 10.f : float(t * per_tick + i) / 100.f;
      g.src->next.emplace_back(v, int64_t(i * step));
    }
    g.tick();
  }

  const auto got = g.drained();
  REQUIRE(got.size() == std::size_t(ticks * per_tick));
  CHECK(g.node().monitor->samples.dropped() == 0);

  for(int t = 0; t < ticks; t++)
    for(int i = 0; i < per_tick; i++)
    {
      const auto& s = got[t * per_tick + i];
      const int64_t sample = int64_t(t) * frames + i * step;
      INFO("tick " << t << ", message " << i);
      REQUIRE(s.count == 1);
      const float expected = (t == 3 && i == 4) ? 10.f : float(t * per_tick + i) / 100.f;
      CHECK(s.v[0] == expected);
      CHECK(s.time == Catch::Approx(sample / rate).margin(1e-9));
      CHECK(s.position == Catch::Approx(positionOf(sample)).margin(1e-7));
      // Inside its tick
      CHECK(s.position >= float(positionOf(int64_t(t) * frames)));
      CHECK(s.position < float(positionOf(int64_t(t + 1) * frames)));
    }

  CHECK(std::is_sorted(got.begin(), got.end(), [](const auto& a, const auto& b) {
    return a.time < b.time;
  }));
  CHECK(std::adjacent_find(got.begin(), got.end(), [](const auto& a, const auto& b) {
          return !(a.time < b.time) || !(a.position < b.position);
        })
        == got.end());

  const auto peak = std::max_element(
      got.begin(), got.end(), [](const auto& a, const auto& b) { return a.v[0] < b.v[0]; });
  CHECK(peak->v[0] == 10.f);
  CHECK(peak->time == Catch::Approx((3 * frames + 4 * step) / rate).margin(1e-9));

  // The output still carries one value per tick: the position at its end and
  // the last message
  REQUIRE(g.sink->received.size() == std::size_t(ticks));
  for(int t = 0; t < ticks; t++)
  {
    INFO("tick " << t);
    std::array<float, 4> out{};
    SD::fixed_visitor vis{out.data(), int(out.size())};
    g.sink->received[t].apply(vis);
    REQUIRE(vis.count == 2);
    CHECK(out[0] == Catch::Approx(positionOf(int64_t(t + 1) * frames)).margin(1e-7));
    CHECK(out[1] == float(t * per_tick + per_tick - 1) / 100.f);
  }
}

TEST_CASE(
    "Signal display: a value that cannot be drawn is skipped, not the tick",
    "[ui][signal_display]")
{
  Graph g;
  g.node().inputs.mode.value = Ui::SignalDisplay::Mode::Array;
  g.src->next = {
      {1.f, 0},
      {std::numeric_limits<float>::quiet_NaN(), 100},
      {std::vector<ossia::value>{2.f, 3.f, 4.f}, 200},
      {std::numeric_limits<float>::infinity(), 300}};
  g.tick();

  const auto got = g.drained();
  REQUIRE(got.size() == 2);
  CHECK(got[0].count == 1);
  CHECK(got[0].v[0] == 1.f);
  CHECK(got[1].count == 3);
  CHECK(got[1].v[0] == 2.f);
  CHECK(got[1].v[2] == 4.f);
  CHECK(got[1].time == Catch::Approx(200 / rate).margin(1e-9));

  // The grid shows the latest array that could be drawn
  Ui::SignalDisplay::ArrayFrame array;
  REQUIRE(g.node().monitor->arrays.consume(array));
  REQUIRE(array.count == 3);
  CHECK(array.v[0] == 2.f);
  CHECK(array.v[1] == 3.f);
  CHECK(array.v[2] == 4.f);

  // The last message cannot be drawn: nothing goes out, as before
  CHECK(g.sink->received.empty());
}

TEST_CASE("Signal display: nothing is kept while no view watches", "[ui][signal_display]")
{
  Graph g;
  g.node().monitor->viewers = 0;
  g.src->next = {{1.f, 0}, {2.f, 256}};
  g.tick();
  CHECK(g.drained().empty());
  CHECK(g.node().monitor->samples.dropped() == 0);
  REQUIRE(g.sink->received.size() == 1);
}

TEST_CASE(
    "Signal display: the timeline keeps its extremes within a bounded storage",
    "[ui][signal_display]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto* proc = score::test::add_process(
        *doc, QStringLiteral("9906e563-ddeb-4ecd-908c-952baee2a0a5"), {});
    REQUIRE(proc);

    Process::DataflowManager dfm;
    FocusDispatcher fd;
    Process::Context pctx{doc->context(), dfm, fd};
    QGraphicsScene scene;
    auto* root = new QGraphicsRectItem{QRectF{0., 0., 2000., 1000.}};
    scene.addItem(root);
    auto* lf = ctx.interfaces<Process::LayerFactoryList>().findDefaultFactory(*proc);
    REQUIRE(lf);
    auto* view = static_cast<SD::Layer*>(lf->makeLayerView(*proc, pctx, root));
    REQUIRE(view);

    // Ten times the values the timeline keeps, in batches the ring holds,
    // each drained by the view as its refresh does. Early on, in what is
    // reduced the most times: a peak and a dip of the first component and a
    // peak of the second.
    Ui::SignalDisplay::SignalMonitor mon;
    constexpr std::size_t cap = 65536;
    constexpr int total = 10 * int(cap), batch = 2000;
    constexpr int peak_at = 1001, dip_at = 1002, second_at = 3000;
    const auto position = [](int i) { return float(i) / total; };
    int pushed = 0;
    for(int i = 0; i < total;)
    {
      for(int k = 0; k < batch && i < total; k++, i++)
      {
        Ui::SignalDisplay::Sample s;
        s.position = position(i);
        s.time = i / rate;
        s.count = 2;
        s.v[0] = i == peak_at ? 100.f : i == dip_at ? -100.f : float(i % 7) / 7.f;
        s.v[1] = i == second_at ? 50.f : float(i % 3);
        pushed += mon.samples.push(s);
      }
      view->refresh(mon);
    }
    REQUIRE(pushed == total);
    CHECK(mon.samples.dropped() == 0);

    const auto& values = view->m_values;
    CHECK(values.size() <= cap);
    CHECK(values.capacity() <= cap);
    CHECK(values.size() > cap / 2);
    // The readout counts what was merged: everything received is either kept
    // or counted
    CHECK(view->merged() == total - values.size());

    // Still in the order of their positions
    CHECK(std::is_sorted(values.begin(), values.end(), [](const auto& a, const auto& b) {
      return a.position < b.position;
    }));

    // A bucket spans at most 4 * total / cap values: the timeline is reduced
    // only once full, to at least cap / 2 values, two per bucket. Each
    // extreme stays within its bucket, wherever it came in.
    const double bucket = 4. / cap;
    const auto where = [&](int component, float value) {
      for(const auto& s : values)
        if(s.count > component && s.v[component] == value)
          return double(s.position);
      return -1.;
    };
    CHECK(where(0, 100.f) >= 0.);
    CHECK(std::abs(where(0, 100.f) - position(peak_at)) <= bucket);
    CHECK(where(0, -100.f) >= 0.);
    CHECK(std::abs(where(0, -100.f) - position(dip_at)) <= bucket);
    CHECK(where(1, 50.f) >= 0.);
    CHECK(std::abs(where(1, 50.f) - position(second_at)) <= bucket);
    // Both ends of the timeline are still shown
    CHECK(values.front().position <= bucket);
    CHECK(values.back().position >= position(total - 1) - bucket);

    delete view;
  });
}
