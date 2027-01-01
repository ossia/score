#include "ClipGraphs.hpp"

#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessHost.hpp>
#include <Process/Style/GridStyle.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/NodeDiagram.hpp>

#include <Clips/ClipModel.hpp>

#include <score/model/Skin.hpp>
#include <score/widgets/ApplicationStyle.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/Pixmap.hpp>

#include <nano_observer.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QColor>
#include <QPainter>
#include <QPixmap>

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

namespace Clips
{
namespace
{
using Processes = score::EntityMap<Process::ProcessModel, true>;

constexpr QSizeF margin{5., 3.};
//! However large the clip and the nodes are
constexpr double largest_scale = 0.2;
constexpr QSizeF largest_node{48., 26.};
//! Its nodes would be specks.
constexpr double smallest_scale = 0.035;
constexpr double smallest_height = 9.;
//! Around the name of a node which is alone
constexpr QSizeF name_margin{5., 1.};
constexpr double smallest_name = 24.;

//! Tells when what a diagram was made from changes.
struct Watch final
    : QObject
    , Nano::Observer
{
  explicit Watch(std::function<void()> f)
      : changed{std::move(f)}
  {
  }

  void on_process(const Process::ProcessModel&) { changed(); }
  void on_replaced() { changed(); }

  void watch(const Processes& processes)
  {
    processes.added.connect<&Watch::on_process>(this);
    processes.removed.connect<&Watch::on_process>(this);
    processes.replaced.connect<&Watch::on_replaced>(this);
  }

  void watch(const Process::ProcessModel& proc)
  {
    using Process::ProcessModel;
    con(proc, &ProcessModel::positionChanged, this, changed);
    con(proc, &ProcessModel::sizeChanged, this, changed);
    con(proc, &ProcessModel::foldModeChanged, this, changed);
    con(proc, &ProcessModel::nodeStateChanged, this, changed);
    con(proc, &ProcessModel::prettyNameChanged, this, changed);
    con(proc.metadata(), &score::ModelMetadata::LabelChanged, this, changed);
    con(proc, &ProcessModel::inletsChanged, this, changed);
    con(proc, &ProcessModel::outletsChanged, this, changed);
    for(const Process::Outlet* outlet : proc.outlets())
      con(*outlet, &Process::Port::cablesChanged, this, changed);
  }

  std::function<void()> changed;
};
}

struct ClipGraphs::Graph
{
  std::unique_ptr<Watch> watch;
  Scenario::NodeDiagram diagram;
  //! Instead, when it is made of a process that has one
  Scenario::CellGrid cells;
  //! Of the only node, whose block alone would tell nothing
  QString name;
  bool upToDate{};

  QPixmap picture;
  //! What it was made for
  struct Look
  {
    QSizeF size;
    double ratio{};
    QRgb ground{};
    QRgb ink{};
    bool operator==(const Look&) const noexcept = default;
  } look;

  int64_t bytes() const noexcept
  {
    return int64_t(picture.width()) * picture.height() * picture.depth() / 8;
  }

  void make(
      const ClipModel& clip, const score::DocumentContext& ctx,
      const std::function<void()>& changed)
  {
    upToDate = true;
    watch = std::make_unique<Watch>([this, &changed] {
      if(std::exchange(upToDate, false))
        changed();
    });

    const IdentifiedObjectAbstract* parent = &clip.content();
    const Processes* processes = &clip.content().processes;
    watch->watch(*processes);
    //! Null when there are none or several
    const auto alone = [&]() -> const Process::ProcessModel* {
      const Process::ProcessModel* res{};
      for(const auto& proc : *processes)
      {
        if(proc.madeByParent())
          continue;
        if(res)
          return nullptr;
        res = &proc;
      }
      return res;
    };
    // What a clip made of a single graph holds is the nodes of this graph.
    while(const auto only = alone())
    {
      const auto& proc = *only;
      const auto host = proc.asHost();
      if(!host || host->mixesGraphs())
        break;
      watch->watch(host->childProcesses());
      if(ossia::all_of(
             host->childProcesses(), [](const auto& p) { return p.madeByParent(); }))
        break;
      parent = &proc;
      processes = &host->childProcesses();
    }

    cells = {};
    if(const auto only = alone())
      if(const auto source = dynamic_cast<const Scenario::CellGridSource*>(only))
      {
        cells = source->cellGrid();
        source->onCellGridChanged(*watch, watch->changed);
      }

    for(const auto& proc : *processes)
      watch->watch(proc);
    auto nodes = Scenario::nodesOf(*parent);
    std::erase_if(nodes, [](const auto* p) { return p->madeByParent(); });
    const auto links = Scenario::linksBetween(nodes, *parent, ctx);
    for(const auto& link : links)
      con(link.cable, &Process::Cable::enabledChanged, watch.get(), watch->changed);
    diagram = Scenario::NodeDiagram{nodes, links};
    name.clear();
    if(nodes.size() == 1)
    {
      const auto& label = nodes.front()->metadata().getLabel();
      name = label.isEmpty() ? nodes.front()->prettyName() : label;
    }
  }
};

ClipGraphs::ClipGraphs(const score::DocumentContext& ctx, std::function<void()> changed)
    : m_context{ctx}
    , m_changed{std::move(changed)}
{
  con(score::Skin::instance(), &score::Skin::changed, this,
      &ClipGraphs::forgetPictures);
}

ClipGraphs::~ClipGraphs() = default;

void ClipGraphs::forgetPictures()
{
  for(auto& [clip, graph] : m_graphs)
    graph->picture = {};
  m_kept = 0;
}

void ClipGraphs::paint(
    QPainter& p, const ClipModel& clip, const QRectF& body, const QRectF& sight,
    const QColor& ground, const QColor& ink)
{
  if(!clip.firstProcess())
    return;
  const QRectF room = body.adjusted(
      margin.width(), margin.height(), -margin.width(), -margin.height());
  if(room.height() < smallest_height || room.width() < smallest_height)
    return;

  auto& graph = m_graphs[&clip];
  if(!graph)
  {
    graph = std::make_unique<Graph>();
    connect(&clip, &QObject::destroyed, this, [this, c = &clip] {
      if(const auto it = m_graphs.find(c); it != m_graphs.end())
      {
        m_kept -= it->second->bytes();
        m_graphs.erase(it);
      }
    });
  }
  if(!graph->upToDate)
  {
    graph->make(clip, m_context, m_changed);
    m_kept -= graph->bytes();
    graph->picture = {};
  }

  // As large wherever the clip is scrolled
  const double width = std::min(room.width(), sight.width() - 2. * margin.width());
  const double ratio = p.deviceTransform().m11();
  if(!(ratio > 0.))
    return;

  // `size`: with a border for the lines that go out of the nodes
  constexpr double border = 2.;
  const auto show = [&](QSizeF size, auto draw) {
    const Graph::Look look{size, ratio, ground.rgba(), ink.rgba()};
    if(graph->picture.isNull() || look != graph->look)
    {
      m_kept -= graph->bytes();
      graph->picture = {};
      QPixmap pix{
          ((size + QSizeF{2. * border, 2. * border}) * ratio).toSize()};
      pix.fill(Qt::transparent);
      {
        QPainter painter{&pix};
        painter.translate(std::round(border * ratio), std::round(border * ratio));
        draw(painter);
      }
      pix.setDevicePixelRatio(ratio);
      graph->picture = std::move(pix);
      graph->look = look;
      m_drawn++;
      if(m_kept + graph->bytes() > max_kept)
      {
        auto last = std::move(graph->picture);
        forgetPictures();
        graph->picture = std::move(last);
      }
      m_kept += graph->bytes();
    }
    const double x = std::max(
        room.left(),
        std::min(sight.left() + margin.width(), room.right() - size.width()));
    const double y = room.center().y() - size.height() / 2.;
    score::drawIcon(
        p, QPointF{std::round(x), std::round(y)} - QPointF{border, border},
        graph->picture);
  };

  if(const auto& cells = graph->cells; cells.columns > 0)
    if(const auto cell = cells.cellSize({width, room.height()}, ratio); !cell.isEmpty())
    {
      const QSizeF size{
          cell.width() * cells.columns / ratio, cell.height() * cells.rows() / ratio};
      show(size, [&](QPainter& p) { cells.paint(p, cell, ratio, ground, ink); });
      return;
    }

  const auto& [nodes, links, bounds, largest] = graph->diagram;
  if(bounds.isEmpty())
    return;
  const double scale = std::min(
      {width / bounds.width(), room.height() / bounds.height(), largest_scale,
       largest_node.width() / largest.width(),
       largest_node.height() / largest.height()});
  if(scale < smallest_scale)
    return;
  if(nodes.size() == 1)
  {
    const auto& skin = score::Skin::instance();
    const QFontMetricsF font{skin.SansFontSmall};
    const double height = std::ceil(font.height() + 2. * name_margin.height());
    const double available = width - 2. * name_margin.width();
    const bool fits = room.height() >= height && available >= smallest_name;
    const auto text
        = fits ? font.elidedText(graph->name, Qt::ElideRight, available) : QString{};
    const QSizeF size
        = fits
              ? QSizeF{std::ceil(font.horizontalAdvance(text) + 2. * name_margin.width()), height}
              : bounds.size() * scale;
    const bool on = nodes.front().on;
    show(size, [&](QPainter& painter) {
      painter.setRenderHint(QPainter::Antialiasing, true);
      painter.scale(ratio, ratio);
      painter.setPen(QPen{Process::mix(ground, ink, on ? 0.5 : 0.2), 1.});
      const auto block = Process::mix(ground, ink, on ? 0.25 : 0.1);
      painter.setBrush(block);
      painter.drawRoundedRect(QRectF{{}, size}.adjusted(0.5, 0.5, -0.5, -0.5), 2., 2.);
      painter.setFont(skin.SansFontSmall);
      painter.setPen(
          on ? score::readable(ink, block, 4.5)
             : score::readable(Process::mix(ground, ink, 0.5), block, 3.));
      painter.drawText(QRectF{{}, size}, Qt::AlignCenter, text);
    });
    return;
  }
  const QSizeF size = bounds.size() * scale;
  show(size, [&](QPainter& painter) {
    painter.setRenderHints(p.renderHints());
    painter.scale(ratio, ratio);
    graph->diagram.paint(painter, {{}, size}, ground);
  });
}
}
