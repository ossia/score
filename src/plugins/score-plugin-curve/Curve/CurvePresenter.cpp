// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "CurvePresenter.hpp"

#include "CurveModel.hpp"
#include "CurveView.hpp"

#include <Curve/ApplicationPlugin.hpp>
#include <Curve/Commands/UpdateCurve.hpp>
#include <Curve/Palette/CommandObjects/CurveCommandObjectBase.hpp>
#include <Curve/Palette/CurveEditionSettings.hpp>
#include <Curve/Palette/CurvePoint.hpp>
#include <Curve/Point/CurvePointModel.hpp>
#include <Curve/Point/CurvePointView.hpp>
#include <Curve/Segment/CurveSegmentData.hpp>
#include <Curve/Segment/CurveSegmentFactory.hpp>
#include <Curve/Segment/CurveSegmentList.hpp>
#include <Curve/Segment/CurveSegmentModel.hpp>
#include <Curve/Segment/CurveSegmentView.hpp>
#include <Curve/Segment/PointArray/PointArraySegment.hpp>
#include <Curve/Segment/Power/PowerSegment.hpp>
#include <Curve/Settings/CurveSettingsModel.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/graphics/GraphicsItem.hpp>
#include <score/model/IdentifiedObject.hpp>
#include <score/model/IdentifiedObjectAbstract.hpp>
#include <score/model/IdentifiedObjectMap.hpp>
#include <score/model/Identifier.hpp>
#include <score/plugins/InterfaceList.hpp>
#include <score/plugins/StringFactoryKey.hpp>
#include <score/selection/Selectable.hpp>
#include <score/tools/Bind.hpp>
#include <score/tools/std/Optional.hpp>
#include <score/widgets/HelpInteraction.hpp>

#include <ossia/detail/flat_map.hpp>

#include <QAction>
#include <QActionGroup>
#include <QGraphicsScene>
#include <QGuiApplication>
#include <QMenu>
#include <QSize>
#include <QString>
#include <QVariant>
#include <qnamespace.h>

#include <wobjectimpl.h>

#include <set>
#include <utility>
#include <vector>
W_OBJECT_IMPL(Curve::Presenter)
namespace Curve
{
struct Style;

static QPointF myscale(QPointF first, QSizeF second)
{
  return {first.x() * second.width(), (1. - first.y()) * second.height()};
}

Presenter::Presenter(
    const score::DocumentContext& context, const Curve::Style& style, const Model& model,
    View* view, QObject* parent)
    : QObject{parent}
    , m_curveSegments{context.app.interfaces<SegmentList>()}
    , m_model{model}
    , m_view{view}
    , m_commandDispatcher{context.commandStack}
    , m_style{style}
    , m_editionSettings{
          context.app.guiApplicationPlugin<Curve::ApplicationPlugin>().editionSettings()}
{
  // For each segment in the model, create a segment and relevant points in the
  // view.
  // If the segment is linked to another, the point is shared.
  setupView();
  setupSignals();

  connect(m_view, &View::contextMenuRequested, this, &Presenter::contextMenuRequested);
}

Presenter::~Presenter() { }

void Presenter::setRect(const QRectF& rect)
{
  m_localRect = rect;
  // Positions
  for(auto& curve_pt : m_points)
  {
    setPos(curve_pt);
  }

  for(auto& curve_segt : m_segments)
  {
    setPos(curve_segt);
  }
}

void Presenter::setPos(PointView& point)
{
  point.setPos(myscale(point.model().pos(), m_localRect.size()));
}

void Presenter::setPos(SegmentView& segment)
{
  // Pos is the top-left corner of the segment
  // Width is from begin to end
  // Height is the height of the curve since the segment can do anything
  // in-between.
  double startx, endx;
  startx = segment.model().start().x() * m_localRect.width();
  endx = segment.model().end().x() * m_localRect.width();
  segment.setPos({startx, 0});
  segment.setRect({0., 0., endx - startx, m_localRect.height()});
}

//! Past it, drawn by the view alone: as many as a curve made from data has
//! points that can be edited
static constexpr std::size_t direct_draw_cutoff = editableSegmentsMax;
//! Up to this many points, a curve has views of its points and segments
//! whether it is edited or not; past it, only while it is edited (focused):
//! a box of many recorded or imported curves would otherwise make and draw a
//! view for every point of every curve. Edited: its layer has the focus.
static constexpr std::size_t always_editable_points = 256;

bool Presenter::wantsViews() const noexcept
{
  const std::size_t n = m_model.points().size();
  return n <= direct_draw_cutoff && (m_edited || n <= always_editable_points);
}

void Presenter::updateViews()
{
  const bool want = wantsViews();
  const bool have = !m_points.empty() || !m_segments.empty();
  if(want && !have)
  {
    for(const auto& segment : m_model.segments())
      addSegment(new SegmentView{&segment, m_style, m_view});
    for(PointModel* pt : m_model.points())
      addPoint(new PointView{pt, m_style, m_view});
  }
  else if(!want && have)
  {
    m_points.remove_all();
    m_segments.remove_all();
  }
  m_view->setDirectDraw(!want);
  m_view->update();
}

void Presenter::setupSignals()
{
  con(m_model, &Model::segmentAdded, this, [&](const SegmentModel* segment) {
    const bool have = !m_points.empty() || !m_segments.empty();
    // Past the limit, or under it with no view yet for the others: all of
    // the curve, one way or the other
    if(!wantsViews() || (!have && m_model.segments().size() > 1))
    {
      updateViews();
      return;
    }
    addSegment(new SegmentView{segment, m_style, m_view});
  });

  con(m_model, &Model::segmentRemoved, this,
      [&](const Id<SegmentModel>& m) { m_segments.erase(m); });

  con(m_model, &Model::cleared, this, [&]() {
    m_view->setDirectDraw(false);
    m_points.remove_all();
    m_segments.remove_all();
  });

  con(m_model, &Model::curveReset, this, &Presenter::modelReset);

  // Without views, the curve is drawn from the model.
  con(m_model, &Model::changed, this, [this] {
    if(m_view->directDraw())
      m_view->update();
  });
}

void Presenter::setupView()
{
  // Initialize the elements
  m_view->setModel(this, &m_model);
  updateViews();
}

void Presenter::fillContextMenu(QMenu& menu, const QPoint& pos, const QPointF& scenepos)
{
  selectForMenu(scenepos);

  menu.addSeparator();

  auto removeAct = new QAction{tr("Remove"), this};
  score::setHelp(removeAct, tr("Remove the selection"));
  connect(removeAct, &QAction::triggered, [&]() { removeSelection(); });

  auto typeMenu = menu.addMenu(tr("Type"));
  // The type of the segments the choice applies to, marked when they share it
  std::optional<UuidKey<Curve::SegmentFactory>> current;
  bool mixed = false;
  for(const auto& seg : m_model.segments())
  {
    if(!seg.selection.get())
      continue;
    if(!current)
      current = seg.concreteKey();
    else if(*current != seg.concreteKey())
      mixed = true;
  }
  if(mixed)
    current.reset();
  auto types = new QActionGroup{typeMenu};
  types->setExclusive(true);
  ossia::flat_map<QString, QMenu*> menus;
  for(const auto& seg : m_curveSegments)
  {
    auto text = seg.category();
    QMenu* menuToAdd{};
    if(text.isEmpty())
    {
      menuToAdd = typeMenu;
    }
    else if(text == "hidden")
    {
      continue;
    }
    else
    {
      auto it = menus.find(text);
      if(it != menus.end())
      {
        menuToAdd = it->second;
      }
      else
      {
        menuToAdd = typeMenu->addMenu(text);
        menus.emplace(text, menuToAdd);
      }
    }

    auto act = menuToAdd->addAction(seg.prettyName());
    act->setCheckable(true);
    act->setChecked(current && *current == seg.concreteKey());
    types->addAction(act);
    connect(act, &QAction::triggered, this, [this, key = seg.concreteKey()]() {
      updateSegmentsType(key);
    });
  }

  auto lockAction = new QAction{tr("Lock between points"), this};
  score::setHelp(lockAction, 
      tr("Prevent the moved point from moving before its previous point or "
         "after its following point."));
  connect(lockAction, &QAction::toggled, this, [&](bool b) {
    m_editionSettings.setLockBetweenPoints(b);
  });
  lockAction->setCheckable(true);
  lockAction->setChecked(m_editionSettings.lockBetweenPoints());

  auto suppressAction = new QAction{tr("Suppress on overlap"), this};
  score::setHelp(suppressAction, 
      tr("When moving past another point, remove the other point."));
  connect(suppressAction, &QAction::toggled, this, [&](bool b) {
    m_editionSettings.setSuppressOnOverlap(b);
  });

  suppressAction->setCheckable(true);
  suppressAction->setChecked(m_editionSettings.suppressOnOverlap());

  const auto sampled = Metadata<ConcreteKey_k, PointArraySegment>::get();
  if(ossia::any_of(m_model.segments(), [&](const SegmentModel& s) {
       return s.concreteKey() == sampled;
     }))
  {
    auto convertAct = new QAction{tr("Convert samples to editable points"), this};
    score::setHelp(
        convertAct, tr("Replace sampled data, such as an imported file, by points "
                       "that follow it and can be edited one by one."));
    connect(convertAct, &QAction::triggered, this, [this] { convertSamplesToPoints(); });
    menu.addAction(convertAct);
  }

  menu.addAction(removeAct);
  menu.addAction(lockAction);
  menu.addAction(suppressAction);
}

void Presenter::addPoint(PointView* pt_view)
{
  setupPointConnections(pt_view);
  addPoint_impl(pt_view);
}

void Presenter::addSegment(SegmentView* seg_view)
{
  setupSegmentConnections(seg_view);
  addSegment_impl(seg_view);
}

void Presenter::addPoint_impl(PointView* pt_view)
{
  m_points.insert(pt_view);
  setPos(*pt_view);

  m_enabled ? pt_view->enable() : pt_view->disable();
}

void Presenter::addSegment_impl(SegmentView* seg_view)
{
  m_segments.insert(seg_view);
  setPos(*seg_view);

  m_enabled ? seg_view->enable() : seg_view->disable();
}

void Presenter::setupPointConnections(PointView* pt_view)
{
  connect(
      pt_view, &PointView::contextMenuRequested, m_view, &View::contextMenuRequested);
  con(pt_view->model(), &PointModel::posChanged, pt_view,
      [this, pt_view]() { setPos(*pt_view); });
}

void Presenter::setupSegmentConnections(SegmentView* seg_view)
{
  connect(
      seg_view, &SegmentView::contextMenuRequested, m_view, &View::contextMenuRequested);
  if(auto m = seg_view->modelPtr())
    con(*m, &SegmentModel::dataChanged, seg_view, [this, seg_view] { setPos(*seg_view); });
}

void Presenter::modelReset()
{
  if(!wantsViews())
  {
    m_points.remove_all();
    m_segments.remove_all();
    m_view->setDirectDraw(true);
    m_view->update();
    return;
  }
  else
  {
    m_view->setDirectDraw(false);
  }

  // 1. We put our current elements in our pool.
  std::vector<PointView*> points = m_points.as_vec();
  std::vector<SegmentView*> segments = m_segments.as_vec();

  std::vector<PointView*> newPoints;
  std::vector<SegmentView*> newSegments;

  // 2. We add / remove new elements if necessary
  {
    const int64_t model_points_n = m_model.points().size();
    const int64_t points_n = points.size();
    int64_t diff_points = model_points_n - points_n;
    if(diff_points > 0)
    {
      points.reserve(points_n + diff_points);
      newPoints.reserve(diff_points);
      for(; diff_points-- > 0;)
      {
        auto pt = new PointView{nullptr, m_style, m_view};
        points.push_back(pt);
        newPoints.push_back(pt);
      }
    }
    else if(diff_points < 0)
    {
      if(points_n + diff_points < 0)
      {
        for(auto p : points)
          deleteGraphicsItem(p);
        points.clear();
      }
      else
      {
        int64_t inv_diff_points = -diff_points;
        for(; inv_diff_points-- > 0;)
        {
          deleteGraphicsItem(points[points_n - inv_diff_points - 1]);
        }
        points.resize(points_n + diff_points);
      }
    }
  }

  // Same for segments
  {
    const int64_t model_segts_n = m_model.segments().size();
    const int64_t segts_n = segments.size();
    int64_t diff_segts = model_segts_n - segts_n;
    if(diff_segts > 0)
    {
      segments.reserve(segts_n + diff_segts);
      newSegments.reserve(diff_segts);
      for(; diff_segts-- > 0;)
      {
        auto seg = new SegmentView{nullptr, m_style, m_view};
        segments.push_back(seg);
        newSegments.push_back(seg);
      }
    }
    else if(diff_segts < 0)
    {
      if(segts_n + diff_segts < 0)
      {
        for(auto s : segments)
          deleteGraphicsItem(s);
        segments.clear();
      }
      else
      {
        int64_t inv_diff_segts = -diff_segts;
        for(; inv_diff_segts-- > 0;)
        {
          deleteGraphicsItem(segments[segts_n - inv_diff_segts - 1]);
        }
        segments.resize(segts_n + diff_segts);
      }
    }
  }

  SCORE_ASSERT(points.size() == m_model.points().size());
  SCORE_ASSERT(segments.size() == m_model.segments().size());

  // 3. We set the data
  { // Points
    std::size_t i = 0;
    for(auto point : m_model.points())
    {
      auto view = points[i];
      if(auto old = view->modelPtr(); old != point)
      {
        if(old)
          QObject::disconnect(old, &PointModel::posChanged, view, nullptr);
        view->setModel(point);
        con(*point, &PointModel::posChanged, view, [this, view] { setPos(*view); });
      }
      i++;
    }
  }
  { // Segments
    std::size_t i = 0;
    for(const auto& segment : m_model.segments())
    {
      auto view = segments[i];
      if(auto old = view->modelPtr(); old != &segment)
      {
        if(old)
          QObject::disconnect(old, &SegmentModel::dataChanged, view, nullptr);
        view->setModel(&segment);
        con(segment, &SegmentModel::dataChanged, view, [this, view] { setPos(*view); });
      }
      i++;
    }
  }

  for(auto seg : newSegments)
    connect(seg, &SegmentView::contextMenuRequested, m_view, &View::contextMenuRequested);
  for(auto pt : newPoints)
    connect(pt, &PointView::contextMenuRequested, m_view, &View::contextMenuRequested);

  // Now the ones that have a new model
  // 4. We put them all back in our maps.
  m_points.m_map.clear();
  m_segments.m_map.clear();

  for(auto pt_view : points)
  {
    addPoint_impl(pt_view);
  }
  for(auto seg_view : segments)
  {
    addSegment_impl(seg_view);
  }
}

void Presenter::enableActions(bool b)
{
  m_view->setFocus();
}

void Presenter::setEdited(bool b)
{
  if(std::exchange(m_edited, b) == b)
    return;
  // The views of its points and segments, to grab them
  updateViews();
}

void Presenter::setPicksNearest(bool b)
{
  if(std::exchange(m_picksNearest, b) == b)
    return;
  m_view->setAcceptHoverEvents(b);
  if(b)
    con(m_editionSettings, &EditionSettings::toolChanged, this,
        [this] { light(m_mouse); });
  else
    QObject::disconnect(&m_editionSettings, &EditionSettings::toolChanged, this, nullptr);
}

QGraphicsItem* Presenter::pick(QPointF scenePos) const
{
  if(!m_enabled)
    return nullptr;
  constexpr double selected_reach = 8., point_reach = 8., line_reach = 6.;
  //! The ends of a selected segment are still there to take
  constexpr double dot = 4.;
  const auto pos = m_view->mapFromScene(scenePos);

  const PointView *nearest{}, *nearestSelected{};
  double distance = point_reach, distanceSelected = selected_reach;
  for(const PointView& p : m_points)
  {
    const auto d = p.pos() - pos;
    if(std::abs(d.x()) > point_reach)
      continue;
    const double pointDistance = std::hypot(d.x(), d.y());
    if(pointDistance <= distance)
    {
      distance = pointDistance;
      nearest = &p;
    }
    if(p.model().selection.get() && pointDistance <= distanceSelected)
    {
      distanceSelected = pointDistance;
      nearestSelected = &p;
    }
  }
  if(nearestSelected)
    return const_cast<PointView*>(nearestSelected);
  if(nearest && distance <= dot)
    return const_cast<PointView*>(nearest);

  const SegmentView *segment{}, *segmentSelected{};
  double line = line_reach, lineSelected = selected_reach;
  for(const SegmentView& s : m_segments)
  {
    const auto at = pos - s.pos();
    if(at.x() < -selected_reach || at.x() > s.boundingRect().right() + selected_reach)
      continue;
    const double lineDistance = s.distance(at, selected_reach);
    if(lineDistance <= line)
    {
      line = lineDistance;
      segment = &s;
    }
    if(s.model().selection.get() && lineDistance <= lineSelected)
    {
      lineSelected = lineDistance;
      segmentSelected = &s;
    }
  }
  if(segmentSelected)
    return const_cast<SegmentView*>(segmentSelected);
  if(nearest)
    return const_cast<PointView*>(nearest);
  return const_cast<SegmentView*>(segment);
}

Tool Presenter::tool() const noexcept
{
  const auto current = m_editionSettings.tool();
  if(current == Tool::Disabled && m_picksNearest)
    return ApplicationPlugin::toolForModifiers(QGuiApplication::keyboardModifiers());
  return current;
}

void Presenter::light(std::optional<QPointF> scenePos)
{
  m_mouse = scenePos;
  const QGraphicsItem* lit = m_picksNearest && scenePos ? pick(*scenePos) : nullptr;
  if(lit)
  {
    const bool point = lit->type() == PointView::Type;
    switch(tool())
    {
      case Tool::Select:
        break;
      case Tool::SetSegment:
        lit = point ? nullptr : lit;
        break;
      case Tool::Create:
        lit = point ? lit : nullptr;
        break;
      default:
        lit = nullptr;
        break;
    }
  }
  for(auto& p : m_points)
    p.setLit(&p == lit);
  for(auto& s : m_segments)
    s.setLit(&s == lit);
}

void Presenter::enable()
{
  // Each view takes the presenter's state when it is added: only a change
  // has something to redraw. A box of thousands of layers puts all but one
  // behind again for each layer it shows.
  if(m_enabled)
    return;
  for(auto& segment : m_segments)
  {
    segment.enable();
  }
  for(auto& point : m_points)
  {
    point.enable();
  }

  m_enabled = true;
}

void Presenter::disable()
{
  if(!m_enabled)
    return;
  for(auto& segment : m_segments)
  {
    segment.disable();
  }
  for(auto& point : m_points)
  {
    point.disable();
  }

  m_enabled = false;
}

void Presenter::removeSelection()
{
  // A selected point takes its two segments with it; the first and last points
  // of a chain are not removed.
  ossia::hash_set<int32_t> segmentsToDelete;
  for(const PointModel* point : m_model.points())
  {
    if(point->selection.get() && point->previous() && point->following())
    {
      segmentsToDelete.insert(point->previous()->val());
      segmentsToDelete.insert(point->following()->val());
    }
  }

  if(segmentsToDelete.empty())
    return;

  auto newSegments = removeSegments(
      m_model, segmentsToDelete,
      editionSettings().removePointBehaviour()
          == RemovePointBehaviour::RemoveAndAddSegment);
  m_commandDispatcher.submit(new UpdateCurve{m_model, newSegments});
}

void Presenter::convertSamplesToPoints()
{
  const auto sampled = Metadata<ConcreteKey_k, PointArraySegment>::get();
  const bool selectedOnly = ossia::any_of(m_model.segments(), [&](const SegmentModel& s) {
    return s.concreteKey() == sampled && s.selection.get();
  });

  auto segs = m_model.toCurveData();
  SegmentIdAllocator ids{segs};
  const auto& set = score::AppContext().settings<Settings::Model>();
  const double tolerance = 1. / std::max(set.getSimplificationRatio(), 100);

  // Converted segment -> the first and last of the segments replacing it.
  ossia::hash_map<int32_t, std::pair<Id<SegmentModel>, Id<SegmentModel>>> replaced;
  std::vector<SegmentData> out;
  out.reserve(segs.size());
  for(auto& s : segs)
  {
    const bool convert
        = s.type == sampled
          && (!selectedOnly || m_model.segments().at(s.id).selection.get());
    auto chain = convert ? editableSegments(s, tolerance, ids) : std::vector<SegmentData>{};
    if(chain.empty())
    {
      out.push_back(std::move(s));
      continue;
    }
    replaced.emplace(s.id.val(), std::pair{chain.front().id, chain.back().id});
    std::move(chain.begin(), chain.end(), std::back_inserter(out));
  }
  if(replaced.empty())
    return;

  for(auto& s : out)
  {
    if(s.previous)
      if(auto it = replaced.find(s.previous->val()); it != replaced.end())
        s.previous = it->second.second;
    if(s.following)
      if(auto it = replaced.find(s.following->val()); it != replaced.end())
        s.following = it->second.first;
  }

  m_commandDispatcher.submit(new UpdateCurve{m_model, out});
}

void Presenter::selectForMenu(const QPointF& scenePos)
{
  const auto scene = m_view->scene();
  if(!scene)
    return;

  const auto select = [this](const auto& model) {
    if(!model.selection.get())
      score::SelectionDispatcher{context().selectionStack}.select(model);
  };
  for(QGraphicsItem* item : scene->items(scenePos))
  {
    if(item->parentItem() != m_view)
      continue;
    if(item->type() == PointView::Type)
      return select(static_cast<PointView*>(item)->model());
    if(item->type() == SegmentView::Type)
      return select(static_cast<SegmentView*>(item)->model());
  }
}

void Presenter::updateSegmentsType(const UuidKey<Curve::SegmentFactory>& segment)
{
  // They keep their start / end and previous / following but change type.
  auto factory = m_curveSegments.get(segment);
  auto this_type_base_data = factory->makeCurveSegmentData();
  auto newSegments = model().toCurveData();

  bool changed = false;
  for(auto& seg_data : newSegments)
  {
    if(model().segments().at(seg_data.id).selection.get())
    {
      changed |= seg_data.type != segment
                 || seg_data.specificSegmentData != this_type_base_data;
      seg_data.type = segment;
      seg_data.specificSegmentData = this_type_base_data;
    }
  }
  if(!changed)
    return;

  m_commandDispatcher.submit(new UpdateCurve{m_model, newSegments});
}

} // namespace Curve
