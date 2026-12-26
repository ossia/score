// The three readings of a table, painted offscreen as the layer and the node
// paint them, from a table like a sensor log: six numeric columns, a text
// column, a vec3 column and missing cells.

#include <Process/Monitoring/Paint.hpp>


#include <score/model/Skin.hpp>


#include <ossia/dataflow/exec_state_facade.hpp>
#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/token_request.hpp>
#include <ossia/dataflow/value_port.hpp>
#include <ossia/math/safe_math.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <QElapsedTimer>
#include <QImage>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLFramebufferObject>
#include <QOpenGLPaintDevice>
#include <QPainter>

#include <Dataset/DataView.hpp>
#include <Dataset/TableEdit.hpp>
#include <Dataset/Node.hpp>
#include <Dataset/Stream.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>

#include "SensorsTable.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>
#include <string>
#include <vector>

using namespace Dataset;
using namespace Dataset::test;
using Catch::Approx;
namespace M = Process::Monitoring;

namespace
{
constexpr int64_t flicksPerSecond = 705'600'000;

DataView view(TablePtr t)
{
  DataView v;
  DataView::Source src;
  src.table = std::move(t);
  for(int c = 0; c < 8; c++)
    src.columns.push_back(c);
  v.build(src);
  return v;
}

struct Render
{
  QSize size{1200, 420};
  DataView::Options options;
  DataView::TimeMap map;
  DataView::Emit em{};
  std::vector<double> grid;
  DataView::Playhead playhead;

  //! The whole data across the width, a grid tick every `step` pixels
  Render(const DataView& v, QSize s, ViewMode mode, double step = 40.)
      : size{s}
  {
    options.mode = mode;
    map.pxPerNs = double(s.width()) / double(v.dataNs());
    for(double x = -step; x <= s.width() + step; x += step)
      grid.push_back(x);
  }

  QRectF bounds() const { return QRectF{QPointF{}, QSizeF{size}}; }
  DataView::Layout layout(const DataView& v) const { return v.layout(bounds(), options); }

  QImage operator()(const DataView& v) const
  {
    QImage img{size, QImage::Format_ARGB32_Premultiplied};
    img.fill(Qt::transparent);
    QPainter p{&img};
    v.paint(p, bounds(), bounds(), options, map, em, grid, playhead);
    p.end();
    if(const auto dir = qEnvironmentVariable("DATASET_VIEW_SHOTS"); !dir.isEmpty())
    {
      static int n = 0;
      img.save(QStringLiteral("%1/dataview_%2.png").arg(dir).arg(n++));
    }
    return img;
  }
};

bool closeTo(QRgb a, QColor b, int tol = 30)
{
  return qAlpha(a) > 128 && std::abs(qRed(a) - b.red()) <= tol
         && std::abs(qGreen(a) - b.green()) <= tol && std::abs(qBlue(a) - b.blue()) <= tol;
}

int count(const QImage& img, QRect r, QColor c, int tol = 30)
{
  r &= img.rect();
  int n = 0;
  for(int y = r.top(); y <= r.bottom(); y++)
    for(int x = r.left(); x <= r.right(); x++)
      n += closeTo(img.pixel(x, y), c, tol);
  return n;
}

//! Rows of `r` with a pixel near `c`
std::pair<int, int> extent(const QImage& img, QRect r, QColor c)
{
  r &= img.rect();
  int top = -1, bottom = -1;
  for(int y = r.top(); y <= r.bottom(); y++)
    for(int x = r.left(); x <= r.right(); x++)
      if(closeTo(img.pixel(x, y), c))
      {
        if(top < 0)
          top = y;
        bottom = y;
        break;
      }
  return {top, bottom};
}

//! What a node emits for its outlet `outlet` when the transport is put at
//! `date` flicks of a parent lasting `parent`: nothing, or one value.
std::optional<float> emitted(
    const TablePtr& t, Interpolation interp, MissingPolicy missing, int outlet,
    int64_t date, int64_t parent)
{
  std::vector<NodeOutput> outs;
  for(int c = 0; c < std::ssize(t->columns); c++)
    outs.push_back({NodeOutput::Column, c});
  NodeParams params;
  params.interpolation = interp;
  params.missing = missing;
  dataset_node n{t, outs, Timing::FollowsParent, RowRange{}, params, 1.f, false, 512};
  ossia::execution_state st;
  st.sampleRate = 48000;
  st.bufferSize = 512;
  st.modelToSamplesRatio = 48000. / double(flicksPerSecond);
  st.samplesToModelRatio = double(flicksPerSecond) / 48000.;
  // No time passes: a jump, the values at that date
  const ossia::token_request tick{
      ossia::time_value{date}, ossia::time_value{date}, ossia::time_value{parent},
      ossia::time_value{0},    1.,                     ossia::time_signature{4, 4},
      120.};
  static_cast<ossia::graph_node&>(n).run(tick, ossia::exec_state_facade{&st});
  const auto& d = n.root_outputs()[outlet]->target<ossia::value_port>()->get_data();
  if(d.empty())
    return std::nullopt;
  return ossia::convert<float>(d.back().value);
}
}

TEST_CASE("Dataset view: Curves, a lane per column", "[dataset][view]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    auto table = sensors(5000);
    REQUIRE(table->columns[7].storage == Storage::Numeric);
    REQUIRE(table->columns[7].width == 3);
    REQUIRE(table->columns[6].storage == Storage::Generic);
    const DataView v = view(table);
    REQUIRE(v.laneCount() == 8);

    Render r{v, QSize{1200, 420}, ViewMode::Curves};
    const auto l = r.layout(v);
    REQUIRE(l.shown == ViewMode::Curves);
    CHECK(!l.collapsed);
    REQUIRE(l.lanes.size() == 8);
    for(const auto& lane : l.lanes)
      CHECK(lane.rect.height() >= DataView::minLaneHeight);

    const QImage img = r(v);

    SECTION("the vec3 column: three sub-lanes, each on its own scale")
    {
      CHECK(v.components(7) == 3);
      REQUIRE(l.lanes[7].sub.size() == 3);
      for(int k = 0; k < 3; k++)
      {
        INFO("component " << k);
        const QRectF sub = l.lanes[7].sub[k];
        CHECK(sub.height() >= DataView::minSubLaneHeight);
        // Right of the labels: y, of 0.2 around 0, and z, of 0.1 around
        // 9.8, each fill most of their height
        const auto [t, b] = extent(
            img, QRect{QPoint{600, int(sub.top())}, QPoint{1150, int(sub.bottom()) - 1}},
            v.color(7, k));
        REQUIRE(t >= 0);
        CHECK(b - t >= 0.6 * (sub.height() - 16.));
        CHECK(t >= sub.top());
        CHECK(b < sub.bottom());
      }
    }

    SECTION("the names are on opaque labels that no trace crosses")
    {
      // The same table mirrored: other traces, the same labels
      const DataView mirrored = view(sensors(5000, -1.f));
      const QImage other = r(mirrored);
      for(std::size_t lane = 0; lane < 8; lane++)
      {
        INFO("lane " << lane);
        const QRect pill = v.nameRect(l, lane, r.bounds()).toAlignedRect().adjusted(2, 1, -2, -1);
        REQUIRE(pill.width() > 10);
        REQUIRE(pill == mirrored.nameRect(r.layout(mirrored), lane, r.bounds()).toAlignedRect().adjusted(2, 1, -2, -1));
        CHECK(img.copy(pill) == other.copy(pill));
      }
      // The fast x of accel does run at the height of its label, right of it
      const QRectF pill = v.nameRect(l, 7, r.bounds());
      CHECK(
          count(
              img, QRect{QPoint{int(pill.right()) + 40, int(pill.top())},
                         QPoint{int(pill.right()) + 120, int(pill.bottom())}},
              v.color(7, 0))
          > 0);
    }

    SECTION("the text column: a block per run of equal values")
    {
      // 5000 rows, a state every 400 rows
      const std::size_t runs = (5000 + stateRun - 1) / stateRun;
      CHECK(v.runCount(6) == runs);
      // Along a line through the blocks, above their text: the colour of
      // their value, which changes once per run, each value its own colour
      const int y = int(l.lanes[6].rect.top() + 2. + 12. + 3.);
      std::size_t changes = 0;
      QRgb last = 0;
      std::vector<QRgb> colours;
      for(int x = 0; x < 1200; x++)
      {
        const QRgb px = img.pixel(x, y);
        // The pixel between two runs
        if(qAlpha(px) != 255)
          continue;
        if(last != 0 && px != last)
          changes++;
        last = px;
        if(std::find(colours.begin(), colours.end(), px) == colours.end())
          colours.push_back(px);
      }
      CHECK(changes + 1 == runs);
      CHECK(colours.size() == 3);
    }

    SECTION("missing cells: counted, and a hatched gap where the trace stops")
    {
      CHECK(v.missingCount(0) == 0);
      CHECK(v.missingCount(1) == humidityGap1 - humidityGap0);
      CHECK(v.missingCount(5) == 10);
      CHECK(v.missingCount(6) == 0);
      // In the middle of the gap no humidity is drawn
      const double ns = double(humidityGap0 + humidityGap1) / 2. * 9e6;
      const int x = int(ns * r.map.pxPerNs);
      const QRectF lane = l.lanes[1].rect;
      CHECK(count(img, QRect{QPoint{x - 1, int(lane.top()) + 16}, QPoint{x + 1, int(lane.bottom()) - 2}}, v.color(1)) == 0);
      // Next to it, it is
      const int before = int(double(humidityGap0 - 60) * 9e6 * r.map.pxPerNs);
      CHECK(count(img, QRect{QPoint{before - 3, int(lane.top())}, QPoint{before + 3, int(lane.bottom())}}, v.color(1)) > 0);
      // The hatching: light pixels that are no trace, in the gap
      int hatch = 0;
      for(int yy = int(lane.top()) + 16; yy < int(lane.bottom()) - 2; yy++)
        hatch += qAlpha(img.pixel(x, yy)) > 0;
      CHECK(hatch > 2);
    }
  });
}

namespace
{
//! Hue in degrees, -1 for a grey
double hueOf(QRgb c)
{
  return QColor::fromRgb(c).hsvHueF() * 360.;
}
double hueDistance(double a, double b)
{
  const double d = std::abs(a - b);
  return std::min(d, 360. - d);
}
//! Opaque pixels of `r`, and the x extent of those whose alpha is past `alpha`
struct Ink
{
  int left{-1}, right{-1}, n{};
};
Ink ink(const QImage& img, QRect r, int alpha = 150)
{
  r &= img.rect();
  Ink k;
  for(int y = r.top(); y <= r.bottom(); y++)
    for(int x = r.left(); x <= r.right(); x++)
      if(qAlpha(img.pixel(x, y)) > alpha)
      {
        k.n++;
        k.left = k.left < 0 ? x : std::min(k.left, x);
        k.right = std::max(k.right, x);
      }
  return k;
}
}

TEST_CASE("Dataset view: Curves, the names left and the ticks right of what is shown", "[dataset][view]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    auto table = sensors(5000);
    const DataView v = view(table);
    for(QRectF vis : {QRectF{}, QRectF{300., 0., 600., 420.}})
    {
      INFO("visible " << vis.left() << " " << vis.width());
      Render r{v, QSize{1200, 420}, ViewMode::Curves};
      r.options.visible = vis;
      const auto l = r.layout(v);
      REQUIRE(l.shown == ViewMode::Curves);
      const double left = vis.isEmpty() ? 0. : vis.left();
      const double right = vis.isEmpty() ? 1200. : vis.right();
      CHECK(l.visible.left() == left);
      CHECK(l.visible.right() == right);
      const QImage img = r(v);

      // The data in the first pixels only: right of them, labels and ticks
      Render tiny = r;
      tiny.map.pxPerNs = 6. / double(v.dataNs());
      const QImage names = tiny(v);
      for(std::size_t lane = 0; lane < 8; lane++)
      {
        INFO("lane " << lane);
        const QRectF box = l.lanes[lane].rect;
        const QRectF name = v.nameRect(l, lane, r.bounds());
        CHECK(name.left() == left + 3.);
        CHECK(ink(names, name.toAlignedRect().adjusted(1, 1, -1, -1), 0).n > 20);
        // Nothing floats right of the names, as the max did
        CHECK(
            ink(names, QRect{QPoint{int(name.right()) + 70, int(box.top())}, QPoint{int(right) - 1, int(box.top()) + 12}}, 0).n
            == 0);
        if(lane == 6)
          continue;
        // The ticks: at the right of what is shown, the max at the top of
        // the lane, in the colour of text where traces have theirs
        int n = 0, rightmost = -1;
        for(int y = int(box.top()); y < int(box.top()) + 12; y++)
          for(int x = int(right) - 80; x < std::min(1200, int(right) + 20); x++)
            if(closeTo(img.pixel(x, y), M::textColor(), 35))
            {
              n++;
              rightmost = std::max(rightmost, x);
            }
        CHECK(n > 4);
        CHECK(rightmost <= int(right) - 2);
        CHECK(rightmost >= int(right) - 8);
        if(!vis.isEmpty())
          CHECK(ink(names, QRect{QPoint{int(right) + 1, int(box.top())}, QPoint{1199, int(box.bottom())}}, 0).n == 0);
      }
    }
  });
}

TEST_CASE("Dataset view: a run's label starts where the run is on screen", "[dataset][view]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    const DataView v = view(sensors(5000));
    Render r{v, QSize{1200, 420}, ViewMode::Curves};
    // The run under x = 300 started before it
    r.options.visible = QRectF{300., 0., 600., 420.};
    const auto l = r.layout(v);
    const QRectF lane = l.lanes[6].rect;
    const double runPx = double(stateRun) * 9e6 * r.map.pxPerNs;
    const int k = int(300. / runPx);
    REQUIRE(k * runPx < 290.);
    REQUIRE((k + 1) * runPx > 340.);
    const QImage img = r(v);
    // Its text, which is not the colour of the run
    const int y0 = int(lane.top() + 16.), y1 = int(lane.bottom() - 3.);
    const QRgb bg = img.pixel(int((k + 1) * runPx) - 3, y0);
    int first = -1;
    for(int x = int(k * runPx) + 1; x < int((k + 1) * runPx) - 2 && first < 0; x++)
      for(int y = y0; y <= y1; y++)
      {
        const QRgb px = img.pixel(x, y);
        if(std::abs(qRed(px) - qRed(bg)) + std::abs(qGreen(px) - qGreen(bg)) > 60)
        {
          first = x;
          break;
        }
      }
    CHECK(first >= 302);
    CHECK(first <= 308);
  });
}

TEST_CASE("Dataset view: each value of a text column has a colour far from the others", "[dataset][view]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    // The palette: halves the gaps
    for(int n : {2, 3, 4, 8})
    {
      double least = 360.;
      for(int a = 0; a < n; a++)
        for(int b = a + 1; b < n; b++)
          least = std::min(
              least, hueDistance(
                         DataView::categoryColor(a).hsvHueF() * 360.,
                         DataView::categoryColor(b).hsvHueF() * 360.));
      INFO(n << " values");
      CHECK(least >= (n <= 2 ? 179. : n <= 4 ? 89. : 44.));
    }

    // In Strip: idle, walking and running, each one colour, far apart
    const DataView v = view(sensors(5000));
    Render r{v, QSize{1200, 420}, ViewMode::Strip, 20.};
    const auto l = r.layout(v);
    const QRectF row = l.lanes[6].sub[0];
    const QImage img = r(v);
    // The cells as painted: the grid's ticks, every other one when closer
    // than a text
    std::vector<double> edges;
    v.stripEdges(0., r.grid, edges);
    std::vector<DataView::Cell> cells;
    v.stripCells(6, 0, 0., edges, r.map, r.em, false, cells);
    std::vector<std::pair<QString, QRgb>> seen;
    for(const auto& c : cells)
    {
      if(c.text.isEmpty() || c.x0 < 200. || c.x1 > 1199.)
        continue;
      CHECK(c.category >= 0);
      const QRgb px = img.pixel(int(c.x0) + 2, int(row.top()) + 1);
      auto it = std::find_if(seen.begin(), seen.end(), [&](auto& e) { return e.first == c.text; });
      if(it == seen.end())
        seen.emplace_back(c.text, px);
      else
        CHECK(it->second == px);
    }
    REQUIRE(seen.size() == 3);
    double least = 360.;
    for(std::size_t a = 0; a < seen.size(); a++)
      for(std::size_t b = a + 1; b < seen.size(); b++)
        least = std::min(least, hueDistance(hueOf(seen[a].second), hueOf(seen[b].second)));
    CHECK(least >= 85.);
  });
}

TEST_CASE("Dataset view: Strip keeps its first cell readable next to the names", "[dataset][view]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    const DataView v = view(sensors(5000));
    for(QRectF vis : {QRectF{}, QRectF{300., 0., 700., 420.}})
    {
      INFO("visible " << vis.left());
      Render r{v, QSize{1200, 420}, ViewMode::Strip, 150.};
      // Zoomed in past the threshold where Strip shows text: a text-wide cell
      // holds fewer than maxRowsPerTextCell rows
      r.map.pxPerNs *= 4.;
      REQUIRE(v.stripShowsText(r.map));
      r.options.visible = vis;
      const auto l = r.layout(v);
      const double gutter = v.labelGutter(l);
      REQUIRE(gutter > 30.);
      // Long enough for "temperature"
      CHECK(gutter < 120.);
      const QImage img = r(v);
      std::vector<DataView::Cell> cells;
      v.stripCells(0, 0, 0., r.grid, r.map, r.em, false, cells);
      // The cell the names are over
      const double left = l.visible.left();
      auto first = std::find_if(cells.begin(), cells.end(), [&](const auto& c) {
        return c.x0 <= left && c.x1 > left + gutter + 30.;
      });
      REQUIRE(first != cells.end());
      REQUIRE(first->valid);
      const QRectF row = l.lanes[0].sub[0];
      // Its value, right of the names, in a colour other than the cell's
      const QRgb bg = img.pixel(int(first->x1) - 2, int(row.top()) + 2);
      int text = 0;
      for(int x = int(left + gutter) + 1; x < int(first->x1) - 1; x++)
        for(int y = int(row.center().y()) - 3; y <= int(row.center().y()) + 3; y++)
        {
          const QRgb px = img.pixel(x, y);
          text += std::abs(qRed(px) - qRed(bg)) + std::abs(qGreen(px) - qGreen(bg))
                      + std::abs(qBlue(px) - qBlue(bg))
                  > 120;
        }
      CHECK(text > 8);
      // The name, whole, in the column of names
      const QRectF name = v.nameRect(l, 0, r.bounds());
      CHECK(name.left() == left + 3.);
      CHECK(name.right() <= left + gutter);
    }
  });
}

TEST_CASE("Dataset view: Rows, each header over its column's values", "[dataset][view]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    const DataView v = view(sensors(5000));
    for(QRectF vis : {QRectF{}, QRectF{500., 0., 900., 400.}})
    {
      INFO("visible " << vis.left());
      Render r{v, QSize{1600, 400}, ViewMode::Rows};
      r.options.visible = vis;
      const auto l = r.layout(v);
      // The table is where the timeline is shown
      REQUIRE(!l.columns.empty());
      CHECK(l.columns.front().rect.left() > l.visible.left());
      CHECK(l.visible.left() == (vis.isEmpty() ? 0. : 500.));
      CHECK(l.columns.back().rect.right() <= l.visible.right() + 1.);
      const QImage img = r(v);
      const double y0 = l.body.top();
      for(const auto& col : l.columns)
      {
        INFO("column " << col.lane << "." << col.component);
        const QRect c = col.rect.toAlignedRect();
        const auto head = ink(img, QRect{QPoint{c.left() + 1, int(y0) + 1}, QPoint{c.right() - 1, int(y0 + DataView::rowHeight) - 2}});
        const auto cells = ink(img, QRect{QPoint{c.left() + 1, int(y0 + DataView::rowHeight) + 1}, QPoint{c.right() - 1, int(y0 + 4 * DataView::rowHeight)}});
        REQUIRE(head.n > 0);
        REQUIRE(cells.n > 0);
        if(col.lane == 6)
          CHECK(std::abs(head.left - cells.left) <= 2); // text: from the left
        else
          CHECK(std::abs(head.right - cells.right) <= 2); // numbers: from the right
        CHECK(head.left >= c.left());
        CHECK(head.right <= c.right());
      }
    }
  });
}

TEST_CASE("Dataset view: Curves too low for its lanes shows Strip", "[dataset][view]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    const DataView v = view(sensors(2000));
    // The minimum heights: 28 px per lane, 20 per float of the vec3
    const double needed = 7 * DataView::minLaneHeight + 3 * DataView::minSubLaneHeight
                          + DataView::headerHeight;
    {
      Render r{v, QSize{800, int(needed) + 1}, ViewMode::Curves};
      CHECK(r.layout(v).shown == ViewMode::Curves);
    }
    {
      Render r{v, QSize{800, int(needed) - 2}, ViewMode::Curves};
      const auto l = r.layout(v);
      CHECK(l.shown == ViewMode::Strip);
      CHECK(l.collapsed);
      // Said by the mode switch's tooltip, not by a line in the header
      CHECK(v.status(r.options, l.collapsed).isEmpty());
      // A row per float
      CHECK(l.lanes[7].sub.size() == 3);
      const QImage img = r(v);
      // Heat cells across the rows of the first column
      const QRectF row = l.lanes[0].sub[0];
      int coloured = 0;
      for(int x = 200; x < 780; x += 10)
        coloured += qAlpha(img.pixel(x, int(row.center().y()))) == 255;
      CHECK(coloured > 50);
    }
    {
      // Strip asked for: not a collapse
      Render r{v, QSize{800, 100}, ViewMode::Strip};
      CHECK(r.layout(v).shown == ViewMode::Strip);
      CHECK(!r.layout(v).collapsed);
    }
  });
}

TEST_CASE("Dataset view: Strip shows what the outlets emit at each tick", "[dataset][view]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    // Few rows, many cells: cells between rows
    auto table = sensors(60);
    const DataView v = view(table);
    Render r{v, QSize{1200, 300}, ViewMode::Strip, 7.};
    const int64_t parent = 10 * flicksPerSecond;

    for(auto interp : {Interpolation::Step, Interpolation::Linear})
    {
      INFO("interpolation " << int(interp));
      r.em.interpolation = interp;
      std::vector<DataView::Cell> cells;
      v.stripCells(0, 0, 0., r.grid, r.map, r.em, false, cells);
      REQUIRE(cells.size() == r.grid.size() - 1);
      int checked = 0, between = 0;
      for(const auto& c : cells)
      {
        if(c.x0 < 0. || c.x0 > 1200.)
        {
          CHECK((c.x0 >= 0. || !c.valid));
          continue;
        }
        // The node at the date of the tick
        const int64_t date = std::llround(c.x0 / 1200. * double(parent));
        const auto out = emitted(table, interp, MissingPolicy::Hold, 0, date, parent);
        REQUIRE(c.valid == out.has_value());
        if(!out)
          continue;
        CHECK(c.value == Approx(*out).epsilon(1e-5));
        checked++;
        // Between two rows, linear is not the row before
        const float row = table->numeric(0, c.row)[0];
        between += c.value != row;
      }
      CHECK(checked > 100);
      if(interp == Interpolation::Step)
        CHECK(between == 0);
      else
        CHECK(between > 50);
    }

    SECTION("missing cells under each policy")
    {
      auto t = sensors(2000);
      const DataView mv = view(t);
      Render mr{mv, QSize{2000, 300}, ViewMode::Strip, 2.};
      const int64_t p = 18 * flicksPerSecond;
      for(auto policy : {MissingPolicy::Hold, MissingPolicy::Skip, MissingPolicy::Interpolate})
      {
        INFO("policy " << int(policy));
        mr.em.missing = policy;
        std::vector<DataView::Cell> cells;
        mv.stripCells(1, 0, 0., mr.grid, mr.map, mr.em, false, cells);
        int inGap = 0;
        for(const auto& c : cells)
        {
          if(c.ns < 0.)
            continue;
          const int64_t row = std::llround(std::floor(c.ns / 9e6));
          if(row < humidityGap0 || row >= humidityGap1)
            continue;
          inGap++;
          const int64_t date = std::llround(c.x0 / 2000. * double(p));
          const auto out = emitted(t, Interpolation::Step, policy, 1, date, p);
          CHECK(c.valid == out.has_value());
          if(out && c.valid)
            CHECK(c.value == Approx(*out).epsilon(1e-5));
        }
        CHECK(inGap > 10);
      }
    }

    SECTION("changes since the cell before")
    {
      std::vector<DataView::Cell> values, deltas;
      // The fast x of accel
      v.stripCells(7, 0, 0., r.grid, r.map, r.em, false, values);
      v.stripCells(7, 0, 0., r.grid, r.map, r.em, true, deltas);
      REQUIRE(values.size() == deltas.size());
      int n = 0, up = 0, down = 0;
      for(std::size_t i = 1; i < values.size(); i++)
      {
        if(!values[i].valid || !values[i - 1].valid)
        {
          CHECK(!deltas[i].hasDelta);
          continue;
        }
        REQUIRE(deltas[i].hasDelta);
        CHECK(deltas[i].delta == values[i].value - values[i - 1].value);
        up += deltas[i].delta > 0.f;
        down += deltas[i].delta < 0.f;
        n++;
      }
      CHECK(n > 100);
      CHECK(up > 0);
      CHECK(down > 0);

      // Drawn tinted by their sign: green up, red down
      r.options.delta = true;
      r.em.interpolation = Interpolation::Linear;
      v.stripCells(7, 0, 0., r.grid, r.map, r.em, true, deltas);
      const QImage img = r(v);
      const QRectF row = r.layout(v).lanes[7].sub[0];
      int green = 0, red = 0;
      for(const auto& c : deltas)
      {
        if(!c.hasDelta || c.x0 < 80. || c.x1 > 1200. || c.delta == 0.f)
          continue;
        const QRgb px = img.pixel(int(c.x0) + 1, int(row.bottom()) - 2);
        if(c.delta > 0.f)
          green += qGreen(px) > qRed(px);
        else
          red += qRed(px) > qGreen(px);
      }
      CHECK(green > 10);
      CHECK(red > 10);
    }
  });
}

TEST_CASE("Dataset view: Rows follows the rows played", "[dataset][view]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    const DataView v = view(sensors(5000));
    Render r{v, QSize{900, 400}, ViewMode::Rows};
    r.playhead = {.row = 2000, .groupFirst = 1990, .groupLast = 2000, .lastRow = 2000};
    const auto l = r.layout(v);
    REQUIRE(l.shown == ViewMode::Rows);
    // A column per float, the text one too
    CHECK(l.columns.size() == 6 + 1 + 3);
    // The row playing starts on the "now" line, at a third of the table
    const auto [top, shown] = v.rowsShown(l, r.playhead);
    const double y0 = l.body.top() + DataView::rowHeight;
    CHECK(y0 + double(2000 - top) * DataView::rowHeight == Approx(l.nowY).margin(DataView::rowHeight));
    CHECK(l.nowY - l.body.top() == Approx((l.body.height() - DataView::rowHeight) / 3. + DataView::rowHeight));

    const QImage img = r(v);
    // The rows of the tick are marked, and only they
    const QColor mark = score::Skin::instance().Base4.main.brush.color();
    int first = -1, last = -1, marked = 0;
    const int x = int(l.body.left());
    for(int y = int(y0); y < int(l.body.bottom()); y++)
      if(closeTo(img.pixel(x, y), mark, 40))
      {
        if(first < 0)
          first = y;
        last = y;
        marked++;
      }
    // Row 1990 is above the table: the group starts at its top
    const double g0 = std::max(y0, y0 + double(1990 - top) * DataView::rowHeight);
    const double g1 = y0 + double(2001 - top) * DataView::rowHeight;
    CHECK(std::abs(first - g0) <= 1.);
    CHECK(std::abs(last + 1 - g1) <= 1.);
    CHECK(marked >= int(g1 - g0) - 2);

    // An inline bar behind each number: wider for larger values
    {
      const auto& col = l.columns[3]; // light
      const QColor bar = v.color(3);
      const int y = int(y0 + double(2000 - top) * DataView::rowHeight + 6.);
      int w = 0;
      for(int xx = int(col.rect.left()); xx < int(col.rect.right()); xx++)
        w += qAlpha(img.pixel(xx, y)) > 0;
      CHECK(w > 2);
    }

    // Stopped: it stays on the last row played
    r.playhead = {.lastRow = 3000};
    CHECK(v.rowsShown(l, r.playhead).first == top + 1000);
  });
}

// NASA's table of exoplanets: 704 columns, most cells missing. In Strip a
// column has less than a pixel: what is painted is bounded by the pixels,
// not by the columns, each of whose missing cells looks back for a value.
TEST_CASE("Dataset view: Strip of hundreds of columns costs its pixels", "[dataset][view][perf]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    const auto wide = [](int columns) {
      TableBuilder b{std::size_t(columns)};
      for(int c = 0; c < columns; c++)
        b.setName(c, "c" + std::to_string(c));
      constexpr int rows = 6000;
      for(int r = 0; r < rows; r++)
      {
        b.time(int64_t(r) * 1'000'000);
        for(int c = 0; c < columns; c++)
        {
          // A value at the start, then nothing: held, looked back for
          if(r == 0)
            b.number(c, c, false);
          else
            b.missing(c);
        }
        b.endRow();
      }
      DataView v;
      DataView::Source src;
      src.table = b.finalize();
      for(int c = 0; c < columns; c++)
        src.columns.push_back(c);
      v.build(src);
      return v;
    };
    const auto paintMs = [](const DataView& v, QImage& img) {
      Render r{v, QSize{1200, 220}, ViewMode::Strip, 12.};
      std::vector<double> ms;
      for(int k = 0; k < 3; k++)
      {
        QElapsedTimer t;
        t.start();
        img = r(v);
        ms.push_back(t.nsecsElapsed() / 1e6);
      }
      std::sort(ms.begin(), ms.end());
      return ms[1];
    };
    // Both more columns than the 200 lines of pixels of the body
    QImage few, many;
    const double a = paintMs(wide(200), few);
    const double b = paintMs(wide(800), many);
    std::printf("dataset view strip, 200 columns: %.2f ms, 800 columns: %.2f ms\n", a, b);
    std::fflush(stdout);
    // Four times the columns in the same pixels: not four times the work
    CHECK(b < 2. * a);
    // Each missing cell does not look back thousands of rows again
    CHECK(a < 1500.);

    // Every line of pixels of the body still has its colours
    const auto l = Render{wide(2), QSize{1200, 220}, ViewMode::Strip}.layout(wide(2));
    int empty = 0;
    for(int y = int(l.body.top()) + 1; y < int(l.body.bottom()) - 1; y++)
      empty += qAlpha(many.pixel(1000, y)) == 0;
    CHECK(empty == 0);
  });
}

// A change of outlets rebuilds the view of the same cells: with the yellow
// taxis of June 2025 (4.3 million rows), a GPU outlet added held the GUI for
// 18 s while all of it was prepared again.
TEST_CASE("Dataset view: built again from the same cells, it prepares nothing again", "[dataset][view][perf]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    auto t = sensors(1'000'000);
    DataView::Source src;
    src.table = t;
    for(int c = 0; c < 8; c++)
      src.columns.push_back(c);
    DataView v;
    QElapsedTimer first;
    first.start();
    v.build(src);
    const double a = first.nsecsElapsed() / 1e6;
    QElapsedTimer again;
    again.start();
    v.build(src);
    const double b = again.nsecsElapsed() / 1e6;
    std::printf("dataset view build 1M rows: %.1f ms, again: %.1f ms\n", a, b);
    std::fflush(stdout);
    CHECK(b < a / 4.);
    CHECK(v.laneCount() == 8);
  });
}

// The 357,704 rows of PhysioNet's accelerometer read with another delimiter:
// a column of text, a value per row. A run narrower than a pixel is not
// drawn, nor labelled, after the run drawn in that pixel.
TEST_CASE("Dataset view: runs of text in a pixel cost a pixel", "[dataset][view][perf]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    const auto texts = [](int rows) {
      TableBuilder b{1};
      b.setName(0, "text");
      for(int r = 0; r < rows; r++)
      {
        b.time(int64_t(r) * 1'000'000);
        // Each a value of its own, as "-3,-62,12": no category of them
        b.text(0, std::to_string(r % 97) + "," + std::to_string(r));
        b.endRow();
      }
      DataView v;
      DataView::Source src;
      src.table = b.finalize();
      src.columns = {0};
      v.build(src);
      return v;
    };
    const auto paintMs = [](const DataView& v) {
      Render r{v, QSize{1600, 200}, ViewMode::Curves};
      std::vector<double> ms;
      for(int k = 0; k < 3; k++)
      {
        QElapsedTimer t;
        t.start();
        (void)r(v);
        ms.push_back(t.nsecsElapsed() / 1e6);
      }
      std::sort(ms.begin(), ms.end());
      return ms[1];
    };
    const DataView few = texts(10'000), many = texts(300'000);
    REQUIRE(few.runCount(0) == 10'000);
    REQUIRE(many.runCount(0) == 300'000);
    const double a = paintMs(few), b = paintMs(many);
    std::printf("dataset view runs, 10k: %.2f ms, 300k: %.2f ms\n", a, b);
    std::fflush(stdout);
    // Thirty times the runs in the same pixels
    CHECK(b < 5. * a + 50.);
  });
}

TEST_CASE("Dataset view: a million rows paint within a frame", "[dataset][view][perf]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    QElapsedTimer build;
    build.start();
    const DataView v = view(sensors(1'000'000));
    std::printf("dataset view build 1M rows x 8 columns: %.1f ms\n", build.nsecsElapsed() / 1e6);
    for(auto mode : {ViewMode::Curves, ViewMode::Strip, ViewMode::Rows})
    {
      Render r{v, QSize{1600, 600}, mode, 12.};
      REQUIRE(r.layout(v).shown == mode);
      std::vector<double> ms;
      for(int k = 0; k < 5; k++)
      {
        QElapsedTimer t;
        t.start();
        const QImage img = r(v);
        ms.push_back(t.nsecsElapsed() / 1e6);
        CHECK(qAlpha(img.pixel(800, 300)) >= 0);
      }
      std::sort(ms.begin(), ms.end());
      std::printf("dataset view paint 1M rows, mode %d, 1600x600: %.2f ms\n", int(mode), ms[2]);
      std::fflush(stdout);
      // Generous for unoptimized and sanitized builds
      CHECK(ms[2] < 250.);
    }
  });
}

TEST_CASE(
    "Dataset view: the views of a table share what they draw, an edit rebuilds its column",
    "[dataset][view][perf]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    const int64_t rows = 1'000'000;
    const TablePtr t = sensors(rows);
    const auto ms = [](QElapsedTimer& timer) { return timer.nsecsElapsed() / 1e6; };
    QElapsedTimer timer;

    // The layer, the node and the editor of one process
    timer.start();
    const DataView a = view(t);
    const double first = ms(timer);
    timer.restart();
    const DataView b = view(t);
    const double second = ms(timer);
    std::printf(
        "dataset view: a first view of 1M rows %.1f ms, a second one %.1f ms\n", first,
        second);
    std::fflush(stdout);
    REQUIRE(a.laneCount() == b.laneCount());
    CHECK(&a.pointTimes() == &b.pointTimes());
    for(std::size_t l = 0; l < a.laneCount(); l++)
      for(int k = 0; k < a.components(l); k++)
      {
        INFO("lane " << l << " component " << k);
        CHECK(a.series(l, k) == b.series(l, k));
      }
    CHECK(second < first / 2.);

    // A cell of humidity edited: its series only is made again, in each view
    const int columns[]{1};
    auto cells = cellsOf(*t, 500, 1, columns);
    cells.columns[0].floats[0] = 1234.f;
    const TablePtr edited = withCells(*t, cells);
    REQUIRE(edited);
    timer.restart();
    const DataView c = view(edited);
    const double rebuilt = ms(timer);
    const DataView d = view(edited);
    std::printf("dataset view: rebuilt after a cell edit %.1f ms\n", rebuilt);
    std::fflush(stdout);
    for(std::size_t l = 0; l < c.laneCount(); l++)
      for(int k = 0; k < c.components(l); k++)
      {
        INFO("lane " << l << " component " << k);
        CHECK(c.series(l, k) == d.series(l, k));
        if(l == 1)
          CHECK(c.series(l, k) != a.series(l, k));
        else
          CHECK(c.series(l, k) == a.series(l, k));
      }
    CHECK(c.series(1, 0)->pyramid.value(500) == 1234.f);
    CHECK(a.series(1, 0)->pyramid.value(500) == t->numeric(1, 500)[0]);
    CHECK(c.series(1, 0)->hi == 1234.f);
    CHECK(rebuilt < first / 2.);
  });
}

TEST_CASE("Dataset view: a group of columns is one lane, a sub-lane each", "[dataset][view][groups]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    TableBuilder b{4};
    b.setName(0, "pos_x");
    b.setName(1, "label");
    b.setName(2, "pos_y");
    b.setName(3, "pos_z");
    b.setUnit(3, "m");
    for(int r = 0; r < 10; r++)
    {
      b.time(r * 100'000'000);
      b.number(0, r, false);
      b.text(1, r % 2 ? "odd" : "even");
      if(r == 4)
        b.missing(2);
      else
        b.number(2, 10 + r, false);
      b.number(3, 100 + r, false);
      b.endRow();
    }
    DataView v;
    DataView::Source src;
    src.table = b.finalize();
    src.columns = {0, 1, 2, 3};
    src.groups.push_back({{0, 2, 3}, QStringLiteral("pos"), QStringLiteral("Position (x y z)")});
    v.build(src);

    // At its first column; the others are not lanes
    REQUIRE(v.laneCount() == 2);
    CHECK(v.column(0) == 0);
    CHECK(v.components(0) == 3);
    CHECK(v.column(1) == 1);
    // The row missing a part is missing for the vector
    CHECK(v.missingCount(0) == 1);

    // Each sub-lane plays its column, as Strip shows it
    Render rd{v, {1000, 300}, ViewMode::Strip, 100.};
    std::vector<DataView::Cell> cells;
    v.stripCells(0, 2, 0., rd.grid, rd.map, rd.em, false, cells);
    const auto at = [&](int64_t row) {
      for(const auto& c : cells)
        if(c.valid && c.row == row)
          return std::optional<float>{c.value};
      return std::optional<float>{};
    };
    REQUIRE(at(3));
    CHECK(*at(3) == 103.f);
    v.stripCells(0, 1, 0., rd.grid, rd.map, rd.em, false, cells);
    REQUIRE(at(3));
    CHECK(*at(3) == 13.f);

    // The tooltip names the part by the column, less the group's name
    Render rows{v, {1000, 300}, ViewMode::Rows};
    const auto l = rows.layout(v);
    REQUIRE(l.shown == ViewMode::Rows);
    const auto col = std::find_if(l.columns.begin(), l.columns.end(), [](const auto& c) {
      return c.lane == 0 && c.component == 2;
    });
    REQUIRE(col != l.columns.end());
    const QString tip = v.describe(
        QPointF{col->rect.center().x(), l.body.top() + DataView::rowHeight * 1.5},
        rows.bounds(), rows.options, rows.map, rows.em, rows.grid, rows.playhead);
    INFO(tip.toStdString());
    CHECK(tip.startsWith(QStringLiteral("pos, row 0: 100")));
    rows(v);
  });
}

namespace
{
//! @p columns numeric columns of @p rows rows, column c named @p prefix + c
TablePtr wide(int columns, int64_t rows, const std::string& prefix = "c")
{
  TableBuilder b{std::size_t(columns)};
  for(int c = 0; c < columns; c++)
    b.setName(c, prefix + std::to_string(c));
  for(int64_t i = 0; i < rows; i++)
  {
    b.time(i * 1'000'000);
    for(int c = 0; c < columns; c++)
      b.number(c, float((i * (c + 3)) % 17), false);
    b.endRow();
  }
  return b.finalize();
}

DataView viewOf(TablePtr t)
{
  DataView v;
  DataView::Source src;
  const int n = int(t->columns.size());
  src.table = std::move(t);
  for(int c = 0; c < n; c++)
    src.columns.push_back(c);
  v.build(src);
  return v;
}
}

TEST_CASE("Dataset view: Strip keeps no column of names its rows cannot show", "[dataset][view]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    // 60 rows of a few pixels: no name fits one
    const DataView v = viewOf(wide(60, 500));
    Render r{v, QSize{1000, 300}, ViewMode::Strip};
    const auto l = r.layout(v);
    REQUIRE(l.shown == ViewMode::Strip);
    REQUIRE(l.lanes.size() == 60u);
    CHECK(l.lanes[0].sub[0].height() < 11.);
    CHECK(v.labelGutter(l) == 0.);
    // The cells start at the left of the layer, as they do right of it
    const QImage img = r(v);
    const int y = int(l.lanes[10].sub[0].center().y());
    CHECK(ink(img, QRect{QPoint{2, y}, QPoint{40, y}}).n > 30);

    // Long names, rows tall enough: a column of names, not a quarter of the layer
    const DataView named = viewOf(wide(4, 500, std::string(60, 'n')));
    Render big{named, QSize{1600, 300}, ViewMode::Strip};
    const auto bl = big.layout(named);
    const double gutter = named.labelGutter(bl);
    CHECK(gutter > 30.);
    CHECK(gutter <= 140.);
  });
}

TEST_CASE("Dataset view: the values at the right of a short lane leave room between them", "[dataset][view]")
{
  // Boxes a line less 2 px high, as the ticks have: their text overflows
  // them by a pixel at each end
  constexpr double text = 13.;
  const QRectF hi{100., 10., 30., text - 2.};
  // 1 px between the boxes: the text of one touches the other's
  CHECK_FALSE(DataView::labelsApart(hi.translated(0., text - 2. + 1.), hi, text));
  CHECK_FALSE(DataView::labelsApart(hi.translated(0., text - 2. + 3.), hi, text));
  // 2 px between their text
  CHECK(DataView::labelsApart(hi.translated(0., text - 2. + 4.), hi, text));
  CHECK(DataView::labelsApart(hi.translated(0., -(text - 2. + 4.)), hi, text));
  // Side by side, apart
  CHECK(DataView::labelsApart(hi.translated(40., 0.), hi, text));
  CHECK_FALSE(DataView::labelsApart(hi.translated(31., 0.), hi, text));
}

TEST_CASE("Dataset view: a constant series is drawn, at a lane's edge too", "[dataset][view]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    // Thousands of rows per pixel: drawn as columns of pixels. A column of 1,
    // a column that is 1 but for one 0 (1 is its lane's top), and one with
    // a single value on the middle of its range
    TableBuilder b{3};
    b.setName(0, "one");
    b.setName(1, "flag");
    b.setName(2, "mid");
    for(int64_t i = 0; i < 20000; i++)
    {
      b.time(i * 1'000'000);
      b.number(0, 1.f, false);
      b.number(1, i == 10 ? 0.f : 1.f, false);
      b.number(2, i == 10 ? -4.f : (i == 11 ? 0.f : -2.f), false);
      b.endRow();
    }
    const DataView v = viewOf(b.finalize());
    Render r{v, QSize{800, 300}, ViewMode::Curves};
    const auto l = r.layout(v);
    REQUIRE(l.shown == ViewMode::Curves);

    // Painted as the timeline paints it, through OpenGL: a line of no length
    // is not drawn there, as the raster engine draws it
    QOffscreenSurface surface;
    surface.create();
    QOpenGLContext gl;
    if(!gl.create() || !gl.makeCurrent(&surface))
      SKIP("No OpenGL context");
    QImage img;
    {
      QOpenGLFramebufferObject fbo{r.size, QOpenGLFramebufferObject::CombinedDepthStencil};
      REQUIRE(fbo.bind());
      QOpenGLPaintDevice device{r.size};
      {
        QPainter p{&device};
        p.fillRect(r.bounds(), Qt::black);
        v.paint(p, r.bounds(), r.bounds(), r.options, r.map, r.em, r.grid, r.playhead);
      }
      fbo.release();
      img = fbo.toImage();
    }
    gl.doneCurrent();
    for(std::size_t lane = 0; lane < 3; lane++)
    {
      INFO("lane " << lane);
      const QRect box = l.lanes[lane].rect.toAlignedRect();
      // Across the data, left of the ticks: a line of its colour
      int columns = 0;
      for(int x = 100; x < 700; x++)
        columns += count(img, QRect{QPoint{x, box.top()}, QPoint{x, box.bottom()}}, v.color(lane), 40) > 0;
      CHECK(columns > 550);
    }
  });
}

TEST_CASE("Dataset view: a cell shows its value, not its type", "[dataset][view]")
{
  CHECK(shortText(ossia::value{740}) == QStringLiteral("740"));
  CHECK(shortText(ossia::value{1.5f}) == QStringLiteral("1.5"));
  CHECK(shortText(ossia::value{true}) == QStringLiteral("true"));
  CHECK(shortText(ossia::value{std::string{"Not Available"}}) == QStringLiteral("Not Available"));
  CHECK(shortText(ossia::value{ossia::vec3f{1.f, 2.f, 3.5f}}) == QStringLiteral("1, 2, 3.5"));
  CHECK(
      shortText(ossia::value{std::vector<ossia::value>{ossia::value{1}, ossia::value{2.5f}}})
      == QStringLiteral("[1, 2.5]"));
  CHECK(shortText(ossia::value{}) == QString{});
}

// Internal timing loops a few rows over a long box: thousands of repetitions
// in each pixel. The lane is painted to its end, for the cost of its pixels.
TEST_CASE("Dataset view: a loop far shorter than a pixel", "[dataset][view][loop]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    TableBuilder b{2};
    b.setName(0, "v");
    b.setName(1, "label");
    for(int r = 0; r < 10; r++)
    {
      b.time(int64_t(r) * 2'000'000);
      if(r == 4)
        b.missing(0);
      else
        b.number(0, r, false);
      b.text(1, r % 2 ? "odd" : "even");
      b.endRow();
    }
    const DataView v = viewOf(b.finalize());
    Render r{v, QSize{1000, 300}, ViewMode::Curves};
    // An hour across the width
    r.map.pxPerNs = 1000. / 3.6e12;
    r.map.periodPx = double(v.dataNs()) * r.map.pxPerNs;
    const auto l = r.layout(v);
    REQUIRE(l.shown == ViewMode::Curves);
    QElapsedTimer t;
    t.start();
    const QImage img = r(v);
    const auto ms = t.elapsed();
    INFO(ms << " ms");
    CHECK(ms < 250);
    for(std::size_t lane = 0; lane < 2; lane++)
    {
      INFO("lane " << lane);
      const QRect box = l.lanes[lane].rect.toAlignedRect();
      // As dense at the right as in the middle, left of the ticks
      const auto columns = [&](int from, int to) {
        int n = 0;
        for(int x = from; x < to; x++)
          for(int y = box.top() + 20; y < box.bottom() - 4; y++)
            if(qAlpha(img.pixel(x, y)) > 128)
            {
              n++;
              break;
            }
        return n;
      };
      CHECK(columns(400, 500) >= 98);
      CHECK(columns(800, 900) >= 98);
    }
  });
}

TEST_CASE("Dataset view: under the mouse past the end of the data", "[dataset][view]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    const DataView v = view(sensors(60));
    Render r{v, QSize{1200, 420}, ViewMode::Curves};
    // The data in the left half
    r.map.pxPerNs /= 2.;
    const auto l = r.layout(v);
    const double y = l.lanes[0].rect.center().y();
    const auto at = [&](double x) {
      return v.describe({x, y}, r.bounds(), r.options, r.map, r.em, r.grid, r.playhead);
    };
    CHECK(at(300.).contains(" = "));
    CHECK(at(1000.).contains("after the data"));
  });
}

TEST_CASE("Dataset view: a text column of a streamed file is not missing", "[dataset][view][stream]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    TableBuilder b{2};
    b.setName(0, "v");
    b.setName(1, "label");
    for(int r = 0; r < 100; r++)
    {
      b.time(int64_t(r) * 10'000'000);
      if(r < 10)
        b.missing(0);
      else
        b.number(0, r, false);
      b.text(1, "text");
      b.endRow();
    }
    const auto table = b.finalize();
    auto stream = std::make_shared<Stream>();
    stream->schema = *table;
    auto& ov = stream->overview;
    ov.rows = 100;
    ov.firstSeries = {0, -1};
    ov.series.resize(1);
    for(int r = 0; r < 100; r++)
    {
      ov.series[0].min.push_back(table->numeric(0, r)[0]);
      ov.series[0].max.push_back(table->numeric(0, r)[0]);
    }
    DataView::Source src;
    src.stream = stream;
    src.columns = {0, 1};
    DataView v;
    v.build(src);
    REQUIRE(v.laneCount() == 2);
    CHECK(v.missingCount(0) == 10);

    for(auto mode : {ViewMode::Curves, ViewMode::Strip})
    {
      INFO("mode " << int(mode));
      Render r{v, QSize{1200, 420}, mode};
      const auto l = r.layout(v);
      REQUIRE(l.shown == mode);
      const auto text = v.describe(
          {600., l.lanes[1].rect.center().y()}, r.bounds(), r.options, r.map, r.em, r.grid, r.playhead);
      INFO(text.toStdString());
      CHECK(!text.isEmpty());
      CHECK(!text.contains("missing"));
      CHECK(text.contains("playback"));
    }

    // Of the rows played, not of the whole file
    src.range = RowRange{50, 99};
    v.build(src);
    CHECK(v.missingCount(0) == 0);
  });
}

TEST_CASE("Dataset view: Rows says an integer kept exactly as it is", "[dataset][view]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    TableBuilder b{1};
    b.setName(0, "id");
    for(int r = 0; r < 5; r++)
    {
      b.time(int64_t(r) * 100'000'000);
      b.number(0, 1700000000123. + r, true);
      b.endRow();
    }
    const DataView v = viewOf(b.finalize());
    Render r{v, QSize{600, 300}, ViewMode::Rows};
    r.options.rowsTop = 0;
    const auto l = r.layout(v);
    REQUIRE(l.shown == ViewMode::Rows);
    REQUIRE(!l.columns.empty());
    bool found = false;
    for(double y = l.body.top(); y < l.body.bottom(); y += 4.)
      found |= v.describe({l.columns[0].rect.center().x(), y}, r.bounds(), r.options, r.map, r.em, r.grid, r.playhead)
                   .contains("1700000000125");
    CHECK(found);
  });
}
