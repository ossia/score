#include <Process/Dataflow/WidgetInlets.hpp>

#include <score/tools/IdentifierGeneration.hpp>

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/graph/graph.hpp>
#include <ossia/dataflow/graph_edge_helpers.hpp>
#include <ossia/dataflow/nodes/faust/faust_node.hpp>
#include <ossia/detail/disable_fpe.hpp>

#include <QObject>

#include <Faust/Utils.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>
#include <faust/dsp/llvm-dsp.h>

#include <cmath>
#include <limits>
#include <map>
#include <random>
#include <string>
#include <vector>

using Catch::Approx;

namespace
{
// The precision libfaust was built with, which the plugin also uses.
constexpr bool faust_single = sizeof(FAUSTFLOAT) == 4;

//! Rounding of a product or a sum in that precision
constexpr double rounding = faust_single ? 1e-6 : 1e-15;

struct Jit
{
  llvm_dsp_factory* fac{};
  llvm_dsp* dsp{};
  std::string err = std::string(4097, '\0');

  explicit Jit(const std::string& code, int rate = 48000)
  {
    // https://github.com/grame-cncm/faust/issues/1117 (mirrors the plugin)
    ossia::reset_default_fpu_state();

    const char* args[] = {faust_single ? "-single" : "-double", "-vec"};
    fac = createDSPFactoryFromString("score_test", code, 2, args, "", err, -1);
    if(fac)
    {
      dsp = fac->createDSPInstance();
      if(dsp)
        dsp->init(rate);
    }
  }

  Jit(const Jit&) = delete;
  Jit& operator=(const Jit&) = delete;

  ~Jit()
  {
    delete dsp;
    if(fac)
      deleteDSPFactory(fac);
  }

  bool ok() const { return dsp != nullptr; }
  bool errored() const { return err[0] != '\0'; }

  // mono in -> mono out
  std::vector<double> run1(const std::vector<double>& in)
  {
    std::vector<FAUSTFLOAT> fin(in.begin(), in.end());
    std::vector<FAUSTFLOAT> out(in.size(), 0);
    FAUSTFLOAT* ins[1] = {fin.data()};
    FAUSTFLOAT* outs[1] = {out.data()};
    dsp->compute((int)in.size(), ins, outs);
    return {out.begin(), out.end()};
  }

  // generator (0 in) -> mono out
  std::vector<double> gen1(int frames)
  {
    std::vector<FAUSTFLOAT> out(frames, 0);
    FAUSTFLOAT* outs[1] = {out.data()};
    dsp->compute(frames, nullptr, outs);
    return {out.begin(), out.end()};
  }
};

// Captures the control zones of a jitted dsp by label.
struct ZoneUI final : ::UI
{
  std::map<std::string, FAUSTFLOAT*> zones;

  void openTabBox(const char*) override { }
  void openHorizontalBox(const char*) override { }
  void openVerticalBox(const char*) override { }
  void closeBox() override { }
  void declare(FAUSTFLOAT*, const char*, const char*) override { }
  void addSoundfile(const char*, const char*, Soundfile**) override { }
  void addButton(const char* l, FAUSTFLOAT* z) override { zones[l] = z; }
  void addCheckButton(const char* l, FAUSTFLOAT* z) override { zones[l] = z; }
  void addVerticalSlider(
      const char* l, FAUSTFLOAT* z, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT,
      FAUSTFLOAT) override
  {
    zones[l] = z;
  }
  void addHorizontalSlider(
      const char* l, FAUSTFLOAT* z, FAUSTFLOAT i, FAUSTFLOAT mn, FAUSTFLOAT mx,
      FAUSTFLOAT st) override
  {
    addVerticalSlider(l, z, i, mn, mx, st);
  }
  void addNumEntry(
      const char* l, FAUSTFLOAT* z, FAUSTFLOAT i, FAUSTFLOAT mn, FAUSTFLOAT mx,
      FAUSTFLOAT st) override
  {
    addVerticalSlider(l, z, i, mn, mx, st);
  }
  void addHorizontalBargraph(
      const char* l, FAUSTFLOAT* z, FAUSTFLOAT, FAUSTFLOAT) override
  {
    zones[l] = z;
  }
  void addVerticalBargraph(const char* l, FAUSTFLOAT* z, FAUSTFLOAT, FAUSTFLOAT) override
  {
    zones[l] = z;
  }
};

class FakeProc : public QObject
{
public:
  Process::Inlets m_inlets;
  Process::Outlets m_outlets;

  Process::Inlets& inlets() { return m_inlets; }
  Process::Outlets& outlets() { return m_outlets; }
  void controlAdded(const Id<Process::Port>&) { }
};

std::vector<double> ramp(int n)
{
  std::vector<double> v(n);
  for(int i = 0; i < n; i++)
    v[i] = FAUSTFLOAT(0.001 * i - 0.25);
  return v;
}
}

TEST_CASE("Faust JIT: identity and constant gain are sample-exact", "[faust][jit]")
{
  const auto in = ramp(512);

  SECTION("process = _;")
  {
    Jit fx{"process = _;"};
    REQUIRE(fx.ok());
    CHECK(fx.dsp->getNumInputs() == 1);
    CHECK(fx.dsp->getNumOutputs() == 1);

    const auto out = fx.run1(in);
    for(int i = 0; i < 512; i++)
      REQUIRE(out[i] == Approx(in[i]).margin(1e-15));
  }

  SECTION("process = _ * 0.5;")
  {
    Jit fx{"process = _ * 0.5;"};
    REQUIRE(fx.ok());

    const auto out = fx.run1(in);
    for(int i = 0; i < 512; i++)
      REQUIRE(out[i] == Approx(0.5 * in[i]).margin(1e-15));
  }
}

TEST_CASE(
    "Faust JIT: hslider default and updated values scale the signal",
    "[faust][jit][controls]")
{
  Jit fx{"process = _ * hslider(\"level\", 0.5, 0, 1, 0.01);"};
  REQUIRE(fx.ok());

  ZoneUI ui;
  fx.dsp->buildUserInterface(&ui);
  REQUIRE(ui.zones.count("level") == 1);

  // init() applied the declared default
  auto* zone = ui.zones["level"];
  CHECK(*zone == Approx(0.5).margin(1e-12));

  const auto in = ramp(256);
  auto out = fx.run1(in);
  for(int i = 0; i < 256; i++)
    REQUIRE(out[i] == Approx(0.5 * in[i]).margin(1e-15));

  // moving the control immediately changes the gain
  *zone = 0.25;
  out = fx.run1(in);
  for(int i = 0; i < 256; i++)
    REQUIRE(out[i] == Approx(0.25 * in[i]).margin(1e-15));
}

TEST_CASE(
    "Faust JIT: recursive one-pole matches the reference recurrence",
    "[faust][jit][filter]")
{
  // y[n] = x[n] + 0.5 * y[n-1]
  Jit fx{"process = + ~ *(0.5);"};
  REQUIRE(fx.ok());

  std::mt19937 rng{1234};
  std::uniform_real_distribution<double> dist{-1.0, 1.0};
  std::vector<double> in(512);
  for(auto& s : in)
    s = FAUSTFLOAT(dist(rng));

  const auto out = fx.run1(in);

  double y = 0;
  for(int i = 0; i < 512; i++)
  {
    y = in[i] + 0.5 * y;
    REQUIRE(out[i] == Approx(y).margin(rounding * 1e3));
  }
}

TEST_CASE("Faust JIT: multi-channel routing is independent", "[faust][jit]")
{
  Jit fx{"process = *(2), *(3);"};
  REQUIRE(fx.ok());
  REQUIRE(fx.dsp->getNumInputs() == 2);
  REQUIRE(fx.dsp->getNumOutputs() == 2);

  const auto in0 = ramp(256);
  auto in1 = in0;
  for(auto& s : in1)
    s = -s + 0.125;

  std::vector<FAUSTFLOAT> fin0(in0.begin(), in0.end()), fin1(in1.begin(), in1.end());
  std::vector<FAUSTFLOAT> out0(256), out1(256);
  FAUSTFLOAT* ins[2] = {fin0.data(), fin1.data()};
  FAUSTFLOAT* outs[2] = {out0.data(), out1.data()};
  fx.dsp->compute(256, ins, outs);

  for(int i = 0; i < 256; i++)
  {
    REQUIRE(out0[i] == Approx(2.0 * in0[i]).margin(1e-15));
    REQUIRE(out1[i] == Approx(3.0 * in1[i]).margin(rounding));
  }
}

TEST_CASE(
    "Faust::UI maps the dsp controls onto score inlets/outlets",
    "[faust][plugin][controls]")
{
  Jit fx{"process = _ * hslider(\"level\", 0.5, 0, 1, 0.01) "
         "* checkbox(\"on\") * button(\"bang\") : hbargraph(\"outv\", 0, 1);"};
  REQUIRE(fx.ok());

  FakeProc proc;
  Faust::UI<FakeProc, false> ui{proc};
  fx.dsp->buildUserInterface(&ui);

  REQUIRE(proc.m_inlets.size() == 3);

  Process::FloatSlider* slider{};
  Process::Toggle* toggle{};
  Process::Button* button{};
  for(auto* inl : proc.m_inlets)
  {
    if(auto* s = dynamic_cast<Process::FloatSlider*>(inl))
      slider = s;
    else if(auto* t = dynamic_cast<Process::Toggle*>(inl))
      toggle = t;
    else if(auto* b = dynamic_cast<Process::Button*>(inl))
      button = b;
  }

  REQUIRE(slider);
  CHECK(slider->name() == "level");
  CHECK(slider->getMin() == Approx(0.f));
  CHECK(slider->getMax() == Approx(1.f));
  CHECK(ossia::convert<float>(slider->value()) == Approx(0.5f));

  REQUIRE(toggle);
  CHECK(toggle->name() == "on");

  REQUIRE(button);
  CHECK(button->name() == "bang");

  // The bargraph became a value outlet
  REQUIRE(proc.m_outlets.size() == 1);
  auto* bar = dynamic_cast<Process::Bargraph*>(proc.m_outlets[0]);
  REQUIRE(bar);
  CHECK(bar->name() == "outv");
}

TEST_CASE(
    "Faust::UpdateUI reuses, renames and replaces existing inlets",
    "[faust][plugin][controls]")
{
  FakeProc proc;
  proc.m_inlets.push_back(new Process::FloatSlider{
      0.f, 1.f, 0.f, "audio-placeholder", getStrongId(proc.m_inlets), &proc});

  // 1) initial build: one slider
  Jit fx1{"process = _ * hslider(\"level\", 0.5, 0, 1, 0.01);"};
  REQUIRE(fx1.ok());
  {
    Faust::UI<FakeProc, false> ui{proc};
    fx1.dsp->buildUserInterface(&ui);
    REQUIRE(proc.m_inlets.size() == 2);
  }
  auto* first = dynamic_cast<Process::FloatSlider*>(proc.m_inlets[1]);
  REQUIRE(first);

  // 2) same control type, new name/range/init: the inlet object is reused
  Jit fx2{"process = _ * hslider(\"volume\", 0.75, 0, 2, 0.01);"};
  REQUIRE(fx2.ok());
  {
    Process::Inlets toRemove;
    Process::Outlets toRemoveO;
    Faust::UpdateUI<FakeProc, true, false> ui{proc, toRemove, toRemoveO};
    fx2.dsp->buildUserInterface(&ui);

    CHECK(toRemove.empty());
    REQUIRE(proc.m_inlets.size() == 2);
    auto* updated = dynamic_cast<Process::FloatSlider*>(proc.m_inlets[1]);
    REQUIRE(updated == first); // reused in place
    CHECK(updated->name() == "volume");
    CHECK(updated->getMin() == Approx(0.f));
    CHECK(updated->getMax() == Approx(2.f));
    CHECK(ossia::convert<float>(updated->value()) == Approx(0.75f));
  }

  Jit fx3{"process = _ * button(\"mute\");"};
  REQUIRE(fx3.ok());
  {
    Process::Inlets toRemove;
    Process::Outlets toRemoveO;
    Faust::UpdateUI<FakeProc, true, false> ui{proc, toRemove, toRemoveO};
    fx3.dsp->buildUserInterface(&ui);

    REQUIRE(proc.m_inlets.size() == 2);
    CHECK(toRemove.size() == 1);
    CHECK(toRemove[0] == first);
    auto* btn = dynamic_cast<Process::Button*>(proc.m_inlets[1]);
    REQUIRE(btn);
    CHECK(btn->name() == "mute");
  }
}

TEST_CASE(
    "Faust JIT: stdfaust.lib import (oscillator frequency, lowpass transfer "
    "function)",
    "[faust][jit][stdlib]")
{
  constexpr int FS = 48000;

  Jit osc{"import(\"stdfaust.lib\"); process = os.osc(440.);", FS};
  if(!osc.ok())
  {
    WARN("libfaust could not resolve stdfaust.lib on this system, skipping: "
         + osc.err);
    return;
  }

  SECTION("os.osc(440) produces a 440 Hz unit sine")
  {
    REQUIRE(osc.dsp->getNumInputs() == 0);
    REQUIRE(osc.dsp->getNumOutputs() == 1);

    const auto out = osc.gen1(FS / 10); // 100 ms
    // 44 periods -> 88 sign changes
    int crossings = 0;
    for(int i = 1; i < (int)out.size(); i++)
      crossings += (out[i] > 0) != (out[i - 1] > 0);
    CHECK(crossings >= 86);
    CHECK(crossings <= 90);

    const double peak
        = std::abs(*std::max_element(out.begin(), out.end(), [](double a, double b) {
            return std::abs(a) < std::abs(b);
          }));
    CHECK(peak == Approx(1.0).margin(0.01));
  }

  SECTION("fi.lowpass(1, 1000): DC gain 1, -3 dB at cutoff, null at Nyquist")
  {
    Jit lp{"import(\"stdfaust.lib\"); process = fi.lowpass(1, 1000);", FS};
    REQUIRE(lp.ok());

    // DC: settles to 1
    const auto dc = lp.run1(std::vector<double>(4800, 1.0));
    CHECK(dc.back() == Approx(1.0).margin(1e-3));

    // 1 kHz (the cutoff): output RMS = input RMS / sqrt(2)
    Jit lp2{"import(\"stdfaust.lib\"); process = fi.lowpass(1, 1000);", FS};
    REQUIRE(lp2.ok());
    std::vector<double> tone(4800);
    for(int i = 0; i < 4800; i++)
      tone[i] = std::sin(2.0 * M_PI * 1000.0 * i / FS);
    const auto lp_out = lp2.run1(tone);
    double acc = 0;
    for(int i = 2400; i < 4800; i++) // steady state
      acc += lp_out[i] * lp_out[i];
    const double out_rms = std::sqrt(acc / 2400.0);
    CHECK(out_rms == Approx(0.5).margin(0.02)); // (1/sqrt2) * (1/sqrt2)

    // Nyquist: bilinear-transform lowpass has a zero at fs/2
    Jit lp3{"import(\"stdfaust.lib\"); process = fi.lowpass(1, 1000);", FS};
    REQUIRE(lp3.ok());
    std::vector<double> nyq(4800);
    for(int i = 0; i < 4800; i++)
      nyq[i] = (i % 2) ? -1.0 : 1.0;
    const auto ny_out = lp3.run1(nyq);
    double ny_peak = 0;
    for(int i = 4700; i < 4800; i++)
      ny_peak = std::max(ny_peak, std::abs(ny_out[i]));
    CHECK(ny_peak < 0.05);
  }
}

TEST_CASE(
    "Faust JIT: malformed programs fail gracefully with an error message",
    "[faust][jit][errors]")
{
  SECTION("syntax error")
  {
    Jit fx{"process = foo(;"};
    CHECK(fx.fac == nullptr);
    CHECK(fx.dsp == nullptr);
    CHECK(fx.errored());
  }

  SECTION("empty program")
  {
    Jit fx{""};
    CHECK(fx.dsp == nullptr);
  }

  SECTION("unknown identifier")
  {
    Jit fx{"process = definitely_not_a_faust_function;"};
    CHECK(fx.dsp == nullptr);
    CHECK(fx.errored());
  }
}

TEST_CASE(
    "Faust JIT: NaN and denormal input do not crash the jitted code",
    "[faust][jit][fuzz]")
{
  Jit fx{"process = _ * 0.5;"};
  REQUIRE(fx.ok());

  std::vector<double> in(256, std::numeric_limits<double>::quiet_NaN());
  auto out = fx.run1(in);
  CHECK(std::isnan(out[0]));

  std::fill(in.begin(), in.end(), 1e-320);
  out = fx.run1(in);
  for(auto v : out)
    CHECK(std::abs(v) <= 1e-320);

  std::fill(in.begin(), in.end(), std::numeric_limits<double>::infinity());
  out = fx.run1(in);
  CHECK(std::isinf(out[0]));

  SUCCEED("no crash on hostile input");
}

TEST_CASE(
    "Faust JIT: repeated compile/destroy cycles are stable",
    "[faust][jit][lifecycle]")
{
  for(int i = 0; i < 3; i++)
  {
    Jit fx{"process = _ * " + std::to_string(i + 1) + ";"};
    REQUIRE(fx.ok());
    const auto out = fx.run1({1.0, 2.0, 3.0});
    CHECK(out[2] == Approx(3.0 * (i + 1)).margin(1e-15));
  }
}

#include <ossia/dataflow/nodes/faust/faust_utils.hpp>
#include <ossia/dataflow/port.hpp>

namespace
{
//! What faust_exec_ui and faust_node_utils need of a node.
struct ButtonNode
{
  ossia::inlets ins;
  ossia::outlets outs;
  std::vector<std::pair<ossia::value_port*, FAUSTFLOAT*>> controls;
  std::vector<std::pair<ossia::value_port*, FAUSTFLOAT*>> displays;
  ossia::inlets& root_inputs() { return ins; }
  ossia::outlets& root_outputs() { return outs; }
  ~ButtonNode()
  {
    for(auto* i : ins)
      delete i;
    for(auto* o : outs)
      delete o;
  }
};
}

// A Faust button is 1 while pressed. An impulse (a cable, a message) is a
// press for the compute of that tick, not ossia::convert<float> -> 0.
TEST_CASE("Faust: an impulse presses a button for one compute", "[faust][button]")
{
  Jit j{R"(process = button("b"), checkbox("c") :> _;)"};
  REQUIRE(j.ok());
  ButtonNode node;
  ossia::nodes::faust_exec_ui<ButtonNode, false> ui{node};
  j.dsp->buildUserInterface(&ui);
  REQUIRE(node.controls.size() == 2);
  auto& [button_port, button_zone] = node.controls[0];
  auto& [check_port, check_zone] = node.controls[1];
  CHECK(button_port->is_event);  // a button is an event port
  CHECK(!check_port->is_event);  // a checkbox is not

  button_port->write_value(ossia::impulse{}, 0);
  ossia::nodes::faust_node_utils::copy_controls(node);
  CHECK(*button_zone == 1.f);
  CHECK(j.gen1(16)[0] == Approx(1.));
  ossia::nodes::faust_node_utils::release_pressed_buttons(node);
  CHECK(*button_zone == 0.f);
  button_port->clear();
  CHECK(j.gen1(16)[0] == Approx(0.));

  // Held with a real value: stays pressed across computes
  button_port->write_value(1.f, 0);
  ossia::nodes::faust_node_utils::copy_controls(node);
  ossia::nodes::faust_node_utils::release_pressed_buttons(node);
  CHECK(*button_zone == 1.f);
  button_port->clear();

  // An impulse on the checkbox is not a press
  check_port->write_value(ossia::impulse{}, 0);
  ossia::nodes::faust_node_utils::copy_controls(node);
  CHECK(*check_zone == 0.f);
}

TEST_CASE(
    "Faust: a mono generator makes a channel with nothing plugged in",
    "[faust][node]")
{
  // score runs every program with at most one input and one output as a mono
  // effect, one clone per incoming channel.
  Jit gen{"process = 0.25;"};
  REQUIRE(gen.ok());

  constexpr int frames = 64;
  ossia::execution_state e;
  e.sampleRate = 48000;
  e.bufferSize = frames;
  e.modelToSamplesRatio = e.sampleRate / ossia::flicks_per_second<double>;
  e.samplesToModelRatio = ossia::flicks_per_second<double> / e.sampleRate;

  auto node = std::make_shared<ossia::nodes::faust_mono_fx>(
      std::shared_ptr<dsp>(gen.dsp, [](dsp*) {}));
  auto g = ossia::make_graph(ossia::graph_setup_options{});
  g->add_node(node);

  // More than one: the channels made by a tick are not input for the next
  const auto tick = int64_t(frames * e.samplesToModelRatio);
  for(int i = 0; i < 3; i++)
  {
    CAPTURE(i);
    node->request(ossia::simple_token_request{
        ossia::time_value{i * tick}, ossia::time_value{(i + 1) * tick}});
    e.begin_tick();
    g->state(e);
    e.commit();

    const auto& out = node->root_outputs()[0]->cast<ossia::audio_port>();
    REQUIRE(out.channels() == 1);
    REQUIRE(out.channel(0).size() == frames);
    CHECK(out.channel(0)[0] == Approx(0.25));
    CHECK(out.channel(0)[frames - 1] == Approx(0.25));
  }
  g->clear();
}

TEST_CASE(
    "Faust: the interface reads the controls and displays of the latest tick",
    "[faust][node]")
{
  Jit gen{R"(process = hslider("g", 0.5, 0, 1, 0.01) : hbargraph("m", 0, 1);)"};
  REQUIRE(gen.ok());

  constexpr int frames = 64;
  ossia::execution_state e;
  e.sampleRate = 48000;
  e.bufferSize = frames;
  e.modelToSamplesRatio = e.sampleRate / ossia::flicks_per_second<double>;
  e.samplesToModelRatio = ossia::flicks_per_second<double> / e.sampleRate;

  auto node = std::make_shared<ossia::nodes::faust_fx>(
      std::shared_ptr<dsp>(gen.dsp, [](dsp*) {}));
  REQUIRE(node->controls.size() == 1);
  REQUIRE(node->displays.size() == 1);
  auto g = ossia::make_graph(ossia::graph_setup_options{});
  g->add_node(node);

  // Nothing ran yet: the interface keeps what it has.
  CHECK(!node->ui.consume());

  const std::vector<float>* first{};
  for(double gain : {0.25, 0.75})
  {
    node->root_inputs()[1]->cast<ossia::value_port>().write_value(gain, 0);
    node->request(ossia::simple_token_request{
        ossia::time_value{0},
        ossia::time_value{int64_t(frames * e.samplesToModelRatio)}});
    e.begin_tick();
    g->state(e);
    e.commit();
  }

  // Two ticks, one read: the latest one.
  const auto* values = node->ui.consume();
  REQUIRE(values);
  REQUIRE(values->size() == 2);
  CHECK((*values)[0] == Approx(0.75));
  CHECK((*values)[1] == Approx(0.75));
  CHECK(!node->ui.consume());
  g->clear();
}

TEST_CASE(
    "Faust: a mono generator follows the channels plugged into it", "[faust][node]")
{
  Jit gen{"process = 0.25;"};
  REQUIRE(gen.ok());

  constexpr int frames = 64;
  ossia::execution_state e;
  e.sampleRate = 48000;
  e.bufferSize = frames;
  e.modelToSamplesRatio = e.sampleRate / ossia::flicks_per_second<double>;
  e.samplesToModelRatio = ossia::flicks_per_second<double> / e.sampleRate;

  auto node = std::make_shared<ossia::nodes::faust_mono_fx>(
      std::shared_ptr<dsp>(gen.dsp, [](dsp*) {}));
  auto g = ossia::make_graph(ossia::graph_setup_options{});
  g->add_node(node);

  // A stereo cable into the unused inlet: one clone per channel, as before.
  Jit stereo{"process = 0.1, 0.2;"};
  REQUIRE(stereo.ok());
  auto src = std::make_shared<ossia::nodes::faust_fx>(
      std::shared_ptr<dsp>(stereo.dsp, [](dsp*) {}));
  g->add_node(src);
  g->connect(ossia::make_glutton_edge(*g, 0, 0, src, node));

  const auto tick = int64_t(frames * e.samplesToModelRatio);
  for(int i = 0; i < 3; i++)
  {
    CAPTURE(i);
    const ossia::simple_token_request tk{
        ossia::time_value{i * tick}, ossia::time_value{(i + 1) * tick}};
    src->request(tk);
    node->request(tk);
    e.begin_tick();
    g->state(e);
    e.commit();

    const auto& out = node->root_outputs()[0]->cast<ossia::audio_port>();
    REQUIRE(out.channels() == 2);
    for(int c = 0; c < 2; c++)
    {
      CAPTURE(c);
      REQUIRE(out.channel(c).size() == frames);
      CHECK(out.channel(c)[0] == Approx(0.25));
      CHECK(out.channel(c)[frames - 1] == Approx(0.25));
    }
  }
  g->clear();
}
