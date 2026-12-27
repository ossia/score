// What is not a plain image goes in and out of effect sequencers, note racks and
// clips as it is: cubemaps, volumes, texture arrays and storage buffers, in a
// document that plays, up to the pixels.

#include "GfxPlayedFixture.hpp"

#include <Gfx/TexturePort.hpp>

#include <QDir>
#include <QFile>
#include <QImage>
#include <QTemporaryDir>

#include <catch2/generators/catch_generators_range.hpp>
#include <score_test/NoteRack.hpp>

namespace
{
using namespace score::test::effects;
using EffectSequencer::Routing;
using score::test::gfx::ReadbackImage;

const char* const csf = "a5bbffe0-93d2-4e70-995c-cf46c2c43520";

enum class Kind
{
  Cube,
  Volume,
  Array,
  Buffer
};
const char* name(Kind k)
{
  constexpr std::array names{"cube", "volume", "array", "buffer"};
  return names[int(k)];
}

//! Of the faces of a cube, the slices of a volume, the layers of an array or the
//! elements of a buffer.
constexpr std::array<rgb, 6> table{
    {{255, 0, 0},
     {0, 255, 255},
     {0, 255, 0},
     {255, 0, 255},
     {0, 0, 255},
     {255, 255, 0}}};

const QString colors = QStringLiteral(R"_(
const vec3 table[6] = vec3[6](vec3(1, 0, 0), vec3(0, 1, 1), vec3(0, 1, 0), vec3(1, 0, 1), vec3(0, 0, 1), vec3(1, 1, 0));
const vec3 dirs[6] = vec3[6](vec3(1, 0, 0), vec3(-1, 0, 0), vec3(0, 1, 0), vec3(0, -1, 0), vec3(0, 0, 1), vec3(0, 0, -1));
vec3 turned(vec3 c, int by) { return by == 1 ? c.gbr : by == 2 ? c.brg : c; }
)_");

//! What makes one of size `size`, its colors turned `turn` times; with an input,
//! those of its input turned once.
QString maker(Kind k, bool effect, int turn = 0, int size = 32)
{
  QString in, out, model = "2D_IMAGE", main;
  const QString color
      = effect ? "turned(read(i), 1)" : QString("turned(table[i], %1)").arg(turn);
  QString local = "8, 8, 1";
  switch(k)
  {
    case Kind::Cube:
      in = R"_({ "NAME": "src", "TYPE": "cubemap" },)_";
      out = R"_("TYPE": "image_cube", "ACCESS": "write_only", "FORMAT": "rgba8", "WIDTH": "%1", "HEIGHT": "%1")_";
      main = R"_(vec3 read(int i) { return textureLod(src, dirs[i], 0.).rgb; }
void main() {
  ivec2 p = ivec2(gl_GlobalInvocationID.xy);
  if(any(greaterThanEqual(p, imageSize(dst).xy))) return;
  for(int i = 0; i < 6; i++) IMG_STORE_CUBE(dst, ivec3(p, i), vec4(COLOR, 1.));
})_";
      break;
    case Kind::Volume:
      in = R"_({ "NAME": "src", "TYPE": "texture", "DIMENSIONS": 3 },)_";
      out = R"_("TYPE": "image", "ACCESS": "write_only", "FORMAT": "rgba8", "WIDTH": "%1", "HEIGHT": "%1", "DEPTH": "%1")_";
      model = "3D_IMAGE";
      local = "4, 4, 4";
      main
          = R"_(vec3 read(int i) { return textureLod(src, vec3(.5, .5, (float(i) + .5) / 4.), 0.).rgb; }
void main() {
  ivec3 p = ivec3(gl_GlobalInvocationID.xyz);
  ivec3 s = imageSize(dst);
  if(any(greaterThanEqual(p, s))) return;
  int i = p.z * 4 / s.z;
  imageStore(dst, p, vec4(COLOR, 1.));
})_";
      break;
    case Kind::Array:
      in = R"_({ "NAME": "src", "TYPE": "texture", "ARRAY": true },)_";
      out = R"_("TYPE": "image", "ACCESS": "write_only", "IS_ARRAY": true, "LAYERS": "4", "FORMAT": "rgba8", "WIDTH": "%1", "HEIGHT": "%1")_";
      main
          = R"_(vec3 read(int i) { return textureLod(src, vec3(.5, .5, float(i)), 0.).rgb; }
void main() {
  ivec2 p = ivec2(gl_GlobalInvocationID.xy);
  if(any(greaterThanEqual(p, imageSize(dst).xy))) return;
  for(int i = 0; i < 4; i++) IMG_STORE_LAYER(dst, ivec3(p, i), vec4(COLOR, 1.));
})_";
      break;
    case Kind::Buffer:
      in = R"_({ "NAME": "src", "TYPE": "storage", "ACCESS": "read_only", "LAYOUT": [ { "NAME": "v", "TYPE": "vec4[8]" } ] },)_";
      out = R"_("TYPE": "storage", "ACCESS": "read_write", "LAYOUT": [ { "NAME": "v", "TYPE": "vec4[8]" } ])_";
      model = "1D_BUFFER";
      local = "1, 1, 1";
      main = R"_(vec3 read(int i) { return src.v[i].rgb; }
void main() {
  int i = int(gl_GlobalInvocationID.x);
  if(i < 4) dst.v[i] = vec4(COLOR, 1.);
  if(i == 4) dst.v[i] = vec4(%1.);
})_";
      break;
  }
  if(!effect)
    main.remove(0, main.indexOf('\n') + 1);
  return QStringLiteral(R"_(/*{ "ISFVSN": "2.0", "MODE": "COMPUTE_SHADER", "RESOURCES": [
%1 { "NAME": "dst", %2 } ],
"PASSES": [ { "LOCAL_SIZE": [%3], "EXECUTION_MODEL": { "TYPE": "%4", "TARGET": "dst" } } ] }*/
)_")
             .arg(
                 effect ? in : QString{},
                 QString{out}.replace("%1", QString::number(size)), local, model)
         + colors
         + QString{main}.replace("COLOR", color).replace("%1", QString::number(size));
}

//! Four columns and two rows: a face, slice, layer or element in each of the
//! first six, then the size. Where `only` is false, nothing.
QString view_of(Kind k, const char* only = "true")
{
  QString in, read, size;
  switch(k)
  {
    case Kind::Cube:
      in = R"_("TYPE": "cubemap")_";
      read = "textureLod(src, dirs[i], 0.).rgb";
      size = "float(textureSize(src, 0).x)";
      break;
    case Kind::Volume:
      in = R"_("TYPE": "image", "DIMENSIONS": 3)_";
      read = "textureLod(src, vec3(.5, .5, (float(i) + .5) / 4.), 0.).rgb";
      size = "float(textureSize(src, 0).x)";
      break;
    case Kind::Array:
      in = R"_("TYPE": "image", "IS_ARRAY": true)_";
      read = "textureLod(src, vec3(.5, .5, float(i)), 0.).rgb";
      size = "float(textureSize(src, 0).x)";
      break;
    case Kind::Buffer:
      in = R"_("TYPE": "storage", "ACCESS": "read_only", "VISIBILITY": "fragment", "LAYOUT": [ { "NAME": "v", "TYPE": "vec4[8]" } ])_";
      read = "src.v[i].rgb";
      size = "src.v[4].x";
      break;
  }
  return QStringLiteral(R"_(/*{ "ISFVSN": "2.0", "INPUTS": [ { "NAME": "src", %1 } ] }*/
)_")
             .arg(in)
         + colors
         + QStringLiteral(R"_(
void main() {
  vec2 uv = isf_FragNormCoord;
  int i = int(uv.x * 4.) + (uv.y > .5 ? 0 : 4);
  bool there = i < 6;
  if(!there) i = 0;
  vec4 c = vec4(there ? %1 : vec3(%2 / 255.), 1.);
  gl_FragColor = (%3) ? c : vec4(0.);
}
)_")
               .arg(read, size, QString::fromUtf8(only));
}

//! What a viewer shows of one: how its colors are turned, and its size.
struct Seen
{
  int turn{-1};
  int size{};
  bool operator==(const Seen&) const = default;
};
constexpr Seen nothing{-1, 0};
std::ostream& operator<<(std::ostream& s, const Seen& v)
{
  return s << (v.turn < 0 ? "nothing" : "turned ") << v.turn << " of size " << v.size;
}

rgb cell(const ReadbackImage& img, int i)
{
  const auto p = img.at(8 + 16 * (i % 4), 16 + 32 * (i / 4));
  return {p[0], p[1], p[2]};
}
rgb turned(rgb c, int by)
{
  return by == 1 ? rgb{c[1], c[2], c[0]} : by == 2 ? rgb{c[2], c[0], c[1]} : c;
}

//! Each of its images has its own color, or -2.
Seen seen(const ReadbackImage& img, Kind k)
{
  REQUIRE(img.valid());
  const int layers = k == Kind::Cube ? 6 : 4;
  const auto close = [](rgb a, rgb b) {
    return std::abs(a[0] - b[0]) < 4 && std::abs(a[1] - b[1]) < 4
           && std::abs(a[2] - b[2]) < 4;
  };
  Seen res{-2, cell(img, 6)[0]};
  bool dark = true;
  for(int i = 0; i < layers; i++)
    dark &= close(cell(img, i), black);
  if(dark)
    return nothing;
  for(int turn = 0; turn < 3; turn++)
  {
    bool all = true;
    for(int i = 0; i < layers; i++)
      all &= close(cell(img, i), turned(table[i], turn));
    if(all)
      res.turn = turn;
  }
  if(res.turn == -2)
    for(int i = 0; i < layers; i++)
      UNSCOPED_INFO(
          "layer " << i << ": " << cell(img, i)[0] << " " << cell(img, i)[1] << " "
                   << cell(img, i)[2]);
  return res;
}

//! The pictures are kept there when it is set.
void keep(const ReadbackImage& img, const std::string& file)
{
  const auto dir = qEnvironmentVariable("SCORE_TEST_PICTURES");
  if(dir.isEmpty() || !img.valid())
    return;
  QImage{
      reinterpret_cast<const uchar*>(img.bytes.constData()), img.width, img.height,
      img.width * 4, QImage::Format_RGBA8888}
      .convertToFormat(QImage::Format_RGB888)
      .save(dir + "/" + QString::fromStdString(file) + ".png");
}

//! An effect sequencer and what is around it.
struct Bench
{
  Fixture& f;
  score::gfx::GraphicsApi api;
  EffectSequencer::Model& seq{make(f.doc)};
  const score::DocumentContext& ctx{f.doc.context()};
  QTemporaryDir dir{};
  int files{};

  QString file(const QString& text)
  {
    const auto path = dir.filePath(QString("s%1.cs").arg(files++));
    QFile f{path};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(text.toUtf8());
    return path;
  }
  Process::ProcessModel& source(Kind k, int turn = 0, int size = 32)
  {
    return f.add(csf, file(maker(k, false, turn, size)));
  }
  int32_t lane(const char* uuid, const QString& data, int at = -1)
  {
    const auto id = EffectSequencer::addLane(seq, at, key(uuid), data, ctx);
    REQUIRE(id);
    return id;
  }
  int32_t gives(Kind k, int turn = 0, int size = 32)
  {
    return lane(csf, file(maker(k, false, turn, size)));
  }
  int32_t turns(Kind k) { return lane(csf, file(maker(k, true))); }

  void steps(std::vector<std::string_view> rows, int length = 4)
  {
    setPattern(seq, ctx, pattern(seq, std::move(rows), length));
  }
  void into(const Process::ProcessModel& p)
  {
    f.cable(of_type(p.outlets(), PortType::Texture), *seq.inlet(PortType::Texture));
  }
  Process::ProcessModel& shown(Kind k)
  {
    auto& res = f.add(isf_filter, view_of(k));
    f.cable(*seq.outlet(PortType::Texture), of_type(res.inlets(), PortType::Texture));
    return res;
  }
  Seen now(Kind k, const std::string& picture = {})
  {
    const auto img = f.image();
    if(!picture.empty())
      keep(img, picture + "-" + name(k) + "-" + score::test::gfx::backend_name(api));
    return seen(img, k);
  }
};

template <typename F>
void on_backends(F f)
{
  const auto api = GENERATE(from_range(score::test::gfx::platform_backends()));
  if(api == score::gfx::Null)
    SKIP("draws nothing");
  CAPTURE(score::test::gfx::backend_name(api));
  with_document([&](Fixture& fix) { f(fix, api); }, api);
}

Kind any_kind()
{
  const auto k = GENERATE(Kind::Cube, Kind::Volume, Kind::Array, Kind::Buffer);
  UNSCOPED_INFO(name(k));
  return k;
}
}

TEST_CASE("Without a sequencer", "[gfx][lanes]")
{
  const auto k = any_kind();
  on_backends([=](Fixture& f, auto api) {
    Bench b{f, api};
    auto& source = b.source(k, 1, 48);
    auto& effect = f.add(csf, b.file(maker(k, true)));
    auto& shown = f.add(isf_filter, view_of(k));
    f.cable(
        of_type(source.outlets(), PortType::Texture),
        of_type(effect.inlets(), PortType::Texture));
    auto& c = f.cable(
        of_type(source.outlets(), PortType::Texture),
        of_type(shown.inlets(), PortType::Texture));
    f.start(shown);
    CHECK(b.now(k, "direct") == Seen{1, 48});
    (void)c;
    auto& second = f.add(isf_filter, view_of(k));
    f.cable(
        of_type(effect.outlets(), PortType::Texture),
        of_type(second.inlets(), PortType::Texture));
    f.show(second);
    CHECK(b.now(k, "direct-effect") == Seen{2, 32});
  });
}

TEST_CASE("Two lanes read the same input at once", "[gfx][lanes]")
{
  const auto k = any_kind();
  on_backends([=](Fixture& f, auto api) {
    Bench b{f, api};
    b.seq.setRouting(Routing::Parallel);
    b.lane(isf_filter, view_of(k, "uv.x < .5"));
    b.lane(isf_filter, view_of(k, "uv.x >= .5"));
    b.into(b.source(k, 1, 48));
    auto& shown = f.add(isf_filter, passthrough);
    f.cable(
        *b.seq.outlet(PortType::Texture), of_type(shown.inlets(), PortType::Texture));
    b.steps({"1222", "1222"});
    f.start(shown);
    CHECK(b.now(k, "inputs") == Seen{1, 48});
  });
}

TEST_CASE("A lane gives what it makes", "[gfx][lanes]")
{
  const auto k = any_kind();
  on_backends([=](Fixture& f, auto api) {
    Bench b{f, api};
    b.gives(k, 1, 48);
    auto& shown = b.shown(k);
    b.steps({"1222"});
    f.start(shown);
    CHECK(b.now(k, "output") == Seen{1, 48});
    b.steps({"----"});
    CHECK(b.now(k) == nothing);
    b.steps({"1222"});
    CHECK(b.now(k) == Seen{1, 48});
  });
}

TEST_CASE("Effects of lanes one after the other, and side by side", "[gfx][lanes]")
{
  const auto k = any_kind();
  on_backends([=](Fixture& f, auto api) {
    Bench b{f, api};
    b.turns(k);
    b.turns(k);
    b.into(b.source(k, 0, 48));
    auto& shown = b.shown(k);
    b.steps({"----", "----"});
    f.start(shown);
    // What comes in, the very same
    CHECK(b.now(k, "through") == Seen{0, 48});
    b.steps({"1222", "----"});
    CHECK(b.now(k) == Seen{1, 32});
    b.steps({"----", "1222"});
    CHECK(b.now(k) == Seen{1, 32});
    b.steps({"1222", "1222"});
    CHECK(b.now(k, "series") == Seen{2, 32});
    b.seq.setRouting(Routing::Parallel);
    CHECK(b.now(k) == Seen{1, 32});
    b.steps({"----", "----"});
    CHECK(b.now(k) == Seen{0, 48});
  });
}

namespace
{
//! The step that plays at the end of the last buffer, and whether it is the same
//! as a frame of sound around it.
std::pair<int, bool> step_of(const Fixture& f, int length = 4)
{
  const double at = double(f.play->frames) / (f.play->rate() * step);
  const double margin = 2. / (f.play->rate() * step);
  return {int(at) % length, int(at - margin) == int(at + margin)};
}

//! Each frame of `buffers` buffers shows what `expected(step)` says.
void each_frame(Bench& b, Kind k, int buffers, auto expected)
{
  b.f.play->sync();
  for(int i = 0; i < buffers; i++)
  {
    b.f.ticks(1);
    b.f.gfx.context.renderFrames(1);
    const auto [at, sure] = step_of(b.f);
    if(!sure)
      continue;
    const auto img = Fixture::drawn(*b.f.sink);
    const auto shown = seen(img, k);
    CAPTURE(at, i);
    REQUIRE(shown == expected(at));
  }
}

}

TEST_CASE("Lanes that make the same kind: the last open one is seen", "[gfx][lanes]")
{
  const auto k = any_kind();
  const auto routing = GENERATE(Routing::Series, Routing::Parallel);
  on_backends([=](Fixture& f, auto api) {
    Bench b{f, api};
    b.seq.setRouting(routing);
    const Seen a{0, 32}, c{1, 64}, e{2, 48};
    b.gives(k, a.turn, a.size);
    b.gives(k, c.turn, c.size);
    auto& shown = b.shown(k);
    b.steps({"1-1-", "-11-"});
    f.start(shown);
    f.image();
    const std::array two{a, c, c, nothing};
    each_frame(b, k, 200, [&](int s) { return two[s]; });

    // One more while it plays, then one less
    const auto third = b.gives(k, e.turn, e.size);
    b.steps({"1-1-", "-11-", "--11"});
    f.image();
    const std::array three{a, c, e, e};
    each_frame(b, k, 200, [&](int s) { return three[s]; });
    b.steps({"1222", "1222", "1222"});
    CHECK(b.now(k, "overlap") == e);
    EffectSequencer::removeLane(b.seq, third, b.ctx);
    CHECK(b.now(k) == c);

    // The one above has no part of it to show: it is there or not
    auto lanes = b.seq.lanes();
    lanes[1].mix = 0.5f;
    f.commands().submit(new EditLanes{b.seq, lanes});
    CHECK(b.now(k) == c);
    lanes[1].mix = 0.f;
    f.commands().submit(new EditLanes{b.seq, lanes});
    CHECK(b.now(k) == a);

    f.restart(shown);
    CHECK(b.now(k) == a);
  });
}

TEST_CASE("Lanes that make different kinds", "[gfx][lanes]")
{
  on_backends([](Fixture& f, auto api) {
    Bench b{f, api};
    b.seq.setRouting(GENERATE(Routing::Series, Routing::Parallel));
    constexpr std::array kinds{Kind::Cube, Kind::Volume, Kind::Array, Kind::Buffer};
    for(auto k : kinds)
      b.gives(k, 1, 48);
    b.lane(isf_filter, solid("1., 0., 0."));
    std::vector<Process::ProcessModel*> viewers;
    for(auto k : kinds)
      viewers.push_back(&b.shown(k));
    auto& image = f.add(isf_filter, passthrough);
    f.cable(
        *b.seq.outlet(PortType::Texture), of_type(image.inlets(), PortType::Texture));

    b.steps({"1222", "1222", "1222", "1222", "1222"});
    f.start(image);
    CHECK(f.center() == red);
    for(auto k : kinds)
    {
      f.show(*viewers[int(k)]);
      CHECK(b.now(k, "together") == Seen{1, 48});
    }
    // Each reads its own, whichever are off
    b.steps({"1222", "----", "1222", "----", "1222"});
    for(auto k : kinds)
    {
      f.show(*viewers[int(k)]);
      CHECK(b.now(k) == (k == Kind::Cube || k == Kind::Array ? Seen{1, 48} : nothing));
    }
  });
}

TEST_CASE("Lanes removed while an effect reads several of them", "[gfx][lanes]")
{
  on_backends([](Fixture& f, auto api) {
    Bench b{f, api};
    const auto cubemap = b.gives(Kind::Cube);
    const auto volume = b.gives(Kind::Volume);
    // The center of the cube on the left, of the volume on the right
    auto& shown = f.add(isf_filter, QStringLiteral(R"_(/*{ "ISFVSN": "2.0", "INPUTS": [
{ "NAME": "around", "TYPE": "cubemap" }, { "NAME": "inside", "TYPE": "image", "DIMENSIONS": 3 } ] }*/
void main() {
  gl_FragColor = vec4(isf_FragNormCoord.x < .5 ? textureLod(around, vec3(1, 0, 0), 0.).rgb
                                               : textureLod(inside, vec3(.5, .5, .1), 0.).rgb, 1.);
}
)_"));
    for(auto in : shown.inlets())
      if(in->type() == PortType::Texture)
        f.cable(*b.seq.outlet(PortType::Texture), *in);
    b.steps({"1222", "1222"});
    f.start(shown);
    const auto check = [&](rgb left, rgb right) {
      const auto img = f.image();
      REQUIRE(img.valid());
      const auto l = img.at(8, 32), r = img.at(56, 32);
      CHECK(rgb{l[0], l[1], l[2]} == left);
      CHECK(rgb{r[0], r[1], r[2]} == right);
    };
    for(int i = 0; i < 3; i++)
    {
      check(red, red);
      EffectSequencer::removeLane(b.seq, volume, b.ctx);
      check(red, black);
      f.doc.commandStack().undo();
      check(red, red);
      EffectSequencer::removeLane(b.seq, cubemap, b.ctx);
      check(black, red);
      f.doc.commandStack().undo();
    }
  });
}

TEST_CASE("A lane that makes a buffer hides no image", "[gfx][lanes]")
{
  on_backends([](Fixture& f, auto api) {
    Bench b{f, api};
    b.lane(isf_filter, solid("1., 0., 0."));
    b.gives(Kind::Buffer);
    auto& shown = f.add(isf_filter, passthrough);
    f.cable(
        *b.seq.outlet(PortType::Texture), of_type(shown.inlets(), PortType::Texture));
    b.steps({"1222", "1222"});
    f.start(shown);
    CHECK(f.center() == red);
  });
}

TEST_CASE("The faces of a cubemap stay where they are", "[gfx][lanes]")
{
  on_backends([](Fixture& f, auto api) {
    Bench b{f, api};
    b.turns(Kind::Cube);
    b.turns(Kind::Cube);
    b.turns(Kind::Cube);
    b.into(b.source(Kind::Cube));
    auto& sky = f.add(
        isf_filter, QStringLiteral(GFX_TEST_CORPUS_DIR "/cubemap-equirect-view.fs"));
    f.cable(*b.seq.outlet(PortType::Texture), of_type(sky.inlets(), PortType::Texture));
    b.steps({"1222", "1222", "1222"});
    f.start(sky);
    const auto img = f.image();
    keep(img, std::string("sky-") + score::test::gfx::backend_name(api));
    REQUIRE(img.valid());
    // +X -X +Y -Y +Z -Z, on a view centered on -Z with +Y at the top
    constexpr std::array<std::pair<int, int>, 6> at{
        {{48, 32}, {16, 32}, {32, 2}, {32, 61}, {1, 32}, {32, 32}}};
    for(int i = 0; i < 6; i++)
    {
      CAPTURE(i);
      const auto p = img.at(at[i].first, at[i].second);
      CHECK(rgb{p[0], p[1], p[2]} == table[i]);
    }
  });
}

TEST_CASE("Cut, muted, bypassed, in another scene", "[gfx][lanes]")
{
  using enum Process::NodeState;
  const auto k = any_kind();
  on_backends([=](Fixture& f, auto api) {
    Bench b{f, api};
    b.turns(k);
    b.gives(k, 2, 64);
    b.into(b.source(k, 0, 48));
    auto& shown = b.shown(k);
    const Seen input{0, 48}, effect{1, 32}, made{2, 64};
    f.start(shown);
    for(auto cut : {CutMode::Both, CutMode::Input, CutMode::Output})
    {
      CAPTURE(int(cut));
      auto lanes = b.seq.lanes();
      for(auto& l : lanes)
        l.cut = cut;
      f.commands().submit(new EditLanes{b.seq, lanes});
      b.steps({"11--", "-1--"});
      f.image();
      const std::array expected{effect, made, input, input};
      each_frame(b, k, 100, [&](int s) { return expected[s]; });
    }

    b.steps({"1222", "1222"});
    CHECK(b.now(k) == made);
    auto lanes = b.seq.lanes();
    lanes[1].bypassed = true;
    f.commands().submit(new EditLanes{b.seq, lanes});
    CHECK(b.now(k) == effect);
    lanes[1].bypassed = false;
    lanes[0].solo = true;
    f.commands().submit(new EditLanes{b.seq, lanes});
    CHECK(b.now(k) == effect);
    lanes[0].solo = false;
    f.commands().submit(new EditLanes{b.seq, lanes});
    CHECK(b.now(k) == made);

    const auto state = [&](Process::ProcessModel& p, Process::NodeState s) {
      f.commands().submit(new Process::SetNodeState{p, s});
    };
    state(b.seq, Bypassed);
    CHECK(b.now(k) == input);
    state(b.seq, Muted);
    CHECK(b.now(k) == nothing);
    state(b.seq, On);
    CHECK(b.now(k) == made);

    // Another pattern plays from the next bar
    const auto change = [&](int n) {
      f.commands().submit(new SetCurrentPattern{b.seq, n});
      f.play->sync();
      f.ticks(int(16 * step * f.play->rate() / Played::buffer) + 2);
    };
    f.commands().submit(new EditPatterns{
        b.seq, {pattern(b.seq, {"1222", "1222"}), pattern(b.seq, {"1222", "----"})}});
    CHECK(b.now(k) == made);
    change(1);
    CHECK(b.now(k) == effect);
    change(0);
    CHECK(b.now(k) == made);
  });
}

TEST_CASE("Images keep their precision through the lanes", "[gfx][lanes]")
{
  const auto format
      = GENERATE(ossia::texture_format::RGBA16F, ossia::texture_format::RGBA32F);
  on_backends([=](Fixture& f, auto api) {
    Bench b{f, api};
    b.lane(isf_filter, solid("4., -2., 1. / 4096."));
    b.lane(isf_filter, solid("0., 0., 0."));
    auto& shown = f.add(isf_filter, QStringLiteral(R"_(/*{ "ISFVSN": "2",
"INPUTS": [ { "NAME": "image", "TYPE": "image" } ] }*/
void main() {
  vec3 c = IMG_THIS_PIXEL(image).rgb;
  gl_FragColor = vec4(c.r == 4. ? 1. : 0., c.g == -2. ? 1. : 0., c.b == 1. / 4096. ? 1. : 0., 1.);
}
)_"));
    auto& in = safe_cast<Gfx::TextureInlet&>(of_type(shown.inlets(), PortType::Texture));
    f.commands().submit(new Gfx::ChangeTextureInletFormat{in, format});
    f.cable(*b.seq.outlet(PortType::Texture), in);
    b.steps({"1222", "----"});
    f.start(shown);
    CHECK(f.center() == rgb{255, 255, 255});
  });
}

TEST_CASE(
    "Vertex buffers made on the GPU go through the lanes", "[gfx][lanes][geometry]")
{
  const QString producer
      = R"_(/*{ "ISFVSN": "2.0", "MODE": "COMPUTE_SHADER", "RESOURCES": [
{ "NAME": "geo", "TYPE": "geometry", "VERTEX_COUNT": "8", "ATTRIBUTES": [
  { "NAME": "position", "SEMANTIC": "position", "TYPE": "vec4", "ACCESS": "write_only" },
  { "NAME": "color", "SEMANTIC": "color", "TYPE": "vec4", "ACCESS": "write_only" } ] } ],
"PASSES": [ { "LOCAL_SIZE": [1, 1, 1], "EXECUTION_MODEL": { "TYPE": "PER_VERTEX", "TARGET": "geo" } } ] }*/
)_" + colors
        + R"_(void main() {
  int i = int(gl_GlobalInvocationID.x);
  geo_position_out[i] = vec4(0.);
  geo_color_out[i] = vec4(i < 4 ? table[i].gbr : vec3(48.), 1.);
})_";
  const auto drawn = [](const char* only) {
    return QString{R"_(/*{ "ISFVSN": "2.0", "MODE": "COMPUTE_SHADER", "RESOURCES": [
{ "NAME": "dst", "TYPE": "image", "ACCESS": "write_only", "FORMAT": "rgba8", "WIDTH": "64", "HEIGHT": "64" },
{ "NAME": "geo", "TYPE": "geometry", "ATTRIBUTES": [
  { "NAME": "color", "SEMANTIC": "color", "TYPE": "vec4", "ACCESS": "read_only" } ] } ],
"PASSES": [ { "LOCAL_SIZE": [8, 8, 1], "EXECUTION_MODEL": { "TYPE": "2D_IMAGE", "TARGET": "dst" } } ] }*/
void main() {
  ivec2 p = ivec2(gl_GlobalInvocationID.xy);
  int i = p.x / 16 + (p.y < 32 ? 0 : 4);
  vec3 c = i < 4 ? ISF_READ(geo, color)[i].rgb : ISF_READ(geo, color)[4].rgb / 255.;
  IMG_STORE(dst, p, (ONLY) ? vec4(c, 1.) : vec4(0.));
})_"}
        .replace("ONLY", only);
  };
  on_backends([=](Fixture& f, auto api) {
    Bench b{f, api};
    b.seq.setRouting(Routing::Parallel);
    b.lane(csf, b.file(drawn("p.x < 32")));
    b.lane(csf, b.file(drawn("p.x >= 32")));
    auto& made = f.add(csf, b.file(producer));
    f.cable(
        of_type(made.outlets(), PortType::Geometry), *b.seq.inlet(PortType::Geometry));
    auto& shown = f.add(isf_filter, passthrough);
    f.cable(
        *b.seq.outlet(PortType::Texture), of_type(shown.inlets(), PortType::Texture));
    b.steps({"1222", "1222"});

    Bench out{f, api};
    out.lane(csf, out.file(producer));
    auto& reader = f.add(csf, out.file(drawn("true")));
    f.cable(
        *out.seq.outlet(PortType::Geometry),
        of_type(reader.inlets(), PortType::Geometry));
    out.steps({"1222"});
    f.start(shown);
    const auto check = [&] {
      const auto img = f.image();
      keep(img, std::string("geometry-") + score::test::gfx::backend_name(api));
      REQUIRE(img.valid());
      for(int i = 0; i < 4; i++)
        CHECK(cell(img, i) == turned(table[i], 1));
      CHECK(cell(img, 6) == rgb{48, 48, 48});
    };
    check();
    f.show(reader);
    check();
  });
}

TEST_CASE("The pads of a note rack give what they make", "[gfx][noterack]")
{
  const auto k = any_kind();
  on_backends([=](Fixture& f, auto api) {
    Bench b{f, api};
    auto& rack = score::test::rack::make_rack(f.doc);
    REQUIRE(
        NoteRack::addPad(rack, -1, 36, key(csf), b.file(maker(k, false, 0, 32)), b.ctx));
    REQUIRE(
        NoteRack::addPad(rack, -1, 38, key(csf), b.file(maker(k, false, 1, 64)), b.ctx));
    auto& shown = f.add(isf_filter, view_of(k));
    f.cable(
        *rack.outletList().main(PortType::Texture),
        of_type(shown.inlets(), PortType::Texture));
    f.start(shown);
    auto notes = f.play->add<source_node>();
    f.play->feed(notes, *rack.inlet);
    const auto send = [&](int status, int note) {
      notes->next_midi.push_back(score::test::rack::midi(status, note, 100, 0));
    };
    CHECK(b.now(k) == nothing);
    send(0x90, 36);
    CHECK(b.now(k, "pad") == Seen{0, 32});
    send(0x90, 38);
    CHECK(b.now(k) == Seen{1, 64});
    send(0x80, 38);
    CHECK(b.now(k) == Seen{0, 32});
    send(0x90, 38);
    send(0x80, 36);
    CHECK(b.now(k) == Seen{1, 64});
    send(0x80, 38);
    CHECK(b.now(k) == nothing);
  });
}

TEST_CASE("What a Nodal process gives", "[gfx][nodal]")
{
  const auto k = any_kind();
  on_backends([=](Fixture& f, auto api) {
    Bench b{f, api};
    auto& nodal
        = safe_cast<Nodal::Model&>(f.add("f5678806-c431-45c5-ae3a-fae5183380fb"));
    auto& in = f.add_port(nodal, true, PortType::Texture);
    auto& out = f.add_port(nodal, false, PortType::Texture);
    auto cmd = new Scenario::Command::AddChildProcess{
        nodal, key(csf), b.file(maker(k, true)), QPointF{}};
    const auto id = cmd->processId();
    f.commands().submit(cmd);
    auto& fx = nodal.nodes.at(id);
    f.cable(
        *nodal.portsNode(true)->find(in.id()), of_type(fx.inlets(), PortType::Texture));
    f.cable(
        of_type(fx.outlets(), PortType::Texture),
        *nodal.portsNode(false)->find(out.id()));
    f.cable(of_type(b.source(k, 0, 48).outlets(), PortType::Texture), in);
    auto& shown = f.add(isf_filter, view_of(k));
    f.cable(out, of_type(shown.inlets(), PortType::Texture));
    f.start(shown);
    CHECK(b.now(k, "nodal") == Seen{1, 32});
    f.commands().submit(new Process::SetNodeState{nodal, Process::NodeState::Bypassed});
    CHECK(b.now(k) == Seen{0, 48});
  });
}

#if defined(SCORE_TEST_CLIPS)
TEST_CASE("A clip that is not at full level gives what it makes", "[gfx][clips]")
{
  const auto k = any_kind();
  on_backends([=](Fixture& f, auto api) {
    Bench b{f, api};
    auto& track = static_cast<Clips::Track::Model&>(
        f.add("2c0f8d7e-6d0b-4a3c-9a49-1b5c3e6f70d2"));
    Clips::EditBuilder edit{b.ctx};
    const auto id = edit.create(track, TimeVal::zero(), TimeVal::fromMsecs(60000));
    f.commands().submit(new Clips::Command::AddClips{edit.finish()});
    auto& clip = track.clips.at(id);
    {
      Scenario::Command::Macro m{new Clips::Command::DropInTrack, b.ctx};
      REQUIRE(m.createProcessInNewSlot(
          clip.content(), key(csf), b.file(maker(k, false, 1, 48))));
      Clips::forwardOutlets(m, clip.content());
      m.commit();
    }
    auto& shown = f.add(isf_filter, view_of(k));
    f.cable(
        of_type(track.outlets(), PortType::Texture),
        of_type(shown.inlets(), PortType::Texture));
    f.start(shown);
    CHECK(b.now(k) == Seen{1, 48});
    Clips::EditBuilder fade{b.ctx};
    auto p = clip.placement();
    p.settings.gain = 0.5;
    fade.place(clip, p);
    f.commands().submit(new Clips::Command::EditClips{fade.finish()});
    CHECK(b.now(k, "clip") == Seen{1, 48});
  });
}
#endif
