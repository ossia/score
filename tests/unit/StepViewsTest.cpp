// The effect and the pattern sequencers draw their steps the same way: these
// tests read the pixels of their views, on their own.

#include <Process/Style/GridStyle.hpp>
#include <Process/Style/Level.hpp>
#include <Process/StepGrid/StepFields.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/model/Skin.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/hash_map.hpp>

#include <QFile>
#include <QGraphicsScene>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QPainter>

#include <EffectSequencer/View.hpp>
#include <Patternist/PatternView.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/EffectSequencer.hpp>
#include <score_test/Events.hpp>

#include <cmath>
#include <numbers>

namespace
{
constexpr QSize size{900, 500};

QImage paint(QGraphicsItem& item, double scale = 1.)
{
  QImage img{(QSizeF{size} * scale).toSize(), QImage::Format_ARGB32_Premultiplied};
  img.fill(score::Skin::instance().Background1.main.brush.color());
  QPainter painter{&img};
  painter.scale(scale, scale);
  item.paint(&painter, nullptr, nullptr);
  return img;
}

void load_skin(const QString& name)
{
  QFile f{QStringLiteral(":/skin/%1Skin.json").arg(name)};
  REQUIRE(f.open(QIODevice::ReadOnly));
  score::Skin::instance().load(QJsonDocument::fromJson(f.readAll()).object());
}

double luminance(QColor c)
{
  const auto lin = [](double v) {
    return v <= 0.03928 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
  };
  return 0.2126 * lin(c.redF()) + 0.7152 * lin(c.greenF()) + 0.0722 * lin(c.blueF());
}
double contrast(QColor a, QColor b)
{
  const double la = luminance(a), lb = luminance(b);
  return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}
QColor accent()
{
  return score::Skin::instance().Base4.main.brush.color();
}
bool near(QColor c, QColor a)
{
  return std::abs(c.redF() - a.redF()) + std::abs(c.greenF() - a.greenF())
             + std::abs(c.blueF() - a.blueF())
         < 0.15;
}
bool lit(QColor c)
{
  return near(c, accent());
}

struct Text
{
  QColor background;
  double contrast{};
};
//! What is most of a rectangle, and how much the rest gets away from it
Text text_in(const QImage& img, const QRect& r)
{
  ossia::hash_map<QRgb, int> colors;
  for(int y = r.top(); y <= r.bottom(); y++)
    for(int x = r.left(); x <= r.right(); x++)
      colors[img.pixel(x, y)]++;
  Text res;
  res.background = QColor::fromRgb(
      std::ranges::max_element(colors, {}, [](auto& c) { return c.second; })->first);
  for(auto& [c, n] : colors)
    res.contrast = std::max(res.contrast, contrast(QColor::fromRgb(c), res.background));
  return res;
}

struct PatternView
{
  Patternist::ProcessModel m{
      TimeVal::fromMsecs(1000), Id<Process::ProcessModel>{0}, nullptr};
  std::unique_ptr<Patternist::View> view;
  double header{};
  static constexpr double field = 150.;

  explicit PatternView(int length, std::vector<Patternist::Lane> lanes)
  {
    Patternist::Pattern p;
    p.length = length;
    p.division = 16;
    p.lanes = std::move(lanes);
    m.setPattern(0, p);
    view = std::make_unique<Patternist::View>(m, nullptr);
    view->setAdvanced(true);
    view->setWidth(size.width());
    view->setHeight(size.height());
    while(view->headerLaneAt({header, 30.}) == 0)
      header += 1.;
  }
  double stepWidth(int steps) const { return (size.width() - 2. - header) / steps; }
};

Patternist::Lane pattern_lane(std::string_view steps, std::vector<Patternist::StepParams> params)
{
  Patternist::Lane l;
  l.note = 40;
  for(char c : steps)
    l.pattern.push_back(
        c == '1'   ? Patternist::Note::Note
        : c == '2' ? Patternist::Note::Legato
                   : Patternist::Note::Rest);
  l.params = std::move(params);
  l.params.resize(l.pattern.size());
  return l;
}
}

TEST_CASE("Steps drawn: a shorter gate leaves the hits of a ratchet where they are", "[step][ui]")
{
  const float gate = GENERATE(1.f, 0.5f, 0.1f);
  const float pace = GENERATE(0.f, 0.5f);
  INFO("gate " << gate << " pace " << pace);
  constexpr int hits = 5;
  const Process::StepTrig trig{.gate = gate, .pace = pace, .ratchet = hits};
  const auto start = [&](int k) { return std::pow(k / double(hits), std::exp2(-2. * pace)); };

  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    //! Those that start in a row of pixels
    const auto starts = [](const auto& at, int n) {
      std::vector<int> res;
      for(int x = 1; x < n; x++)
        if(lit(at(x)) && !lit(at(x - 1)))
          res.push_back(x);
      return res;
    };

    SECTION("pattern sequencer")
    {
      Patternist::StepParams p;
      static_cast<Process::StepTrig&>(p) = trig;
      const std::string_view steps = GENERATE(as<std::string_view>{}, "-1--", "-12-");
      INFO(steps);
      const int step = int(steps.find_last_not_of('-'));
      std::vector<Patternist::StepParams> params(4);
      params[step] = p;
      params[1].gate = step == 1 ? gate : 0.5f;
      PatternView v{4, {pattern_lane(steps, params)}};

      SECTION("grid")
      {
        const auto img = paint(*v.view);
        const double w = v.stepWidth(4), x0 = v.header + step * w;
        const auto found
            = starts([&](int x) { return img.pixelColor(int(x0) - 4 + x, 300); }, int(w));
        REQUIRE(found.size() == hits);
        for(int k = 0; k < hits; k++)
          CHECK(std::abs(found[k] - 4 - start(k) * w) <= 3.);
      }
      SECTION("rings")
      {
        v.view->setRings(true);
        const auto img = paint(*v.view);
        const QRectF area{
            v.header + 6., 18., size.width() - 2. - v.header - 6.,
            size.height() - 2. - v.field - 8. - 18.};
        const auto c = area.center();
        const double radius = area.height() * 0.3;
        constexpr int n = 4000;
        const auto found = starts(
            [&](int i) {
          const double t = 2. * std::numbers::pi * (step / 4. - 0.02 + 0.3 * i / n);
          return img.pixelColor(
              int(std::floor(c.x() + std::sin(t) * radius)),
              int(std::floor(c.y() - std::cos(t) * radius)));
        }, n);
        INFO(found.size());
        REQUIRE(found.size() == hits);
        for(int k = 0; k < hits; k++)
          CHECK((0.3 * found[k] / n - 0.02) * 4. == Catch::Approx(start(k)).margin(0.04));
      }
    }
    SECTION("effect sequencer")
    {
      using namespace score::test::effects;
      auto doc = score::test::new_document(ctx);
      REQUIRE(doc);
      auto& m = make(*doc);
      addLane(m, -1, laneGraphKey(), {}, doc->context());
      auto p = pattern(m, {"-12-"});
      p.lanes[0].trigs[1].gate = 0.5f;
      p.lanes[0].trigs[2] = trig;
      setPattern(m, doc->context(), p);
      EffectSequencer::View v{m, nullptr};
      v.setWidth(size.width());
      v.setHeight(size.height());
      const auto img = paint(v);
      const auto r = v.rect({EffectSequencer::View::Part::Step, 0, 2});
      const auto found = starts([&](int x) {
        return img.pixelColor(int(r.x()) - 4 + x, int(r.bottom()) - 3);
      }, int(r.width()));
      REQUIRE(found.size() == hits);
      for(int k = 0; k < hits; k++)
        CHECK(std::abs(found[k] - 4 - start(k) * r.width()) <= 3.);
    }
  });
}

TEST_CASE("Steps drawn: the value of a bar is read whatever it is", "[step][ui]")
{
  const auto skin = GENERATE(as<QString>{}, "Default", "SolarizedLight", "CatppuccinLatte");
  INFO(skin.toStdString());
  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    load_skin(skin);
    // Off, low, high, all the way
    const std::vector<float> levels{1.f, 0.1f, 0.9f, 1.f};

    const auto check = [&](const QImage& img, auto rect) {
      const auto low = text_in(img, rect(1));
      for(int k = 0; k < 4; k++)
      {
        INFO("step " << k);
        const auto t = text_in(img, rect(k));
        CHECK(t.contrast >= 4.5);
        CHECK(t.background == low.background);
      }
    };
    SECTION("pattern sequencer")
    {
      std::vector<Patternist::StepParams> params(4);
      for(int k = 0; k < 4; k++)
        params[k].velocity = levels[k];
      PatternView v{4, {pattern_lane("-111", params)}};
      check(paint(*v.view), [&](int k) {
        const double w = v.stepWidth(4);
        return QRectF{
            v.header + k * w + 2., size.height() - 2. - v.field, w - 4., 16.}
            .toRect();
      });
    }
    SECTION("effect sequencer")
    {
      using namespace score::test::effects;
      auto doc = score::test::new_document(ctx);
      REQUIRE(doc);
      auto& m = make(*doc);
      addLane(m, -1, laneGraphKey(), {}, doc->context());
      auto p = pattern(m, {"-111"});
      for(int k = 0; k < 4; k++)
        p.lanes[0].trigs[k].velocity = levels[k];
      setPattern(m, doc->context(), p);
      EffectSequencer::View v{m, nullptr};
      v.setWidth(size.width());
      v.setHeight(size.height());
      v.showValues(true);
      check(paint(v), [&](int k) {
        const auto r = v.rect({EffectSequencer::View::Part::Bar, -1, k});
        return QRectF{r.x() + 1., v.valuesTop() + 2., r.width() - 3., 12.}.toRect();
      });
    }
    load_skin("Default");
  });
}

TEST_CASE("Steps drawn: lanes of several rates line up in time", "[step][ui]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    using namespace score::test::effects;
    using View = EffectSequencer::View;
    using Part = View::Part;
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = make(*doc);
    for(int i = 0; i < 4; i++)
      addLane(m, -1, laneGraphKey(), {}, doc->context());
    // One bar each, but for the last one: a quarter of it
    auto p = pattern(m, {"1---1---1---1---", "1222----", "1--", "1-"}, 16);
    p.division = 16;
    p.lanes[1].length = 8;
    p.lanes[1].division = 8;
    p.lanes[2].length = 3;
    p.lanes[2].division = 3;
    p.lanes[3].length = 2;
    p.lanes[3].division = 8;
    setPattern(m, doc->context(), p);
    m.inputLevel->setValue(0.f);
    View v{m, nullptr};
    v.setHeight(size.height());
    v.setWidth(size.width());
    const auto cell = [&](int lane, int step) { return v.rect({Part::Step, lane, step}); };

    CHECK(cell(1, 0).x() == cell(0, 0).x());
    CHECK(cell(1, 1).x() == Catch::Approx(cell(0, 2).x()));
    CHECK(cell(1, 7).right() == Catch::Approx(cell(0, 15).right()));
    CHECK(cell(2, 2).right() == Catch::Approx(cell(0, 15).right()));
    CHECK(v.hit(cell(1, 7).center()) == View::Hit{Part::Step, 1, 7});
    CHECK(v.hit(cell(2, 2).center()) == View::Hit{Part::Step, 2, 2});

    // A block of half a bar is there once, the short loop four times
    const auto img = paint(v);
    const auto drawn = [&](int lane, double from, double to) {
      const auto background = score::Skin::instance().Background1.main.brush.color();
      int n = 0;
      bool before = false;
      const double y = cell(lane, 0).bottom() - 3.;
      for(double x = from; x < to; x += 1.)
      {
        const auto c = img.pixelColor(int(x), int(y));
        const auto a = accent();
        // Those that repeat are half as bright
        const bool on = std::abs(c.redF() - background.redF())
                        > 0.3 * std::abs(a.redF() - background.redF());
        n += on && !before;
        before = on;
      }
      return n;
    };
    const double x0 = cell(0, 0).x() - 1., half = cell(0, 8).x(), end = cell(0, 15).right();
    CHECK(drawn(0, x0, end) == 4);
    CHECK(drawn(1, x0, half) == 1);
    CHECK(drawn(1, half + 1., end) == 0);
    CHECK(drawn(2, x0, end) == 1);
    CHECK(drawn(3, x0, end) == 4);

    // Too narrow for that: each lane has all of the width
    v.setWidth(200.);
    v.setWidth(cell(0, 0).x() + 60.);
    CHECK(cell(0, 15).right() == Catch::Approx(v.width()));
    CHECK(cell(1, 7).right() == Catch::Approx(cell(0, 15).right()));
    CHECK(cell(3, 1).right() == Catch::Approx(cell(0, 15).right()));

    // No step wider than what is useful
    p = pattern(m, {"1-", "1-", "1-", "1-"}, 2);
    setPattern(m, doc->context(), p);
    v.setWidth(size.width());
    CHECK(cell(0, 0).width() == 56.);
  });
}

TEST_CASE("Steps drawn: those next to each other are apart at every zoom", "[step][ui]")
{
  const int length = GENERATE(8, 16, 48, 128);
  const float offset = GENERATE(0.f, 0.3f);
  CAPTURE(length, offset);
  score::test::run_in_app([&](const score::GUIApplicationContext& ctx) {
    const auto blocks = [](const QImage& img, double from, double to, double y) {
      int n = 0;
      bool before = false;
      for(int x = int(from) - 1; x < int(to); x++)
      {
        const bool on = lit(img.pixelColor(x, int(y)));
        n += on && !before;
        before = on;
      }
      return n;
    };
    const auto each = [](auto f) {
      for(double width : {900., 500., 380.})
        for(double scale : {0.25, 0.5, 0.75, 1., 1.25, 1.5, 2.})
        {
          CAPTURE(width, scale);
          f(width, scale);
        }
    };
    const std::string steps(length, '1');
    SECTION("pattern sequencer")
    {
      Patternist::StepParams late;
      late.offset = offset;
      PatternView v{length, {pattern_lane(steps, std::vector(length, late))}};
      each([&](double width, double scale) {
        v.view->setWidth(width);
        if((width - 2. - v.header) / length * scale < 2.)
          return;
        const auto img = paint(*v.view, scale);
        CHECK(blocks(img, v.header * scale, width * scale, 300. * scale) == length);
      });
    }
    SECTION("effect sequencer")
    {
      using namespace score::test::effects;
      auto doc = score::test::new_document(ctx);
      REQUIRE(doc);
      auto& m = make(*doc);
      addLane(m, -1, laneGraphKey(), {}, doc->context());
      auto p = pattern(m, {steps}, length);
      for(auto& t : p.lanes[0].trigs)
        t.offset = offset;
      setPattern(m, doc->context(), p);
      EffectSequencer::View v{m, nullptr};
      v.setHeight(size.height());
      each([&](double width, double scale) {
        v.setWidth(width);
        const auto r = v.rect({EffectSequencer::View::Part::Step, 0, 0});
        if(r.width() * scale < 2.)
          return;
        // Those that do not fit are cut
        const int seen = std::min(length, int((width - r.x()) / r.width()));
        const auto img = paint(v, scale);
        const int found
            = blocks(img, r.x() * scale, width * scale, (r.bottom() - 3.) * scale);
        CHECK(std::abs(found - seen) <= int(seen < length));
      });
    }
  });
}

TEST_CASE("Mute and solo: what is on has the light blue of the icons", "[step][ui]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    // From the top of each, above the letter
    const auto count = [](const QImage& img, QRectF where) {
      int n = 0;
      const auto r = where.toAlignedRect() & img.rect();
      for(int y = r.top(); y <= r.bottom(); y++)
        for(int x = r.left(); x <= r.right(); x++)
          n += near(img.pixelColor(x, y), Process::GridStyle::instance().on);
      return n;
    };
    {
      const auto in_header = [&](bool mute, bool solo) {
        auto lane = pattern_lane("0000", {});
        lane.mute = mute;
        lane.solo = solo;
        PatternView v{4, {lane}};
        return count(
            paint(*v.view), QRectF{4., 0., v.header - 4., double(size.height())});
      };
      const int off = in_header(false, false);
      const int one = in_header(true, false) - off;
      CHECK(one > 40);
      CHECK(std::abs(in_header(false, true) - off - one) < 40);
      CHECK(in_header(true, true) - off > one + 40);
    }
    {
      using namespace score::test::effects;
      auto doc = score::test::new_document(ctx);
      REQUIRE(doc);
      auto& m = make(*doc);
      addLane(m, -1, laneGraphKey(), {}, doc->context());
      EffectSequencer::View v{m, nullptr};
      v.setHeight(size.height());
      v.setWidth(size.width());
      const auto at = v.rect({EffectSequencer::View::Part::Solo, 0});
      CHECK(count(paint(v), at) == 0);
      auto lanes = m.lanes();
      lanes[0].solo = true;
      m.setLanes(std::move(lanes));
      CHECK(count(paint(v), at) > at.width() * at.height() / 3.);
    }
  });
}

TEST_CASE("Levels: text and place of a volume, a pan and a mix", "[ui]")
{
  using enum Process::Level;
  CHECK(Process::levelToText(Volume, 1.) == "0.0 dB");
  CHECK(Process::levelToText(Pan, 0.) == "C");
  CHECK(Process::levelToText(Pan, -0.001) == "C");
  CHECK(Process::levelToText(Pan, -0.3) == "L 30");
  CHECK(Process::levelToText(Pan, 1.) == "R 100");
  CHECK(Process::levelToText(Mix, 0.5) == "50 %");

  const auto pan = [](const char* text) { return Process::levelFromText(Pan, text); };
  CHECK(pan("C") == 0.);
  CHECK(pan("0") == 0.);
  CHECK(pan(" l 30 ") == -0.3);
  CHECK(pan("30L") == -0.3);
  CHECK(pan("-30") == -0.3);
  CHECK(pan("R 12,5") == 0.125);
  CHECK(pan("R 150") == 1.);
  for(const char* wrong : {"", "L", "R -30", "LR 3", "left", "nan", "inf"})
  {
    INFO(wrong);
    CHECK(!pan(wrong));
  }
  CHECK(Process::levelFromText(Mix, "150") == 1.);
  CHECK(Process::levelFromText(Mix, "25%") == 0.25);
  CHECK(!Process::levelFromText(Mix, "L 30"));
  CHECK(Process::levelFromText(Volume, "+12 dB") == 1.);

  for(auto level : {Volume, Pan, Mix})
  {
    CHECK(
        Process::positionToLevel(
            level, Process::levelToPosition(level, Process::defaultLevel(level)))
        == Process::defaultLevel(level));
    // Nothing moves a value that is where it was
    Process::LevelDrag drag;
    drag.start(level, 10., 28., 0.3);
    CHECK(drag.move(13.) == 0.3);
    CHECK(drag.move(50.) > 0.3);
    CHECK(drag.move(-40.) < 0.3);
    CHECK(drag.move(7.) == 0.3);
    CHECK(drag.isBack(0.3f));
  }
}

TEST_CASE("The corners of a place are whole at every zoom", "[ui]")
{
  const double height = GENERATE(20., 60.);
  score::test::run_in_app([&](const score::GUIApplicationContext&) {
    const auto& style = Process::GridStyle::instance();
    for(double scale : {0.4, 0.5, 0.61, 0.75, 0.9, 1., 1.3, 2.})
      for(double at : {0., 0.25, 0.5, 0.8})
      {
        CAPTURE(height, scale, at);
        QImage img{(QSizeF{140., 90.} * scale).toSize(), QImage::Format_ARGB32};
        img.fill(Qt::black);
        const QRectF r{10., 10. + at, 100., height};
        {
          QPainter p{&img};
          p.scale(scale, scale);
          style.emptyPlace(p, r, Process::Place::Rest);
        }
        // Of each corner, a line along both sides
        const auto line = [&](QRectF in, bool across) {
          const auto a = in.topLeft() * scale, b = in.bottomRight() * scale;
          int longest = 0;
          for(int i = int(across ? a.y() : a.x()) - 1; i <= int(across ? b.y() : b.x()) + 1; i++)
          {
            int n = 0;
            for(int k = int(across ? a.x() : a.y()) - 1; k <= int(across ? b.x() : b.y()) + 1; k++)
            {
              const QPoint pt = across ? QPoint{k, i} : QPoint{i, k};
              n += img.rect().contains(pt) && qRed(img.pixel(pt)) > 0;
            }
            longest = std::max(longest, n);
          }
          return longest;
        };
        const double inset = height < 24. ? 2. : 4., size = 5.;
        for(double x : {r.left() + inset, r.right() - inset - size})
          for(double y : {r.top() + inset, r.bottom() - inset - size})
          {
            const QRectF corner{x, y, size, size};
            CHECK(line(corner, true) >= int(size * scale));
            CHECK(line(corner, false) >= int(size * scale));
          }
      }
  });
}

TEST_CASE("Steps drawn: what is selected has the one border", "[step][ui][selection]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    const auto blue = Process::GridStyle::instance().selection.rgb();
    const auto orange = accent().rgb();
    //! Of its edges, how many pixels are of the color
    const auto edges = [](const QImage& img, const QRectF& r, QRgb color) {
      int n = 0;
      for(int x = int(r.left()); x < int(r.right()); x++)
        for(int y : {int(r.top()), int(r.bottom()) - 1})
          n += img.pixel(x, y) == color;
      return n;
    };
    SECTION("effect sequencer")
    {
      using namespace score::test::effects;
      using Part = EffectSequencer::View::Part;
      auto doc = score::test::new_document(ctx);
      REQUIRE(doc);
      auto& m = make(*doc);
      for(int i : {0, 1})
        addLane(m, -1, laneGraphKey(), {}, doc->context());
      setPattern(m, doc->context(), pattern(m, {"1---1---", "--------"}, 8));
      EffectSequencer::View v{m, nullptr};
      v.setHeight(size.height());
      v.setWidth(size.width());
      const auto lane = [&](int i) {
        const auto cell = v.rect({Part::Step, i, 0});
        return QRectF{0., cell.y(), cell.x() - 4., cell.height()};
      };
      const int shown = v.selectedIndex();
      const int other = 1 - shown;
      // The one that the fields are about is not what is selected
      {
        const auto current = paint(v);
        CHECK(edges(current, lane(shown), blue) == 0);
        CHECK(edges(current, lane(other), blue) == 0);
        const int y = int(lane(shown).center().y());
        CHECK(current.pixel(1, y) != blue);
        CHECK(current.pixel(1, y) != orange);
        CHECK(current.pixel(5, y) != current.pixel(5, int(lane(other).center().y())));
      }
      m.graph(m.lanes()[shown])->selection.set(true);
      const auto img = paint(v);
      CHECK(edges(img, lane(shown), blue) > lane(shown).width() * 1.9);
      CHECK(edges(img, lane(other), blue) == 0);
      CHECK(img.pixel(1, int(lane(shown).center().y())) == blue);
      CHECK(img.pixel(1, int(lane(shown).center().y())) != orange);

      v.selectAll();
      const auto all = paint(v);
      for(int step : {0, 1, 7})
        for(int i : {0, 1})
        {
          CAPTURE(step, i);
          const auto r = v.rect({Part::Step, i, step});
          CHECK(edges(img, r, blue) == 0);
          CHECK(edges(all, r, blue) > r.width() * 1.7);
        }
    }
    SECTION("pattern sequencer")
    {
      PatternView v{8, {pattern_lane("1---1---", {}), pattern_lane("--------", {})}};
      int y = 0;
      while(v.view->headerLaneAt({2., double(y)}) != 0)
        y++;
      const auto img = paint(*v.view);
      CHECK(img.pixel(1, y + 5) != blue);
      CHECK(img.pixel(1, y + 5) != orange);
      CHECK(edges(img, QRectF{0., double(y), v.header - 4., 2.}, blue) == 0);
      v.view->setSelectedLanes({0});
      CHECK(paint(*v.view).pixel(1, y + 5) == blue);
      v.view->setSelectedLanes({});
      const auto row = [&](const QImage& i) {
        return edges(i, QRectF{v.header, double(y), size.width() - 2. - v.header, 2.}, blue);
      };
      CHECK(row(img) == 0);
      v.view->selectAll();
      CHECK(row(paint(*v.view)) > size.width() / 2);
    }
  });
}

TEST_CASE("Steps drawn: the name of a pattern is typed in its tab", "[step][ui][text]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    using namespace score::test::effects;
    using Part = EffectSequencer::View::Part;
    auto doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& m = make(*doc);
    addLane(m, -1, laneGraphKey(), {}, doc->context());
    auto patterns = m.patterns();
    patterns[0].name = "Verse";
    patterns.push_back(patterns[0]);
    patterns.back().name = "Chorus";
    m.setPatterns(patterns);
    QGraphicsScene scene;
    auto v = new EffectSequencer::View{m, nullptr};
    scene.addItem(v);
    v->setHeight(size.height());
    v->setWidth(size.width());
    const auto draw = [&] {
      QImage img{QSize{400, 44}, QImage::Format_ARGB32_Premultiplied};
      img.fill(Qt::black);
      QPainter p{&img};
      scene.render(&p, img.rect(), QRectF{0., 0., 200., 22.});
      return img;
    };
    const auto before = draw();
    const auto next = v->rect({Part::PatternTab, 1});
    std::optional<QString> done;
    v->editName({Part::PatternTab, 0}, "Verse", [&](const QString& t) { done = t; });
    Process::TextEditor* editor{};
    for(auto item : v->childItems())
      if(auto e = dynamic_cast<Process::TextEditor*>(item))
        editor = e;
    REQUIRE(editor);
    CHECK(editor->line().text() == "Verse");
    editor->line().setText("A longer name than this");
    // The tab has the room for it: nothing is over the next one
    const auto typed = v->rect({Part::PatternTab, 0});
    CHECK(typed.right() < v->rect({Part::PatternTab, 1}).left());
    CHECK(v->rect({Part::PatternTab, 1}).left() > next.left());
    CHECK(typed.contains(editor->place().center()));
    editor->finish(false);
    score::test::run_events_for(50);
    CHECK_FALSE(done);
    CHECK(v->rect({Part::PatternTab, 1}) == next);
    CHECK(draw() == before);
  });
}
